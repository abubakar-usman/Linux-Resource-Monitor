/*
 * cpu.h - CPU usage from /proc/stat
 *
 * The kernel keeps, for every CPU, how many clock ticks ("jiffies", usually
 * 1/100 s) it has spent in each mode since boot:
 *
 *   cpu  user nice system idle iowait irq softirq steal ...
 *
 * These counters only ever grow, so a single reading says nothing about
 * "now". We read twice and compare:
 *
 *   usage % = 100 * (1 - delta(idle + iowait) / delta(all ticks))
 *
 * This is exactly how top and htop do it.
 */
#ifndef CPU_H
#define CPU_H

typedef struct {
    unsigned long long user, nice, system, idle, iowait, irq, softirq, steal;
} cpu_times_t;

typedef struct {                 /* percentages over the last interval */
    double total;                /* busy = everything except idle/iowait */
    double user;                 /* user + nice (your programs)          */
    double system;               /* kernel code (system calls etc.)      */
    double iowait;               /* idle while waiting for disk I/O      */
    double irq;                  /* hardware + software interrupts       */
    double steal;                /* time the hypervisor gave to others   */
    double idle;
} cpu_usage_t;

typedef struct {
    int ncpu;                    /* number of logical CPUs (cores/threads) */
    cpu_times_t prev_all;
    cpu_times_t *prev_core;
    cpu_times_t *cur_core;       /* scratch buffer */
    cpu_usage_t all;
    cpu_usage_t *core;

    /* other counters from /proc/stat */
    unsigned long long ctxt;     /* context switches since boot */
    unsigned long long intr;     /* interrupts since boot       */
    unsigned long long forks;    /* processes created since boot */
    double ctxt_rate, intr_rate, fork_rate;   /* per second */
    int procs_running;           /* runnable right now          */
    int procs_blocked;           /* blocked on I/O right now    */
} cpu_state_t;

int  cpu_init(cpu_state_t *s);
int  cpu_update(cpu_state_t *s, double dt);
void cpu_free(cpu_state_t *s);

#endif
