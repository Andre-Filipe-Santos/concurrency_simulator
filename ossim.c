#include <stdio.h>
#include <unistd.h>
#include <string.h>
#include <signal.h>
#include <stdlib.h>
#include <sys/errno.h>
#include <pthread.h>
#include <stdatomic.h>

#include "scheduler.h"
#include "virtmem.h"
#include "msg.h"
#include "queue.h"
#include "sync.h"

// Passa a 0 quando o main recebe SIGINT (Ctrl-C) ou SIGTERM (ver o fim do main).
// Todas as threads o consultam no seu ciclo para saberem quando terminar.
// É atómica (C11) porque é escrita pelo main e lida por várias threads ao mesmo
// tempo; um int normal seria um data race. As threads que estão a dormir numa
// variável de condição não a veem mudar sozinhas: o main acorda-as com broadcast.
static atomic_int keep_running = 1;

int parse_uint_arg(const char *name, const char *val, int min, int *out) {
    char *endptr;
    errno = 0;
    long v = strtol(val, &endptr, 10);
    if (errno != 0 || *endptr != '\0' || v < min) {
        fprintf(stderr, "Error: invalid number for %s: %s\n", name, val);
        return -1;
    }
    *out = (int) v;
    return 0;
}

// Número máximo de cores aceite pelo simulador.
// Evita valores absurdos (ex: --cores 100000 criaria 100000 threads).
#define MAX_CORES 16

/**
 * Lê os argumentos da linha de comandos e preenche as variáveis de configuração.
 *
 * Valores de retorno:
 *   0  -> argumentos válidos, o simulador pode arrancar
 *   1  -> foi pedido --help (a ajuda já foi impressa; o main termina com sucesso)
 *  -1  -> erro nos argumentos (a mensagem já foi impressa; o main termina com erro)
 */
int parse_args(int argc, char *argv[], int *vpages, int *pframes, int *threshold,
               int *cores) {
    // Percorre todos os argumentos. argv[0] é o nome do programa, por isso começa em 1.
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--vpages") == 0) {
            // Número de páginas virtuais (mínimo 1).
            // "i + 1 >= argc" deteta a opção escrita no fim, sem valor a seguir.
            // "argv[++i]" avança o índice para o valor (ex: "16").
            if (i + 1 >= argc || parse_uint_arg("--vpages", argv[++i], 1, vpages) < 0)
                return -1;
        } else if (strcmp(argv[i], "--pframes") == 0) {
            // Número de page frames da memória física (mínimo 1).
            if (i + 1 >= argc || parse_uint_arg("--pframes", argv[++i], 1, pframes) < 0)
                return -1;
        } else if (strcmp(argv[i], "--threshold") == 0) {
            // Mínimo de frames livres a manter (low watermark). Aceita 0.
            if (i + 1 >= argc || parse_uint_arg("--threshold", argv[++i], 0, threshold) < 0)
                return -1;
        } else if (strcmp(argv[i], "--cores") == 0) {
            // Número de COREs simulados = número de threads core_worker.
            // Passo 1: tem de existir um valor a seguir a "--cores".
            // Passo 2: converter para inteiro, com mínimo 1 (pelo menos um core).
            if (i + 1 >= argc || parse_uint_arg("--cores", argv[++i], 1, cores) < 0)
                return -1;
            // Passo 3: impor o limite superior.
            if (*cores > MAX_CORES) {
                fprintf(stderr, "Error: --cores must be between 1 and %d\n", MAX_CORES);
                return -1;
            }
        } else if (strcmp(argv[i], "--vm") == 0) {
            // Algoritmo de substituição de páginas.
            if (i + 1 >= argc) {
                fprintf(stderr, "Error: --vm requires a name [FIFO, RANDOM, LRU, NRU, CLOCK]\n");
                return -1;
            }
            // set_eviction_algo devolve -1 se o nome não for reconhecido.
            if (set_eviction_algo(argv[++i]) < 0) {
                fprintf(stderr, "Error: invalid / unimplemented eviction algo: %s\n", argv[i]);
                return -1;
            }
        } else if (strcmp(argv[i], "--sched") == 0) {
            // Algoritmo de escalonamento.
            // set_sched_algo devolve -1 se o nome não for reconhecido.
            if (i + 1 >= argc || set_sched_algo(argv[++i]) < 0) {
                fprintf(stderr, "Error: --sched requires a name [FIFO, RR, MLFQ]\n");
                return -1;
            }
        } else if (strcmp(argv[i], "--help") == 0) {
            // Mostra a utilização e pede ao main para terminar sem erro.
            printf("Usage: %s [--sched FIFO|RR|MLFQ] [--vm FIFO|RANDOM|LRU|NRU|CLOCK] "
                   "[--cores N] [--vpages N] [--pframes N] [--threshold N]\n", argv[0]);
            return 1;
        } else {
            // Qualquer outra palavra é uma opção desconhecida.
            fprintf(stderr, "Unknown option: %s\nTry --help\n", argv[i]);
            return -1;
        }
    }
    return 0;
}

