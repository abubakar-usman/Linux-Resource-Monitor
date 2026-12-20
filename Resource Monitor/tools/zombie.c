/*
 * zombie - creates zombie processes on purpose.
 *
 *   ./tools/zombie [count] [seconds]      default: 3 zombies, 60 s
 *
 * A child that exits becomes a ZOMBIE (state Z) until its parent calls
 * wait() to collect the exit status. This parent never calls wait(), so the
 * children stay as zombies. In SysMon they show up in red as
 * "[zombie] <defunct>" and the Tasks line counts them.
 *
 * Killing a zombie does nothing - it is already dead. Kill the PARENT
 * instead: its children are then adopted by init (PID 1) which reaps them.
 */
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

int main(int argc, char **argv)
{
    int count = argc > 1 ? atoi(argv[1]) : 3;
    int seconds = argc > 2 ? atoi(argv[2]) : 60;
    if (count < 1) count = 1;
    if (count > 50) count = 50;
    if (seconds < 1) seconds = 60;

    printf("zombie: parent PID %d creating %d zombie child(ren)\n", getpid(), count);
    for (int i = 0; i < count; i++) {
        pid_t pid = fork();
        if (pid < 0) {
            perror("fork");
            return 1;
        }
        if (pid == 0)
            _exit(0);                      /* child exits immediately */
        printf("  child PID %d is now a zombie\n", pid);
    }
    printf("parent sleeping %d s without calling wait()...\n", seconds);
    printf("(kill the parent, PID %d, to clean them up)\n", getpid());
    fflush(stdout);
    sleep((unsigned)seconds);
    printf("zombie: parent exiting - init will reap the children\n");
    return 0;
}
