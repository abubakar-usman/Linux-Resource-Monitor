/*
 * SysMon - Linux System Resource Monitor
 * Operating Systems PBL project
 *
 * Reads CPU, memory, disk, network and process information straight from the
 * Linux /proc file system and shows it live in the terminal, with process
 * control (signals, nice), alerts and CSV logging.
 *
 * Build:  make          Run:  ./sysmon        Help:  ./sysmon --help
 */
#include <getopt.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "monitor.h"
#include "report.h"
#include "ui.h"
#include "util.h"

static void usage(const char *prog)
{
    printf("SysMon %s - Linux System Resource Monitor\n\n", SYSMON_VERSION);
    printf("Usage: %s [options]\n\n", prog);
    printf("  (no options)          interactive full-screen dashboard\n");
    printf("  -o, --once            print one detailed snapshot and exit\n");
    printf("  -b, --batch           print one line per interval (no full screen)\n");
    printf("  -n, --count N         with --batch: stop after N lines\n");
    printf("  -d, --delay SEC       seconds between updates (0.2 - 60, default 1)\n");
    printf("  -l, --log FILE        write every sample to FILE as CSV\n");
    printf("      --cpu-alert PCT   alert when CPU stays above PCT%% (default 90, 0 = off)\n");
    printf("      --mem-alert PCT   alert when memory stays above PCT%% (default 90)\n");
    printf("      --disk-alert PCT  alert when a file system is PCT%% full (default 90)\n");
    printf("  -h, --help            show this help\n");
    printf("  -v, --version         show version\n\n");
    printf("Examples:\n");
    printf("  %s                       live dashboard\n", prog);
    printf("  %s -d 2 -l session.csv   refresh every 2 s and log to session.csv\n", prog);
    printf("  %s -b -n 10              10 one-line samples, then exit\n", prog);
    printf("  sudo %s                  needed to kill/renice other users' processes\n", prog);
}

static int parse_pct(const char *s, double *out)
{
    char *end;
    double v = strtod(s, &end);
    if (*end != '\0' || v < 0 || v > 100)
        return -1;
    *out = v;
    return 0;
}

int main(int argc, char **argv)
{
    double delay = 1.0, cpu_alert = 90, mem_alert = 90, disk_alert = 90;
    int once = 0, batch = 0;
    long count = 0;
    const char *log_path = NULL;

    static const struct option opts[] = {
        { "once",       no_argument,       NULL, 'o' },
        { "batch",      no_argument,       NULL, 'b' },
        { "count",      required_argument, NULL, 'n' },
        { "delay",      required_argument, NULL, 'd' },
        { "log",        required_argument, NULL, 'l' },
        { "cpu-alert",  required_argument, NULL, 1 },
        { "mem-alert",  required_argument, NULL, 2 },
        { "disk-alert", required_argument, NULL, 3 },
        { "help",       no_argument,       NULL, 'h' },
        { "version",    no_argument,       NULL, 'v' },
        { NULL, 0, NULL, 0 }
    };

    int c;
    while ((c = getopt_long(argc, argv, "obn:d:l:hv", opts, NULL)) != -1) {
        char *end;
        switch (c) {
        case 'o': once = 1; break;
        case 'b': batch = 1; break;
        case 'n':
            count = strtol(optarg, &end, 10);
            if (*end != '\0' || count < 1) {
                fprintf(stderr, "Invalid count: %s\n", optarg);
                return 2;
            }
            break;
        case 'd':
            delay = strtod(optarg, &end);
            if (*end != '\0' || delay < 0.2 || delay > 60) {
                fprintf(stderr, "Delay must be between 0.2 and 60 seconds\n");
                return 2;
            }
            break;
        case 'l': log_path = optarg; break;
        case 1: case 2: case 3: {
            double *target = c == 1 ? &cpu_alert : c == 2 ? &mem_alert : &disk_alert;
            if (parse_pct(optarg, target) < 0) {
                fprintf(stderr, "Alert limits must be 0-100\n");
                return 2;
            }
            break;
        }
        case 'h': usage(argv[0]); return 0;
        case 'v': printf("SysMon %s\n", SYSMON_VERSION); return 0;
        default:  usage(argv[0]); return 2;
        }
    }

    monitor_t m;
    if (monitor_init(&m, delay, cpu_alert, mem_alert, disk_alert) < 0) {
        fprintf(stderr, "Could not read /proc - SysMon only runs on Linux.\n");
        return 1;
    }
    if (log_path) {
        char err[256];
        str_copy(m.log_path, sizeof m.log_path, log_path);
        if (logger_open(&m.log, log_path, err, sizeof err) < 0) {
            fprintf(stderr, "%s\n", err);
            monitor_free(&m);
            return 1;
        }
    }

    int rc = 0;
    if (once) {
        report_print_snapshot(&m, stdout);
    } else if (batch) {
        rc = report_run_batch(&m, count);
        monitor_print_summary(&m, stderr);
    } else {
        if (!isatty(STDIN_FILENO) || !isatty(STDOUT_FILENO)) {
            fprintf(stderr, "Not running in a terminal - use --once or --batch.\n");
            monitor_free(&m);
            return 1;
        }
        rc = ui_run(&m);
        monitor_print_summary(&m, stdout);
    }
    monitor_free(&m);
    return rc;
}
