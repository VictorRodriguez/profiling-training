#include <mpi.h>
#include <omp.h>
#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>

static uint64_t positive(const char *s) {
    char *end;
    errno = 0;
    uint64_t v = strtoull(s, &end, 10);
    return errno || *s < '0' || *s > '9' || *end || !v || v > UINT64_C(1000000000) ? 0 : v;
}

/* Same deterministic work per item regardless of rank/thread assignment.
   Unsigned arithmetic deliberately wraps modulo 2^64. */
__attribute__((noinline)) static uint64_t kernel(uint64_t x) {
    for (int j = 0; j < 32; ++j) {
        x ^= x >> 13;
        x *= UINT64_C(0x9e3779b97f4a7c15);
        x ^= x << 17;
    }
    return x;
}

static void partition(uint64_t n, int rank, int size, uint64_t *start, uint64_t *count) {
    uint64_t q = n / (uint64_t)size, r = n % (uint64_t)size;
    *start = q * (uint64_t)rank + ((uint64_t)rank < r ? (uint64_t)rank : r);
    *count = q + ((uint64_t)rank < r);
}

static uint64_t compute(uint64_t start, uint64_t count, int lock) {
    uint64_t sum = 0;
    if (lock) {
        #pragma omp parallel for schedule(static)
        for (uint64_t i = 0; i < count; ++i) {
            uint64_t v = kernel(start + i + 1);
            /* BUG: one shared accumulator; every item acquires a lock. */
            #pragma omp critical(accumulator)
            sum += v;
        }
    } else {
        #pragma omp parallel for schedule(static) reduction(+:sum)
        for (uint64_t i = 0; i < count; ++i)
            sum += kernel(start + i + 1);
    }
    return sum;
}

int main(int argc, char **argv) {
    int rank, size, provided;
    MPI_Init_thread(&argc, &argv, MPI_THREAD_FUNNELED, &provided);
    MPI_Comm_rank(MPI_COMM_WORLD, &rank);
    MPI_Comm_size(MPI_COMM_WORLD, &size);
    if (provided < MPI_THREAD_FUNNELED) MPI_Abort(MPI_COMM_WORLD, 1);
    const char *mode = argc > 1 ? argv[1] : "good";
    int skew = !strcmp(mode,"imbalance") || !strcmp(mode,"bad");
    int lock = !strcmp(mode,"contention") || !strcmp(mode,"bad");
    uint64_t n = argc > 2 ? positive(argv[2]) : 4000000;
    uint64_t iterations = argc > 3 ? positive(argv[3]) : 8;
    if ((!skew && !lock && strcmp(mode,"good")) || !n || !iterations || argc > 4 ||
        (skew && size < 3)) {
        if (!rank) fprintf(stderr,"Usage: %s good|imbalance|contention|bad [items] [iterations]; imbalance needs >=3 ranks\n",argv[0]);
        MPI_Finalize();
        return 2;
    }
    omp_set_dynamic(0);
    uint64_t start, count;
    if (skew) {
        /* BUG: rank 0 receives half the work, remainder spread across peers. */
        uint64_t half = n / 2;
        if (!rank) { start = 0; count = half; }
        else { partition(n-half,rank-1,size-1,&start,&count); start += half; }
    } else partition(n,rank,size,&start,&count);

    int threads = 0;
    #pragma omp parallel
    {
        #pragma omp single
        threads = omp_get_num_threads();
    }
    MPI_Barrier(MPI_COMM_WORLD);
    double begin = MPI_Wtime(), comp = 0, wait = 0;
    uint64_t checksum = 0;
    for (uint64_t it = 0; it < iterations; ++it) {
        double a = MPI_Wtime();
        checksum += compute(start,count,lock);
        double b = MPI_Wtime();
        /* Model a timestep boundary: all ranks must finish before next step. */
        MPI_Barrier(MPI_COMM_WORLD);
        comp += b-a;
        wait += MPI_Wtime()-b;
    }
    double elapsed = MPI_Wtime()-begin, wall;
    uint64_t global;
    /* MPI_SUM on unsigned integers is modulo arithmetic on the target platform. */
    MPI_Reduce(&checksum,&global,1,MPI_UINT64_T,MPI_SUM,0,MPI_COMM_WORLD);
    MPI_Reduce(&elapsed,&wall,1,MPI_DOUBLE,MPI_MAX,0,MPI_COMM_WORLD);
    double local[2] = {comp,wait};
    double *all = rank == 0 ? malloc((size_t)size*2*sizeof(double)) : NULL;
    uint64_t *counts = rank == 0 ? malloc((size_t)size*sizeof(uint64_t)) : NULL;
    int *nt = rank == 0 ? malloc((size_t)size*sizeof(int)) : NULL;
    if (!rank && (!all || !counts || !nt)) MPI_Abort(MPI_COMM_WORLD,1);
    MPI_Gather(local,2,MPI_DOUBLE,all,2,MPI_DOUBLE,0,MPI_COMM_WORLD);
    MPI_Gather(&count,1,MPI_UINT64_T,counts,1,MPI_UINT64_T,0,MPI_COMM_WORLD);
    MPI_Gather(&threads,1,MPI_INT,nt,1,MPI_INT,0,MPI_COMM_WORLD);
    if (!rank) {
        printf("mode=%s ranks=%d items=%" PRIu64 " iterations=%" PRIu64 "\n",mode,size,n,iterations);
        puts("rank,threads,items_per_iteration,compute_s,barrier_wait_s");
        for (int r=0;r<size;++r)
            printf("%d,%d,%" PRIu64 ",%.6f,%.6f\n",r,nt[r],counts[r],all[2*r],all[2*r+1]);
        printf("wall_s=%.6f checksum=%016" PRIx64 "\n",wall,global);
        free(all); free(counts); free(nt);
    }
    MPI_Finalize();
    return 0;
}
