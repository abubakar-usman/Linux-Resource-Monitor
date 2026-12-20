/*
 * ui.c - the ncurses dashboard
 *
 * Layout (wide terminal):
 *
 *   title bar: host | kernel | uptime | clock | refresh rate | flags
 *   +-------- CPU side ---------+-------- memory / disk / net -------+
 *   | total CPU bar + breakdown | memory bar, swap bar               |
 *   | one bar per core          | file system bars                   |
 *   | load, tasks, ctx switches | disk I/O, network speed            |
 *   +---------------------------+------------------------------------+
 *   process table (scrollable, sortable, filterable)
 *   message line (status / alerts)
 *   key bar
 *
 * The screen is redrawn after every sample or key press. Only the main loop
 * at the bottom of this file changes state; the draw_* functions only read.
 */
#include "ui.h"
#include "control.h"
#include "util.h"

#include <ctype.h>
#include <ncurses.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

/* ------------------------------------------------------------------ */
/* colours                                                             */
/* ------------------------------------------------------------------ */

enum { C_GREEN = 1, C_RED, C_YELLOW, C_CYAN, C_MAGENTA, C_BLUE,
       C_TITLE, C_HEADER, C_ALERT, C_KEY };

static int g_colors;
static int CP(int pair) { return g_colors ? COLOR_PAIR(pair) : 0; }

static void init_colors(void)
{
    if (!has_colors())
        return;
    start_color();
    int bg = (use_default_colors() == OK) ? -1 : COLOR_BLACK;
    init_pair(C_GREEN,   COLOR_GREEN,   bg);
    init_pair(C_RED,     COLOR_RED,     bg);
    init_pair(C_YELLOW,  COLOR_YELLOW,  bg);
    init_pair(C_CYAN,    COLOR_CYAN,    bg);
    init_pair(C_MAGENTA, COLOR_MAGENTA, bg);
    init_pair(C_BLUE,    COLOR_BLUE,    bg);
    init_pair(C_TITLE,   COLOR_BLACK,   COLOR_CYAN);
    init_pair(C_HEADER,  COLOR_BLACK,   COLOR_GREEN);
    init_pair(C_ALERT,   COLOR_WHITE,   COLOR_RED);
    init_pair(C_KEY,     COLOR_BLACK,   COLOR_CYAN);
    g_colors = 1;
}

/* ------------------------------------------------------------------ */
/* UI state                                                            */
/* ------------------------------------------------------------------ */

typedef enum { SORT_CPU, SORT_MEM, SORT_TIME, SORT_PID, SORT_THREADS,
               SORT_USER, SORT_NAME, SORT_COUNT } sort_key_t;

static const char *sort_names[SORT_COUNT] = {
    "CPU%", "MEM%", "TIME+", "PID", "THREADS", "USER", "COMMAND"
};
/* 1 = biggest first by default */
static const int sort_desc[SORT_COUNT] = { 1, 1, 1, 0, 1, 0, 0 };

typedef struct {
    monitor_t *m;
    sort_key_t sort;
    int reverse;
    char filter[64];
    int hide_kthreads;
    int frozen;
    int show_help;
    int show_details;
    proc_details_t det;

    int sel_pid, sel_index, scroll, table_rows;
    const proc_info_t **view;          /* filtered + sorted pointers */
    int nview, view_cap;

    char status[256];
    double status_until;
} ui_t;

static volatile sig_atomic_t g_quit = 0;
static void on_signal(int sig) { (void)sig; g_quit = 1; }

static void set_status(ui_t *u, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(u->status, sizeof u->status, fmt, ap);
    va_end(ap);
    u->status_until = now_seconds() + 4.0;
}

/* ------------------------------------------------------------------ */
/* building the sorted / filtered process view                         */
/* ------------------------------------------------------------------ */

static sort_key_t g_sort;   /* qsort() has no context argument in C11 */
static int g_desc;

static int cmp_view(const void *a, const void *b)
{
    const proc_info_t *p = *(const proc_info_t *const *)a;
    const proc_info_t *q = *(const proc_info_t *const *)b;
    int r = 0;
    switch (g_sort) {
    case SORT_CPU:
        r = (p->cpu_pct > q->cpu_pct) - (p->cpu_pct < q->cpu_pct);
        if (r == 0)
            r = (p->rss_pages > q->rss_pages) - (p->rss_pages < q->rss_pages);
        break;
    case SORT_MEM:
        r = (p->rss_pages > q->rss_pages) - (p->rss_pages < q->rss_pages);
        break;
    case SORT_TIME: {
        unsigned long long tp = p->utime + p->stime, tq = q->utime + q->stime;
        r = (tp > tq) - (tp < tq);
        break;
    }
    case SORT_THREADS: r = (p->threads > q->threads) - (p->threads < q->threads); break;
    case SORT_PID:     r = (p->pid > q->pid) - (p->pid < q->pid); break;
    case SORT_USER:    r = strcasecmp(p->user, q->user); break;
    case SORT_NAME:    r = strcasecmp(p->comm, q->comm); break;
    default: break;
    }
    if (g_desc)
        r = -r;
    if (r == 0)
        r = (p->pid > q->pid) - (p->pid < q->pid);
    return r;
}

static int matches_filter(const ui_t *u, const proc_info_t *p)
{
    if (u->hide_kthreads && p->kthread)
        return 0;
    if (u->filter[0] == '\0')
        return 1;
    char pidbuf[16];
    snprintf(pidbuf, sizeof pidbuf, "%d", p->pid);
    return strcasestr(p->cmd, u->filter) || strcasestr(p->user, u->filter) ||
           strncmp(pidbuf, u->filter, strlen(u->filter)) == 0;
}

