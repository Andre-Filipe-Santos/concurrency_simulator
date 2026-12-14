#define _GNU_SOURCE   // gettid()
#include <stdio.h>
#include <unistd.h>
#include <string.h>
#include <signal.h>
#include <stdlib.h>
#include <sys/errno.h>
#include <pthread.h>

#include "scheduler.h"
#include "virtmem.h"
#include "msg.h"
#include "queue.h"

static volatile sig_atomic_t keep_running = 1;

void handle_signal(int sig) {
    printf("\n[Signal] Caught signal %d — stopping scheduler...\n", sig);
    keep_running = 0;
}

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
void handle_pages(int core, pcb_t *task, frame_table_t *frame_table, swap_hash_t *swap,
                  int threshold) {
    printf("[%6u ms] [CORE %d] PID %d accesses %u page(s)\n",
           now_ms(), core, task->pid, task->requested_pages.count);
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
/* TP3: threads do simulador                                             */
/* ===================================================================== */

/*
 * Estado partilhado pelas threads (variáveis globais: todas as threads do processo
 * veem as mesmas variáveis). Cada estrutura partilhada tem o seu lock:
 *
 *   command_lock -> command_queue
 *   blocked_lock -> blocked_queue
 *   ready_lock   -> ready_queue e estado do escalonador (filas do MLFQ, sched_idle_cores)
 *   vm_lock      -> memória virtual (frame_table e swap)
 *
 * Variáveis de condição:
 *   ready_cond   (com o ready_lock):   um core sem trabalho espera aqui
 *   blocked_cond (com o blocked_lock): o block_worker espera aqui se a blocked_queue está vazia
 *
 * ORDEM DOS LOCKS (para não haver deadlock): quando uma thread precisa de mais do
 * que um lock, pede-os sempre por esta ordem:
 *   command_lock -> blocked_lock -> ready_lock -> vm_lock
 * Assim não pode haver espera circular.
 *
 * terminar: pedido de terminação. Só é escrita pelo main, com o command_lock, o
 * blocked_lock e o ready_lock na mão; por isso cada thread pode lê-la com o lock
 * que já usa no seu ciclo.
 */
static queue_t command_queue = {0};
static queue_t ready_queue = {0};
static queue_t blocked_queue = {0};
static frame_table_t *frame_table;
static swap_hash_t swap = {0};
static int server_fd;
static int min_pages_threshold = 3;
static int terminar = 0;

pthread_mutex_t command_lock = PTHREAD_MUTEX_INITIALIZER;
pthread_mutex_t blocked_lock = PTHREAD_MUTEX_INITIALIZER;
pthread_mutex_t ready_lock = PTHREAD_MUTEX_INITIALIZER;
pthread_mutex_t vm_lock = PTHREAD_MUTEX_INITIALIZER;
pthread_cond_t ready_cond = PTHREAD_COND_INITIALIZER;
pthread_cond_t blocked_cond = PTHREAD_COND_INITIALIZER;

/*
 * Thread core_worker (uma por core). O argumento é o número do core.
 */
void *core_worker(void *arg) {
    int core = *(int *) arg;
    pcb_t *cpu_task = NULL;   // processo que está neste core
    printf("[CORE %d] core_worker thread started (tid=%d)\n", core, gettid());

    while (1) {
        // 1. Esperar por trabalho: se o core está livre e não há processos prontos,
        //    dorme em ready_cond até o command_worker pôr um processo na ready_queue.
        pthread_mutex_lock(&ready_lock);
        while (!terminar && cpu_task == NULL && sched_ready_count(&ready_queue) == 0) {
            sched_idle_cores++;
            pthread_cond_wait(&ready_cond, &ready_lock);
            sched_idle_cores--;
        }
        int stop = terminar;
        pthread_mutex_unlock(&ready_lock);
        if (stop) break;

        // 2. Um passo de escalonamento. Usa a ready_queue e a command_queue (onde
        //    ficam os bursts terminados), por isso precisa dos dois locks, pela ordem.
        pthread_mutex_lock(&command_lock);
        pthread_mutex_lock(&ready_lock);
        int placed = scheduler(core, now_ms(), &ready_queue, &command_queue, &cpu_task);
        // Se ainda há processos prontos e cores parados, acorda mais um core.
        if (sched_idle_cores > 0 && sched_ready_count(&ready_queue) > 0) {
            pthread_cond_signal(&ready_cond);
        }
        pthread_mutex_unlock(&ready_lock);
        pthread_mutex_unlock(&command_lock);

        // 3. O processo que entrou no core acede às suas páginas (memória partilhada).
        if (placed && cpu_task) {
            pthread_mutex_lock(&vm_lock);
            handle_pages(core, cpu_task, frame_table, &swap, min_pages_threshold);
            pthread_mutex_unlock(&vm_lock);
        }
        usleep(TICKS_MS * 1000);
    }
    printf("[CORE %d] core_worker thread finished\n", core);
    return NULL;
}

/*
 * Thread command_worker (uma): aceita aplicações e lê os pedidos RUN/BLOCK.
 */
void *command_worker(void *arg) {
    (void) arg;
    printf("[COMMAND] command_worker thread started (tid=%d)\n", gettid());

    while (1) {
        pthread_mutex_lock(&command_lock);
        if (terminar) {
            pthread_mutex_unlock(&command_lock);
            break;
        }
        check_new_commands(&command_queue, &blocked_queue, &ready_queue, server_fd, now_ms(),
                           frame_table, &swap);
        pthread_mutex_unlock(&command_lock);
        usleep(TICKS_MS * 1000);
    }
    printf("[COMMAND] command_worker thread finished\n");
    return NULL;
}

/*
 * Thread block_worker (uma): trata do fim das operações de BLOCK (E/S).
 */
void *block_worker(void *arg) {
    (void) arg;
    printf("[BLOCK] block_worker thread started (tid=%d)\n", gettid());

    while (1) {
        // 1. Esperar até haver processos bloqueados (dorme em blocked_cond).
        pthread_mutex_lock(&blocked_lock);
        while (!terminar && blocked_queue.size == 0) {
            pthread_cond_wait(&blocked_cond, &blocked_lock);
        }
        int stop = terminar;
        pthread_mutex_unlock(&blocked_lock);
        if (stop) break;

        // 2. Avançar o tempo de E/S. Os processos que terminam vão para a
        //    command_queue, por isso precisa dos dois locks, pela ordem.
        pthread_mutex_lock(&command_lock);
        pthread_mutex_lock(&blocked_lock);
        check_blocked_queue(&blocked_queue, &command_queue, now_ms());
        pthread_mutex_unlock(&blocked_lock);
        pthread_mutex_unlock(&command_lock);
        usleep(TICKS_MS * 1000);
    }
    printf("[BLOCK] block_worker thread finished\n");
    return NULL;
}

int main(int argc, char *argv[]) {
    int num_vpages = 16;
    int num_pframes = 10;
    int num_cores = 1;

    int res = parse_args(argc, argv, &num_vpages, &num_pframes, &min_pages_threshold, &num_cores);
    if (res > 0) return EXIT_SUCCESS;
    if (res < 0) return EXIT_FAILURE;

    signal(SIGINT, handle_signal);
    signal(SIGTERM, handle_signal);

    printf("OSSIM: scheduler=%s, eviction=%s, vpages=%d, pframes=%d, threshold=%d, cores=%d\n",
           get_sched_algo_str(), get_eviction_algo_str(), num_vpages, num_pframes, min_pages_threshold, num_cores);

    frame_table = create_frame_table(num_pframes);
    if (frame_table == NULL) {
        // B14
        fprintf(stderr, "Failed to create frame table\n");
        return EXIT_FAILURE;
    }

    server_fd = setup_server_socket(SOCKET_PATH);
    if (server_fd < 0) {
        fprintf(stderr, "Failed to set up server socket\n");
        return EXIT_FAILURE;
    }
    printf("Scheduler server listening on %s...\n", SOCKET_PATH);
    reset_time();

    // TP3: criar as threads.
    pthread_t command_thread, block_thread;
    pthread_t core_threads[MAX_CORES];
    int core_ids[MAX_CORES];   // argumento de cada core_worker: o número do core

    printf("[MAIN] creating 1 command_worker, 1 block_worker and %d core_worker thread(s)\n",
           num_cores);
    pthread_create(&command_thread, NULL, command_worker, NULL);
    pthread_create(&block_thread, NULL, block_worker, NULL);
    for (int i = 0; i < num_cores; i++) {
        core_ids[i] = i;
        pthread_create(&core_threads[i], NULL, core_worker, &core_ids[i]);
    }

    // O main espera pelo Ctrl-C (SIGINT) ou SIGTERM, como no ciclo do código base.
    while (keep_running) {
        usleep(TICKS_MS * 1000);
    }

    // TP3: pedir às threads que terminem e acordar as que estão a dormir.
    pthread_mutex_lock(&command_lock);
    pthread_mutex_lock(&blocked_lock);
    pthread_mutex_lock(&ready_lock);
    terminar = 1;
    pthread_cond_broadcast(&ready_cond);
    pthread_cond_broadcast(&blocked_cond);
    pthread_mutex_unlock(&ready_lock);
    pthread_mutex_unlock(&blocked_lock);
    pthread_mutex_unlock(&command_lock);

    // Esperar que todas as threads terminem.
    pthread_join(command_thread, NULL);
    pthread_join(block_thread, NULL);
    for (int i = 0; i < num_cores; i++) {
        pthread_join(core_threads[i], NULL);
    }

    printf("[Scheduler] Cleaning up and shutting down...\n");
    close(server_fd);
    unlink(SOCKET_PATH);
    destroy_swap(&swap);
    printf("[Scheduler] Shutdown complete.\n");
    return 0;
}