/**
 * Serve the page list of the burst that was just placed on the CPU: for each
 * virtual page, evict if needed and then request it. A negative page id means a
 * write (dirty).
 */
void handle_pages(pcb_t *task, frame_table_t *frame_table, swap_hash_t *swap,
                  int threshold) {
    for (uint32_t i = 0; i < task->requested_pages.count; i++) {
        int vpn = task->requested_pages.ids[i];
        int is_write = 0;
        if (vpn < 0) {
            is_write = 1;
            vpn = -vpn;
        }

        page_eviction(frame_table, swap, threshold);
        pte_t *pte = page_request(task, frame_table, swap, vpn);
        if (!pte) continue;
        pte->present = 1;
        pte->referenced = 1;
        pte->last_accessed = now_ms();
        if (is_write) pte->dirty = 1;
    }
}

/* ===================================================================== */
/* TP3 — threads do simulador                                            */
/* ===================================================================== */

/*
 * Estado partilhado por todas as threads. Existe uma única instância (no main) e
 * cada thread recebe um ponteiro para ela. As filas e a memória virtual são
 * protegidas pelos locks descritos em sync.h.
 */
typedef struct {
    queue_t command_queue;   // processos à espera do próximo pedido (RUN/BLOCK)
    queue_t ready_queue;     // processos prontos a correr       (ready_lock)
    queue_t blocked_queue;   // processos bloqueados em E/S       (blocked_lock)
    frame_table_t *frame_table;  // memória física               (vm_lock)
    swap_hash_t swap;            // swap                          (vm_lock)
    int server_fd;
    int threshold;
} sim_t;

// Argumento de cada core_worker: o estado partilhado e o número do seu core.
typedef struct {
    sim_t *sim;
    int core_id;
} core_arg_t;

/*
 * Thread core_worker (uma por CORE).
 *
 * Em cada tick (TICKS_MS):
 *   1. Com o ready_lock: se o core não tem processo e não há processos prontos,
 *      espera na variável de condição ready_cond (sem gastar CPU) até o
 *      command_worker assinalar que chegou um processo.
 *   2. Ainda com o ready_lock: chama o escalonador para ESTE core, que avança o
 *      processo atual um tick e decide se ele termina, é preemptado (RR/MLFQ) ou
 *      se entra outro processo.
 *   3. Sem lock: envia DONE às aplicações cujo burst terminou (fila local "done");
 *      depois, só com o command_lock, entrega esses processos na command_queue.
 *   4. Se entrou um processo novo no core, serve as suas páginas com o vm_lock.
 *
 * O core nunca tem dois locks ao mesmo tempo (ver sync.h).
 */
