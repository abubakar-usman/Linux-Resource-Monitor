/*
 * alert.h - threshold alerts
 *
 * CPU and memory alerts fire only after the value stays over the limit for
 * `hold` samples in a row (default 3), so a short spike does not trigger
 * them. Disk-full alerts fire immediately.
 */
#ifndef ALERT_H
#define ALERT_H

typedef struct {
    double cpu_limit, mem_limit, disk_limit;   /* percent, 0 = disabled */
    int hold;
    int cpu_run, mem_run;                      /* samples in a row over limit */
    int cpu_active, mem_active, disk_active;
    int just_fired;                            /* a new alert started now */
    long fired;                                /* total alerts this session */
    char message[256];                         /* text for the screen */
    char codes[32];                            /* "CPU;MEM" for the CSV log */
} alert_state_t;

void alert_init(alert_state_t *a, double cpu, double mem, double disk);
void alert_check(alert_state_t *a, double cpu, double mem,
                 double disk, const char *disk_mount);
int  alert_any(const alert_state_t *a);

#endif
