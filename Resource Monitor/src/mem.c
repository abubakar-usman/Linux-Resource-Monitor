#include "mem.h"
#include "util.h"

#include <stdio.h>
#include <string.h>

int mem_update(mem_info_t *m)
{
    char buf[8192];
    if (read_file("/proc/meminfo", buf, sizeof buf) < 0)
        return -1;

    memset(m, 0, sizeof *m);
    int have_available = 0;
    char *save = NULL;

    /* each line looks like "MemTotal:        4028236 kB" */
    for (char *line = strtok_r(buf, "\n", &save); line;
         line = strtok_r(NULL, "\n", &save)) {
        char key[64];
        unsigned long long val;
        if (sscanf(line, "%63[^:]: %llu", key, &val) != 2)
            continue;
        if      (!strcmp(key, "MemTotal"))     m->total = val;
        else if (!strcmp(key, "MemFree"))      m->free = val;
        else if (!strcmp(key, "MemAvailable")) { m->available = val; have_available = 1; }
        else if (!strcmp(key, "Buffers"))      m->buffers = val;
        else if (!strcmp(key, "Cached"))       m->cached = val;
        else if (!strcmp(key, "SReclaimable")) m->sreclaimable = val;
        else if (!strcmp(key, "Shmem"))        m->shmem = val;
        else if (!strcmp(key, "SwapTotal"))    m->swap_total = val;
        else if (!strcmp(key, "SwapFree"))     m->swap_free = val;
    }

    /* kernels older than 3.14 have no MemAvailable: estimate it */
    if (!have_available)
        m->available = m->free + m->buffers + m->cached;
    if (m->available > m->total)
        m->available = m->total;

    m->used       = m->total - m->available;
    m->buff_cache = m->buffers + m->cached + m->sreclaimable;
    m->swap_used  = m->swap_total > m->swap_free ? m->swap_total - m->swap_free : 0;

    if (m->total) {
        unsigned long long reclaimable =
            m->available > m->free ? m->available - m->free : 0;
        m->used_pct  = 100.0 * (double)m->used / (double)m->total;
        m->cache_pct = 100.0 * (double)reclaimable / (double)m->total;
    }
    if (m->swap_total)
        m->swap_pct = 100.0 * (double)m->swap_used / (double)m->swap_total;
    return 0;
}
