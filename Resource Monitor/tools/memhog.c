/*
 * memhog - slowly allocates memory so you can watch RAM usage (and the
 * memory alert) in SysMon.
 *
 *   ./tools/memhog [megabytes] [hold_seconds]     default: 512 MB, 30 s
 *
 * malloc() alone only reserves *virtual* memory. The pages become *resident*
 * (real RAM) only when they are written to - that is why we memset() every
 * chunk. In SysMon's details window (Enter) you can see VIRT and RES grow.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define CHUNK_MB 32

int main(int argc, char **argv)
{
    long total = argc > 1 ? atol(argv[1]) : 512;
    int hold = argc > 2 ? atoi(argv[2]) : 30;
    if (total < CHUNK_MB) total = CHUNK_MB;
    if (hold < 1) hold = 30;

    long nchunks = total / CHUNK_MB;
    char **chunks = calloc((size_t)nchunks, sizeof *chunks);
    if (!chunks)
        return 1;

    printf("memhog (PID %d): allocating %ld MB in %d MB steps\n", getpid(), total, CHUNK_MB);
    for (long i = 0; i < nchunks; i++) {
        chunks[i] = malloc((size_t)CHUNK_MB * 1024 * 1024);
        if (!chunks[i]) {
            printf("malloc failed after %ld MB\n", i * CHUNK_MB);
            break;
        }
        memset(chunks[i], 1, (size_t)CHUNK_MB * 1024 * 1024);   /* touch pages */
        printf("  %ld MB resident\n", (i + 1) * CHUNK_MB);
        fflush(stdout);
        usleep(300000);
    }
    printf("memhog: holding for %d s\n", hold);
    fflush(stdout);
    sleep((unsigned)hold);
    for (long i = 0; i < nchunks; i++)
        free(chunks[i]);
    free(chunks);
    printf("memhog: freed, exiting\n");
    return 0;
}
