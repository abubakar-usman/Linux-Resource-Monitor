#include "report.h"
#include "util.h"

#include <errno.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static volatile sig_atomic_t g_stop = 0;
static void on_stop(int sig) { (void)sig; g_stop = 1; }

/* ---------- --once ---------- */

static const proc_info_t **sorted_copy(const monitor_t *m,
                                       int (*cmp)(const void *, const void *))
{
    int n = m->procs.cur.count;
    const proc_info_t **v = malloc((size_t)(n ? n : 1) * sizeof *v);
    if (!v)
        return NULL;
    for (int i = 0; i < n; i++)
        v[i] = &m->procs.cur.items[i];
    qsort(v, (size_t)n, sizeof *v, cmp);
    return v;
}

static int by_cpu(const void *a, const void *b)
{
    const proc_info_t *p = *(const proc_info_t *const *)a;
    const proc_info_t *q = *(const proc_info_t *const *)b;
    if (q->cpu_pct != p->cpu_pct)
        return q->cpu_pct > p->cpu_pct ? 1 : -1;
    return (q->rss_pages > p->rss_pages) - (q->rss_pages < p->rss_pages);
}

static int by_mem(const void *a, const void *b)
{
    const proc_info_t *p = *(const proc_info_t *const *)a;
    const proc_info_t *q = *(const proc_info_t *const *)b;
    return (q->rss_pages > p->rss_pages) - (q->rss_pages < p->rss_pages);
}

static void print_procs(const monitor_t *m, FILE *out, const proc_info_t **v,
                        int limit)
{
    fprintf(out, "  %7s %-10s %s %4s %4s %7s %6s %6s  %s\n",
            "PID", "USER", "S", "NI", "THR", "RES", "CPU%", "MEM%", "COMMAND");
    for (int i = 0; i < limit && i < m->procs.cur.count; i++) {
        const proc_info_t *p = v[i];
        char res[16];
        format_bytes((double)p->rss_pages * (double)m->procs.page_size, res, sizeof res);
        fprintf(out, "  %7d %-10.10s %c %4ld %4ld %7s %6.1f %6.1f  %.60s\n",
                p->pid, p->user, p->state, p->nice, p->threads, res,
                p->cpu_pct, p->mem_pct, p->cmd);
    }
}

void report_print_snapshot(monitor_t *m, FILE *out)
{
    char t1[32], t2[32], t3[32];
    time_t now = time(NULL);
    struct tm tm;
    localtime_r(&now, &tm);
    char clock[32];
    strftime(clock, sizeof clock, "%Y-%m-%d %H:%M:%S", &tm);

    /* sample over a full second for steadier numbers */
    struct timespec ts = { 1, 0 };
    nanosleep(&ts, NULL);
    monitor_sample(m);

    format_uptime(m->sys.uptime, t1, sizeof t1);
    fprintf(out, "SysMon %s snapshot - %s (Linux %s %s) - %s\n",
            SYSMON_VERSION, m->sys.hostname, m->sys.kernel, m->sys.machine, clock);
    fprintf(out, "Uptime %s   Load average %.2f %.2f %.2f\n\n", t1,
            m->sys.load1, m->sys.load5, m->sys.load15);

    const cpu_usage_t *c = &m->cpu.all;
    fprintf(out, "CPU     %5.1f%% busy  (user %.1f  system %.1f  iowait %.1f  irq %.1f  steal %.1f)  %d logical CPUs\n",
            c->total, c->user, c->system, c->iowait, c->irq, c->steal, m->cpu.ncpu);
    for (int i = 0; i < m->cpu.ncpu; i++) {          /* 4 cores per line */
        if (i % 4 == 0)
            fprintf(out, "       ");
        fprintf(out, "  cpu%-3d %5.1f%%", i, m->cpu.core[i].total);
        if (i % 4 == 3 || i == m->cpu.ncpu - 1)
            fputc('\n', out);
    }
    fprintf(out, "        context switches/s %.0f   interrupts/s %.0f   new processes/s %.1f\n\n",
            m->cpu.ctxt_rate, m->cpu.intr_rate, m->cpu.fork_rate);

    format_bytes((double)m->mem.used * 1024, t1, sizeof t1);
    format_bytes((double)m->mem.total * 1024, t2, sizeof t2);
    format_bytes((double)m->mem.available * 1024, t3, sizeof t3);
    fprintf(out, "Memory  %s used of %s (%.1f%%)   available %s", t1, t2, m->mem.used_pct, t3);
    format_bytes((double)m->mem.buff_cache * 1024, t1, sizeof t1);
    fprintf(out, "   buff/cache %s\n", t1);
    if (m->mem.swap_total) {
        format_bytes((double)m->mem.swap_used * 1024, t1, sizeof t1);
        format_bytes((double)m->mem.swap_total * 1024, t2, sizeof t2);
        fprintf(out, "Swap    %s used of %s (%.1f%%)\n\n", t1, t2, m->mem.swap_pct);
    } else {
        fprintf(out, "Swap    none configured\n\n");
    }

    const proc_state_t *ps = &m->procs;
    fprintf(out, "Tasks   %d processes, %ld threads: %d running, %d sleeping, %d stopped, "
                 "%d zombie, %d uninterruptible (%d kernel threads)\n\n",
            ps->cur.count, ps->n_threads, ps->n_running, ps->n_sleeping,
            ps->n_stopped, ps->n_zombie, ps->n_disk, ps->n_kthreads);

    fprintf(out, "File systems\n");
    for (int i = 0; i < m->disk.nfs; i++) {
        const fs_info_t *f = &m->disk.fs[i];
        format_bytes((double)f->used, t1, sizeof t1);
        format_bytes((double)f->total, t2, sizeof t2);
        fprintf(out, "  %-20.20s %-6.6s %8s / %-8s %5.1f%%   %s\n",
                f->mount, f->fstype, t1, t2, f->used_pct, f->device);
    }
    fprintf(out, "Disk I/O\n");
    if (m->disk.ndev == 0)
        fprintf(out, "  (no block devices visible)\n");
    for (int i = 0; i < m->disk.ndev; i++) {
        const disk_dev_t *d = &m->disk.dev[i];
        format_rate(d->rd_rate, t1, sizeof t1);
        format_rate(d->wr_rate, t2, sizeof t2);
        fprintf(out, "  %-10s read %10s   write %10s   busy %5.1f%%\n",
                d->name, t1, t2, d->busy_pct);
    }
    fprintf(out, "Network\n");
    for (int i = 0; i < m->net.nif; i++) {
        const net_if_t *e = &m->net.ifs[i];
        format_rate(e->rx_rate, t1, sizeof t1);
        format_rate(e->tx_rate, t2, sizeof t2);
        format_bytes((double)e->rx, t3, sizeof t3);
        fprintf(out, "  %-12s rx %10s   tx %10s   (received %s since boot)\n",
                e->name, t1, t2, t3);
    }

    const proc_info_t **v = sorted_copy(m, by_cpu);
    if (v) {
        fprintf(out, "\nTop processes by CPU\n");
        print_procs(m, out, v, 10);
        free(v);
    }
    v = sorted_copy(m, by_mem);
    if (v) {
        fprintf(out, "\nTop processes by memory\n");
        print_procs(m, out, v, 5);
        free(v);
    }
    fprintf(out, "\nAlerts: %s\n", alert_any(&m->alerts) ? m->alerts.message : "none");
}