static void build_view(ui_t *u)
{
    const proc_state_t *ps = &u->m->procs;
    if (u->view_cap < ps->cur.count) {
        int ncap = ps->cur.count + 256;
        const proc_info_t **nv = realloc(u->view, (size_t)ncap * sizeof *nv);
        if (!nv)
            return;
        u->view = nv;
        u->view_cap = ncap;
    }
    u->nview = 0;
    for (int i = 0; i < ps->cur.count; i++)
        if (matches_filter(u, &ps->cur.items[i]))
            u->view[u->nview++] = &ps->cur.items[i];

    g_sort = u->sort;
    g_desc = sort_desc[u->sort] ^ u->reverse;
    qsort(u->view, (size_t)u->nview, sizeof *u->view, cmp_view);

    /* keep the same process selected even when rows move around */
    int found = -1;
    for (int i = 0; i < u->nview; i++)
        if (u->view[i]->pid == u->sel_pid) {
            found = i;
            break;
        }
    if (found >= 0) {
        u->sel_index = found;
    } else {
        if (u->sel_index >= u->nview)
            u->sel_index = u->nview - 1;
        if (u->sel_index < 0)
            u->sel_index = 0;
        u->sel_pid = u->nview ? u->view[u->sel_index]->pid : -1;
    }
}

static const proc_info_t *selected(const ui_t *u)
{
    if (u->nview == 0 || u->sel_index < 0 || u->sel_index >= u->nview)
        return NULL;
    return u->view[u->sel_index];
}

/* ------------------------------------------------------------------ */
/* drawing helpers                                                     */
/* ------------------------------------------------------------------ */

/* print at (y,x), never past column `maxx`; returns the new x */
static int vput(int y, int x, int maxx, int attr, const char *fmt, va_list ap)
{
    if (y < 0 || y >= LINES || x >= maxx || x >= COLS)
        return x;
    if (maxx > COLS)
        maxx = COLS;
    char buf[1024];
    vsnprintf(buf, sizeof buf, fmt, ap);
    int len = (int)strlen(buf);
    if (len > maxx - x)
        len = maxx - x;
    attron(attr);
    mvaddnstr(y, x, buf, len);
    attroff(attr);
    return x + len;
}

static int put(int y, int x, int attr, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int r = vput(y, x, COLS, attr, fmt, ap);
    va_end(ap);
    return r;
}

static int put_w(int y, int x, int w, int attr, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int r = vput(y, x, x + w, attr, fmt, ap);
    va_end(ap);
    return r;
}

typedef struct { double pct; int color; } seg_t;

/*  LABEL[||||||||||          ] text   -- segments are drawn in colour */
static void draw_bar(int y, int x, int w, const char *label, int label_w,
                     const seg_t *segs, int nseg, const char *text)
{
    int textw = (int)strlen(text);
    int barw = w - label_w - 3 - textw;
    if (barw < 3) {                        /* too narrow: text only */
        put_w(y, x, w, CP(C_CYAN) | A_BOLD, "%-*s", label_w, label);
        put_w(y, x + label_w, w - label_w, A_BOLD, "%s", text);
        return;
    }
    put_w(y, x, label_w, CP(C_CYAN) | A_BOLD, "%-*s", label_w, label);
    int cx = x + label_w;
    put(y, cx++, A_BOLD, "[");

    int filled = 0;
    for (int i = 0; i < nseg; i++) {
        double p = segs[i].pct;
        if (p < 0) p = 0;
        if (p > 100) p = 100;
        int nchar = (int)(p / 100.0 * barw + 0.5);
        if (filled + nchar > barw)
            nchar = barw - filled;
        attron(CP(segs[i].color));
        for (int k = 0; k < nchar; k++)
            mvaddch(y, cx + filled + k, '|');
        attroff(CP(segs[i].color));
        filled += nchar;
    }
    for (int k = filled; k < barw; k++)
        mvaddch(y, cx + k, ' ');
    put(y, cx + barw, A_BOLD, "]");
    put_w(y, cx + barw + 2, textw, A_BOLD, "%s", text);
}

static int pct_color(double p)
{
    return p >= 90 ? C_RED : p >= 70 ? C_YELLOW : C_GREEN;
}

static void cpu_segments(const cpu_usage_t *c, seg_t s[4])
{
    s[0].pct = c->user;               s[0].color = C_GREEN;    /* user   */
    s[1].pct = c->system;             s[1].color = C_RED;      /* kernel */
    s[2].pct = c->irq + c->steal;     s[2].color = C_YELLOW;   /* irq    */
    s[3].pct = c->iowait;             s[3].color = C_CYAN;     /* iowait */
}

/* ------------------------------------------------------------------ */
/* screen sections                                                     */
/* ------------------------------------------------------------------ */

