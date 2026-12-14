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
 *  ready_lock    ready_queue + estado interno do escalonador   core_worker, command_worker,
 *                (filas do MLFQ, boost, sched_idle_cores)      main
 *                + flag de paragem cores_stop
 *  command_lock  command_queue: "caixa de entrada" onde os      command_worker, core_worker,
 *                cores e o block_worker entregam processos     block_worker, main
 *                ao command_worker (este passa-os para uma
 *                lista privada antes de ler os sockets)
 *                + flag de paragem command_stop
 *  blocked_lock  blocked_queue                                 block_worker, command_worker,
 *                + flag de paragem block_stop                  main
 *  vm_lock       memória virtual: frame table, swap, tabelas   core_worker, command_worker
 *                de páginas, contadores e prints do virtmem
 *  log_lock      mensagens do simulador: nomes das threads e   todas
 *                secções do log (ver o fim deste ficheiro)
 *
 * Variáveis de condição (espera por condições, sem espera ativa):
 *  ready_cond    associada ao ready_lock: um core_worker sem processo espera aqui
 *                até haver processos prontos (assinalada pelo command_worker).
 *  blocked_cond  associada ao blocked_lock: o block_worker espera aqui enquanto a
 *                blocked_queue estiver vazia (assinalada pelo command_worker).
 *
 * DEADLOCK (OSTEP cap. 32):
 *   Entre os locks das estruturas (ready_lock, command_lock, blocked_lock, vm_lock)
 *   nenhuma thread tem dois ao mesmo tempo: larga sempre um antes de pedir o
 *   seguinte. Quando é preciso passar um processo de uma fila para outra, usa-se uma
 *   fila LOCAL da thread como intermediária (ex.: a fila "done" do core_worker).
 *   Sem "hold-and-wait" entre eles não pode haver espera circular.
 *   A única exceção é o log_lock, que pode ser pedido com um destes na mão para
 *   escrever uma mensagem; mas é sempre o ÚLTIMO lock pedido (com ele na mão não se
 *   pede nenhum outro). Com esta ordem global (lock da estrutura -> log_lock) a
 *   espera circular continua impossível, logo não há deadlock (cap. 32.3).
 *
 * SECÇÕES CRÍTICAS CURTAS (OSTEP cap. 29, Fig. 29.8, "just lock critical section"):
 *   As chamadas ao sistema lentas (accept/read/write nos sockets) são feitas fora
 *   dos locks, para não obrigar as outras threads a esperar por elas.
 *
 * VERIFICAÇÃO DE ERROS (OSTEP cap. 27, Fig. 27.4):
 *   As funções pthread podem falhar e, se o erro não for verificado, a falha é
 *   silenciosa (ex.: duas threads dentro da mesma secção crítica). Por isso o código
 *   usa os "wrappers" Pthread_* abaixo, que verificam o resultado com assert(rc == 0),
 *   como no livro: se a chamada falhar, o programa termina.
 */

#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <sys/types.h>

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
 * pthread e verificam com assert(rc == 0) que devolveu 0 (slide 25: "always check
 * success!"). */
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

/* Identificador da thread no kernel (o "TID" que aparece em `ps -L` ou no `top -H`),
 * obtido com gettid(), a mesma função usada no livro (OSTEP cap. 28, Fig. 28.9).
 * Serve para mostrar nos printf que as threads são mesmo threads diferentes. */
long thread_tid(void);

/* ===================================================================== */
/* Mensagens do simulador (log)                                          */
/* ===================================================================== */
/*
 * Todas as mensagens do simulador saem pela macro sim_log(), com o mesmo formato
 * em colunas, para ser fácil seguir o que cada thread está a fazer:
 *
 *   [  56189 ms] [CORE 0  tid=144   ] SCHED FIFO | dispatch PID 151: ...
 *    tempo        thread + TID         origem       o que aconteceu
 *
 *   - tempo:  tempo do simulador (ms desde o arranque, now_ms());
 *   - thread: nome lógico da thread (MAIN, COMMAND, BLOCK, CORE n) e o seu TID no
 *             kernel — prova que são threads diferentes (requisito 6 do enunciado);
 *   - origem: SCHED <alg.> (escalonador), VM <alg.> (memória virtual),
 *             CMD (pedidos das aplicações), I/O (fim de bloqueios),
 *             SYNC (esperas e sinais nas variáveis de condição),
 *             THREAD (arranque/fim das threads) e SIM (arranque/fim do simulador).
 *
 * As linhas são agrupadas em secções, separadas por uma linha em branco: começa
 * uma secção nova quando muda a thread que escreve ou quando passou pelo menos um
 * tick (10 ms) desde a linha anterior (ver log_prefix em sync.c).
 *
 * SINCRONIZAÇÃO DO LOG — log_lock (um mutex, como os outros):
 *   protege a tabela dos nomes das threads e o estado das secções (que thread
 *   escreveu a última linha e quando), e garante que uma linha (ou uma tabela de
 *   várias linhas) sai inteira, sem linhas de outras threads pelo meio.
 *
 *   ORDEM DOS LOCKS: o log_lock é o ÚNICO lock que se pede tendo outro na mão
 *   (ex.: um core escreve uma mensagem com o ready_lock ou o vm_lock na mão), e é
 *   sempre o ÚLTIMO: com o log_lock na mão nunca se pede mais nenhum lock. Há
 *   portanto uma ordem global fixa (qualquer lock -> log_lock), o que impede a
 *   espera circular e, com ela, o deadlock (OSTEP cap. 32.3, "Circular Wait":
 *   ordem total na aquisição dos locks; slides SO-04: "Garantir uma ordem global
 *   nas aquisições dos locks").
 */
extern pthread_mutex_t log_lock;

/* Regista o nome lógico da thread que a chama (ex.: "CORE 0"), associado ao seu
 * TID. Cada thread chama-a uma vez, no início. */
void thread_set_name(const char *name);

/* Escreve o início de uma linha: a linha em branco (se começar uma secção nova),
 * o tempo, o nome da thread, o TID e a origem. Tem de ser chamada com o log_lock
 * na mão; o resto da linha escreve-se a seguir com printf. */
void log_prefix(uint32_t t_ms, const char *tag);

/* sim_log(t, origem, formato, ...): escreve uma linha completa (como printf, mais o
 * prefixo e o '\n'). Usa o mesmo tipo de macro que DBG() em debug.h (código base). */
#define sim_log(t_ms, tag, fmt, ...)            \
    do {                                        \
        Pthread_mutex_lock(&log_lock);          \
        log_prefix((t_ms), (tag));              \
        printf(fmt, ##__VA_ARGS__);             \
        printf("\n");                           \
        Pthread_mutex_unlock(&log_lock);        \
    } while (0)

/* Igual a sim_log, mas para quem JÁ tem o log_lock na mão: serve para escrever
 * várias linhas seguidas (ex.: a tabela das páginas em memória) sem que outra
 * thread escreva no meio:
 *     Pthread_mutex_lock(&log_lock);
 *     sim_log_held(...); sim_log_held(...); ...
 *     Pthread_mutex_unlock(&log_lock);                                         */
#define sim_log_held(t_ms, tag, fmt, ...)       \
    do {                                        \
        log_prefix((t_ms), (tag));              \
        printf(fmt, ##__VA_ARGS__);             \
        printf("\n");                           \
    } while (0)

#endif //SYNC_H
