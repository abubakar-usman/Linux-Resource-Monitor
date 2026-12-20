/*
 * logger.h - append one CSV row per sample, so a session can be graphed
 * later in Excel / Google Sheets / Python for the project report.
 */
#ifndef LOGGER_H
#define LOGGER_H

#include <stdio.h>

typedef struct {
    FILE *fp;
    char path[256];
    long rows;
} logger_t;

struct monitor;

int  logger_open(logger_t *lg, const char *path, char *err, size_t n);
void logger_write(logger_t *lg, const struct monitor *m);
void logger_close(logger_t *lg);
int  logger_is_open(const logger_t *lg);

#endif