static void draw_title(const ui_t *u)
{
    const monitor_t *m = u->m;
    char up[32], clk[16];
    format_uptime(m->sys.uptime, up, sizeof up);
    time_t now = time(NULL);
    struct tm tm;
    localtime_r(&now, &tm);
    strftime(clk, sizeof clk, "%H:%M:%S", &tm);

    char flags[64] = "";
    if (logger_is_open(&m->log)) strcat(flags, " [LOG]");
    if (u->frozen)               strcat(flags, " [FROZEN]");
    if (geteuid() == 0)          strcat(flags, " [root]");
    int fl = (int)strlen(flags);
    int text_end = COLS - fl - 1;          /* leave room for the flags */

    attron(CP(C_TITLE));
    mvhline(0, 0, ' ', COLS);
    attroff(CP(C_TITLE));
    int x = put_w(0, 0, text_end, CP(C_TITLE) | A_BOLD, " SysMon %s ", SYSMON_VERSION);
    put_w(0, x, text_end - x, CP(C_TITLE), "| %s | %s | up %s | Linux %s %s | every %.1fs",
          m->sys.hostname, clk, up, m->sys.kernel, m->sys.machine, m->delay);
    if (fl && text_end > 0)
        put(0, text_end, CP(C_TITLE) | A_BOLD, "%s", flags);
}

/* left column: CPU. Returns number of rows used. */
static int draw_cpu_panel(const ui_t *u, int y, int x, int w, int compact)
{
    const monitor_t *m = u->m;
    const cpu_state_t *c = &m->cpu;
    int row = y;
    char txt[32];
    seg_t s[4];

    cpu_segments(&c->all, s);
    snprintf(txt, sizeof txt, "%5.1f%%", c->all.total);
    draw_bar(row++, x, w, "CPU", 4, s, 4, txt);

    int cx;
    if (!compact) {                       /* breakdown line */
        cx = put_w(row, x, w, 0, "    ");
        cx = put_w(row, cx, x + w - cx, CP(C_GREEN), "usr %.1f%% ", c->all.user);
        cx = put_w(row, cx, x + w - cx, CP(C_RED), "sys %.1f%% ", c->all.system);
        cx = put_w(row, cx, x + w - cx, CP(C_YELLOW), "irq %.1f%% ", c->all.irq);
        cx = put_w(row, cx, x + w - cx, CP(C_CYAN), "iow %.1f%% ", c->all.iowait);
        put_w(row, cx, x + w - cx, 0, "st %.1f%%", c->all.steal);
        row++;
    }

    /* per-core bars, arranged in columns */
    const int min_cell = 18;
    int cols = 1;
    if (c->ncpu > 1 && w >= 2 * min_cell + 1)
        cols = 2;
    while ((c->ncpu + cols - 1) / cols > 4 && (w - cols) / (cols + 1) >= min_cell)
        cols++;
    int rows = (c->ncpu + cols - 1) / cols;
    int cellw = (w - (cols - 1)) / cols;
    for (int i = 0; i < c->ncpu; i++) {
        char lbl[16];
        snprintf(lbl, sizeof lbl, "%3d", i);
        cpu_segments(&c->core[i], s);
        snprintf(txt, sizeof txt, "%5.1f%%", c->core[i].total);
        draw_bar(row + i % rows, x + (i / rows) * (cellw + 1), cellw, lbl, 4, s, 4, txt);
    }
    row += rows;

    char up[32];
    format_uptime(m->sys.uptime, up, sizeof up);
    cx = put_w(row, x, w, CP(C_CYAN) | A_BOLD, "Load ");
    cx = put_w(row, cx, x + w - cx, A_BOLD, "%.2f %.2f %.2f", m->sys.load1, m->sys.load5, m->sys.load15);
    cx = put_w(row, cx, x + w - cx, CP(C_CYAN) | A_BOLD, "   Uptime ");
    put_w(row, cx, x + w - cx, A_BOLD, "%s", up);
    row++;

    const proc_state_t *ps = &m->procs;
    cx = put_w(row, x, w, CP(C_CYAN) | A_BOLD, "Tasks ");
    cx = put_w(row, cx, x + w - cx, A_BOLD, "%d", ps->cur.count);
    cx = put_w(row, cx, x + w - cx, 0, " (%ld thr): ", ps->n_threads);
    cx = put_w(row, cx, x + w - cx, CP(C_GREEN) | A_BOLD, "%d R", ps->n_running);
    cx = put_w(row, cx, x + w - cx, 0, "  %d S", ps->n_sleeping);
    cx = put_w(row, cx, x + w - cx, ps->n_disk ? CP(C_MAGENTA) | A_BOLD : 0, "  %d D", ps->n_disk);
    cx = put_w(row, cx, x + w - cx, ps->n_stopped ? CP(C_YELLOW) | A_BOLD : 0, "  %d T", ps->n_stopped);
    put_w(row, cx, x + w - cx, ps->n_zombie ? CP(C_RED) | A_BOLD : 0, "  %d Z", ps->n_zombie);
    row++;

    cx = put_w(row, x, w, CP(C_CYAN) | A_BOLD, "Ctx sw/s ");
    cx = put_w(row, cx, x + w - cx, A_BOLD, "%-7.0f", c->ctxt_rate);
    cx = put_w(row, cx, x + w - cx, CP(C_CYAN) | A_BOLD, " Intr/s ");
    cx = put_w(row, cx, x + w - cx, A_BOLD, "%-6.0f", c->intr_rate);
    cx = put_w(row, cx, x + w - cx, CP(C_CYAN) | A_BOLD, " Forks/s ");
    put_w(row, cx, x + w - cx, A_BOLD, "%.1f", c->fork_rate);
    row++;
    return row - y;
}

