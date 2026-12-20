#include "monitor.h"
#include "util.h"

#include <string.h>
#include <time.h>

int monitor_init(monitor_t *m, double delay, double cpu_alert,
                 double mem_alert, double disk_alert)
{
    memset(m, 0, sizeof *m);
    m->delay = delay;
    str_copy(m->log_path, sizeof m->log_path, "sysmon_log.csv");

    if (cpu_init(&m->cpu) < 0)
        return -1;
    if (mem_update(&m->mem) < 0)
        return -1;
    if (sys_init(&m->sys) < 0)
        return -1;
    proc_init(&m->procs);
    alert_init(&m->alerts, cpu_alert, mem_alert, disk_alert);

    /* baseline reading of every counter */
    disk_update(&m->disk, 0);
    net_update(&m->net, 0);
    proc_update(&m->procs, m->mem.total);
    m->last_sample = now_seconds();

    /* wait a moment so the first screen already has real percentages */
    struct timespec ts = { 0, 400 * 1000 * 1000 };
    nanosleep(&ts, NULL);

    m->start_time = now_seconds();
    monitor_sample(m);
    return 0;
}

int monitor_sample(monitor_t *m)
{
    double t = now_seconds();
    double dt = t - m->last_sample;
    if (dt <= 0)
        dt = 0.001;

    cpu_update(&m->cpu, dt);
    mem_update(&m->mem);
    sys_update(&m->sys);
    disk_update(&m->disk, dt);
    net_update(&m->net, dt);
    proc_update(&m->procs, m->mem.total);
    m->last_sample = t;

    m->samples++;
    m->cpu_sum += m->cpu.all.total;
    m->mem_sum += m->mem.used_pct;
    if (m->cpu.all.total > m->cpu_peak)
        m->cpu_peak = m->cpu.all.total;
    if (m->mem.used_pct > m->mem_peak)
        m->mem_peak = m->mem.used_pct;
    if (m->procs.n_zombie > m->zombie_peak)
        m->zombie_peak = m->procs.n_zombie;

    alert_check(&m->alerts, m->cpu.all.total, m->mem.used_pct,
                m->disk.max_used_pct, m->disk.max_used_mount);

    if (logger_is_open(&m->log))
        logger_write(&m->log, m);
    return 0;
}

const proc_info_t *monitor_top_cpu(const monitor_t *m)
{
    const proc_info_t *best = NULL;
    for (int i = 0; i < m->procs.cur.count; i++) {
        const proc_info_t *p = &m->procs.cur.items[i];
        if (!best || p->cpu_pct > best->cpu_pct)
            best = p;
    }
    return best;
}

void monitor_print_summary(const monitor_t *m, FILE *out)
{
    char dur[32];
    format_uptime(now_seconds() - m->start_time, dur, sizeof dur);
    fprintf(out, "\nSysMon session summary\n");
    fprintf(out, "  Duration        : %s (%ld samples)\n", dur, m->samples);
    if (m->samples > 0) {
        fprintf(out, "  CPU usage       : average %.1f%%, peak %.1f%%\n",
                m->cpu_sum / (double)m->samples, m->cpu_peak);
        fprintf(out, "  Memory usage    : average %.1f%%, peak %.1f%%\n",
                m->mem_sum / (double)m->samples, m->mem_peak);
    }
    fprintf(out, "  Most zombies    : %d\n", m->zombie_peak);
    fprintf(out, "  Alerts raised   : %ld\n", m->alerts.fired);
    if (m->log.rows > 0 || logger_is_open(&m->log))
        fprintf(out, "  Log file        : %s (%ld rows this session)\n",
                m->log.path, m->log.rows);
}

void monitor_free(monitor_t *m)
{
    logger_close(&m->log);
    cpu_free(&m->cpu);
    proc_free(&m->procs);
    disk_free();
    net_free();
}
