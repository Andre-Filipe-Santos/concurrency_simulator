#include "scheduler.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "msg.h"
#include "sync.h"

/* Nomes aceites em --sched. A ordem tem de coincidir com o enum sched_algo_en. */
static const char *SCHED_NAMES[] = {"FIFO", "RR", "MLFQ", NULL};

static sched_algo_en sched_algo = SCHED_ALGO_FIFO;

/*
 * TP3 — escalonador com vários cores.
 * Todas as funções deste ficheiro (exceto set/get_sched_algo, usadas antes de as
 * threads arrancarem) são chamadas com o ready_lock na mão (ver ossim.c, core_worker).
 * Por isso as variáveis globais abaixo, as filas do MLFQ e a ready_queue nunca são
 * acedidas por duas threads ao mesmo tempo.
 */
int sched_idle_cores = 0;   // nº de core_worker bloqueados à espera de trabalho

/* As mensagens do escalonador saem por sim_log() (sync.h). O core que tomou a
 * decisão aparece na coluna da thread (ex.: "CORE 1 tid=145"), porque é sempre a
 * thread desse core que chama o escalonador. */

int set_sched_algo(const char *name) {
    for (int i = 0; SCHED_NAMES[i] != NULL; i++) {
        if (strcasecmp(SCHED_NAMES[i], name) == 0) {
            sched_algo = (sched_algo_en) i;
            return sched_algo;
        }
    }
    return -1;
}

const char *get_sched_algo_str(void) {
    return SCHED_NAMES[sched_algo];
}

/**
 * Move the finished burst to the queue of finished bursts (cq).
 *
 * TP3: o escalonador é chamado com o ready_lock na mão, por isso aqui NÃO se envia
 * a mensagem DONE à aplicação (seria uma chamada ao sistema, write(), dentro da
 * secção crítica, a atrasar todos os outros cores). O processo só é posto na fila
 * local "done" do core; é o core_worker que, já sem o ready_lock, envia o DONE
 * (send_done) e entrega o processo na command_queue.
 */
void finish_burst(uint32_t current_time_ms, queue_t *cq, pcb_t *task) {
    (void) current_time_ms;
    enqueue_pcb(cq, task);
}

/** Envia DONE à aplicação: o burst (ou a E/S) do processo terminou. */
void send_done(pcb_t *task, uint32_t current_time_ms) {
    msg_t msg = {
        .pid = task->pid,
        .request = PROCESS_REQUEST_DONE,
        .time_ms = current_time_ms
    };
    if (write(task->sockfd, &msg, sizeof(msg_t)) != sizeof(msg_t)) {
        perror("write");
    }
}

/* ------------------------------------------------------------------ */
/* FIFO                                                               */
/* ------------------------------------------------------------------ */

