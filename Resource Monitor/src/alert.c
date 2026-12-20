#include "alert.h"

#include <stdio.h>
#include <string.h>

void alert_init(alert_state_t *a, double cpu, double mem, double disk)
{
    memset(a, 0, sizeof *a);
    a->cpu_limit = cpu;
    a->mem_limit = mem;
    a->disk_limit = disk;
    a->hold = 3;
}

int alert_any(const alert_state_t *a)
{
    return a->cpu_active || a->mem_active || a->disk_active;
}

static void append(char *buf, size_t size, size_t *off, const char *fmt,
                   double v, double lim, const char *extra)
{
    if (*off >= size)
        return;
    int w;
    if (extra)
        w = snprintf(buf + *off, size - *off, fmt, extra, v, lim);
    else
        w = snprintf(buf + *off, size - *off, fmt, v, lim);
    if (w > 0)
        *off += (size_t)w;
}

void alert_check(alert_state_t *a, double cpu, double mem, double disk,
                 const char *disk_mount)
{
    int was_cpu = a->cpu_active, was_mem = a->mem_active, was_disk = a->disk_active;

    a->cpu_run = (a->cpu_limit > 0 && cpu >= a->cpu_limit) ? a->cpu_run + 1 : 0;
    a->mem_run = (a->mem_limit > 0 && mem >= a->mem_limit) ? a->mem_run + 1 : 0;
    a->cpu_active  = a->cpu_run >= a->hold;
    a->mem_active  = a->mem_run >= a->hold;
    a->disk_active = a->disk_limit > 0 && disk >= a->disk_limit;

    a->just_fired = 0;
    if (a->cpu_active && !was_cpu)   { a->fired++; a->just_fired = 1; }
    if (a->mem_active && !was_mem)   { a->fired++; a->just_fired = 1; }
    if (a->disk_active && !was_disk) { a->fired++; a->just_fired = 1; }

    size_t off = 0;
    a->message[0] = '\0';
    a->codes[0] = '\0';
    if (a->cpu_active) {
        append(a->message, sizeof a->message, &off, "CPU %.1f%% (limit %.0f%%)   ",
               cpu, a->cpu_limit, NULL);
        strcat(a->codes, "CPU;");
    }
    if (a->mem_active) {
        append(a->message, sizeof a->message, &off, "MEMORY %.1f%% (limit %.0f%%)   ",
               mem, a->mem_limit, NULL);
        strcat(a->codes, "MEM;");
    }
    if (a->disk_active) {
        append(a->message, sizeof a->message, &off, "DISK %s %.0f%% full (limit %.0f%%)",
               disk, a->disk_limit, disk_mount ? disk_mount : "?");
        strcat(a->codes, "DISK;");
    }
    size_t cl = strlen(a->codes);
    if (cl)
        a->codes[cl - 1] = '\0';                   /* drop last ';' */
}
