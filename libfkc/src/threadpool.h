/* SPDX-License-Identifier: MIT
 *
 * A minimal pthread worker pool with a dynamic parallel-for. Callers make
 * the result independent of the thread count: every item is processed the
 * same way whichever thread runs it.
 */
#ifndef FKC_THREADPOOL_H
#define FKC_THREADPOOL_H

#include <stddef.h>

typedef struct fkc_pool fkc_pool;

/* fn(ctx, begin, end, tid) processes items [begin, end); tid in [0, nthreads). */
typedef void (*fkc_for_fn)(void *ctx, size_t begin, size_t end, int tid);

/* nthreads <= 0: use the number of online CPUs. Returns NULL on failure
 * (callers fall back to running serially with nthreads = 1). */
fkc_pool *fkc_pool_new(int nthreads);
int  fkc_pool_size(const fkc_pool *p);
/* Run fn over [0, n) in dynamic chunks of at least min_chunk items. */
void fkc_pool_for(fkc_pool *p, size_t n, size_t min_chunk, fkc_for_fn fn, void *ctx);
void fkc_pool_free(fkc_pool *p);

#endif