void *core_worker(void *arg) {
    core_arg_t *ca = (core_arg_t *) arg;
    sim_t *sim = ca->sim;
    int core = ca->core_id;

    pcb_t *cpu_task = NULL;   // processo que está neste core (só esta thread lhe mexe)
    queue_t done = {0};       // bursts terminados neste tick (fila local, sem lock)

    printf("[CORE %d tid=%ld] core_worker thread started\n", core, thread_tid());

    while (keep_running) {
        // Passo 1: a ready_queue e o escalonador são partilhados por todos os cores.
        Pthread_mutex_lock(&ready_lock);

        // Esperar por trabalho. Usa-se "while" e não "if" porque:
        //  - outro core pode ter ficado com o processo antes de este acordar;
        //  - pode haver acordares espúrios (spurious wakeups) do pthread_cond_wait.
        while (keep_running && cpu_task == NULL && sched_ready_count(&sim->ready_queue) == 0) {
            sched_idle_cores++;
            printf("[CORE %d tid=%ld] t=%u ms: idle, waiting on ready_cond\n",
                   core, thread_tid(), now_ms());
            // Liberta o ready_lock e adormece; quando acorda, já tem o lock outra vez.
            Pthread_cond_wait(&ready_cond, &ready_lock);
            sched_idle_cores--;
            printf("[CORE %d tid=%ld] t=%u ms: woken up\n", core, thread_tid(), now_ms());
        }
        if (!keep_running) {
            Pthread_mutex_unlock(&ready_lock);
            break;
        }

        // Passo 2: um passo de escalonamento para este core.
        uint32_t now = now_ms();
        int placed = scheduler(core, now, &sim->ready_queue, &done, &cpu_task);

        // Se ainda houver processos prontos e cores livres (ex.: este core preemptou
        // um processo no RR), acorda mais um core para não ficar trabalho parado.
        if (sched_idle_cores > 0 && sched_ready_count(&sim->ready_queue) > 0) {
            Pthread_cond_signal(&ready_cond);
        }
        Pthread_mutex_unlock(&ready_lock);

        // Passo 3: bursts terminados neste tick (fila local "done").
        //  3a) sem lock: enviar DONE à aplicação (chamada ao sistema fora das
        //      secções críticas; o PCB só é visto por esta thread até 3b);
        //  3b) com o command_lock: entregá-lo na command_queue (caixa de entrada
        //      do command_worker), que é partilhada.
        if (done.size > 0) {
            for (queue_elem_t *e = done.head; e != NULL; e = e->next) {
                send_done(e->pcb, now);
                e->pcb->status = TASK_COMMAND;
            }
            Pthread_mutex_lock(&command_lock);
            pcb_t *p;
            while ((p = dequeue_pcb(&done)) != NULL) {
                enqueue_pcb(&sim->command_queue, p);
            }
            Pthread_mutex_unlock(&command_lock);
        }

        // Passo 4: o processo que acabou de entrar no core acede às suas páginas.
        // A memória física, o swap e os algoritmos de substituição são partilhados
        // por todos os cores -> vm_lock durante todo o tratamento das páginas do
        // burst (assim os printf de faltas de página de um core não se misturam
        // com os de outro).
        if (placed && cpu_task) {
            Pthread_mutex_lock(&vm_lock);
            printf("[CORE %d tid=%ld] t=%u ms: serving %u page(s) of PID %d\n",
                   core, thread_tid(), now_ms(), cpu_task->requested_pages.count, cpu_task->pid);
            handle_pages(cpu_task, sim->frame_table, &sim->swap, sim->threshold);
            Pthread_mutex_unlock(&vm_lock);
        }

        // Um tick de simulação: o processo "corre" TICKS_MS neste core.
        usleep(TICKS_MS * 1000);
    }

    printf("[CORE %d tid=%ld] core_worker thread finished\n", core, thread_tid());
    return NULL;
}

/*
 * Thread command_worker (uma).
 * Aceita ligações novas e lê os pedidos RUN/BLOCK das aplicações (check_new_commands,
 * em queue.c, que trata da sincronização). Os sockets são não bloqueantes, por isso
 * a thread consulta-os uma vez por tick.
 */
