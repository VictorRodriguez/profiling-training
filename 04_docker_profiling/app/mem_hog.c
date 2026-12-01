#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif

#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <unistd.h>

#define DEFAULT_ARRAY_SIZE_MB 512UL
#define DEFAULT_PASSES 6UL
#define BYTES_PER_MIB ((size_t)1024 * 1024)

static unsigned long read_positive_env(const char *name, unsigned long fallback)
{
    const char *value = getenv(name);
    if (value == NULL) {
        return fallback;
    }

    char *end;
    errno = 0;
    unsigned long number = strtoul(value, &end, 10);

    if (value[0] < '0' || value[0] > '9' ||
        *end != '\0' || errno != 0 || number == 0) {
        fprintf(stderr, "%s must be a positive integer\n", name);
        exit(EXIT_FAILURE);
    }

    return number;
}

static double elapsed_ms(struct timespec start, struct timespec end)
{
    return (end.tv_sec - start.tv_sec) * 1e3 +
           (end.tv_nsec - start.tv_nsec) / 1e6;
}

int main(void)
{
    const unsigned long array_size_mb =
        read_positive_env("ARRAY_SIZE_MB", DEFAULT_ARRAY_SIZE_MB);
    const unsigned long passes =
        read_positive_env("PASSES", DEFAULT_PASSES);

    if (array_size_mb > SIZE_MAX / BYTES_PER_MIB) {
        fprintf(stderr, "ARRAY_SIZE_MB is too large\n");
        return EXIT_FAILURE;
    }

    const size_t array_bytes = (size_t)array_size_mb * BYTES_PER_MIB;
    const size_t element_count = array_bytes / sizeof(double);

    printf("mem_hog starting (PID %ld, %lu MiB, %lu passes)\n",
           (long)getpid(), array_size_mb, passes);
    fflush(stdout);

    double *buf = malloc(array_bytes);
    if (buf == NULL) {
        fprintf(stderr, "malloc failed for %zu bytes\n", array_bytes);
        return EXIT_FAILURE;
    }

    /* Write every page before timing the scans. */
    for (size_t i = 0; i < element_count; ++i) {
        buf[i] = 1.0 + (double)(i % 256);
    }

    for (unsigned long pass = 0; pass < passes; ++pass) {
        struct timespec start, end;
        if (clock_gettime(CLOCK_MONOTONIC, &start) != 0) {
            perror("clock_gettime");
            free(buf);
            return EXIT_FAILURE;
        }

        double sum = 0.0;
        for (size_t i = 0; i < element_count; ++i) {
            sum += buf[i];
        }

        if (clock_gettime(CLOCK_MONOTONIC, &end) != 0) {
            perror("clock_gettime");
            free(buf);
            return EXIT_FAILURE;
        }

        const double ms = elapsed_ms(start, end);
        const double gib = (double)array_bytes / (1024.0 * 1024.0 * 1024.0);
        const double gib_per_s = gib / (ms / 1000.0);

        printf("iteration %lu done  time=%.1f ms  bandwidth=%.2f GiB/s  sum=%.0f\n",
               pass + 1, ms, gib_per_s, sum);
        fflush(stdout);
    }

    free(buf);
    return EXIT_SUCCESS;
}
