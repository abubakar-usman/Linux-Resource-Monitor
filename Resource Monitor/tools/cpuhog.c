/*
 * cpuhog - keeps CPU cores busy so you can watch SysMon react.
 *
 *   ./tools/cpuhog [workers] [seconds]       default: 1 worker, 30 s
 *
 * Each worker is a separate process made with fork() that runs an endless
 * loop. Try:  ./tools/cpuhog 2 60   then in SysMon select one worker and
 * press n to give it nice 19 - watch the other one get more CPU when both
 * share one core (start the VM with 1 core to see this clearly).
 */
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/wait.h>
#include <unistd.h>

int main(int argc, char **argv)
{
    int workers = argc > 1 ? atoi(argv[1]) : 1;
    int seconds = argc > 2 ? atoi(argv[2]) : 30;
    if (workers < 1) workers = 1;
    if (workers > 64) workers = 64;
    if (seconds < 1) seconds = 30;

    printf("cpuhog: %d worker(s) for %d s (parent PID %d)\n", workers, seconds, getpid());
    pid_t kids[64];
    for (int i = 0; i < workers; i++) {
        pid_t pid = fork();                     /* create a child process */
        if (pid < 0) {
            perror("fork");
            return 1;
        }
        if (pid == 0) {                         /* child: burn CPU */
            volatile unsigned long x = 0;
            for (;;)
                x++;
        }
        kids[i] = pid;
        printf("  worker %d -> PID %d\n", i + 1, pid);
    }
    fflush(stdout);
    sleep((unsigned)seconds);
    for (int i = 0; i < workers; i++)
        kill(kids[i], SIGTERM);
    for (int i = 0; i < workers; i++)
        waitpid(kids[i], NULL, 0);              /* reap - no zombies */
    printf("cpuhog: done\n");
    return 0;
}
