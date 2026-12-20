#include "disk.h"
#include "util.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/statvfs.h>
#include <unistd.h>

static char  *g_mounts;
static size_t g_mcap;
static char  *g_stats;
static size_t g_scap;

/* /proc/mounts writes a space in a path as "\040" - decode it */
static void unescape_octal(char *s)
{
    char *r = s, *w = s;
    while (*r) {
        if (r[0] == '\\' && r[1] >= '0' && r[1] <= '7' && r[2] >= '0' &&
            r[2] <= '7' && r[3] >= '0' && r[3] <= '7') {
            *w++ = (char)((r[1] - '0') * 64 + (r[2] - '0') * 8 + (r[3] - '0'));
            r += 4;
        } else {
            *w++ = *r++;
        }
    }
    *w = '\0';
}

/* Only real storage: skip proc, sysfs, tmpfs, snap loop images ... */
static int want_fs(const char *dev, const char *mnt, const char *type)
{
    if (strncmp(dev, "/dev/", 5) != 0)
        return 0;
    if (strncmp(dev, "/dev/loop", 9) == 0)
        return 0;
    if (strncmp(dev, "/dev/sr", 7) == 0)      /* CD/DVD drive */
        return 0;
    /* read-only images (snaps, installer ISOs) are always "100% full" */
    if (strcmp(type, "squashfs") == 0 || strcmp(type, "iso9660") == 0 ||
        strcmp(type, "udf") == 0)
        return 0;
    if (strncmp(mnt, "/snap", 5) == 0)
        return 0;
    return 1;
}

static void add_fs(disk_state_t *d, const char *dev, const char *mnt,
                   const char *type)
{
    if (d->nfs >= DISK_MAX_FS)
        return;
    for (int i = 0; i < d->nfs; i++)          /* same device mounted twice */
        if (strcmp(d->fs[i].device, dev) == 0)
            return;

    struct statvfs v;
    if (statvfs(mnt, &v) != 0 || v.f_blocks == 0)   /* system call */
        return;

    fs_info_t *f = &d->fs[d->nfs];
    str_copy(f->device, sizeof f->device, dev);
    str_copy(f->mount, sizeof f->mount, mnt);
    str_copy(f->fstype, sizeof f->fstype, type);

    unsigned long long bs = v.f_frsize ? v.f_frsize : v.f_bsize;
    unsigned long long freeb = (unsigned long long)v.f_bfree * bs;
    f->total = (unsigned long long)v.f_blocks * bs;
    f->avail = (unsigned long long)v.f_bavail * bs;   /* free for normal users */
    f->used  = f->total - freeb;
    unsigned long long denom = f->used + f->avail;     /* df ignores root reserve */
    f->used_pct = denom ? 100.0 * (double)f->used / (double)denom : 0.0;
    d->nfs++;
}

static void update_fs(disk_state_t *d)
{
    d->nfs = 0;
    if (read_file_grow("/proc/mounts", &g_mounts, &g_mcap) >= 0) {
        char *save = NULL;
        for (char *line = strtok_r(g_mounts, "\n", &save); line;
             line = strtok_r(NULL, "\n", &save)) {
            char dev[256], mnt[256], type[64];
            if (sscanf(line, "%255s %255s %63s", dev, mnt, type) != 3)
                continue;
            unescape_octal(dev);
            unescape_octal(mnt);
            if (want_fs(dev, mnt, type))
                add_fs(d, dev, mnt, type);
        }
    }
    if (d->nfs == 0)                 /* containers: at least show "/" */
        add_fs(d, "rootfs", "/", "-");

    d->max_used_pct = 0;
    d->max_used_mount[0] = '\0';
    for (int i = 0; i < d->nfs; i++) {
        if (d->fs[i].used_pct > d->max_used_pct) {
            d->max_used_pct = d->fs[i].used_pct;
            str_copy(d->max_used_mount, sizeof d->max_used_mount, d->fs[i].mount);
        }
    }
}

static void update_io(disk_state_t *d, double dt)
{
    disk_dev_t old[DISK_MAX_DEV];
    int nold = d->ndev;
    memcpy(old, d->dev, sizeof old);

    d->ndev = 0;
    d->rd_rate = d->wr_rate = 0;
    if (read_file_grow("/proc/diskstats", &g_stats, &g_scap) < 0)
        return;

    char *save = NULL;
    for (char *line = strtok_r(g_stats, "\n", &save); line;
         line = strtok_r(NULL, "\n", &save)) {
        unsigned maj, mnr;
        char name[64];
        unsigned long long v[10];
        /* major minor name reads rd_merged rd_sectors rd_ms
         *                  writes wr_merged wr_sectors wr_ms in_flight io_ms */
        int n = sscanf(line, "%u %u %63s %llu %llu %llu %llu %llu %llu %llu %llu %llu %llu",
                       &maj, &mnr, name, &v[0], &v[1], &v[2], &v[3], &v[4],
                       &v[5], &v[6], &v[7], &v[8], &v[9]);
        if (n < 13)
            continue;
        if (!strncmp(name, "loop", 4) || !strncmp(name, "ram", 3) ||
            !strncmp(name, "fd", 2) || !strncmp(name, "sr", 2))
            continue;

        /* whole disks have an entry in /sys/block, partitions do not */
        char path[128];
        snprintf(path, sizeof path, "/sys/block/%s", name);
        if (access(path, F_OK) != 0)
            continue;
        if (d->ndev >= DISK_MAX_DEV)
            break;

        disk_dev_t *e = &d->dev[d->ndev++];
        memset(e, 0, sizeof *e);
        str_copy(e->name, sizeof e->name, name);
        e->rd_sectors = v[2];
        e->wr_sectors = v[6];
        e->io_ms      = v[9];

        for (int i = 0; i < nold && dt > 0; i++) {
            if (strcmp(old[i].name, e->name) != 0)
                continue;
            /* a sector in /proc/diskstats is always 512 bytes */
            e->rd_rate  = (double)counter_delta(e->rd_sectors, old[i].rd_sectors) * 512.0 / dt;
            e->wr_rate  = (double)counter_delta(e->wr_sectors, old[i].wr_sectors) * 512.0 / dt;
            e->busy_pct = (double)counter_delta(e->io_ms, old[i].io_ms) / (dt * 1000.0) * 100.0;
            if (e->busy_pct > 100.0)
                e->busy_pct = 100.0;
            break;
        }
        /* LVM (dm-*) and RAID (md*) sit on top of real disks: don't count twice */
        if (strncmp(name, "dm-", 3) != 0 && strncmp(name, "md", 2) != 0) {
            d->rd_rate += e->rd_rate;
            d->wr_rate += e->wr_rate;
        }
    }
}

int disk_update(disk_state_t *d, double dt)
{
    update_fs(d);
    update_io(d, dt);
    return 0;
}

void disk_free(void)
{
    free(g_mounts);
    free(g_stats);
    g_mounts = g_stats = NULL;
    g_mcap = g_scap = 0;
}
