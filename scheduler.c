#include "scheduler.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "msg.h"

/* Nomes aceites em --sched. A ordem tem de coincidir com o enum sched_algo_en. */
static const char *SCHED_NAMES[] = {"FIFO", "RR", "MLFQ", NULL};

static sched_algo_en sched_algo = SCHED_ALGO_FIFO;

/*
 * TP3: as funções de escalonamento são chamadas pelo core_worker com o ready_lock
 * (e o command_lock) na mão. Por isso a ready queue, as filas do MLFQ e as
 * variáveis globais deste ficheiro nunca são usadas por duas threads ao mesmo tempo.
 */
int sched_idle_cores = 0;   // cores parados à espera de trabalho (ready_lock)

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
int sched_fifo(int core, uint32_t current_time_ms, queue_t *rq, queue_t *cq, pcb_t **cpu_task) {
    if (*cpu_task) {
        (*cpu_task)->ellapsed_time_ms += TICKS_MS;
        if ((*cpu_task)->ellapsed_time_ms >= (*cpu_task)->time_ms) {
            printf("[%6u ms] [CORE %d] FIFO: PID %d finished its burst (%u ms)\n",
                   current_time_ms, core, (*cpu_task)->pid, (*cpu_task)->time_ms);
            finish_burst(current_time_ms, cq, *cpu_task);
            *cpu_task = NULL;
        }
    }

    if (*cpu_task == NULL) {
        *cpu_task = dequeue_pcb(rq);
        if (*cpu_task) {
            (*cpu_task)->slice_start_ms = current_time_ms;
            printf("[%6u ms] [CORE %d] FIFO: dispatch PID %d (burst %u ms, %zd still in ready queue)\n",
                   current_time_ms, core, (*cpu_task)->pid, (*cpu_task)->time_ms, rq->size);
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
 * Se o burst não terminar dentro do time slice, o processo volta para o FIM da
 * ready queue e o processo seguinte da fila passa a correr.
 *   ellapsed_time_ms = tempo do burst já executado
 *   slice_used_ms    = tempo já usado no time slice atual
 */
int sched_rr(int core, uint32_t current_time_ms, queue_t *rq, queue_t *cq, pcb_t **cpu_task) {
    pcb_t *task = *cpu_task;

    // Passo 1: contabilizar o tick do processo que está no core.
    if (task) {
        task->ellapsed_time_ms += TICKS_MS;
        task->slice_used_ms += TICKS_MS;

        if (task->ellapsed_time_ms >= task->time_ms) {
            // Passo 2a: o burst terminou dentro do time slice.
            printf("[%6u ms] [CORE %d] RR: PID %d finished its burst (%u ms)\n",
                   current_time_ms, core, task->pid, task->time_ms);
            finish_burst(current_time_ms, cq, task);
            *cpu_task = NULL;

        } else if (task->slice_used_ms >= TIME_SLICE_MS) {
            // Passo 2b: o time slice esgotou-se sem o burst terminar.
            if (rq->size == 0) {
                // Ninguém à espera: o mesmo processo começa um novo time slice.
                printf("[%6u ms] [CORE %d] RR: PID %d time slice expired (%u/%u ms done), "
                       "ready queue empty -> keeps the CPU\n",
                       current_time_ms, core, task->pid, task->ellapsed_time_ms, task->time_ms);
                task->slice_used_ms = 0;
                task->slice_start_ms = current_time_ms;
            } else {
                printf("[%6u ms] [CORE %d] RR: PID %d time slice expired (%u/%u ms done) "
                       "-> preempted, back to the tail of the ready queue\n",
                       current_time_ms, core, task->pid, task->ellapsed_time_ms, task->time_ms);
                enqueue_pcb(rq, task);
                *cpu_task = NULL;
            }
        }
    }

    // Passo 3: core livre -> escolher o processo à cabeça da ready queue.
    if (*cpu_task == NULL) {
        task = dequeue_pcb(rq);
        if (task) {
            task->slice_start_ms = current_time_ms;
            task->slice_used_ms = 0;
            printf("[%6u ms] [CORE %d] RR: dispatch PID %d (%u/%u ms done, slice %d ms, "
                   "%zd still in ready queue)\n",
                   current_time_ms, core, task->pid, task->ellapsed_time_ms, task->time_ms,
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
 * MLFQ com as 5 regras:
 *   Regra 1: se Prioridade(A) > Prioridade(B), A executa (B não executa).
 *   Regra 2: se Prioridade(A) = Prioridade(B), A e B executam em round-robin.
 *   Regra 3: um processo novo entra na fila do topo (Q2).
 *   Regra 4: quando um processo usa um time slice da sua fila (somando o CPU de
 *            vários bursts, mesmo com E/S pelo meio), desce uma fila.
 *   Regra 5: de S em S ms (MLFQ_BOOST_MS), todos os processos voltam ao topo.
 *
 * As filas de cada nível são internas a este ficheiro. Os processos chegam pela
 * ready queue normal (rq) e, em cada tick, o MLFQ passa-os para a fila do seu nível.
 */

// Time slice de cada fila: mlfq_quantum_ms[0] = Q0, [1] = Q1, [2] = Q2.
static const uint32_t mlfq_quantum_ms[MLFQ_LEVELS] = {
    MLFQ_TIME_SLICE_Q0_MS, MLFQ_TIME_SLICE_Q1_MS, MLFQ_TIME_SLICE_Q2_MS
};

static queue_t mlfq_queues[MLFQ_LEVELS];  // mlfq_queues[q] = fila Qq
static uint32_t mlfq_boost_epoch = 0;     // número de boosts já feitos
static uint32_t mlfq_last_boost_ms = 0;

/* Regra 5 "à chegada": se houve um boost desde a última vez que este processo foi
 * visto (estava bloqueado ou à espera de comando), volta ao topo. */
static void mlfq_apply_boost(pcb_t *task) {
    if (task->mlfq_boost_epoch != mlfq_boost_epoch) {
        task->mlfq_boost_epoch = mlfq_boost_epoch;
        task->mlfq_level = MLFQ_TOP;
        task->mlfq_used_ms = 0;
    }
}

/* Fila de prioridade mais alta com processos à espera, ou -1 se estão todas vazias. */
static int mlfq_highest_ready_level(void) {
    for (int q = MLFQ_TOP; q >= MLFQ_BOTTOM; q--) {
        if (mlfq_queues[q].size > 0) return q;
    }
    return -1;
}

static void mlfq_print_queues(int core, uint32_t current_time_ms) {
    printf("[%6u ms] [CORE %d] MLFQ:   waiting in Q2=%zd Q1=%zd Q0=%zd\n",
           current_time_ms, core, mlfq_queues[2].size, mlfq_queues[1].size, mlfq_queues[0].size);
}

int sched_mlfq(int core, uint32_t current_time_ms, queue_t *rq, queue_t *cq, pcb_t **cpu_task) {
    pcb_t *task;

    // Passo 1 (regra 5): priority boost periódico. Os processos das filas sobem já
    // para o topo; os que estão nos cores sobem no passo 3; os outros sobem quando
    // voltarem à ready queue (mlfq_apply_boost no passo 2).
    if (current_time_ms - mlfq_last_boost_ms >= MLFQ_BOOST_MS) {
        mlfq_last_boost_ms = current_time_ms;
        mlfq_boost_epoch++;
        printf("[%6u ms] [CORE %d] MLFQ: RULE 5: priority boost #%u -> all processes move to Q%d\n",
               current_time_ms, core, mlfq_boost_epoch, MLFQ_TOP);
        for (int q = MLFQ_TOP - 1; q >= MLFQ_BOTTOM; q--) {
            while ((task = dequeue_pcb(&mlfq_queues[q])) != NULL) {
                mlfq_apply_boost(task);
                enqueue_pcb(&mlfq_queues[MLFQ_TOP], task);
            }
        }
        for (queue_elem_t *e = mlfq_queues[MLFQ_TOP].head; e != NULL; e = e->next) {
            mlfq_apply_boost(e->pcb);
        }
        mlfq_print_queues(core, current_time_ms);
    }

    // Passo 2: processos que chegaram à ready queue vão para a fila do seu nível
    // (regra 3: um processo novo tem mlfq_level = MLFQ_TOP, definido em new_pcb()).
    while ((task = dequeue_pcb(rq)) != NULL) {
        mlfq_apply_boost(task);
        enqueue_pcb(&mlfq_queues[task->mlfq_level], task);
        printf("[%6u ms] [CORE %d] MLFQ: PID %d ready -> Q%d (CPU used in Q%d: %u/%u ms)\n",
               current_time_ms, core, task->pid, task->mlfq_level,
               task->mlfq_level, task->mlfq_used_ms, mlfq_quantum_ms[task->mlfq_level]);
    }

    // Passo 3: contabilizar o tick do processo que está neste core.
    task = *cpu_task;
    if (task) {
        // Regra 5 para o processo que está no core: sobe ao topo, time slice novo.
        if (task->mlfq_boost_epoch != mlfq_boost_epoch) {
            mlfq_apply_boost(task);
            task->slice_used_ms = 0;
            task->slice_start_ms = current_time_ms;
            printf("[%6u ms] [CORE %d] MLFQ: RULE 5: PID %d (on this core) boosted to Q%d\n",
                   current_time_ms, core, task->pid, MLFQ_TOP);
        }
        int level = task->mlfq_level;
        task->ellapsed_time_ms += TICKS_MS;
        task->slice_used_ms += TICKS_MS;
        if (level > MLFQ_BOTTOM) task->mlfq_used_ms += TICKS_MS;  // CPU somado nesta fila

        int finished = task->ellapsed_time_ms >= task->time_ms;
        // Regra 4: usou um time slice desta fila (somado entre bursts) -> desce.
        int demote = level > MLFQ_BOTTOM && task->mlfq_used_ms >= mlfq_quantum_ms[level];
        // Regra 2 na fila mais baixa: esta vez no core já durou um time slice de Q0.
        int bottom_slice_expired = level == MLFQ_BOTTOM && task->slice_used_ms >= mlfq_quantum_ms[level];

        if (demote) {
            task->mlfq_level = level - 1;
            task->mlfq_used_ms = 0;
            printf("[%6u ms] [CORE %d] MLFQ: RULE 4: PID %d used the %u ms time slice of Q%d "
                   "-> demoted to Q%d\n",
                   current_time_ms, core, task->pid, mlfq_quantum_ms[level], level, level - 1);
        }

        if (finished) {
            printf("[%6u ms] [CORE %d] MLFQ: PID %d finished its burst (%u ms), stays in Q%d\n",
                   current_time_ms, core, task->pid, task->time_ms, task->mlfq_level);
            finish_burst(current_time_ms, cq, task);
            *cpu_task = NULL;

        } else if (demote) {
            // Desceu de fila: sai do core e vai para o fim da fila do novo nível.
            enqueue_pcb(&mlfq_queues[task->mlfq_level], task);
            *cpu_task = NULL;

        } else if (bottom_slice_expired) {
            if (mlfq_highest_ready_level() == -1) {
                printf("[%6u ms] [CORE %d] MLFQ: RULE 2: PID %d time slice expired in Q%d, "
                       "no one else ready -> keeps the CPU\n",
                       current_time_ms, core, task->pid, level);
                task->slice_used_ms = 0;
                task->slice_start_ms = current_time_ms;
            } else {
                printf("[%6u ms] [CORE %d] MLFQ: RULE 2: PID %d time slice expired in Q%d "
                       "-> round-robin, back to the tail of Q%d\n",
                       current_time_ms, core, task->pid, level, level);
                enqueue_pcb(&mlfq_queues[level], task);
                *cpu_task = NULL;
            }
        }
    }

    // Passo 4 (regra 1): se está à espera um processo de uma fila mais alta do que o
    // deste core, este é preemptado. Só se não houver nenhum core parado: se houver,
    // é esse core que vai buscar o processo mais prioritário.
    task = *cpu_task;
    if (task && sched_idle_cores == 0) {
        int high = mlfq_highest_ready_level();
        if (high != -1 && high > task->mlfq_level) {
            printf("[%6u ms] [CORE %d] MLFQ: RULE 1: PID %d (Q%d) preempted by a process in Q%d\n",
                   current_time_ms, core, task->pid, task->mlfq_level, high);
            enqueue_pcb(&mlfq_queues[task->mlfq_level], task);
            *cpu_task = NULL;
        }
    }

    // Passo 5: core livre -> escolher a cabeça da fila mais alta que não está vazia.
    if (*cpu_task == NULL) {
        int high = mlfq_highest_ready_level();
        if (high != -1) {
            task = dequeue_pcb(&mlfq_queues[high]);
            task->slice_start_ms = current_time_ms;
            task->slice_used_ms = 0;
            printf("[%6u ms] [CORE %d] MLFQ: dispatch PID %d from Q%d (%u/%u ms done, "
                   "CPU used in Q%d: %u/%u ms)\n",
                   current_time_ms, core, task->pid, high, task->ellapsed_time_ms, task->time_ms,
                   high, task->mlfq_used_ms, mlfq_quantum_ms[high]);
            mlfq_print_queues(core, current_time_ms);
            *cpu_task = task;
            return 1;
        }
    }
    return 0;
}

/* ------------------------------------------------------------------ */

int sched_ready_count(queue_t *rq) {
    int n = (int) rq->size;
    // No MLFQ, os processos prontos também podem estar nas filas de cada nível.
    if (sched_algo == SCHED_ALGO_MLFQ) {
        for (int q = 0; q < MLFQ_LEVELS; q++) n += (int) mlfq_queues[q].size;
    }
    return n;
}

int scheduler(int core, uint32_t current_time_ms, queue_t *rq, queue_t *cq, pcb_t **cpu_task) {
    switch (sched_algo) {
        case SCHED_ALGO_FIFO: return sched_fifo(core, current_time_ms, rq, cq, cpu_task);
        case SCHED_ALGO_RR:   return sched_rr(core, current_time_ms, rq, cq, cpu_task);
        case SCHED_ALGO_MLFQ: return sched_mlfq(core, current_time_ms, rq, cq, cpu_task);
    }
    return 0;
}
