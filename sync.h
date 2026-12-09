#ifndef SYNC_H
#define SYNC_H

/*
 * Sincronização do simulador concorrente (TP3).
 *
 * O ossim tem várias threads (ver ossim.c):
 *   - core_worker   (uma por CORE): tira processos da ready queue e simula o burst
 *   - command_worker (uma): lê os pedidos RUN/BLOCK das aplicações (check_new_commands)
 *   - block_worker   (uma): liberta os processos cuja E/S terminou (check_blocked_queue)
 *
 * Estas threads partilham estruturas de dados. Cada estrutura partilhada tem o seu
 * próprio lock (locks de granularidade fina), em vez de um único lock global, para
 * que, por exemplo, um core possa escolher o próximo processo (ready_lock) ao mesmo
 * tempo que o command_worker lê sockets (command_lock).
 *
 *  Lock          Protege                                       Quem usa
 *  ------------  --------------------------------------------  ----------------------------
 *  ready_lock    ready_queue + estado interno do escalonador   core_worker, command_worker
 *                (filas do MLFQ, boost, sched_idle_cores)
 *  command_lock  command_queue: "caixa de entrada" onde os      command_worker, core_worker,
 *                cores e o block_worker entregam processos     block_worker
 *                ao command_worker (este passa-os para uma
 *                lista privada antes de ler os sockets)
 *  blocked_lock  blocked_queue                                 block_worker, command_worker
 *  vm_lock       memória virtual: frame table, swap, tabelas   core_worker, command_worker
 *                de páginas, contadores e prints do virtmem
 *
 * Variáveis de condição (espera por condições, sem espera ativa):
 *  ready_cond    associada ao ready_lock: um core_worker sem processo espera aqui
 *                até haver processos prontos (assinalada pelo command_worker).
 *  blocked_cond  associada ao blocked_lock: o block_worker espera aqui enquanto a
 *                blocked_queue estiver vazia (assinalada pelo command_worker).
 *
 * DEADLOCK (OSTEP cap. 32):
 *   Nenhuma thread tem dois locks ao mesmo tempo: larga sempre um antes de pedir o
 *   seguinte. Quando é preciso passar um processo de uma fila para outra, usa-se uma
 *   fila LOCAL da thread como intermediária (ex.: a fila "done" do core_worker).
 *   Sem "hold-and-wait" não pode haver espera circular, logo não há deadlock.
 *
 * SECÇÕES CRÍTICAS CURTAS (OSTEP cap. 29, Fig. 29.8, "just lock critical section"):
 *   As chamadas ao sistema lentas (accept/read/write nos sockets) são feitas fora
 *   dos locks, para não obrigar as outras threads a esperar por elas.
 *
 * VERIFICAÇÃO DE ERROS (OSTEP cap. 27, Fig. 27.4):
 *   As funções pthread podem falhar e, se o erro não for verificado, a falha é
 *   silenciosa (ex.: duas threads dentro da mesma secção crítica). Por isso o código
 *   usa os "wrappers" Pthread_* abaixo, que terminam o programa se a chamada falhar.
 */

#include <pthread.h>

extern pthread_mutex_t ready_lock;
extern pthread_cond_t  ready_cond;

extern pthread_mutex_t command_lock;

extern pthread_mutex_t blocked_lock;
extern pthread_cond_t  blocked_cond;

extern pthread_mutex_t vm_lock;

/* Inicializa todos os locks e variáveis de condição (pthread_mutex_init /
 * pthread_cond_init). Tem de ser chamada no main ANTES de criar as threads. */
void sync_init(void);
/* Destrói-os. Chamada no main DEPOIS do pthread_join de todas as threads. */
void sync_destroy(void);

/* Wrappers (OSTEP Fig. 27.4; usados nos slides SO-04 5, 35 e 36): fazem a chamada
 * pthread e verificam que devolveu 0 (slide 25: "always check success!"). */
void Pthread_mutex_init(pthread_mutex_t *m, const pthread_mutexattr_t *attr);
void Pthread_mutex_destroy(pthread_mutex_t *m);
void Pthread_cond_init(pthread_cond_t *c, const pthread_condattr_t *attr);
void Pthread_cond_destroy(pthread_cond_t *c);
void Pthread_mutex_lock(pthread_mutex_t *m);
void Pthread_mutex_unlock(pthread_mutex_t *m);
void Pthread_cond_wait(pthread_cond_t *c, pthread_mutex_t *m);
void Pthread_cond_signal(pthread_cond_t *c);
void Pthread_cond_broadcast(pthread_cond_t *c);
void Pthread_create(pthread_t *t, const pthread_attr_t *attr,
                    void *(*start_routine)(void *), void *arg);
void Pthread_join(pthread_t t, void **value_ptr);

/* Identificador da thread no kernel (o "TID" que aparece em `ps -L` ou no `top -H`).
 * Serve para mostrar nos printf que as threads são mesmo threads diferentes. */
long thread_tid(void);

#endif //SYNC_H
