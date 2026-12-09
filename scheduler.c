#include "scheduler.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "msg.h"

/* Nomes aceites em --sched. A ordem tem de coincidir com o enum sched_algo_en. */
static const char *SCHED_NAMES[] = {"FIFO", "RR", "MLFQ", NULL};

static sched_algo_en sched_algo = SCHED_FIFO;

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

/** Send DONE to the application and move the finished burst to the command queue. */
void finish_burst(uint32_t current_time_ms, queue_t *cq, pcb_t *task) {
    msg_t msg = {
        .pid = task->pid,
        .request = PROCESS_REQUEST_DONE,
        .time_ms = current_time_ms
    };
    if (write(task->sockfd, &msg, sizeof(msg_t)) != sizeof(msg_t)) {
        perror("write");
    }
    enqueue_pcb(cq, task);
}

/* ------------------------------------------------------------------ */
/* FIFO                                                               */
/* ------------------------------------------------------------------ */

/* FIFO — não preemptivo: corre o burst até ao fim. */
int sched_fifo(uint32_t current_time_ms, queue_t *rq, queue_t *cq, pcb_t **cpu_task) {
    if (*cpu_task) {
        (*cpu_task)->ellapsed_time_ms += TICKS_MS;
        if ((*cpu_task)->ellapsed_time_ms >= (*cpu_task)->time_ms) {
            printf("[FIFO] t=%u ms: PID %d finished its burst (%u ms)\n",
                   current_time_ms, (*cpu_task)->pid, (*cpu_task)->time_ms);
            finish_burst(current_time_ms, cq, *cpu_task);
            *cpu_task = NULL;
        }
    }

    if (*cpu_task == NULL) {
        *cpu_task = dequeue_pcb(rq);
        if (*cpu_task) {
            (*cpu_task)->slice_start_ms = current_time_ms;
            printf("[FIFO] t=%u ms: dispatch PID %d (burst %u ms, %zd still in ready queue)\n",
                   current_time_ms, (*cpu_task)->pid, (*cpu_task)->time_ms, rq->size);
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
            printf("[RR] t=%u ms: PID %d finished its burst (%u ms)\n",
                   current_time_ms, task->pid, task->time_ms);
            finish_burst(current_time_ms, cq, task);
            *cpu_task = NULL;

        } else if (task->slice_used_ms >= TIME_SLICE_MS) {
            // Passo 2b: o time-slice esgotou-se sem o burst terminar.
            if (rq->size == 0) {
                // Não há mais ninguém à espera: o mesmo processo começa um novo
                // time-slice (preemptá-lo só para o voltar a escolher seria inútil).
                printf("[RR] t=%u ms: PID %d time slice expired (%u/%u ms done), "
                       "ready queue empty -> keeps the CPU\n",
                       current_time_ms, task->pid, task->ellapsed_time_ms, task->time_ms);
                task->slice_used_ms = 0;
                task->slice_start_ms = current_time_ms;
            } else {
                printf("[RR] t=%u ms: PID %d time slice expired (%u/%u ms done) "
                       "-> preempted, back to the tail of the ready queue\n",
                       current_time_ms, task->pid, task->ellapsed_time_ms, task->time_ms);
                enqueue_pcb(rq, task);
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
            printf("[RR] t=%u ms: dispatch PID %d (%u/%u ms done, slice %d ms, "
                   "%zd still in ready queue)\n",
                   current_time_ms, task->pid, task->ellapsed_time_ms, task->time_ms,
                   TIME_SLICE_MS, rq->size);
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
 * MLFQ segundo o OSTEP (cap. 8), com as 5 regras finais:
 *   Regra 1: se Prioridade(A) > Prioridade(B), corre A (e B não corre).
 *   Regra 2: se Prioridade(A) == Prioridade(B), A e B correm em RR, com o
 *            time-slice desse nível.
 *   Regra 3: um processo novo entra no nível de prioridade mais alto (nível 0).
 *   Regra 4: quando um processo esgota o seu allotment num nível (seja qual for
 *            o número de vezes que largou o CPU), desce um nível.
 *   Regra 5: de S em S ms (MLFQ_BOOST_MS), todos os processos sobem ao nível 0.
 *
 * Os níveis mais baixos têm time-slices maiores. Aqui o allotment de cada nível
 * é igual ao seu time-slice. O allotment gasto (mlfq_used_ms) fica guardado no PCB
 * e NÃO é reposto quando o processo bloqueia ou acaba um burst: é isto que impede
 * um processo de "enganar" o escalonador largando o CPU pouco antes do fim do
 * time-slice (regra 4 na versão final do OSTEP).
 *
 * As filas por nível são internas a este ficheiro. Os processos continuam a chegar
 * pela ready queue normal (rq), a partir do check_new_commands(); em cada tick o
 * MLFQ passa-os da rq para a fila do respetivo nível.
 */

// Time-slice (= allotment) de cada nível, em ms. Nível 0 = prioridade mais alta.
static const uint32_t mlfq_slice_ms[MLFQ_LEVELS] = {250, 500, 1000};

static queue_t mlfq_queues[MLFQ_LEVELS];
static uint32_t mlfq_boost_epoch = 0;     // número de boosts já feitos
static uint32_t mlfq_last_boost_ms = 0;

/* Regra 5 aplicada "à chegada": se houve um boost desde a última vez que este
 * processo foi visto (estava bloqueado, ou à espera de comando), volta ao nível 0. */
static void mlfq_apply_boost(pcb_t *task) {
    if (task->mlfq_boost_epoch != mlfq_boost_epoch) {
        task->mlfq_boost_epoch = mlfq_boost_epoch;
        task->mlfq_level = 0;
        task->mlfq_used_ms = 0;
    }
}

/* Nível mais prioritário com processos à espera, ou -1 se todas as filas estiverem vazias. */
static int mlfq_highest_ready_level(void) {
    for (int l = 0; l < MLFQ_LEVELS; l++) {
        if (mlfq_queues[l].size > 0) return l;
    }
    return -1;
}

static void mlfq_print_queues(void) {
    printf("[MLFQ]     queues:");
    for (int l = 0; l < MLFQ_LEVELS; l++) {
        printf("  Q%d(%ums)=[", l, mlfq_slice_ms[l]);
        for (queue_elem_t *e = mlfq_queues[l].head; e != NULL; e = e->next) {
            printf("%d%s", e->pcb->pid, e->next ? "," : "");
        }
        printf("]");
    }
    printf("\n");
}

int sched_mlfq(uint32_t current_time_ms, queue_t *rq, queue_t *cq, pcb_t **cpu_task) {
    pcb_t *task;

    // Passo 1 (regra 5): priority boost periódico. Todos os processos que o MLFQ
    // conhece (nas filas e no CPU) sobem ao nível 0; os outros (bloqueados ou à
    // espera de comando) sobem quando voltarem à ready queue (mlfq_apply_boost).
    if (current_time_ms - mlfq_last_boost_ms >= MLFQ_BOOST_MS) {
        mlfq_last_boost_ms = current_time_ms;
        mlfq_boost_epoch++;
        printf("[MLFQ] t=%u ms: priority boost #%u -> all processes move to Q0\n",
               current_time_ms, mlfq_boost_epoch);
        for (int l = 1; l < MLFQ_LEVELS; l++) {
            while ((task = dequeue_pcb(&mlfq_queues[l])) != NULL) {
                mlfq_apply_boost(task);
                enqueue_pcb(&mlfq_queues[0], task);
            }
        }
        for (queue_elem_t *e = mlfq_queues[0].head; e != NULL; e = e->next) {
            mlfq_apply_boost(e->pcb);
        }
        if (*cpu_task) {
            // O processo que está no CPU também sobe ao nível 0 e começa um
            // time-slice novo nesse nível.
            mlfq_apply_boost(*cpu_task);
            (*cpu_task)->slice_used_ms = 0;
            (*cpu_task)->slice_start_ms = current_time_ms;
            printf("[MLFQ]     PID %d (on the CPU) is now in Q0\n", (*cpu_task)->pid);
        }
        mlfq_print_queues();
    }

    // Passo 2: processos que chegaram à ready queue vão para a fila do seu nível
    // (regra 3: um processo novo tem mlfq_level = 0, definido em new_pcb()).
    while ((task = dequeue_pcb(rq)) != NULL) {
        mlfq_apply_boost(task);
        enqueue_pcb(&mlfq_queues[task->mlfq_level], task);
        printf("[MLFQ] t=%u ms: PID %d ready -> Q%d (allotment used %u/%u ms)\n",
               current_time_ms, task->pid, task->mlfq_level,
               task->mlfq_used_ms, mlfq_slice_ms[task->mlfq_level]);
    }

    // Passo 3: contabilizar o tick do processo que está no CPU.
    task = *cpu_task;
    if (task) {
        int level = task->mlfq_level;
        task->ellapsed_time_ms += TICKS_MS;
        task->slice_used_ms += TICKS_MS;
        if (level < MLFQ_LEVELS - 1) task->mlfq_used_ms += TICKS_MS; // no último nível não há allotment

        int finished = task->ellapsed_time_ms >= task->time_ms;
        int allotment_spent = task->mlfq_used_ms >= mlfq_slice_ms[level];

        // Regra 4: allotment esgotado -> desce um nível (exceto no último nível,
        // onde os processos simplesmente fazem RR).
        if (allotment_spent && level < MLFQ_LEVELS - 1) {
            task->mlfq_level = level + 1;
            task->mlfq_used_ms = 0;
            printf("[MLFQ] t=%u ms: PID %d used its %u ms allotment in Q%d -> demoted to Q%d\n",
                   current_time_ms, task->pid, mlfq_slice_ms[level], level, level + 1);
        }

        if (finished) {
            printf("[MLFQ] t=%u ms: PID %d finished its burst (%u ms), stays in Q%d\n",
                   current_time_ms, task->pid, task->time_ms, task->mlfq_level);
            finish_burst(current_time_ms, cq, task);
            *cpu_task = NULL;

        } else if (task->mlfq_level != level) {
            // Foi despromovido: sai do CPU e vai para o fim da fila do novo nível.
            enqueue_pcb(&mlfq_queues[task->mlfq_level], task);
            *cpu_task = NULL;

        } else if (task->slice_used_ms >= mlfq_slice_ms[level]) {
            // Só acontece no último nível: time-slice esgotado, RR entre os
            // processos desse nível (regra 2).
            if (mlfq_highest_ready_level() == -1) {
                printf("[MLFQ] t=%u ms: PID %d time slice expired in Q%d, no one else ready "
                       "-> keeps the CPU\n", current_time_ms, task->pid, level);
                task->slice_used_ms = 0;
                task->slice_start_ms = current_time_ms;
            } else {
                printf("[MLFQ] t=%u ms: PID %d time slice expired in Q%d -> back to the tail of Q%d\n",
                       current_time_ms, task->pid, level, level);
                enqueue_pcb(&mlfq_queues[level], task);
                *cpu_task = NULL;
            }
        }
    }

    // Passo 4 (regra 1): se chegou um processo de prioridade mais alta do que o que
    // está no CPU, este é preemptado e volta ao fim da sua fila (mantém o allotment gasto).
    task = *cpu_task;
    if (task) {
        int high = mlfq_highest_ready_level();
        if (high != -1 && high < task->mlfq_level) {
            printf("[MLFQ] t=%u ms: PID %d (Q%d) preempted by a process in Q%d\n",
                   current_time_ms, task->pid, task->mlfq_level, high);
            enqueue_pcb(&mlfq_queues[task->mlfq_level], task);
            *cpu_task = NULL;
        }
    }

    // Passo 5: CPU livre -> escolher a cabeça da fila de nível mais alto não vazia.
    if (*cpu_task == NULL) {
        int high = mlfq_highest_ready_level();
        if (high != -1) {
            task = dequeue_pcb(&mlfq_queues[high]);
            task->slice_start_ms = current_time_ms;
            task->slice_used_ms = 0;
            printf("[MLFQ] t=%u ms: dispatch PID %d from Q%d (%u/%u ms done, "
                   "allotment used %u/%u ms)\n",
                   current_time_ms, task->pid, high, task->ellapsed_time_ms, task->time_ms,
                   task->mlfq_used_ms, mlfq_slice_ms[high]);
            mlfq_print_queues();
            *cpu_task = task;
            return 1;
        }
    }
    return 0;
}

/* ------------------------------------------------------------------ */

int scheduler(uint32_t current_time_ms, queue_t *rq, queue_t *cq, pcb_t **cpu_task) {
    switch (sched_algo) {
        case SCHED_FIFO: return sched_fifo(current_time_ms, rq, cq, cpu_task);
        case SCHED_RR:   return sched_rr(current_time_ms, rq, cq, cpu_task);
        case SCHED_MLFQ: return sched_mlfq(current_time_ms, rq, cq, cpu_task);
    }
    return 0;
}