/* right column: memory, disks, network. Returns rows used. */
static int draw_res_panel(const ui_t *u, int y, int x, int w, int budget)
{
    const monitor_t *m = u->m;
    int row = y;
    char a[16], b[16], txt[48];
    seg_t s[2];

    /* decide how many file system / disk / network lines fit */
    int real_disks = 0, real_ifs = 0;
    for (int i = 0; i < m->disk.ndev; i++)
        if (strncmp(m->disk.dev[i].name, "dm-", 3) != 0 || m->disk.ndev == 1)
            real_disks++;
    for (int i = 0; i < m->net.nif; i++)
        if (!m->net.ifs[i].is_loopback)
            real_ifs++;
    int nfs  = m->disk.nfs < 4 ? m->disk.nfs : 4;
    int nio  = real_disks < 2 ? real_disks : 2;
    int nnet = real_ifs == 0 ? (m->net.nif > 0) : (real_ifs < 2 ? real_ifs : 2);
    while (2 + nfs + nio + nnet > budget) {
        if (nio > 1)       nio--;
        else if (nnet > 1) nnet--;
        else if (nfs > 1)  nfs--;
        else if (nio > 0)  nio--;
        else break;
    }

    format_bytes((double)m->mem.used * 1024, a, sizeof a);
    format_bytes((double)m->mem.total * 1024, b, sizeof b);
    snprintf(txt, sizeof txt, "%s/%s", a, b);
    s[0].pct = m->mem.used_pct;  s[0].color = pct_color(m->mem.used_pct);
    s[1].pct = m->mem.cache_pct; s[1].color = C_YELLOW;
    draw_bar(row++, x, w, "Mem", 5, s, 2, txt);

    if (m->mem.swap_total) {
        format_bytes((double)m->mem.swap_used * 1024, a, sizeof a);
        format_bytes((double)m->mem.swap_total * 1024, b, sizeof b);
        snprintf(txt, sizeof txt, "%s/%s", a, b);
    } else {
        snprintf(txt, sizeof txt, "no swap");
    }
    s[0].pct = m->mem.swap_pct; s[0].color = C_MAGENTA;
    draw_bar(row++, x, w, "Swp", 5, s, 1, txt);

    /* file systems: label is the mount point */
    for (int i = 0; i < nfs; i++) {
        const fs_info_t *f = &m->disk.fs[i];
        char lbl[16];
        size_t ml = strlen(f->mount);
        if (ml <= 7)
            snprintf(lbl, sizeof lbl, "%s", f->mount);
        else
            snprintf(lbl, sizeof lbl, "~%s", f->mount + ml - 6);
        format_bytes((double)f->used, a, sizeof a);
        format_bytes((double)f->total, b, sizeof b);
        snprintf(txt, sizeof txt, "%s/%s", a, b);
        s[0].pct = f->used_pct;
        s[0].color = pct_color(f->used_pct);
        draw_bar(row++, x, w, lbl, 8, s, 1, txt);
    }

    /* disk I/O: the busiest real disks */
    int used_dev[DISK_MAX_DEV] = { 0 };
    for (int k = 0; k < nio; k++) {
        int best = -1;
        unsigned long long bv = 0;
        for (int i = 0; i < m->disk.ndev; i++) {
            const disk_dev_t *d = &m->disk.dev[i];
            unsigned long long tot = d->rd_sectors + d->wr_sectors;
            if (used_dev[i] || (!strncmp(d->name, "dm-", 3) && m->disk.ndev > 1))
                continue;
            if (best < 0 || tot > bv) {
                best = i;
                bv = tot;
            }
        }
        if (best < 0)
            break;
        used_dev[best] = 1;
        const disk_dev_t *d = &m->disk.dev[best];
        format_rate(d->rd_rate, a, sizeof a);
        format_rate(d->wr_rate, b, sizeof b);
        int cx = put_w(row, x, w, CP(C_CYAN) | A_BOLD, "IO  %-8.8s", d->name);
        cx = put_w(row, cx, x + w - cx, 0, " R ");
        cx = put_w(row, cx, x + w - cx, A_BOLD, "%-10s", a);
        cx = put_w(row, cx, x + w - cx, 0, " W ");
        cx = put_w(row, cx, x + w - cx, A_BOLD, "%-10s", b);
        put_w(row, cx, x + w - cx, d->busy_pct > 80 ? CP(C_RED) | A_BOLD : 0, " busy %.0f%%", d->busy_pct);
        row++;
    }

    /* network: the interfaces that moved the most data (loopback only
     * when there is nothing else) */
    int used_if[NET_MAX_IF] = { 0 };
    for (int k = 0; k < nnet; k++) {
        int best = -1;
        unsigned long long bv = 0;
        for (int i = 0; i < m->net.nif; i++) {
            const net_if_t *e = &m->net.ifs[i];
            if (used_if[i] || (e->is_loopback && real_ifs > 0))
                continue;
            if (best < 0 || e->rx + e->tx > bv) {
                best = i;
                bv = e->rx + e->tx;
            }
        }
        if (best < 0)
            break;
        used_if[best] = 1;
        const net_if_t *e = &m->net.ifs[best];
        format_rate(e->rx_rate, a, sizeof a);
        format_rate(e->tx_rate, b, sizeof b);
        int cx = put_w(row, x, w, CP(C_CYAN) | A_BOLD, "Net %-8.8s", e->name);
        cx = put_w(row, cx, x + w - cx, 0, " RX ");
        cx = put_w(row, cx, x + w - cx, CP(C_GREEN) | A_BOLD, "%-10s", a);
        cx = put_w(row, cx, x + w - cx, 0, " TX ");
        put_w(row, cx, x + w - cx, CP(C_MAGENTA) | A_BOLD, "%s", b);
        row++;
    }
    return row - y;
}

static int show_virt_column(void) { return COLS >= 100; }

