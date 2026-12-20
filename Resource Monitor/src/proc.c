#include "proc.h"
#include "util.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <pwd.h>
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* ---------- uid -> user name, cached (getpwuid reads /etc/passwd) ---------- */
#define UCACHE_MAX 128
static struct { unsigned int uid; char name[32]; } g_ucache[UCACHE_MAX];
static int g_ucount;

static void uid_to_name(unsigned int uid, char *out, size_t n)
{
    for (int i = 0; i < g_ucount; i++) {
        if (g_ucache[i].uid == uid) {
            str_copy(out, n, g_ucache[i].name);
            return;
        }
    }
    char name[32];
    struct passwd *pw = (uid == (unsigned int)-1) ? NULL : getpwuid(uid);
    if (pw)
        str_copy(name, sizeof name, pw->pw_name);
    else if (uid == (unsigned int)-1)
        str_copy(name, sizeof name, "?");
    else
        snprintf(name, sizeof name, "%u", uid);
    if (g_ucount < UCACHE_MAX) {
        g_ucache[g_ucount].uid = uid;
        str_copy(g_ucache[g_ucount].name, sizeof g_ucache[0].name, name);
        g_ucount++;
    }
    str_copy(out, n, name);
}

/* ---------- parsing ---------- */

/*
 * /proc/<pid>/stat example:
 *   1234 (bash) S 1200 1234 1234 34816 ...
 * The name is inside ( ) and may itself contain spaces or ')', so we look
 * for the LAST ')' and parse the numbered fields after it.
 */
static int parse_stat(const char *buf, proc_info_t *p)
{
    const char *open = strchr(buf, '(');
    const char *close = strrchr(buf, ')');
    if (!open || !close || close < open)
        return -1;

    size_t len = (size_t)(close - open - 1);
    if (len >= sizeof p->comm)
        len = sizeof p->comm - 1;
    memcpy(p->comm, open + 1, len);
    p->comm[len] = '\0';

    /* field numbers follow `man 5 proc` */
    int n = sscanf(close + 1,
        " %c %d"                     /*  3 state   4 ppid                     */
        " %*s %*s %*s %*s"           /*  5 pgrp    6 session 7 tty   8 tpgid  */
        " %u"                        /*  9 flags                              */
        " %*s %*s %*s %*s"           /* 10-13 page fault counters             */
        " %llu %llu"                 /* 14 utime  15 stime                    */
        " %*s %*s"                   /* 16 cutime 17 cstime                   */
        " %ld %ld %ld"               /* 18 priority 19 nice 20 num_threads    */
        " %*s"                       /* 21 itrealvalue                        */
        " %llu %llu %ld"             /* 22 starttime 23 vsize 24 rss          */
        " %*s %*s %*s %*s %*s %*s %*s" /* 25-31                               */
        " %*s %*s %*s %*s %*s %*s %*s" /* 32-38                               */
        " %d",                       /* 39 processor                          */
        &p->state, &p->ppid, &p->flags, &p->utime, &p->stime,
        &p->priority, &p->nice, &p->threads,
        &p->starttime, &p->vsize, &p->rss_pages, &p->processor);
    return n >= 11 ? 0 : -1;
}

static unsigned int read_uid(int pid)
{
    char path[64], buf[4096];
    snprintf(path, sizeof path, "/proc/%d/status", pid);
    if (read_file(path, buf, sizeof buf) <= 0)
        return (unsigned int)-1;
    const char *u = strstr(buf, "\nUid:");
    unsigned int uid;
    if (!u || sscanf(u + 5, "%u", &uid) != 1)
        return (unsigned int)-1;
    return uid;
}

