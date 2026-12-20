/* SPDX-License-Identifier: MIT
 *
 * Worker pool (see threadpool.h).
 */
#include "threadpool.h"
#include <pthread.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <unistd.h>

struct fkc_pool {
    int nthreads;                     /* including the calling thread */
    pthread_t *threads;               /* nthreads - 1 workers */
    struct worker_arg *args;
    pthread_mutex_t mu;
    pthread_cond_t work_cv, done_cv;
    int shutdown;
    /* current job */
    unsigned job_id;
    fkc_for_fn fn;
    void *ctx;
    size_t n, chunk;
    atomic_size_t next;
    int active;                       /* workers still inside the job */
};

struct worker_arg {
    struct fkc_pool *pool;
    int tid;                          /* 1 .. nthreads-1; the caller is tid 0 */
};

static void run_job(fkc_pool *p, int tid)
{
    for (;;) {
        size_t begin = atomic_fetch_add(&p->next, p->chunk);
        if (begin >= p->n)
            break;
        size_t end = begin + p->chunk;
        if (end > p->n)
            end = p->n;
        p->fn(p->ctx, begin, end, tid);
    }
}

static void *worker(void *arg)
{
    struct worker_arg *wa = arg;
    fkc_pool *p = wa->pool;
    unsigned seen = 0;
    for (;;) {
        pthread_mutex_lock(&p->mu);
        while (!p->shutdown && p->job_id == seen)
            pthread_cond_wait(&p->work_cv, &p->mu);
        if (p->shutdown) {
            pthread_mutex_unlock(&p->mu);
            return NULL;
        }
        seen = p->job_id;
        pthread_mutex_unlock(&p->mu);

        run_job(p, wa->tid);

        pthread_mutex_lock(&p->mu);
        if (--p->active == 0)
            pthread_cond_signal(&p->done_cv);
        pthread_mutex_unlock(&p->mu);
    }
}

fkc_pool *fkc_pool_new(int nthreads)
{
    if (nthreads <= 0) {
        long n = sysconf(_SC_NPROCESSORS_ONLN);
        nthreads = n > 0 ? (int)n : 1;
    }
    if (nthreads > 64)
        nthreads = 64;

    fkc_pool *p = calloc(1, sizeof *p);
    if (!p)
        return NULL;
    p->nthreads = 1;
    pthread_mutex_init(&p->mu, NULL);
    pthread_cond_init(&p->work_cv, NULL);
    pthread_cond_init(&p->done_cv, NULL);
    if (nthreads > 1) {
        p->threads = calloc((size_t)nthreads - 1, sizeof(pthread_t));
        p->args = calloc((size_t)nthreads - 1, sizeof(struct worker_arg));
        if (!p->threads || !p->args) {
            fkc_pool_free(p);
            return NULL;
        }
        for (int i = 0; i < nthreads - 1; i++) {
            p->args[i].pool = p;
            p->args[i].tid = i + 1;
            if (pthread_create(&p->threads[i], NULL, worker, &p->args[i]) != 0)
                break;                /* keep the workers that did start */
            p->nthreads++;
        }
    }
    return p;
}

int fkc_pool_size(const fkc_pool *p)
{
    return p ? p->nthreads : 1;
}

void fkc_pool_for(fkc_pool *p, size_t n, size_t min_chunk, fkc_for_fn fn, void *ctx)
{
    if (n == 0)
        return;
    if (!p || p->nthreads == 1) {
        fn(ctx, 0, n, 0);
        return;
    }
    size_t chunk = n / ((size_t)p->nthreads * 8);
    if (chunk < min_chunk)
        chunk = min_chunk;
    if (chunk < 1)
        chunk = 1;

    pthread_mutex_lock(&p->mu);
    p->fn = fn;
    p->ctx = ctx;
    p->n = n;
    p->chunk = chunk;
    atomic_store(&p->next, 0);
    p->active = p->nthreads - 1;
    p->job_id++;
    pthread_cond_broadcast(&p->work_cv);
    pthread_mutex_unlock(&p->mu);

    run_job(p, 0);                    /* the calling thread participates */

    pthread_mutex_lock(&p->mu);
    while (p->active > 0)
        pthread_cond_wait(&p->done_cv, &p->mu);
    pthread_mutex_unlock(&p->mu);
}

void fkc_pool_free(fkc_pool *p)
{
    if (!p)
        return;
    if (p->threads) {
        pthread_mutex_lock(&p->mu);
        p->shutdown = 1;
        pthread_cond_broadcast(&p->work_cv);
        pthread_mutex_unlock(&p->mu);
        for (int i = 0; i < p->nthreads - 1; i++)
            pthread_join(p->threads[i], NULL);
    }
    /* either may be allocated without the other (allocation failure in new) */
    free(p->threads);
    free(p->args);
    pthread_mutex_destroy(&p->mu);
    pthread_cond_destroy(&p->work_cv);
    pthread_cond_destroy(&p->done_cv);
    free(p);
}