/* FIFO — não preemptivo: corre o burst até ao fim. */
int sched_fifo(uint32_t current_time_ms, queue_t *rq, queue_t *cq, pcb_t **cpu_task) {
    if (*cpu_task) {
        (*cpu_task)->ellapsed_time_ms += TICKS_MS;
        if ((*cpu_task)->ellapsed_time_ms >= (*cpu_task)->time_ms) {
            sim_log(current_time_ms, "SCHED FIFO",
                    "PID %d finished its CPU burst (%u/%u ms) -> leaves the CPU",
                    (*cpu_task)->pid, (*cpu_task)->ellapsed_time_ms, (*cpu_task)->time_ms);
            finish_burst(current_time_ms, cq, *cpu_task);
            *cpu_task = NULL;
        }
    }

    if (*cpu_task == NULL) {
        *cpu_task = dequeue_pcb(rq);
        if (*cpu_task) {
            (*cpu_task)->slice_start_ms = current_time_ms;
            sim_log(current_time_ms, "SCHED FIFO",
                    "DISPATCH PID %d (head of the ready queue): CPU burst of %u ms, runs to the end"
                    " (no preemption) | still waiting in ready queue: %zd",
                    (*cpu_task)->pid, (*cpu_task)->time_ms, rq->size);
            return 1;
        }
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* RR (Round Robin)                                                   */
/* ------------------------------------------------------------------ */

/*
 * RR — preemptivo: cada processo corre no máximo TIME_SLICE_MS seguidos.
 * Se o burst não terminar dentro do time-slice, o processo é retirado do CPU e
 * volta para o FIM da ready queue, e o processo seguinte da fila passa a correr.
 *
 * O tempo de CPU é contado em ticks (TICKS_MS), tal como no FIFO:
 *   ellapsed_time_ms = tempo do burst já executado (não é reposto na preempção)
 *   slice_used_ms    = tempo já usado no time-slice atual
 */
int sched_rr(uint32_t current_time_ms, queue_t *rq, queue_t *cq, pcb_t **cpu_task) {
    pcb_t *task = *cpu_task;

    // Passo 1: contabilizar o tick do processo que está no CPU.
    if (task) {
        task->ellapsed_time_ms += TICKS_MS;
        task->slice_used_ms += TICKS_MS;

        if (task->ellapsed_time_ms >= task->time_ms) {
            // Passo 2a: o burst terminou dentro do time-slice.
            sim_log(current_time_ms, "SCHED RR",
                    "PID %d finished its CPU burst (%u/%u ms) after %u ms of its %d ms time slice"
                    " -> leaves the CPU",
                    task->pid, task->ellapsed_time_ms, task->time_ms, task->slice_used_ms, TIME_SLICE_MS);
            finish_burst(current_time_ms, cq, task);
            *cpu_task = NULL;

        } else if (task->slice_used_ms >= TIME_SLICE_MS) {
            // Passo 2b: o time-slice esgotou-se sem o burst terminar.
            if (rq->size == 0) {
                // Não há mais ninguém à espera: o mesmo processo começa um novo
                // time-slice (preemptá-lo só para o voltar a escolher seria inútil).
                sim_log(current_time_ms, "SCHED RR",
                        "PID %d used its whole %d ms time slice (burst %u/%u ms done); ready queue"
                        " is empty -> keeps the CPU with a new time slice",
                        task->pid, TIME_SLICE_MS, task->ellapsed_time_ms, task->time_ms);
                task->slice_used_ms = 0;
                task->slice_start_ms = current_time_ms;
            } else {
                enqueue_pcb(rq, task);
                sim_log(current_time_ms, "SCHED RR",
                        "PREEMPT PID %d: used its whole %d ms time slice (burst %u/%u ms done)"
                        " -> back to the TAIL of the ready queue (now %zd waiting)",
                        task->pid, TIME_SLICE_MS, task->ellapsed_time_ms, task->time_ms, rq->size);
                *cpu_task = NULL;
            }
        }
    }

    // Passo 3: CPU livre -> escolher o processo à cabeça da ready queue.
    if (*cpu_task == NULL) {
        task = dequeue_pcb(rq);
        if (task) {
            task->slice_start_ms = current_time_ms;
            task->slice_used_ms = 0;
            sim_log(current_time_ms, "SCHED RR",
                    "DISPATCH PID %d (head of the ready queue): burst %u/%u ms done, gets a %d ms"
                    " time slice | still waiting in ready queue: %zd",
                    task->pid, task->ellapsed_time_ms, task->time_ms, TIME_SLICE_MS, rq->size);
            *cpu_task = task;
            return 1;
        }
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* MLFQ (Multi-Level Feedback Queue)                                  */
/* ------------------------------------------------------------------ */

/*
 * MLFQ com as 5 regras dos slides (SO-02, slides 70-82) e do email dos docentes:
 *   Regra 1: se Prioridade(A) > Prioridade(B), A executa (B não executa).
 *   Regra 2: se Prioridade(A) = Prioridade(B), A e B executam em regime round-robin,
 *            usando o time slice (quantum) definido para essa fila.
 *   Regra 3: quando um processo entra no sistema, é colocado na fila de prioridade
 *            mais alta (a fila do topo).
 *   Regra 4: quando um processo usa o CPU durante um time slice, mesmo que tenha
 *            feito E/S pelo meio, a sua prioridade é reduzida um nível (slide 79).
 *   Regra 5: após um determinado período S, todos os processos do sistema são
 *            movidos para a fila do topo.
 *
 * NUMERAÇÃO DAS FILAS (igual aos slides): o número MAIOR é a prioridade MAIS ALTA.
 * Com 3 níveis: Q2 = fila do topo (MLFQ_TOP), Q1, Q0 = fila mais baixa
 * (MLFQ_BOTTOM). Um processo "desce" de Q2 para Q1 e de Q1 para Q0.
 *
 * TIME SLICE POR FILA (mlfq_quantum_ms, definido em scheduler.h): as filas de
 * prioridade mais alta têm time slices mais pequenos (slide 80).
 *
 * REGRA 4 — "mesmo que tenha feito E/S pelo meio": o tempo de CPU que o processo
 * usa na fila vai-se SOMANDO em mlfq_used_ms, também entre bursts diferentes. Não é
 * reposto quando o processo cede o CPU (bloqueia em E/S ou acaba o burst); só é
 * reposto quando o processo desce de fila ou há um boost. Quando a soma chega a um
 * time slice da fila, o processo desce. É isto que impede um processo de "enganar"
 * o escalonador fazendo E/S pouco antes do fim do time slice (slide 77).
 * Na fila mais baixa (Q0) não há para onde descer: aí os processos fazem
 * round-robin, cada vez com um time slice de Q0 (regra 2).
 *
 * As filas por nível são internas a este ficheiro. Os processos continuam a chegar
 * pela ready queue normal (rq), a partir do check_new_commands(); em cada tick o
 * MLFQ passa-os da rq para a fila do respetivo nível.
 */

// Time slice de cada fila, indexado pelo número da fila (valores em scheduler.h):
//   mlfq_quantum_ms[0] = Q0 (mínima), [1] = Q1, [2] = Q2 (fila do topo).
static const uint32_t mlfq_quantum_ms[MLFQ_LEVELS] = {
    MLFQ_TIME_SLICE_Q0_MS, MLFQ_TIME_SLICE_Q1_MS, MLFQ_TIME_SLICE_Q2_MS
};

// O período S do boost (regra 5) é MLFQ_BOOST_MS, em scheduler.h.

static queue_t mlfq_queues[MLFQ_LEVELS];  // mlfq_queues[q] = fila Qq
static uint32_t mlfq_boost_epoch = 0;     // número de boosts já feitos
static uint32_t mlfq_last_boost_ms = 0;

/* Regra 5 aplicada "à chegada": se houve um boost desde a última vez que este
 * processo foi visto (estava bloqueado, ou à espera de comando), volta ao topo. */
static void mlfq_apply_boost(pcb_t *task) {
    if (task->mlfq_boost_epoch != mlfq_boost_epoch) {
        task->mlfq_boost_epoch = mlfq_boost_epoch;
        task->mlfq_level = MLFQ_TOP;
        task->mlfq_used_ms = 0;
    }
}

/* Fila de prioridade mais alta com processos à espera (procura de Q2 para Q0),
 * ou -1 se todas as filas estiverem vazias. */
static int mlfq_highest_ready_level(void) {
    for (int q = MLFQ_TOP; q >= MLFQ_BOTTOM; q--) {
        if (mlfq_queues[q].size > 0) return q;
    }
    return -1;
}

/* Mostra as filas da prioridade mais alta para a mais baixa, como nos slides
 * (a cabeça de cada fila é o PID mais à esquerda). A linha é escrita aos bocados
 * (um printf por PID), por isso é escrita com o log_lock na mão: assim nenhuma
 * outra thread escreve no meio dela. */
static void mlfq_print_queues(uint32_t current_time_ms) {
    Pthread_mutex_lock(&log_lock);
    log_prefix(current_time_ms, "SCHED MLFQ");
    printf("  waiting in the queues (highest priority first, head on the left):");
    for (int q = MLFQ_TOP; q >= MLFQ_BOTTOM; q--) {
        printf("  Q%d(slice %u ms)=[", q, mlfq_quantum_ms[q]);
        for (queue_elem_t *e = mlfq_queues[q].head; e != NULL; e = e->next) {
            printf("%d%s", e->pcb->pid, e->next ? "," : "");
        }
        printf("]");
    }
    printf("\n");
    Pthread_mutex_unlock(&log_lock);
}

int sched_mlfq(uint32_t current_time_ms, queue_t *rq, queue_t *cq, pcb_t **cpu_task) {
    pcb_t *task;

    // Passo 1 (regra 5): priority boost periódico. Todos os processos que estão nas
    // filas sobem já para o topo; os que estão nos CPUs sobem no próximo tick do
    // respetivo core (passo 3); os outros (bloqueados ou à espera de comando) sobem
    // quando voltarem à ready queue (mlfq_apply_boost no passo 2).
    if (current_time_ms - mlfq_last_boost_ms >= MLFQ_BOOST_MS) {
        mlfq_last_boost_ms = current_time_ms;
        mlfq_boost_epoch++;
        sim_log(current_time_ms, "SCHED MLFQ",
                "RULE 5: priority BOOST #%u (every S = %u ms) -> all processes move to the top"
                " queue Q%d",
                mlfq_boost_epoch, MLFQ_BOOST_MS, MLFQ_TOP);
        // Passar as filas de baixo para o fim da fila do topo (Q1 primeiro, depois Q0).
        for (int q = MLFQ_TOP - 1; q >= MLFQ_BOTTOM; q--) {
            while ((task = dequeue_pcb(&mlfq_queues[q])) != NULL) {
                mlfq_apply_boost(task);
                enqueue_pcb(&mlfq_queues[MLFQ_TOP], task);
            }
        }
        for (queue_elem_t *e = mlfq_queues[MLFQ_TOP].head; e != NULL; e = e->next) {
            mlfq_apply_boost(e->pcb);
        }
        mlfq_print_queues(current_time_ms);
    }

    // Passo 2: processos que chegaram à ready queue vão para a fila do seu nível
    // (regra 3: um processo novo tem mlfq_level = MLFQ_TOP, definido em new_pcb()).
    while ((task = dequeue_pcb(rq)) != NULL) {
        mlfq_apply_boost(task);
        enqueue_pcb(&mlfq_queues[task->mlfq_level], task);
        sim_log(current_time_ms, "SCHED MLFQ",
                "PID %d is ready -> enters Q%d%s (CPU already used in Q%d: %u of %u ms)",
                task->pid, task->mlfq_level, task->mlfq_level == MLFQ_TOP ? " = top queue" : "",
                task->mlfq_level, task->mlfq_used_ms, mlfq_quantum_ms[task->mlfq_level]);
    }

    // Passo 3: contabilizar o tick do processo que está neste core.
    task = *cpu_task;
    if (task) {
        // Regra 5 para o processo que está neste core: se houve um boost desde que
        // foi escolhido, sobe ao topo e começa um time-slice novo nesse nível.
        if (task->mlfq_boost_epoch != mlfq_boost_epoch) {
            mlfq_apply_boost(task);
            task->slice_used_ms = 0;
            task->slice_start_ms = current_time_ms;
            sim_log(current_time_ms, "SCHED MLFQ",
                    "RULE 5: PID %d is on this CPU -> boosted to Q%d, starts a new time slice",
                    task->pid, MLFQ_TOP);
        }
        int level = task->mlfq_level;
        task->ellapsed_time_ms += TICKS_MS;   // progresso do burst
        task->slice_used_ms += TICKS_MS;      // tempo desta vez no CPU (para o RR em Q0)
        if (level > MLFQ_BOTTOM) task->mlfq_used_ms += TICKS_MS; // CPU somado nesta fila (regra 4)

        int finished = task->ellapsed_time_ms >= task->time_ms;
        // Regra 4: o CPU somado nesta fila (mesmo com E/S pelo meio) chegou a um
        // time slice da fila -> desce uma fila (de Qn para Qn-1).
        int demote = level > MLFQ_BOTTOM && task->mlfq_used_ms >= mlfq_quantum_ms[level];
        // Regra 2 na fila mais baixa: esta vez no CPU já durou um time slice de Q0.
        int bottom_slice_expired = level == MLFQ_BOTTOM && task->slice_used_ms >= mlfq_quantum_ms[level];

        if (demote) {
            task->mlfq_level = level - 1;
            task->mlfq_used_ms = 0;   // na nova fila começa a somar do zero
            sim_log(current_time_ms, "SCHED MLFQ",
                    "RULE 4: PID %d used up the %u ms time slice of Q%d (CPU summed over its"
                    " bursts) -> DEMOTED to Q%d",
                    task->pid, mlfq_quantum_ms[level], level, level - 1);
        }

        if (finished) {
            sim_log(current_time_ms, "SCHED MLFQ",
                    "PID %d finished its CPU burst (%u/%u ms) -> leaves the CPU, stays in Q%d"
                    " (CPU used in Q%d: %u of %u ms)",
                    task->pid, task->ellapsed_time_ms, task->time_ms, task->mlfq_level,
                    task->mlfq_level, task->mlfq_used_ms, mlfq_quantum_ms[task->mlfq_level]);
            finish_burst(current_time_ms, cq, task);
            *cpu_task = NULL;

        } else if (demote) {
            // Desceu de fila: sai do CPU e vai para o fim da fila do novo nível.
            enqueue_pcb(&mlfq_queues[task->mlfq_level], task);
            *cpu_task = NULL;

        } else if (bottom_slice_expired) {
            // Regra 2 em Q0: round-robin. O processo vai para o fim de Q0 e dá a vez
            // ao próximo. Se não houver mais ninguém pronto, continua a correr com um
            // time slice novo (todas as filas acima estão vazias).
            if (mlfq_highest_ready_level() == -1) {
                sim_log(current_time_ms, "SCHED MLFQ",
                        "RULE 2: PID %d used its %u ms time slice in Q%d; no other process is"
                        " ready -> keeps the CPU with a new time slice",
                        task->pid, mlfq_quantum_ms[level], level);
                task->slice_used_ms = 0;
                task->slice_start_ms = current_time_ms;
            } else {
                enqueue_pcb(&mlfq_queues[level], task);
                sim_log(current_time_ms, "SCHED MLFQ",
                        "RULE 2: PREEMPT PID %d: used its %u ms time slice in Q%d -> round-robin,"
                        " back to the TAIL of Q%d",
                        task->pid, mlfq_quantum_ms[level], level, level);
                *cpu_task = NULL;
            }
        }
    }

    // Passo 4 (regra 1): se está à espera um processo de prioridade mais alta (fila
    // de número maior) do que o que está no CPU, este é preemptado e volta ao fim da
    // sua fila (mantém o tempo de CPU já somado nessa fila).
    // Com vários cores: só se preempta se não houver nenhum core livre; se houver,
    // é esse core livre que vai buscar o processo prioritário (o core_worker acorda-o).
    task = *cpu_task;
    if (task && sched_idle_cores == 0) {
        int high = mlfq_highest_ready_level();
        if (high != -1 && high > task->mlfq_level) {
            sim_log(current_time_ms, "SCHED MLFQ",
                    "RULE 1: PREEMPT PID %d (Q%d): a process in Q%d (higher priority) is waiting"
                    " and no core is idle -> PID %d back to the tail of Q%d",
                    task->pid, task->mlfq_level, high, task->pid, task->mlfq_level);
            enqueue_pcb(&mlfq_queues[task->mlfq_level], task);
            *cpu_task = NULL;
        }
    }

    // Passo 5: CPU livre -> escolher a cabeça da fila de prioridade mais alta não vazia.
    if (*cpu_task == NULL) {
        int high = mlfq_highest_ready_level();
        if (high != -1) {
            task = dequeue_pcb(&mlfq_queues[high]);
            task->slice_start_ms = current_time_ms;
            task->slice_used_ms = 0;
            sim_log(current_time_ms, "SCHED MLFQ",
                    "DISPATCH PID %d from Q%d (highest non-empty queue): burst %u/%u ms done,"
                    " CPU used in Q%d: %u of %u ms",
                    task->pid, high, task->ellapsed_time_ms, task->time_ms,
                    high, task->mlfq_used_ms, mlfq_quantum_ms[high]);
            mlfq_print_queues(current_time_ms);
            *cpu_task = task;
            return 1;
        }
    }
    return 0;
}

/* ------------------------------------------------------------------ */

int sched_ready_count(queue_t *rq) {
    int n = (int) rq->size;
    // No MLFQ os processos prontos também podem estar nas filas internas de cada nível.
    if (sched_algo == SCHED_ALGO_MLFQ) {
        for (int l = 0; l < MLFQ_LEVELS; l++) n += (int) mlfq_queues[l].size;
    }
    return n;
}

int scheduler(int core_id, uint32_t current_time_ms, queue_t *rq, queue_t *cq, pcb_t **cpu_task) {
    (void) core_id;  // o core aparece no log pelo nome da thread (ver sim_log)
    switch (sched_algo) {
        case SCHED_ALGO_FIFO: return sched_fifo(current_time_ms, rq, cq, cpu_task);
        case SCHED_ALGO_RR:   return sched_rr(current_time_ms, rq, cq, cpu_task);
        case SCHED_ALGO_MLFQ: return sched_mlfq(current_time_ms, rq, cq, cpu_task);
    }
    return 0;
}