static void draw_table(ui_t *u, int y)
{
    const monitor_t *m = u->m;
    int virt = show_virt_column();

    attron(CP(C_HEADER) | A_BOLD);
    mvhline(y, 0, ' ', COLS);
    attroff(CP(C_HEADER) | A_BOLD);
    put(y, 0, CP(C_HEADER) | A_BOLD, "    PID USER      S  PR  NI THR %s   RES  CPU%%  MEM%%     TIME+  COMMAND",
        virt ? "  VIRT " : "");

    int top = y + 1;
    int rows = LINES - 2 - top;
    if (rows < 1)
        rows = 1;
    u->table_rows = rows;

    if (u->sel_index < u->scroll)
        u->scroll = u->sel_index;
    if (u->sel_index >= u->scroll + rows)
        u->scroll = u->sel_index - rows + 1;
    int maxscroll = u->nview - rows;
    if (maxscroll < 0)
        maxscroll = 0;
    if (u->scroll > maxscroll)
        u->scroll = maxscroll;
    if (u->scroll < 0)
        u->scroll = 0;

    for (int r = 0; r < rows; r++) {
        int idx = u->scroll + r;
        if (idx >= u->nview)
            break;
        const proc_info_t *p = u->view[idx];
        int yy = top + r;
        int sel = (idx == u->sel_index);

        int base = sel ? (A_REVERSE | A_BOLD) : 0;
        int st_attr = 0, cpu_attr = 0, cmd_attr = 0;
        if (!sel) {
            switch (p->state) {
            case 'R': st_attr = CP(C_GREEN) | A_BOLD; break;
            case 'Z': st_attr = CP(C_RED) | A_BOLD; cmd_attr = CP(C_RED); break;
            case 'T': case 't': st_attr = CP(C_YELLOW) | A_BOLD; break;
            case 'D': st_attr = CP(C_MAGENTA) | A_BOLD; break;
            default: break;
            }
            if (p->cpu_pct >= 50)
                cpu_attr = CP(C_RED) | A_BOLD;
            else if (p->cpu_pct >= 10)
                cpu_attr = CP(C_YELLOW) | A_BOLD;
            if (p->kthread && !cmd_attr)
                cmd_attr = CP(C_BLUE);
        } else {
            attron(A_REVERSE);
            mvhline(yy, 0, ' ', COLS);
            attroff(A_REVERSE);
        }

        char pri[24], vbuf[16], rbuf[16], tbuf[24];
        if (p->priority <= -100)
            snprintf(pri, sizeof pri, "rt");
        else
            snprintf(pri, sizeof pri, "%ld", p->priority);
        format_bytes((double)p->vsize, vbuf, sizeof vbuf);
        format_bytes((double)p->rss_pages * (double)m->procs.page_size, rbuf, sizeof rbuf);
        format_cputime(p->utime + p->stime, m->procs.hz, tbuf, sizeof tbuf);

        int x = put(yy, 0, base, "%7d %-9.9s ", p->pid, p->user);
        x = put(yy, x, base | st_attr, "%c", p->state);
        x = put(yy, x, base, " %3s %3ld %3ld ", pri, p->nice, p->threads);
        if (virt)
            x = put(yy, x, base, "%6s ", vbuf);
        x = put(yy, x, base, "%6s ", rbuf);
        x = put(yy, x, base | cpu_attr, "%5.1f", p->cpu_pct);
        x = put(yy, x, base, " %5.1f %9s  ", p->mem_pct, tbuf);
        put(yy, x, base | cmd_attr, "%s", p->cmd);
    }
}

static void draw_message_line(const ui_t *u)
{
    int y = LINES - 2;
    const monitor_t *m = u->m;
    if (u->status[0]) {
        put(y, 0, CP(C_YELLOW) | A_BOLD, " %s", u->status);
    } else if (alert_any(&m->alerts)) {
        attron(CP(C_ALERT) | A_BOLD);
        mvhline(y, 0, ' ', COLS);
        attroff(CP(C_ALERT) | A_BOLD);
        put(y, 0, CP(C_ALERT) | A_BOLD, " ALERT: %s", m->alerts.message);
    } else {
        int desc = sort_desc[u->sort] ^ u->reverse;
        int x = put(y, 0, 0, " %d of %d processes | sort ", u->nview, m->procs.cur.count);
        x = put(y, x, A_BOLD, "%s %s", sort_names[u->sort], desc ? "(high->low)" : "(low->high)");
        if (u->filter[0])
            x = put(y, x, CP(C_YELLOW) | A_BOLD, " | filter \"%s\" (Esc clears)", u->filter);
        if (u->hide_kthreads)
            x = put(y, x, 0, " | kernel threads hidden");
        if (logger_is_open(&m->log))
            put(y, x, CP(C_GREEN), " | logging to %s (%ld rows)", m->log.path, m->log.rows);
    }
}

static void draw_keybar(void)
{
    /* keys in order of importance; less important ones are dropped when
     * the terminal is too narrow */
    static const struct { const char *key, *label; int prio; } keys[] = {
        { "h", "Help", 0 },  { "s", "Sort", 1 },   { "/", "Filter", 1 },
        { "Enter", "Info", 2 }, { "k", "Term", 1 }, { "K", "Kill", 1 },
        { "p", "Pause", 2 }, { "c", "Cont", 3 },   { "n", "Nice", 2 },
        { "l", "Log", 3 },   { "Spc", "Freeze", 4 }, { "q", "Quit", 0 },
    };
    int n = (int)(sizeof keys / sizeof keys[0]);
    int maxprio = 4;
    for (; maxprio > 0; maxprio--) {          /* find what fits */
        int width = 0;
        for (int i = 0; i < n; i++)
            if (keys[i].prio <= maxprio)
                width += (int)(strlen(keys[i].key) + strlen(keys[i].label)) + 3;
        if (width <= COLS)
            break;
    }
    int y = LINES - 1, x = 0;
    for (int i = 0; i < n; i++) {
        if (keys[i].prio > maxprio)
            continue;
        x = put(y, x, CP(C_KEY) | A_BOLD, " %s", keys[i].key);
        x = put(y, x, 0, " %s ", keys[i].label);
    }
}

