#include "util.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

ssize_t read_file(const char *path, char *buf, size_t size)
{
    if (size == 0)
        return -1;

    int fd = open(path, O_RDONLY | O_CLOEXEC);      /* system call */
    if (fd < 0)
        return -1;

    size_t total = 0;
    while (total < size - 1) {
        ssize_t r = read(fd, buf + total, size - 1 - total);  /* system call */
        if (r < 0) {
            if (errno == EINTR)
                continue;
            close(fd);
            return -1;
        }
        if (r == 0)              /* end of file */
            break;
        total += (size_t)r;
    }
    close(fd);                   /* system call */
    buf[total] = '\0';
    return (ssize_t)total;
}

ssize_t read_file_grow(const char *path, char **buf, size_t *cap)
{
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0)
        return -1;

    if (*buf == NULL || *cap == 0) {
        *cap = 8192;
        *buf = malloc(*cap);
        if (*buf == NULL) {
            close(fd);
            return -1;
        }
    }

    size_t total = 0;
    for (;;) {
        if (total + 1 >= *cap) {             /* buffer full: double it */
            size_t ncap = *cap * 2;
            char *nbuf = realloc(*buf, ncap);
            if (nbuf == NULL) {
                close(fd);
                return -1;
            }
            *buf = nbuf;
            *cap = ncap;
        }
        ssize_t r = read(fd, *buf + total, *cap - 1 - total);
        if (r < 0) {
            if (errno == EINTR)
                continue;
            close(fd);
            return -1;
        }
        if (r == 0)
            break;
        total += (size_t)r;
    }
    close(fd);
    (*buf)[total] = '\0';
    return (ssize_t)total;
}

double now_seconds(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}

void str_copy(char *dst, size_t size, const char *src)
{
    if (size == 0)
        return;
    size_t len = strlen(src);
    if (len >= size)
        len = size - 1;
    memcpy(dst, src, len);
    dst[len] = '\0';
}

void format_bytes(double b, char *out, size_t n)
{
    static const char units[] = "BKMGTP";
    int i = 0;
    if (b < 0)
        b = 0;
    while (b >= 1024.0 && i < 5) {
        b /= 1024.0;
        i++;
    }
    if (i == 0)
        snprintf(out, n, "%.0fB", b);
    else if (b < 10)
        snprintf(out, n, "%.2f%c", b, units[i]);
    else if (b < 100)
        snprintf(out, n, "%.1f%c", b, units[i]);
    else
        snprintf(out, n, "%.0f%c", b, units[i]);
}

void format_rate(double bps, char *out, size_t n)
{
    char tmp[32];
    format_bytes(bps, tmp, sizeof tmp);
    snprintf(out, n, "%s/s", tmp);
}

void format_uptime(double seconds, char *out, size_t n)
{
    long t = (long)seconds;
    long d = t / 86400;
    t %= 86400;
    long h = t / 3600, m = (t % 3600) / 60, s = t % 60;
    if (d > 0)
        snprintf(out, n, "%ldd %02ld:%02ld:%02ld", d, h, m, s);
    else
        snprintf(out, n, "%02ld:%02ld:%02ld", h, m, s);
}

void format_cputime(unsigned long long ticks, long hz, char *out, size_t n)
{
    if (hz <= 0)
        hz = 100;
    unsigned long long hundredths = ticks * 100ULL / (unsigned long long)hz;
    unsigned long long secs = hundredths / 100;
    snprintf(out, n, "%llu:%02llu.%02llu", secs / 60, secs % 60, hundredths % 100);
}
