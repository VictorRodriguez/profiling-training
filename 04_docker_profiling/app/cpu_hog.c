#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

#define DEFAULT_ITERATIONS 100000000UL
#define DEFAULT_PASSES 6UL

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

int main(void)
{
    const unsigned long iterations =
        read_positive_env("ITERATIONS", DEFAULT_ITERATIONS);
    const unsigned long passes =
        read_positive_env("PASSES", DEFAULT_PASSES);

    printf("cpu_hog starting (PID %ld, %lu passes, %lu iterations per pass)\n",
           (long)getpid(), passes, iterations);
    fflush(stdout);

    for (unsigned long pass = 0; pass < passes; ++pass) {
        volatile double acc = 0.0;

        for (unsigned long i = 0; i < iterations; ++i) {
            const unsigned long n = i + 1;
            acc += sqrt((double)n) + (double)(n % 7919);
        }

        printf("iteration %lu done  acc=%.2f\n", pass + 1, acc);
        fflush(stdout);
    }

    return EXIT_SUCCESS;
}