/* ---------- --batch ---------- */

int report_run_batch(monitor_t *m, long count)
{
    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_handler = on_stop;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);

    printf("%-8s %6s %6s %6s %6s %6s %5s %4s %10s %10s %10s %10s  %s\n",
           "TIME", "CPU%", "USR%", "SYS%", "MEM%", "LOAD1", "PROCS", "ZOMB",
           "DISK-R", "DISK-W", "NET-RX", "NET-TX", "TOP PROCESS");

    for (long i = 0; !g_stop; ) {
        char clock[16], dr[16], dw[16], rx[16], tx[16];
        time_t now = time(NULL);
        struct tm tm;
        localtime_r(&now, &tm);
        strftime(clock, sizeof clock, "%H:%M:%S", &tm);
        format_rate(m->disk.rd_rate, dr, sizeof dr);
        format_rate(m->disk.wr_rate, dw, sizeof dw);
        format_rate(m->net.rx_rate, rx, sizeof rx);
        format_rate(m->net.tx_rate, tx, sizeof tx);
        const proc_info_t *top = monitor_top_cpu(m);

        printf("%-8s %6.1f %6.1f %6.1f %6.1f %6.2f %5d %4d %10s %10s %10s %10s  %s (%.1f%%)\n",
               clock, m->cpu.all.total, m->cpu.all.user, m->cpu.all.system,
               m->mem.used_pct, m->sys.load1, m->procs.cur.count, m->procs.n_zombie,
               dr, dw, rx, tx, top ? top->comm : "-", top ? top->cpu_pct : 0.0);
        if (m->alerts.just_fired)
            fprintf(stderr, "ALERT: %s\n", m->alerts.message);
        fflush(stdout);

        if (count > 0 && ++i >= count)
            break;

        /* sleep until the next sample; a signal (Ctrl+C) wakes us early */
        double end = m->last_sample + m->delay;
        double left;
        while (!g_stop && (left = end - now_seconds()) > 0) {
            struct timespec ts;
            ts.tv_sec = (time_t)left;
            ts.tv_nsec = (long)((left - (double)ts.tv_sec) * 1e9);
            if (nanosleep(&ts, NULL) < 0 && errno != EINTR)
                break;
        }
        if (g_stop)
            break;
        monitor_sample(m);
    }
    return 0;
}