/* ------------------------------------------------------------------ */
/* pop-up windows                                                      */
/* ------------------------------------------------------------------ */

static void draw_help(void)
{
    static const char *lines[] = {
        "SysMon - keyboard shortcuts",
        "",
        "  Up/Down PgUp/PgDn Home/End   move the selection",
        "  s  /  r                      next sort column / reverse order",
        "  P  M  T  N                   sort by CPU, memory, CPU time, PID",
        "  /                            filter by name, user or PID (Esc clears)",
        "  Enter or i                   details of the selected process",
        "  k                            SIGTERM - ask the process to stop",
        "  K                            SIGKILL - force kill (cannot be caught)",
        "  p  /  c                      SIGSTOP pause  /  SIGCONT continue",
        "  n                            change nice value (-20 high .. 19 low)",
        "  H                            hide / show kernel threads",
        "  l                            start / stop CSV logging",
        "  +  /  -                      slower / faster refresh",
        "  Space                        freeze the screen",
        "  q                            quit",
        "",
        "CPU bars:  green = user   red = kernel   yellow = irq/steal   cyan = iowait",
        "Mem bar:   coloured = used   yellow = cache the kernel can free",
        "States:    R run  S sleep  D disk wait  T stopped  Z zombie  I idle",
        "",
        "Press any key to close",
    };
    int n = (int)(sizeof lines / sizeof lines[0]);
    int h = n + 2, w = 80;
    if (w > COLS - 2) w = COLS - 2;
    if (h > LINES - 2) h = LINES - 2;
    if (w < 20 || h < 5)
        return;
    WINDOW *win = newwin(h, w, (LINES - h) / 2, (COLS - w) / 2);
    if (!win)
        return;
    werase(win);
    wattron(win, CP(C_CYAN) | A_BOLD);
    box(win, 0, 0);
    wattroff(win, CP(C_CYAN) | A_BOLD);
    for (int i = 0; i < n && i < h - 2; i++) {
        if (i == 0)
            wattron(win, A_BOLD);
        mvwaddnstr(win, i + 1, 2, lines[i], w - 4);
        if (i == 0)
            wattroff(win, A_BOLD);
    }
    wnoutrefresh(win);
    delwin(win);
}

static void draw_details(const ui_t *u)
{
    const proc_details_t *d = &u->det;
    int h = 18, w = 96;
    if (w > COLS - 2) w = COLS - 2;
    if (h > LINES - 2) h = LINES - 2;
    if (w < 30 || h < 6)
        return;
    WINDOW *win = newwin(h, w, (LINES - h) / 2, (COLS - w) / 2);
    if (!win)
        return;
    werase(win);
    wattron(win, CP(C_CYAN) | A_BOLD);
    box(win, 0, 0);
    wattroff(win, CP(C_CYAN) | A_BOLD);

    int r = 1, iw = w - 4;
    char a[16], b[16], c[16], e[16], t[32];
#define WL(attr, ...) do { char _l[600]; snprintf(_l, sizeof _l, __VA_ARGS__); \
        wattron(win, attr); mvwaddnstr(win, r++, 2, _l, iw); wattroff(win, attr); } while (0)

    if (!d->ok) {
        WL(A_BOLD, "Process %d no longer exists.", u->sel_pid);
    } else {
        long hz = u->m->procs.hz;
        WL(A_BOLD, "Process %d - %s", d->pid, d->name);
        WL(0, "Command    : %s", d->cmd);
        WL(0, "State      : %-28s Parent PID: %d", d->state, d->ppid);
        WL(0, "User       : %s (uid %u)", d->user, d->uid);
        WL(0, "Scheduling : %s, priority %ld, nice %ld, last ran on CPU %d",
           d->policy, d->priority, d->nice, d->processor);
        format_uptime(d->start_ago, t, sizeof t);
        WL(0, "CPU time   : user %.2fs  kernel %.2fs   started %s ago",
           (double)d->utime / (double)hz, (double)d->stime / (double)hz, t);
        WL(0, "Threads    : %ld", d->threads);
        format_bytes((double)d->vm_size * 1024, a, sizeof a);
        format_bytes((double)d->vm_rss * 1024, b, sizeof b);
        format_bytes((double)d->vm_peak * 1024, c, sizeof c);
        format_bytes((double)d->vm_swap * 1024, e, sizeof e);
        WL(0, "Memory     : virtual %s   resident (RAM) %s   peak virtual %s   swapped %s", a, b, c, e);
        format_bytes((double)d->vm_data * 1024, a, sizeof a);
        format_bytes((double)d->vm_stk * 1024, b, sizeof b);
        WL(0, "             data+heap %s   stack %s", a, b);
        WL(0, "Context sw : %llu voluntary (waited for I/O / sleep), %llu involuntary (preempted)",
           d->vol_ctxt, d->invol_ctxt);
        if (d->fd_count >= 0)
            WL(0, "Open files : %d file descriptors", d->fd_count);
        else
            WL(0, "Open files : (permission denied - run with sudo)");
        WL(0, "Executable : %s", d->exe);
        WL(0, "Work dir   : %s", d->cwd);
    }
    r = h - 2;
    WL(CP(C_CYAN), "k term  K kill  p pause  c continue  n nice  Up/Down other process  Esc close");
