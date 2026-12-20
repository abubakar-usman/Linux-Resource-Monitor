/*
 * proc.h - the process table, built from /proc/[pid]/
 *
 * Every running process has a directory /proc/<pid>/ created by the kernel:
 *   stat     one line: state, parent, CPU ticks, priority, nice, threads,
 *            virtual size, resident pages ...
 *   status   the same information as "Key: value" lines (plus Uid,
 *            VmRSS, context switch counts ...)
 *   cmdline  the program's argv[], separated by '\0'
 *
 * Per-process CPU% works like system CPU%: CPU ticks used by the process
 * during the interval divided by the ticks in the interval:
 *
 *   cpu% = delta(utime + stime) / (seconds * CLK_TCK) * 100
 *
 * 100% means one full core (same as top), so a multithreaded program can go
 * above 100% on a multi-core machine.
 */
#ifndef PROC_H
#define PROC_H

#define PROC_CMD_LEN 256
#define PF_KTHREAD   0x00200000   /* flag bit in /proc/pid/stat: kernel thread */

typedef struct {
    int  pid, ppid;
    char state;                   /* R S D Z T t I X */
    unsigned int uid;
    char user[32];
    char comm[64];                /* short name, max 15 chars from kernel */
    char cmd[PROC_CMD_LEN];       /* full command line */
    long priority, nice, threads;
    unsigned long long utime, stime;   /* clock ticks in user / kernel mode */
    unsigned long long starttime;      /* ticks after boot when it started  */
    unsigned long long vsize;          /* virtual memory size, bytes        */
    long rss_pages;                    /* resident (in RAM) pages           */
    unsigned int flags;
    int processor;                     /* CPU it last ran on                */
    double cpu_pct, mem_pct;
    int kthread;
} proc_info_t;

typedef struct {
    proc_info_t *items;
    int count, cap;
} proc_list_t;

typedef struct {
    proc_list_t cur, prev;        /* prev is kept sorted by pid for lookup */
    double last_time;
    int have_prev;
    long hz;                      /* clock ticks per second (CLK_TCK)       */
    long page_size;
    int ncpu;
    /* counts from the last scan */
    int n_running, n_sleeping, n_disk, n_stopped, n_zombie, n_kthreads;
    long n_threads;
} proc_state_t;

/* extra information shown in the "process details" window */
typedef struct {
    int ok;
    int pid, ppid;
    char name[64];
    char state[48];
    unsigned int uid;
    char user[32];
    long threads, nice, priority;
    int processor;
    unsigned long long utime, stime;
    double start_ago;                         /* seconds */
    unsigned long long vm_peak, vm_size, vm_rss, vm_swap, vm_data, vm_stk; /* kB */
    unsigned long long vol_ctxt, invol_ctxt;
    char policy[24];
    int fd_count;                             /* -1 = no permission */
    char exe[256], cwd[256], cmd[512];
} proc_details_t;

int  proc_init(proc_state_t *s);
int  proc_update(proc_state_t *s, unsigned long long mem_total_kb);
const proc_info_t *proc_find(const proc_state_t *s, int pid);
int  proc_read_details(int pid, long hz, proc_details_t *d);
const char *proc_state_name(char state);
void proc_free(proc_state_t *s);

#endif