/* cmdline is argv[] joined with '\0' - turn it into one printable line */
static void cmdline_to_string(const char *src, ssize_t n, char *out, size_t size)
{
    size_t j = 0;
    for (ssize_t i = 0; i < n && j + 1 < size; i++) {
        unsigned char c = (unsigned char)src[i];
        out[j++] = (c == '\0' || c < 32 || c == 127) ? ' ' : (char)c;
    }
    while (j > 0 && out[j - 1] == ' ')
        j--;
    out[j] = '\0';
}

static void read_cmd(int pid, proc_info_t *p)
{
    char path[64], buf[4096];
    snprintf(path, sizeof path, "/proc/%d/cmdline", pid);
    ssize_t n = read_file(path, buf, sizeof buf);
    p->cmd[0] = '\0';
    if (n > 0)
        cmdline_to_string(buf, n, p->cmd, sizeof p->cmd);
    if (p->cmd[0] == '\0')               /* kernel threads have no cmdline */
        snprintf(p->cmd, sizeof p->cmd, "[%s]", p->comm);
}

/* ---------- list helpers ---------- */

static int list_push(proc_list_t *l, const proc_info_t *p)
{
    if (l->count == l->cap) {
        int ncap = l->cap ? l->cap * 2 : 512;
        proc_info_t *ni = realloc(l->items, (size_t)ncap * sizeof *ni);
        if (!ni)
            return -1;
        l->items = ni;
        l->cap = ncap;
    }
    l->items[l->count++] = *p;
    return 0;
}

static int cmp_pid(const void *a, const void *b)
{
    const proc_info_t *x = a, *y = b;
    return (x->pid > y->pid) - (x->pid < y->pid);
}

static const proc_info_t *list_find(const proc_list_t *l, int pid)
{
    proc_info_t key;
    key.pid = pid;
    if (l->count == 0)
        return NULL;
    return bsearch(&key, l->items, (size_t)l->count, sizeof key, cmp_pid);
}

/* ---------- public ---------- */

int proc_init(proc_state_t *s)
{
    memset(s, 0, sizeof *s);
    s->hz = sysconf(_SC_CLK_TCK);           /* usually 100 */
    if (s->hz <= 0)
        s->hz = 100;
    s->page_size = sysconf(_SC_PAGESIZE);   /* usually 4096 */
    if (s->page_size <= 0)
        s->page_size = 4096;
    s->ncpu = (int)sysconf(_SC_NPROCESSORS_ONLN);
    if (s->ncpu < 1)
        s->ncpu = 1;
    return 0;
}

