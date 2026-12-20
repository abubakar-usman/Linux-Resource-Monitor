/*
 * system.h - load average, uptime and machine identity
 *
 *   /proc/loadavg : "0.52 0.40 0.30 2/345 6789"
 *                    1, 5 and 15 minute load averages,
 *                    runnable/total scheduling entities, last PID used
 *   /proc/uptime  : seconds since boot
 *   uname()       : system call that returns host name, kernel version, arch
 */
#ifndef SYSTEM_H
#define SYSTEM_H

typedef struct {
    double load1, load5, load15;
    int sched_running, sched_total, last_pid;
    double uptime;
    char hostname[128];
    char kernel[128];
    char machine[64];
} sys_info_t;

int sys_init(sys_info_t *s);
int sys_update(sys_info_t *s);

#endif
