#include "system.h"
#include "util.h"

#include <stdio.h>
#include <string.h>
#include <sys/utsname.h>

int sys_init(sys_info_t *s)
{
    memset(s, 0, sizeof *s);
    struct utsname u;
    if (uname(&u) == 0) {                     /* system call */
        str_copy(s->hostname, sizeof s->hostname, u.nodename);
        str_copy(s->kernel, sizeof s->kernel, u.release);
        str_copy(s->machine, sizeof s->machine, u.machine);
    }
    return sys_update(s);
}

int sys_update(sys_info_t *s)
{
    char buf[256];
    int ok = 0;
    if (read_file("/proc/loadavg", buf, sizeof buf) > 0) {
        sscanf(buf, "%lf %lf %lf %d/%d %d", &s->load1, &s->load5, &s->load15,
               &s->sched_running, &s->sched_total, &s->last_pid);
        ok++;
    }
    if (read_file("/proc/uptime", buf, sizeof buf) > 0) {
        sscanf(buf, "%lf", &s->uptime);
        ok++;
    }
    return ok == 2 ? 0 : -1;
}