void *command_worker(void *arg) {
    sim_t *sim = (sim_t *) arg;
    printf("[COMMAND_WORKER tid=%ld] command_worker thread started\n", thread_tid());
    while (keep_running) {
        check_new_commands(&sim->command_queue, &sim->blocked_queue, &sim->ready_queue,
                           sim->server_fd, now_ms(), sim->frame_table, &sim->swap);
        usleep(TICKS_MS * 1000);
    }
    printf("[COMMAND_WORKER tid=%ld] command_worker thread finished\n", thread_tid());
    return NULL;
}

/*
 * Thread block_worker (uma).
 * Enquanto a blocked_queue estiver vazia, espera na variável de condição
 * blocked_cond (assinalada pelo command_worker quando chega um BLOCK). Enquanto
 * houver processos bloqueados, avança o tempo de E/S deles uma vez por tick
 * (check_blocked_queue, em queue.c).
 */
void *block_worker(void *arg) {
    sim_t *sim = (sim_t *) arg;
    printf("[BLOCK_WORKER tid=%ld] block_worker thread started\n", thread_tid());
    while (keep_running) {
        Pthread_mutex_lock(&blocked_lock);
        while (keep_running && sim->blocked_queue.size == 0) {
            Pthread_cond_wait(&blocked_cond, &blocked_lock);
        }
        Pthread_mutex_unlock(&blocked_lock);
        if (!keep_running) break;

        // check_blocked_queue obtém ela própria o blocked_lock e o command_lock.
        check_blocked_queue(&sim->blocked_queue, &sim->command_queue, now_ms());
        usleep(TICKS_MS * 1000);
    }
    printf("[BLOCK_WORKER tid=%ld] block_worker thread finished\n", thread_tid());
    return NULL;
}

