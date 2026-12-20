#include "cpu.h"
#include "util.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static char  *g_buf;             /* reused buffer for /proc/stat */
static size_t g_cap;

static int parse_times(const char *line, cpu_times_t *t)
{
    memset(t, 0, sizeof *t);
    int n = sscanf(line, "%*s %llu %llu %llu %llu %llu %llu %llu %llu",
                   &t->user, &t->nice, &t->system, &t->idle,
                   &t->iowait, &t->irq, &t->softirq, &t->steal);
    return n >= 4 ? 0 : -1;
}

/* Turn two readings of the tick counters into percentages. */
static void compute_usage(const cpu_times_t *p, const cpu_times_t *c,
                          cpu_usage_t *u)
{
    unsigned long long du = counter_delta(c->user, p->user) +
                            counter_delta(c->nice, p->nice);
    unsigned long long ds = counter_delta(c->system, p->system);
    unsigned long long di = counter_delta(c->idle, p->idle);
    unsigned long long dw = counter_delta(c->iowait, p->iowait);
    unsigned long long dq = counter_delta(c->irq, p->irq) +
                            counter_delta(c->softirq, p->softirq);
    unsigned long long dst = counter_delta(c->steal, p->steal);
    unsigned long long total = du + ds + di + dw + dq + dst;

    memset(u, 0, sizeof *u);
    if (total == 0) {
        u->idle = 100.0;
        return;
    }
    double f = 100.0 / (double)total;
    u->user   = (double)du * f;
    u->system = (double)ds * f;
    u->iowait = (double)dw * f;
    u->irq    = (double)dq * f;
    u->steal  = (double)dst * f;
    u->idle   = (double)di * f;
    u->total  = (double)(du + ds + dq + dst) * f;
}

/* Parse /proc/stat. core may be NULL (used to just count CPUs). */
static int read_stat(cpu_state_t *s, cpu_times_t *all, cpu_times_t *core,
                     int max_core, int *ncpu_out,
                     unsigned long long *ctxt, unsigned long long *intr,
                     unsigned long long *forks)
{
    if (read_file_grow("/proc/stat", &g_buf, &g_cap) < 0)
        return -1;

    int ncpu = 0;
    char *save = NULL;
    for (char *line = strtok_r(g_buf, "\n", &save); line;
         line = strtok_r(NULL, "\n", &save)) {
        if (strncmp(line, "cpu", 3) == 0) {
            if (line[3] == ' ') {
                parse_times(line, all);
            } else if (isdigit((unsigned char)line[3])) {
                int id = atoi(line + 3);
                if (core && id >= 0 && id < max_core)
                    parse_times(line, &core[id]);
                if (id + 1 > ncpu)
                    ncpu = id + 1;
            }
        } else if (strncmp(line, "ctxt ", 5) == 0) {
            sscanf(line + 5, "%llu", ctxt);
        } else if (strncmp(line, "intr ", 5) == 0) {
            sscanf(line + 5, "%llu", intr);          /* first number = total */
        } else if (strncmp(line, "processes ", 10) == 0) {
            sscanf(line + 10, "%llu", forks);
        } else if (strncmp(line, "procs_running ", 14) == 0) {
            sscanf(line + 14, "%d", &s->procs_running);
        } else if (strncmp(line, "procs_blocked ", 14) == 0) {
            sscanf(line + 14, "%d", &s->procs_blocked);
        }
    }
    if (ncpu_out)
        *ncpu_out = ncpu;
    return 0;
}

int cpu_init(cpu_state_t *s)
{
    memset(s, 0, sizeof *s);
    cpu_times_t all;
    int ncpu = 0;
    /* first pass: count the cpuN lines */
    if (read_stat(s, &all, NULL, 0, &ncpu, &s->ctxt, &s->intr, &s->forks) < 0)
        return -1;
    if (ncpu < 1)
        ncpu = 1;

    s->ncpu      = ncpu;
    s->prev_core = calloc((size_t)ncpu, sizeof(cpu_times_t));
    s->cur_core  = calloc((size_t)ncpu, sizeof(cpu_times_t));
    s->core      = calloc((size_t)ncpu, sizeof(cpu_usage_t));
    if (!s->prev_core || !s->cur_core || !s->core)
        return -1;

    /* second pass: baseline values for every core */
    if (read_stat(s, &s->prev_all, s->prev_core, ncpu, NULL,
                  &s->ctxt, &s->intr, &s->forks) < 0)
        return -1;
    return 0;
}

int cpu_update(cpu_state_t *s, double dt)
{
    cpu_times_t all;
    unsigned long long ctxt = s->ctxt, intr = s->intr, forks = s->forks;

    memset(s->cur_core, 0, (size_t)s->ncpu * sizeof(cpu_times_t));
    if (read_stat(s, &all, s->cur_core, s->ncpu, NULL, &ctxt, &intr, &forks) < 0)
        return -1;

    compute_usage(&s->prev_all, &all, &s->all);
    for (int i = 0; i < s->ncpu; i++)
        compute_usage(&s->prev_core[i], &s->cur_core[i], &s->core[i]);

    if (dt > 0) {
        s->ctxt_rate = (double)counter_delta(ctxt, s->ctxt) / dt;
        s->intr_rate = (double)counter_delta(intr, s->intr) / dt;
        s->fork_rate = (double)counter_delta(forks, s->forks) / dt;
    }
    s->ctxt = ctxt;
    s->intr = intr;
    s->forks = forks;

    /* current reading becomes the baseline for the next interval */
    s->prev_all = all;
    memcpy(s->prev_core, s->cur_core, (size_t)s->ncpu * sizeof(cpu_times_t));
    return 0;
}

void cpu_free(cpu_state_t *s)
{
    free(s->prev_core);
    free(s->cur_core);
    free(s->core);
    s->prev_core = s->cur_core = NULL;
    s->core = NULL;
    free(g_buf);
    g_buf = NULL;
    g_cap = 0;
}
