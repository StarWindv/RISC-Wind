#ifndef WIND_PTHREAD_H
#define WIND_PTHREAD_H

#include <errno.h>
#include <stddef.h>

typedef int pthread_t;
typedef struct { int unused; } pthread_attr_t;
typedef struct { int unused; } pthread_mutex_t;
typedef struct { int unused; } pthread_cond_t;

#define PTHREAD_CREATE_DETACHED 1
#define PTHREAD_MUTEX_INITIALIZER { 0 }

static inline int pthread_mutex_init(pthread_mutex_t *m, const void *a) {
    (void)m;
    (void)a;
    return 0;
}
static inline int pthread_mutex_destroy(pthread_mutex_t *m) {
    (void)m;
    return 0;
}
static inline int pthread_mutex_lock(pthread_mutex_t *m) {
    (void)m;
    return 0;
}
static inline int pthread_mutex_unlock(pthread_mutex_t *m) {
    (void)m;
    return 0;
}
static inline int pthread_attr_init(pthread_attr_t *a) {
    (void)a;
    return 0;
}
static inline int pthread_attr_setdetachstate(pthread_attr_t *a, int s) {
    (void)a;
    (void)s;
    return 0;
}
static inline int pthread_attr_destroy(pthread_attr_t *a) {
    (void)a;
    return 0;
}
static inline int pthread_create(pthread_t *t, const pthread_attr_t *a,
                                 void *(*f)(void *), void *arg) {
    (void)t;
    (void)a;
    (void)f;
    (void)arg;
    return ENOSYS;
}
#endif
