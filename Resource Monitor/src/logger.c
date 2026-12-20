#include "logger.h"
#include "monitor.h"
#include "util.h"

#include <errno.h>
#include <string.h>
#include <time.h>

int logger_open(logger_t *lg, const char *path, char *err, size_t n)
{
    FILE *fp = fopen(path, "a");
    if (!fp) {
        snprintf(err, n, "Cannot open %s: %s", path, strerror(errno));
        return -1;
    }
    lg->fp = fp;
    lg->rows = 0;
    str_copy(lg->path, sizeof lg->path, path);

    fseek(fp, 0, SEEK_END);
    if (ftell(fp) == 0) {                         /* new file: write header */
        fprintf(fp, "timestamp,cpu_pct,user_pct,system_pct,iowait_pct,"
                    "mem_pct,mem_used_kb,mem_total_kb,swap_pct,"
                    "load1,load5,load15,processes,running,zombies,"
                    "ctxt_per_s,intr_per_s,disk_read_Bps,disk_write_Bps,"
                    "net_rx_Bps,net_tx_Bps,top_process,top_cpu_pct,alerts\n");
        fflush(fp);
    }
    return 0;
}

int logger_is_open(const logger_t *lg)
{
    return lg->fp != NULL;
}

void logger_write(logger_t *lg, const struct monitor *m)
{
    if (!lg->fp)
        return;

    char ts[32];
    time_t now = time(NULL);
    struct tm tm;
    localtime_r(&now, &tm);
    strftime(ts, sizeof ts, "%Y-%m-%d %H:%M:%S", &tm);

    const proc_info_t *top = monitor_top_cpu(m);
    char name[64] = "-";
    double top_cpu = 0;
    if (top) {
        str_copy(name, sizeof name, top->comm);
        for (char *c = name; *c; c++)              /* keep the CSV valid */
            if (*c == ',' || *c == '"' || *c == '\n')
                *c = '_';
        top_cpu = top->cpu_pct;
    }

    fprintf(lg->fp,
            "%s,%.1f,%.1f,%.1f,%.1f,%.1f,%llu,%llu,%.1f,%.2f,%.2f,%.2f,"
            "%d,%d,%d,%.0f,%.0f,%.0f,%.0f,%.0f,%.0f,%s,%.1f,%s\n",
            ts, m->cpu.all.total, m->cpu.all.user, m->cpu.all.system,
            m->cpu.all.iowait, m->mem.used_pct, m->mem.used, m->mem.total,
            m->mem.swap_pct, m->sys.load1, m->sys.load5, m->sys.load15,
            m->procs.cur.count, m->procs.n_running, m->procs.n_zombie,
            m->cpu.ctxt_rate, m->cpu.intr_rate, m->disk.rd_rate, m->disk.wr_rate,
            m->net.rx_rate, m->net.tx_rate, name, top_cpu,
            m->alerts.codes[0] ? m->alerts.codes : "-");
    fflush(lg->fp);              /* data survives even if we are killed */
    lg->rows++;
}

void logger_close(logger_t *lg)
{
    if (lg->fp)
        fclose(lg->fp);
    lg->fp = NULL;
}
