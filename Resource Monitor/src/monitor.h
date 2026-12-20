/*
 * monitor.h - ties all collectors together
 *
 *   monitor_sample() = read every /proc source once, compute rates against
 *   the previous sample, check alerts and write the log row.
 */
#ifndef MONITOR_H
#define MONITOR_H

#include <stdio.h>

#include "alert.h"
#include "cpu.h"
#include "disk.h"
#include "logger.h"
#include "mem.h"
#include "net.h"
#include "proc.h"
#include "system.h"

#define SYSMON_VERSION "1.0.1"

typedef struct monitor {
    cpu_state_t   cpu;
    mem_info_t    mem;
    sys_info_t    sys;
    disk_state_t  disk;
    net_state_t   net;
    proc_state_t  procs;
    alert_state_t alerts;
    logger_t      log;

    double delay;            /* seconds between samples */
    double last_sample;
    double start_time;
    char   log_path[256];

    /* session statistics for the summary at exit */
    long   samples;
    double cpu_sum, cpu_peak, mem_sum, mem_peak;
    int    zombie_peak;
} monitor_t;

int  monitor_init(monitor_t *m, double delay, double cpu_alert,
                  double mem_alert, double disk_alert);
int  monitor_sample(monitor_t *m);
const proc_info_t *monitor_top_cpu(const monitor_t *m);
void monitor_print_summary(const monitor_t *m, FILE *out);
void monitor_free(monitor_t *m);

#endif
