#ifndef SCHEDULER_H
#define SCHEDULER_H

#include "queue.h"

// Time-slice do RR.
#define TIME_SLICE_MS 500

// MLFQ: número de níveis (filas) de prioridade, numerados como nos slides (SO-02,
// slides 72-80): o número MAIOR é a prioridade MAIS ALTA. Com 3 níveis: Q2 (máxima),
// Q1, Q0 (mínima).
#define MLFQ_LEVELS 3
#define MLFQ_TOP    (MLFQ_LEVELS - 1)   // fila de prioridade máxima (Q2): onde entram os processos novos
#define MLFQ_BOTTOM 0                   // fila de prioridade mínima (Q0)
// MLFQ: time slice (quantum) de cada fila, em ms (regras 2 e 4).
// Como no refinamento dos slides (SO-02, slide 80), as filas de prioridade mais alta
// têm time slices mais pequenos. O time slice serve para duas coisas:
//   - regra 2: duração de cada vez no CPU, em round-robin, na fila mais baixa (Q0);
//   - regra 4: tempo de CPU que um processo pode usar numa fila antes de descer.
#define MLFQ_TIME_SLICE_Q2_MS 250U    // fila do topo (prioridade máxima)
#define MLFQ_TIME_SLICE_Q1_MS 500U
#define MLFQ_TIME_SLICE_Q0_MS 1000U   // fila mais baixa (prioridade mínima)

// MLFQ: período S do priority boost (regra 5), em ms.
// Para experimentar o impacto no escalonador, mudar aqui e recompilar.
#define MLFQ_BOOST_MS     5000U

// Escalonadores disponíveis (a ordem tem de coincidir com SCHED_NAMES[] em scheduler.c).
// Prefixo SCHED_ALGO_ porque SCHED_FIFO e SCHED_RR já existem em <sched.h>
// (incluído pelo <pthread.h>), onde são as políticas de escalonamento do Linux.
typedef enum {
    SCHED_ALGO_FIFO = 0,
    SCHED_ALGO_RR,
    SCHED_ALGO_MLFQ
} sched_algo_en;

int set_sched_algo(const char *name); // -1 se o nome for inválido / não implementado
const char *get_sched_algo_str(void);

/** Envia DONE à aplicação. Chamada pelo core_worker SEM o ready_lock. */
void send_done(pcb_t *task, uint32_t current_time_ms);

/*
 * TP3: todas as funções abaixo devem ser chamadas com o ready_lock na mão (sync.h).
 */

// Número de core_worker que estão bloqueados à espera de trabalho (em pthread_cond_wait).
// Atualizado pelo core_worker; lido pelo MLFQ para decidir se preempta (regra 1).
extern int sched_idle_cores;

/**
 * @brief Número de processos prontos a correr (ready queue + filas internas do MLFQ).
 */
int sched_ready_count(queue_t *rq);

/**
 * @brief One scheduling step of ONE core (called once per tick by each core_worker).
 *
 * @param core_id  número do core que está a chamar (só para os printf)
 * @param current_time_ms  current simulated time
 * @param rq   ready queue
 * @param cq   fila onde são postos os bursts terminados (no TP3 é uma fila local do
 *             core; o core_worker passa-os depois para a command_queue)
 * @param cpu_task  in/out: the PCB currently on this core (NULL if the core is idle)
 * @return 1 if a new task was placed on the core this step, 0 otherwise
 */
int scheduler(int core_id, uint32_t current_time_ms, queue_t *rq, queue_t *cq, pcb_t **cpu_task);

#endif //SCHEDULER_H
