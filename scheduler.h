#ifndef SCHEDULER_H
#define SCHEDULER_H

#include "queue.h"

// Time slice do RR.
#define TIME_SLICE_MS 500

// MLFQ: 3 filas. O número MAIOR é a prioridade MAIS ALTA (como nos slides):
// Q2 = fila do topo (onde entram os processos novos), Q1, Q0 = fila mais baixa.
#define MLFQ_LEVELS 3
#define MLFQ_TOP    (MLFQ_LEVELS - 1)
#define MLFQ_BOTTOM 0

// MLFQ: time slice de cada fila (filas mais altas têm time slices mais pequenos).
#define MLFQ_TIME_SLICE_Q2_MS 250U
#define MLFQ_TIME_SLICE_Q1_MS 500U
#define MLFQ_TIME_SLICE_Q0_MS 1000U

// MLFQ: período S do priority boost (regra 5).
#define MLFQ_BOOST_MS 5000U

// Escalonadores disponíveis (a ordem tem de coincidir com SCHED_NAMES[] em scheduler.c).
typedef enum {
    SCHED_ALGO_FIFO = 0,
    SCHED_ALGO_RR,
    SCHED_ALGO_MLFQ
} sched_algo_en;

int set_sched_algo(const char *name); // -1 se o nome for inválido / não implementado
const char *get_sched_algo_str(void);

// TP3: número de cores parados à espera de trabalho (em pthread_cond_wait).
// Protegido pelo ready_lock.
extern int sched_idle_cores;

// TP3: número de processos prontos (ready queue + filas do MLFQ).
// Chamada com o ready_lock na mão.
int sched_ready_count(queue_t *rq);

/**
 * @brief Um passo de escalonamento do core "core" (chamado uma vez por tick).
 *
 * TP3: é chamada pelo core_worker com o command_lock e o ready_lock na mão.
 *
 * @param core             número do core (só para as mensagens)
 * @param current_time_ms  tempo atual
 * @param rq        ready queue
 * @param cq        command queue (os bursts terminados vão para aqui)
 * @param cpu_task  in/out: o processo que está neste core (NULL se o core está livre)
 * @return 1 se entrou um processo novo no core neste passo, 0 caso contrário
 */
int scheduler(int core, uint32_t current_time_ms, queue_t *rq, queue_t *cq, pcb_t **cpu_task);

#endif //SCHEDULER_H
