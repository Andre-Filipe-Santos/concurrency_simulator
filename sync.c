#define _GNU_SOURCE
#include "sync.h"

#include <assert.h>
#include <stdio.h>
#include <unistd.h>

/*
 * Os locks e as variáveis de condição são globais (partilhados por todas as threads).
 * A explicação de cada um está em sync.h.
 *
 * São inicializados em sync_init() com pthread_mutex_init()/pthread_cond_init(),
 * a opção "preferencial" dos slides (SO-04, slide 25: "Opção 2 (preferencial):
 * pthread_mutex_init()" ... "always check success!"; o slide 64 usa também
 * pthread_cond_init()). Em relação ao inicializador estático
 * PTHREAD_MUTEX_INITIALIZER, esta forma:
 *   - é uma chamada de função, por isso o seu resultado pode ser verificado;
 *   - permite passar atributos (aqui NULL = atributos por omissão);
 *   - tem o par sync_destroy(), que liberta os objetos no fim.
 */
pthread_mutex_t ready_lock;
pthread_cond_t ready_cond;

pthread_mutex_t command_lock;

pthread_mutex_t blocked_lock;
pthread_cond_t blocked_cond;

pthread_mutex_t vm_lock;
pthread_mutex_t log_lock;   // mensagens do simulador (ver sync.h)

void sync_init(void) {
    Pthread_mutex_init(&ready_lock, NULL);
    Pthread_cond_init(&ready_cond, NULL);
    Pthread_mutex_init(&command_lock, NULL);
    Pthread_mutex_init(&blocked_lock, NULL);
    Pthread_cond_init(&blocked_cond, NULL);
    Pthread_mutex_init(&vm_lock, NULL);
    Pthread_mutex_init(&log_lock, NULL);
}

void sync_destroy(void) {
    // Só se pode destruir um mutex/variável de condição que nenhuma thread esteja a
    // usar: por isso sync_destroy() é chamada depois do pthread_join de todas.
    Pthread_mutex_destroy(&ready_lock);
    Pthread_cond_destroy(&ready_cond);
    Pthread_mutex_destroy(&command_lock);
    Pthread_mutex_destroy(&blocked_lock);
    Pthread_cond_destroy(&blocked_cond);
    Pthread_mutex_destroy(&vm_lock);
    Pthread_mutex_destroy(&log_lock);
}

long thread_tid(void) {
    // gettid(): devolve o identificador da thread (livro, cap. 28, Fig. 28.9).
    return (long) gettid();
}

/* ---- Mensagens do simulador (formato descrito em sync.h) ---------------- */

/*
 * Tabela dos nomes das threads: cada thread regista o seu TID e o seu nome no
 * início (thread_set_name). Para escrever o prefixo de uma linha procura-se o TID
 * da thread que está a escrever. Protegida pelo log_lock.
 */
#define MAX_LOG_THREADS 32
static long log_tids[MAX_LOG_THREADS];
static const char *log_names[MAX_LOG_THREADS];
static int log_nthreads = 0;

void thread_set_name(const char *name) {
    Pthread_mutex_lock(&log_lock);
    if (log_nthreads < MAX_LOG_THREADS) {
        log_tids[log_nthreads] = thread_tid();
        log_names[log_nthreads] = name;   // string que existe durante todo o programa
        log_nthreads++;
    }
    Pthread_mutex_unlock(&log_lock);
}

/*
 * Secções do log: as linhas são agrupadas em blocos separados por uma linha em
 * branco. Começa uma secção nova quando:
 *   - a linha é escrita por uma thread diferente da linha anterior, ou
 *   - passou pelo menos SECTION_GAP_MS (um tick do simulador, TICKS_MS = 10 ms)
 *     desde a linha anterior.
 * Assim, por exemplo, um DISPATCH e os acessos às páginas desse burst ficam no
 * mesmo bloco, e o fim do burst (300 ms depois) fica num bloco à parte.
 * last_tid e last_t_ms são partilhadas por todas as threads: só são lidas e
 * escritas com o log_lock na mão.
 */
