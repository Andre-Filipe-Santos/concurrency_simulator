#define _GNU_SOURCE
#include "sync.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/syscall.h>
#include <unistd.h>

/*
 * Wrappers das funções pthread (OSTEP cap. 27, Fig. 27.4).
 * Todas as funções pthread devolvem 0 em caso de sucesso e um código de erro caso
 * contrário (não usam o errno). Num simulador, se um lock falhar não há forma
 * sensata de continuar, por isso o wrapper mostra o erro e termina o programa.
 * (O livro usa assert(rc == 0); aqui usa-se um teste explícito para que a
 * verificação não desapareça quando se compila em modo Release, com NDEBUG.)
 */
static void check(int rc, const char *what) {
    if (rc != 0) {
        fprintf(stderr, "%s failed: %s\n", what, strerror(rc));
        exit(EXIT_FAILURE);
    }
}

/*
 * Os locks e as variáveis de condição são globais (partilhados por todas as threads).
 * A explicação de cada um está em sync.h.
 *
 * São inicializados em sync_init() com pthread_mutex_init()/pthread_cond_init(),
 * a opção "preferencial" dos slides (SO-04, slide 25: "Opção 2 (preferencial):
 * pthread_mutex_init()" ... "always check success!"; slide 86 usa também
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

void sync_init(void) {
    Pthread_mutex_init(&ready_lock, NULL);
    Pthread_cond_init(&ready_cond, NULL);
    Pthread_mutex_init(&command_lock, NULL);
    Pthread_mutex_init(&blocked_lock, NULL);
    Pthread_cond_init(&blocked_cond, NULL);
    Pthread_mutex_init(&vm_lock, NULL);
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
}

long thread_tid(void) {
    // gettid() só existe na glibc a partir da 2.30; a chamada ao sistema funciona sempre.
    return (long) syscall(SYS_gettid);
}

void Pthread_mutex_init(pthread_mutex_t *m, const pthread_mutexattr_t *attr) {
    check(pthread_mutex_init(m, attr), "pthread_mutex_init");
}

void Pthread_mutex_destroy(pthread_mutex_t *m) { check(pthread_mutex_destroy(m), "pthread_mutex_destroy"); }

void Pthread_cond_init(pthread_cond_t *c, const pthread_condattr_t *attr) {
    check(pthread_cond_init(c, attr), "pthread_cond_init");
}

void Pthread_cond_destroy(pthread_cond_t *c) { check(pthread_cond_destroy(c), "pthread_cond_destroy"); }
void Pthread_mutex_lock(pthread_mutex_t *m) { check(pthread_mutex_lock(m), "pthread_mutex_lock"); }
void Pthread_mutex_unlock(pthread_mutex_t *m) { check(pthread_mutex_unlock(m), "pthread_mutex_unlock"); }

void Pthread_cond_wait(pthread_cond_t *c, pthread_mutex_t *m) {
    check(pthread_cond_wait(c, m), "pthread_cond_wait");
}

void Pthread_cond_signal(pthread_cond_t *c) { check(pthread_cond_signal(c), "pthread_cond_signal"); }
void Pthread_cond_broadcast(pthread_cond_t *c) { check(pthread_cond_broadcast(c), "pthread_cond_broadcast"); }

void Pthread_create(pthread_t *t, const pthread_attr_t *attr,
                    void *(*start_routine)(void *), void *arg) {
    check(pthread_create(t, attr, start_routine, arg), "pthread_create");
}

void Pthread_join(pthread_t t, void **value_ptr) { check(pthread_join(t, value_ptr), "pthread_join"); }
