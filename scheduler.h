#ifndef SCHEDULER_H
#define SCHEDULER_H

#include "queue.h"

// Time-slice do RR.
#define TIME_SLICE_MS 500

// MLFQ: número de níveis (filas) de prioridade. O nível 0 é o de prioridade mais alta.
#define MLFQ_LEVELS 3
// MLFQ: período S do priority boost (regra 5): de S em S ms todos os processos
// voltam ao nível 0.
#define MLFQ_BOOST_MS 2000
// (o time-slice e o allotment de cada nível estão em scheduler.c: mlfq_slice_ms[])

// Escalonadores disponíveis (a ordem tem de coincidir com SCHED_NAMES[] em scheduler.c).
typedef enum {
    SCHED_FIFO = 0,
    SCHED_RR,
    SCHED_MLFQ
} sched_algo_en;

int set_sched_algo(const char *name); // -1 se o nome for inválido / não implementado
const char *get_sched_algo_str(void);

/**
 * @brief One scheduling step (called once per simulator tick).
 *
 * @param current_time_ms  current simulated time
 * @param rq   ready queue
 * @param cq   command queue (finished bursts go here to wait for the next instruction)
 * @param cpu_task  in/out: the PCB currently on the CPU (NULL if the CPU is idle)
 * @return 1 if a new task was placed on the CPU this step, 0 otherwise
 */
int scheduler(uint32_t current_time_ms, queue_t *rq, queue_t *cq, pcb_t **cpu_task);

#endif //SCHEDULER_H