int proc_update(proc_state_t *s, unsigned long long mem_total_kb)
{
    double t = now_seconds();
    double dt = s->have_prev ? t - s->last_time : 0.0;

    /* the old "current" list becomes "previous"; reuse the other buffer */
    proc_list_t tmp = s->prev;
    s->prev = s->cur;
    s->cur = tmp;
    s->cur.count = 0;

    s->n_running = s->n_sleeping = s->n_disk = 0;
    s->n_stopped = s->n_zombie = s->n_kthreads = 0;
    s->n_threads = 0;

    DIR *dir = opendir("/proc");
    if (!dir)
        return -1;

    struct dirent *e;
    char path[64], buf[2048];
    while ((e = readdir(dir)) != NULL) {
        if (!isdigit((unsigned char)e->d_name[0]))
            continue;                      /* not a process directory */
        int pid = atoi(e->d_name);

        snprintf(path, sizeof path, "/proc/%d/stat", pid);
        if (read_file(path, buf, sizeof buf) <= 0)
            continue;                      /* process exited meanwhile */

        proc_info_t p;
        memset(&p, 0, sizeof p);
        p.pid = pid;
        p.processor = -1;
        if (parse_stat(buf, &p) < 0)
            continue;
        p.kthread = (p.flags & PF_KTHREAD) != 0;

        unsigned long long ticks = p.utime + p.stime;
        const proc_info_t *old = list_find(&s->prev, pid);

        /* Same PID *and* same start time = same process (PIDs get reused) */
        if (old && old->starttime == p.starttime) {
            p.uid = old->uid;
            str_copy(p.user, sizeof p.user, old->user);
            if (strcmp(old->comm, p.comm) == 0)
                str_copy(p.cmd, sizeof p.cmd, old->cmd);
            else
                read_cmd(pid, &p);         /* it called exec(): new program */
            if (dt > 0)
                p.cpu_pct = (double)counter_delta(ticks, old->utime + old->stime) *
                            100.0 / (dt * (double)s->hz);
        } else {
            p.uid = read_uid(pid);
            uid_to_name(p.uid, p.user, sizeof p.user);
            read_cmd(pid, &p);
            if (dt > 0 && s->have_prev)    /* born during this interval */
                p.cpu_pct = (double)ticks * 100.0 / (dt * (double)s->hz);
        }
        double cap = 100.0 * (double)s->ncpu;
        if (p.cpu_pct > cap)
            p.cpu_pct = cap;

        if (p.state == 'Z')
            snprintf(p.cmd, sizeof p.cmd, "[%s] <defunct>", p.comm);

        if (mem_total_kb)
            p.mem_pct = (double)p.rss_pages * (double)s->page_size / 1024.0 /
                        (double)mem_total_kb * 100.0;

        switch (p.state) {
        case 'R': s->n_running++; break;
        case 'D': s->n_disk++; break;
        case 'Z': s->n_zombie++; break;
        case 'T': case 't': s->n_stopped++; break;
        default:  s->n_sleeping++; break;      /* S, I (idle kernel thread) */
        }
        if (p.kthread)
            s->n_kthreads++;
        s->n_threads += p.threads;

        if (list_push(&s->cur, &p) < 0)
            break;
    }
    closedir(dir);

    qsort(s->cur.items, (size_t)s->cur.count, sizeof(proc_info_t), cmp_pid);
    s->last_time = t;
    s->have_prev = 1;
    return 0;
}

const proc_info_t *proc_find(const proc_state_t *s, int pid)
{
    return list_find(&s->cur, pid);
}

const char *proc_state_name(char st)
{
    switch (st) {
    case 'R': return "running";
    case 'S': return "sleeping";
    case 'D': return "disk sleep (uninterruptible)";
    case 'Z': return "zombie";
    case 'T': return "stopped";
    case 't': return "tracing stop";
    case 'I': return "idle (kernel thread)";
    case 'X': return "dead";
    default:  return "unknown";
    }
}

static const char *policy_name(int p)
{
    switch (p) {
    case SCHED_OTHER: return "SCHED_OTHER (normal)";
    case SCHED_FIFO:  return "SCHED_FIFO (real-time)";
    case SCHED_RR:    return "SCHED_RR (real-time)";
#ifdef SCHED_BATCH
    case SCHED_BATCH: return "SCHED_BATCH";
#endif
#ifdef SCHED_IDLE
    case SCHED_IDLE:  return "SCHED_IDLE";
#endif
    case 6:           return "SCHED_DEADLINE";
    default:          return "unknown";
    }
}