#undef WL
    wnoutrefresh(win);
    delwin(win);
}

static void draw(ui_t *u)
{
    erase();
    if (LINES < 16 || COLS < 60) {
        put(0, 0, A_BOLD, "Terminal too small (%dx%d). Need at least 60x16.", COLS, LINES);
        put(1, 0, 0, "Make the window bigger or press q to quit.");
        refresh();
        return;
    }
    draw_title(u);

    int top = 1;
    int used;
    /* rows left for the panels so the process table keeps 6-8 rows */
    int avail = LINES - 4 - (COLS >= 100 ? 6 : 8);
    if (COLS >= 100) {                          /* two columns */
        int lw = (COLS - 1) / 2;
        int rw = COLS - lw - 1;
        int l = draw_cpu_panel(u, top, 0, lw, LINES < 30);
        int r = draw_res_panel(u, top, lw + 1, rw, avail > 4 ? avail : 4);
        used = l > r ? l : r;
    } else {                                    /* one column */
        used = draw_cpu_panel(u, top, 0, COLS, LINES < 40);
        int left = avail - used;
        used += draw_res_panel(u, top + used, 0, COLS, left > 3 ? left : 3);
    }
    draw_table(u, top + used);
    draw_message_line(u);
    draw_keybar();

    wnoutrefresh(stdscr);
    if (u->show_help)
        draw_help();
    else if (u->show_details)
        draw_details(u);
    doupdate();
}

/* ------------------------------------------------------------------ */
/* input                                                               */
/* ------------------------------------------------------------------ */

/* one-line editor on the message line. Returns 1 = Enter, 0 = Esc */
static int prompt_line(const char *prompt, char *out, size_t n)
{
    size_t len = strlen(out);
    int ok = 0;
    curs_set(1);
    timeout(-1);
    for (;;) {
        int y = LINES - 2;
        move(y, 0);
        clrtoeol();
        int x = put(y, 0, CP(C_YELLOW) | A_BOLD, " %s", prompt);
        put(y, x, A_BOLD, "%s", out);
        refresh();
        int ch = getch();
        if (ch == '\n' || ch == '\r' || ch == KEY_ENTER) { ok = 1; break; }
        if (ch == 27) break;
        if (ch == KEY_BACKSPACE || ch == 127 || ch == 8) {
            if (len)
                out[--len] = '\0';
        } else if (ch >= 32 && ch < 127 && len + 1 < n) {
            out[len++] = (char)ch;
            out[len] = '\0';
        }
        if (g_quit)
            break;
    }
    curs_set(0);
    timeout(100);
    return ok;
}

static int confirm(const char *question)
{
    int y = LINES - 2;
    move(y, 0);
    clrtoeol();
    attron(CP(C_ALERT) | A_BOLD);
    mvhline(y, 0, ' ', COLS);
    attroff(CP(C_ALERT) | A_BOLD);
    put(y, 0, CP(C_ALERT) | A_BOLD, " %s [y/N] ", question);
    refresh();
    timeout(-1);
    int ch = getch();
    timeout(100);
    return ch == 'y' || ch == 'Y';
}

static void do_signal(ui_t *u, int sig, int ask)
{
    const proc_info_t *p = selected(u);
    if (!p)
        return;
    int pid = p->pid;
    char comm[64];
    str_copy(comm, sizeof comm, p->comm);
    if (ask) {
        char q[160];
        snprintf(q, sizeof q, "Send %s to PID %d (%s)?", signal_label(sig), pid, comm);
        if (!confirm(q)) {
            set_status(u, "Cancelled");
            return;
        }
    }
    char msg[256];
    proc_send_signal(pid, sig, msg, sizeof msg);
    set_status(u, "%s", msg);
}

static void do_renice(ui_t *u)
{
    const proc_info_t *p = selected(u);
    if (!p)
        return;
    int pid = p->pid;
    char prompt[128], val[16] = "";
    snprintf(prompt, sizeof prompt, "New nice for PID %d %s (now %ld, -20..19): ",
             pid, p->comm, p->nice);
    if (!prompt_line(prompt, val, sizeof val) || val[0] == '\0') {
        set_status(u, "Cancelled");
        return;
    }
    char *end;
    long nv = strtol(val, &end, 10);
    if (*end != '\0') {
        set_status(u, "\"%s\" is not a number", val);
        return;
    }
    char msg[256];
    proc_set_nice(pid, (int)nv, msg, sizeof msg);
    set_status(u, "%s", msg);
}

static void toggle_log(ui_t *u)
{
    monitor_t *m = u->m;
    if (logger_is_open(&m->log)) {
        long rows = m->log.rows;
        logger_close(&m->log);
        set_status(u, "Logging stopped - %ld rows written to %s", rows, m->log.path);
    } else {
        char err[256];
        if (logger_open(&m->log, m->log_path, err, sizeof err) == 0)
            set_status(u, "Logging every sample to %s", m->log_path);
        else
            set_status(u, "%s", err);
    }
}

static void change_delay(ui_t *u, int dir)
{
    static const double steps[] = { 0.5, 1, 2, 3, 5, 10 };
    int n = (int)(sizeof steps / sizeof steps[0]);
    int i = 0;
    while (i < n - 1 && steps[i] < u->m->delay - 1e-9)
        i++;
    i += dir;
    if (i < 0) i = 0;
    if (i >= n) i = n - 1;
    u->m->delay = steps[i];
    set_status(u, "Refreshing every %.1f s", u->m->delay);
}