#define SECTION_GAP_MS 10
static long last_tid = 0;          // 0 = ainda não foi escrita nenhuma linha
static uint32_t last_t_ms = 0;

void log_prefix(uint32_t t_ms, const char *tag) {
    long me = thread_tid();

    // Nome da thread que está a escrever (procura na tabela pelo TID).
    const char *name = "?";
    for (int i = 0; i < log_nthreads; i++) {
        if (log_tids[i] == me) {
            name = log_names[i];
            break;
        }
    }

    // Diferença de tempo com sinal: as threads leem o relógio em momentos
    // ligeiramente diferentes, por isso t_ms pode ser 1 ms MENOR do que o da
    // linha anterior.
    int gap = (int) (t_ms - last_t_ms);
    if (last_tid == 0 || last_tid != me || gap >= SECTION_GAP_MS || gap <= -SECTION_GAP_MS) {
        printf("\n");   // linha em branco: começa uma secção nova
    }
    last_tid = me;
    last_t_ms = t_ms;

    printf("[%7u ms] [%-7s tid=%-6ld] %-10s | ", t_ms, name, me, tag);
}

/*
 * Wrappers das funções pthread, como no livro (OSTEP cap. 27, Fig. 27.4).
 *
 * Todas as funções pthread devolvem 0 em caso de sucesso e um código de erro caso
 * contrário (não usam o errno). Se o erro não for verificado, a falha é silenciosa
 * (por exemplo, duas threads podiam entrar na mesma secção crítica). Cada wrapper
 * chama a função pthread, guarda o resultado em rc e verifica com assert que é 0
 * (slide 25 do SO-04: "assert(rc == 0); // always check success!").
 *
 * Se rc != 0, o assert escreve no stderr a condição que falhou, o ficheiro e a
 * linha, e termina o programa (abort, sinal SIGABRT) — todas as threads terminam.
 *
 * A chamada pthread está FORA do assert, numa linha própria: assim, se o programa
 * for compilado com NDEBUG (que desliga os asserts, como no modo Release), a função
 * continua a ser chamada; só a verificação desaparece. Escrever
 * assert(pthread_mutex_lock(m) == 0) seria errado: com NDEBUG o lock nunca era feito.
 */
void Pthread_mutex_init(pthread_mutex_t *mutex, const pthread_mutexattr_t *attr) {
    int rc = pthread_mutex_init(mutex, attr);
    assert(rc == 0);
}

void Pthread_mutex_destroy(pthread_mutex_t *mutex) {
    int rc = pthread_mutex_destroy(mutex);
    assert(rc == 0);
}

void Pthread_cond_init(pthread_cond_t *cond, const pthread_condattr_t *attr) {
    int rc = pthread_cond_init(cond, attr);
    assert(rc == 0);
}

void Pthread_cond_destroy(pthread_cond_t *cond) {
    int rc = pthread_cond_destroy(cond);
    assert(rc == 0);
}

void Pthread_mutex_lock(pthread_mutex_t *mutex) {
    int rc = pthread_mutex_lock(mutex);
    assert(rc == 0);
}

void Pthread_mutex_unlock(pthread_mutex_t *mutex) {
    int rc = pthread_mutex_unlock(mutex);
    assert(rc == 0);
}

void Pthread_cond_wait(pthread_cond_t *cond, pthread_mutex_t *mutex) {
    int rc = pthread_cond_wait(cond, mutex);
    assert(rc == 0);
}

void Pthread_cond_signal(pthread_cond_t *cond) {
    int rc = pthread_cond_signal(cond);
    assert(rc == 0);
}

void Pthread_cond_broadcast(pthread_cond_t *cond) {
    int rc = pthread_cond_broadcast(cond);
    assert(rc == 0);
}

void Pthread_create(pthread_t *thread, const pthread_attr_t *attr,
                    void *(*start_routine)(void *), void *arg) {
    int rc = pthread_create(thread, attr, start_routine, arg);
    assert(rc == 0);
}

void Pthread_join(pthread_t thread, void **value_ptr) {
    int rc = pthread_join(thread, value_ptr);
    assert(rc == 0);
}