int proc_read_details(int pid, long hz, proc_details_t *d)
{
    memset(d, 0, sizeof *d);
    d->pid = pid;
    d->fd_count = -1;
    if (hz <= 0)
        hz = 100;

    char path[64], buf[4096];
    snprintf(path, sizeof path, "/proc/%d/stat", pid);
    if (read_file(path, buf, sizeof buf) <= 0)
        return -1;
    proc_info_t p;
    memset(&p, 0, sizeof p);
    p.processor = -1;
    if (parse_stat(buf, &p) < 0)
        return -1;

    str_copy(d->name, sizeof d->name, p.comm);
    d->ppid = p.ppid;
    d->threads = p.threads;
    d->nice = p.nice;
    d->priority = p.priority;
    d->processor = p.processor;
    d->utime = p.utime;
    d->stime = p.stime;

    double up = 0;
    char ubuf[128];
    if (read_file("/proc/uptime", ubuf, sizeof ubuf) > 0)
        sscanf(ubuf, "%lf", &up);
    d->start_ago = up - (double)p.starttime / (double)hz;
    if (d->start_ago < 0)
        d->start_ago = 0;

    /* /proc/<pid>/status: "Key:\tvalue" lines */
    snprintf(path, sizeof path, "/proc/%d/status", pid);
    d->uid = (unsigned int)-1;
    if (read_file(path, buf, sizeof buf) > 0) {
        char *save = NULL;
        for (char *line = strtok_r(buf, "\n", &save); line;
             line = strtok_r(NULL, "\n", &save)) {
            char *colon = strchr(line, ':');
            if (!colon)
                continue;
            *colon = '\0';
            char *val = colon + 1;
            while (*val == ' ' || *val == '\t')
                val++;
            unsigned long long num = strtoull(val, NULL, 10);
            if      (!strcmp(line, "State"))   str_copy(d->state, sizeof d->state, val);
            else if (!strcmp(line, "Uid"))     d->uid = (unsigned int)num;
            else if (!strcmp(line, "VmPeak"))  d->vm_peak = num;
            else if (!strcmp(line, "VmSize"))  d->vm_size = num;
            else if (!strcmp(line, "VmRSS"))   d->vm_rss = num;
            else if (!strcmp(line, "VmSwap"))  d->vm_swap = num;
            else if (!strcmp(line, "VmData"))  d->vm_data = num;
            else if (!strcmp(line, "VmStk"))   d->vm_stk = num;
            else if (!strcmp(line, "voluntary_ctxt_switches"))    d->vol_ctxt = num;
            else if (!strcmp(line, "nonvoluntary_ctxt_switches")) d->invol_ctxt = num;
        }
    }
    if (d->state[0] == '\0')
        snprintf(d->state, sizeof d->state, "%c (%s)", p.state, proc_state_name(p.state));
    uid_to_name(d->uid, d->user, sizeof d->user);

    snprintf(path, sizeof path, "/proc/%d/cmdline", pid);
    ssize_t n = read_file(path, buf, sizeof buf);
    if (n > 0)
        cmdline_to_string(buf, n, d->cmd, sizeof d->cmd);
    if (d->cmd[0] == '\0')
        snprintf(d->cmd, sizeof d->cmd, "[%s]", d->name);

    /* readlink(): /proc/<pid>/exe and /cwd are symbolic links */
    snprintf(path, sizeof path, "/proc/%d/exe", pid);
    ssize_t l = readlink(path, d->exe, sizeof d->exe - 1);
    if (l >= 0)
        d->exe[l] = '\0';
    else
        snprintf(d->exe, sizeof d->exe, "(%s)", strerror(errno));

    snprintf(path, sizeof path, "/proc/%d/cwd", pid);
    l = readlink(path, d->cwd, sizeof d->cwd - 1);
    if (l >= 0)
        d->cwd[l] = '\0';
    else
        snprintf(d->cwd, sizeof d->cwd, "(%s)", strerror(errno));

    /* every entry in /proc/<pid>/fd is one open file descriptor */
    snprintf(path, sizeof path, "/proc/%d/fd", pid);
    DIR *fd = opendir(path);
    if (fd) {
        struct dirent *e;
        int cnt = 0;
        while ((e = readdir(fd)) != NULL)
            if (e->d_name[0] != '.')
                cnt++;
        closedir(fd);
        d->fd_count = cnt;
    }

    int pol = sched_getscheduler(pid);            /* system call */
    str_copy(d->policy, sizeof d->policy, pol >= 0 ? policy_name(pol) : "?");

    d->ok = 1;
    return 0;
}

void proc_free(proc_state_t *s)
{
    free(s->cur.items);
    free(s->prev.items);
    memset(&s->cur, 0, sizeof s->cur);
    memset(&s->prev, 0, sizeof s->prev);
}