static void move_sel(ui_t *u, int delta)
{
    if (u->nview == 0)
        return;
    u->sel_index += delta;
    if (u->sel_index < 0)
        u->sel_index = 0;
    if (u->sel_index >= u->nview)
        u->sel_index = u->nview - 1;
    u->sel_pid = u->view[u->sel_index]->pid;
}

static void refresh_details(ui_t *u)
{
    if (proc_read_details(u->sel_pid, u->m->procs.hz, &u->det) < 0)
        u->det.ok = 0;
}

/* returns 1 to quit */
static int handle_key(ui_t *u, int ch)
{
    if (u->show_help) {                 /* any key closes help */
        u->show_help = 0;
        return 0;
    }
    if (u->show_details) {
        switch (ch) {
        case 27: case 'q': case 'i': case '\n': case '\r': case KEY_ENTER:
            u->show_details = 0;
            return 0;
        case KEY_UP:   move_sel(u, -1); refresh_details(u); return 0;
        case KEY_DOWN: move_sel(u, 1);  refresh_details(u); return 0;
        default: break;                 /* k K p c n fall through below */
        }
    }

    int rebuild = 0;
    int page = u->table_rows > 1 ? u->table_rows - 1 : 1;
    switch (ch) {
    case 'q': case 'Q': case KEY_F(10):
        return 1;
    case KEY_UP:    move_sel(u, -1); break;
    case KEY_DOWN:  move_sel(u, 1); break;
    case KEY_PPAGE: move_sel(u, -page); break;
    case KEY_NPAGE: move_sel(u, page); break;
    case KEY_HOME:  move_sel(u, -u->nview); break;
    case KEY_END:   move_sel(u, u->nview); break;

    case 's': u->sort = (sort_key_t)((u->sort + 1) % SORT_COUNT); u->reverse = 0; rebuild = 1; break;
    case 'r': u->reverse ^= 1; rebuild = 1; break;
    case 'P': u->sort = SORT_CPU;  u->reverse = 0; rebuild = 1; break;
    case 'M': u->sort = SORT_MEM;  u->reverse = 0; rebuild = 1; break;
    case 'T': u->sort = SORT_TIME; u->reverse = 0; rebuild = 1; break;
    case 'N': u->sort = SORT_PID;  u->reverse = 0; rebuild = 1; break;
    case 'H':
        u->hide_kthreads ^= 1;
        set_status(u, u->hide_kthreads ? "Kernel threads hidden" : "Kernel threads shown");
        rebuild = 1;
        break;

    case '/': {
        char f[64];
        str_copy(f, sizeof f, u->filter);
        if (prompt_line("Filter (name, user or PID): ", f, sizeof f))
            str_copy(u->filter, sizeof u->filter, f);
        u->sel_index = 0;
        u->sel_pid = -1;
        rebuild = 1;
        break;
    }
    case 27:
        if (u->filter[0]) {
            u->filter[0] = '\0';
            rebuild = 1;
        }
        break;

    case '\n': case '\r': case KEY_ENTER: case 'i':
        if (selected(u)) {
            u->show_details = 1;
            refresh_details(u);
        }
        break;

    case 'k': do_signal(u, SIGTERM, 1); break;
    case 'K': do_signal(u, SIGKILL, 1); break;
    case 'p': do_signal(u, SIGSTOP, 0); break;
    case 'c': do_signal(u, SIGCONT, 0); break;
    case 'n': do_renice(u); break;

    case 'l': toggle_log(u); break;
    case '+': case '=': change_delay(u, 1); break;
    case '-': case '_': change_delay(u, -1); break;
    case ' ':
        u->frozen ^= 1;
        set_status(u, u->frozen ? "Display frozen - press Space to continue" : "Live again");
        break;
    case 'h': case '?': case KEY_F(1):
        u->show_help = 1;
        break;
    default:
        break;
    }
    if (rebuild)
        build_view(u);
    return 0;
}

/* ------------------------------------------------------------------ */
/* main loop                                                           */
/* ------------------------------------------------------------------ */

int ui_run(monitor_t *m)
{
    /* Ctrl+C / kill: leave the loop cleanly so the terminal is restored */
    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_handler = on_signal;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);
    sigaction(SIGHUP, &sa, NULL);

    initscr();
    cbreak();
    noecho();
    keypad(stdscr, TRUE);
    curs_set(0);
    set_escdelay(25);
    timeout(100);               /* getch() waits at most 100 ms */
    init_colors();

    ui_t u;
    memset(&u, 0, sizeof u);
    u.m = m;
    u.sort = SORT_CPU;
    u.sel_pid = -1;
    build_view(&u);

    int dirty = 1;
    while (!g_quit) {
        double t = now_seconds();
        if (!u.frozen && t - m->last_sample >= m->delay) {
            monitor_sample(m);
            build_view(&u);
            if (u.show_details)
                refresh_details(&u);
            if (m->alerts.just_fired)
                beep();
            dirty = 1;
        }
        if (u.status[0] && t > u.status_until) {
            u.status[0] = '\0';
            dirty = 1;
        }
        if (dirty) {
            draw(&u);
            dirty = 0;
        }
        int ch = getch();
        if (ch == ERR)
            continue;
        dirty = 1;
        if (handle_key(&u, ch))
            break;
    }

    endwin();
    free(u.view);
    return 0;
}
