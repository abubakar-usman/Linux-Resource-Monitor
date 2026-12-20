#include "control.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <unistd.h>

const char *signal_label(int sig)
{
    switch (sig) {
    case SIGTERM: return "SIGTERM";
    case SIGKILL: return "SIGKILL";
    case SIGSTOP: return "SIGSTOP";
    case SIGCONT: return "SIGCONT";
    case SIGINT:  return "SIGINT";
    case SIGHUP:  return "SIGHUP";
    default:      return "signal";
    }
}

static int refuse(int pid, char *msg, size_t n)
{
    if (pid <= 1) {
        snprintf(msg, n, "Refusing to touch PID %d (init / kernel)", pid);
        return 1;
    }
    if (pid == getpid()) {
        snprintf(msg, n, "That is SysMon itself - use q to quit");
        return 1;
    }
    return 0;
}

int proc_send_signal(int pid, int sig, char *msg, size_t n)
{
    if (refuse(pid, msg, n))
        return -1;
    if (kill(pid, sig) == 0) {                         /* system call */
        snprintf(msg, n, "Sent %s to PID %d", signal_label(sig), pid);
        return 0;
    }
    int err = errno;
    snprintf(msg, n, "kill(%d, %s) failed: %s%s", pid, signal_label(sig),
             strerror(err), err == EPERM ? " - not your process, run with sudo" : "");
    return -1;
}

/*
 * On Linux, nice is a property of each *thread*, and setpriority() with
 * PRIO_PROCESS only changes the one thread whose id is given. To renice the
 * whole process we walk /proc/<pid>/task/ and renice every thread.
 */
int proc_set_nice(int pid, int nice_value, char *msg, size_t n)
{
    if (refuse(pid, msg, n))
        return -1;
    if (nice_value < -20 || nice_value > 19) {
        snprintf(msg, n, "Nice must be between -20 (highest) and 19 (lowest)");
        return -1;
    }

    int ok = 0, fail = 0, err = 0;
    char path[64];
    snprintf(path, sizeof path, "/proc/%d/task", pid);
    DIR *d = opendir(path);
    if (d) {
        struct dirent *e;
        while ((e = readdir(d)) != NULL) {
            if (!isdigit((unsigned char)e->d_name[0]))
                continue;
            int tid = atoi(e->d_name);
            if (setpriority(PRIO_PROCESS, (id_t)tid, nice_value) == 0)  /* system call */
                ok++;
            else {
                fail++;
                err = errno;
            }
        }
        closedir(d);
    } else if (setpriority(PRIO_PROCESS, (id_t)pid, nice_value) == 0) {
        ok++;
    } else {
        fail++;
        err = errno;
    }

    if (ok > 0 && fail == 0) {
        snprintf(msg, n, "PID %d now has nice %d (%d thread%s)", pid, nice_value,
                 ok, ok == 1 ? "" : "s");
        return 0;
    }
    if (err == EACCES)
        snprintf(msg, n, "Renice failed: lowering nice needs root (sudo ./sysmon)");
    else if (err == EPERM)
        snprintf(msg, n, "Renice failed: not your process (run with sudo)");
    else
        snprintf(msg, n, "Renice failed: %s", strerror(err ? err : ESRCH));
    return -1;
}