int main(int argc, char *argv[]) {
    int num_vpages = 16;
    int num_pframes = 10;
    int min_pages_threshold = 3;
    int num_cores = 1;

    int res = parse_args(argc, argv, &num_vpages, &num_pframes, &min_pages_threshold, &num_cores);
    if (res > 0) return EXIT_SUCCESS;
    if (res < 0) return EXIT_FAILURE;

    // ---- Sinais (Ctrl-C = SIGINT, kill = SIGTERM) -------------------------
    // Num programa com threads, um sinal pode ser entregue a qualquer thread. Em vez
    // de um handler que muda uma flag (e de o main ficar num ciclo a verificá-la),
    // bloqueiam-se aqui estes sinais. As threads criadas a seguir herdam esta
    // máscara, por isso nenhuma é interrompida por eles; no fim, o main espera por
    // eles de forma síncrona com sigwait() (dorme, sem gastar CPU).
    sigset_t stop_signals;
    sigemptyset(&stop_signals);
    sigaddset(&stop_signals, SIGINT);
    sigaddset(&stop_signals, SIGTERM);
    if (pthread_sigmask(SIG_BLOCK, &stop_signals, NULL) != 0) {
        fprintf(stderr, "pthread_sigmask failed\n");
        return EXIT_FAILURE;
    }

    printf("OSSIM: scheduler=%s, eviction=%s, vpages=%d, pframes=%d, threshold=%d, cores=%d\n",
           get_sched_algo_str(), get_eviction_algo_str(), num_vpages, num_pframes, min_pages_threshold, num_cores);
    if (strcmp(get_sched_algo_str(), "MLFQ") == 0) {
        // Parâmetros do MLFQ (defines em scheduler.h), para ficarem registados no log.
        printf("OSSIM: MLFQ time slices Q2=%u ms, Q1=%u ms, Q0=%u ms; boost period S (rule 5) = %u ms\n",
               MLFQ_TIME_SLICE_Q2_MS, MLFQ_TIME_SLICE_Q1_MS, MLFQ_TIME_SLICE_Q0_MS, MLFQ_BOOST_MS);
    }

    // Estado partilhado por todas as threads (filas a zero = filas vazias).
    sim_t sim = {0};
    sim.threshold = min_pages_threshold;

    sim.frame_table = create_frame_table(num_pframes);
    if (sim.frame_table == NULL) {
        // B14
        fprintf(stderr, "Failed to create frame table\n");
        return EXIT_FAILURE;
    }

    sim.server_fd = setup_server_socket(SOCKET_PATH);
    if (sim.server_fd < 0) {
        fprintf(stderr, "Failed to set up server socket\n");
        return EXIT_FAILURE;
    }
    printf("Scheduler server listening on %s...\n", SOCKET_PATH);
    reset_time();

    // ---- Inicialização da sincronização -----------------------------------
    // Os locks e as variáveis de condição têm de estar inicializados antes de
    // qualquer thread os usar (pthread_mutex_init / pthread_cond_init, sync.c).
    sync_init();

    // ---- Lançamento das threads ----------------------------------------
    // O main (thread inicial, tid = pid do processo) cria:
    //   - 1 command_worker, 1 block_worker e num_cores core_worker.
    // Todas as threads partilham o mesmo espaço de endereçamento, por isso basta
    // passar-lhes um ponteiro para "sim" (e, aos cores, o número do core).
    printf("[MAIN tid=%ld] creating 1 command_worker, 1 block_worker and %d core_worker thread(s)\n",
           thread_tid(), num_cores);

    pthread_t command_thread, block_thread;
    pthread_t core_threads[MAX_CORES];
    core_arg_t core_args[MAX_CORES];

    // Pthread_create termina o programa se a criação falhar (wrapper, sync.c).
    Pthread_create(&command_thread, NULL, command_worker, &sim);
    Pthread_create(&block_thread, NULL, block_worker, &sim);
    for (int i = 0; i < num_cores; i++) {
        // Cada core recebe o seu próprio elemento de core_args (e não uma variável
        // reutilizada no ciclo), para que todos tenham um core_id diferente.
        // core_args está na pilha do main, o que é seguro: o main só retorna depois
        // do pthread_join de todas as threads, por isso a sua pilha existe enquanto
        // elas correm.
        core_args[i].sim = &sim;
        core_args[i].core_id = i;
        Pthread_create(&core_threads[i], NULL, core_worker, &core_args[i]);
    }

    // ---- O main dorme até chegar SIGINT ou SIGTERM ------------------------
    int sig;
    if (sigwait(&stop_signals, &sig) != 0) {
        fprintf(stderr, "sigwait failed\n");
    }
    printf("\n[MAIN tid=%ld] received signal %d (%s) — stopping scheduler...\n",
           thread_tid(), sig, sig == SIGINT ? "SIGINT" : "SIGTERM");
    atomic_store(&keep_running, 0);

    // ---- Terminação ordenada --------------------------------------------
    // As threads que estão bloqueadas em pthread_cond_wait não veem keep_running
    // a mudar sozinhas: é preciso acordá-las com broadcast (a todas, não só a uma).
    printf("[MAIN tid=%ld] stopping threads...\n", thread_tid());
    Pthread_mutex_lock(&ready_lock);
    Pthread_cond_broadcast(&ready_cond);
    Pthread_mutex_unlock(&ready_lock);
    Pthread_mutex_lock(&blocked_lock);
    Pthread_cond_broadcast(&blocked_cond);
    Pthread_mutex_unlock(&blocked_lock);

    // Esperar que cada thread termine (pthread_join), antes de libertar o que elas usam.
    Pthread_join(command_thread, NULL);
    Pthread_join(block_thread, NULL);
    for (int i = 0; i < num_cores; i++) {
        Pthread_join(core_threads[i], NULL);
    }

    // Todas as threads terminaram: já ninguém usa os locks, podem ser destruídos.
    sync_destroy();

    printf("[Scheduler] Cleaning up and shutting down...\n");
    close(sim.server_fd);
    unlink(SOCKET_PATH);
    destroy_swap(&sim.swap);
    printf("[Scheduler] Shutdown complete.\n");
    return 0;
}
