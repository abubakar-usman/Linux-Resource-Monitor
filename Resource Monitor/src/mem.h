/*
 * mem.h - memory usage from /proc/meminfo (all values in kB)
 *
 * "Used" is MemTotal - MemAvailable. MemAvailable is the kernel's own
 * estimate of how much memory can be given to new programs without swapping,
 * counting page cache that can be dropped. This is the same definition the
 * modern `free` command uses.
 */
#ifndef MEM_H
#define MEM_H

typedef struct {
    unsigned long long total, free, available, buffers, cached,
                       sreclaimable, shmem, swap_total, swap_free;
    unsigned long long used;        /* total - available          */
    unsigned long long buff_cache;  /* buffers + cached + slab    */
    unsigned long long swap_used;
    double used_pct;                /* used / total               */
    double cache_pct;               /* reclaimable cache / total  */
    double swap_pct;
} mem_info_t;

int mem_update(mem_info_t *m);

#endif
