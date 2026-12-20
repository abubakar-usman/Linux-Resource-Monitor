/*
 * disk.h - file system space and disk I/O speed
 *
 * Space:  /proc/mounts lists what is mounted where; the statvfs() system
 *         call then asks the file system how many blocks are used/free.
 * Speed:  /proc/diskstats keeps, per block device, the number of 512-byte
 *         sectors read and written since boot and the milliseconds the
 *         device was busy. Two readings -> bytes per second and busy %.
 */
#ifndef DISK_H
#define DISK_H

#define DISK_MAX_FS  12
#define DISK_MAX_DEV 16

typedef struct {
    char device[128];
    char mount[128];
    char fstype[32];
    unsigned long long total, used, avail;     /* bytes */
    double used_pct;                           /* like df's Use% */
} fs_info_t;

typedef struct {
    char name[32];                             /* sda, vda, nvme0n1 ... */
    unsigned long long rd_sectors, wr_sectors, io_ms;
    double rd_rate, wr_rate;                   /* bytes per second */
    double busy_pct;                           /* % of time doing I/O */
} disk_dev_t;

typedef struct {
    fs_info_t  fs[DISK_MAX_FS];
    int        nfs;
    disk_dev_t dev[DISK_MAX_DEV];
    int        ndev;
    double     rd_rate, wr_rate;               /* totals over real disks */
    double     max_used_pct;                   /* fullest file system */
    char       max_used_mount[128];
} disk_state_t;

int  disk_update(disk_state_t *d, double dt);
void disk_free(void);

#endif
