/*
 * report.h - text output without the full-screen UI
 *
 *   --once   print one detailed snapshot (good for the project report)
 *   --batch  print one line per interval, like vmstat (good for scripts,
 *            SSH sessions and redirecting to a file)
 */
#ifndef REPORT_H
#define REPORT_H

#include <stdio.h>
#include "monitor.h"

void report_print_snapshot(monitor_t *m, FILE *out);
int  report_run_batch(monitor_t *m, long count);

#endif
