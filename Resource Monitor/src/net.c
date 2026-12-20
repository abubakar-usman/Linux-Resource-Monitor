#include "net.h"
#include "util.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static char  *g_buf;
static size_t g_cap;

int net_update(net_state_t *s, double dt)
{
    net_if_t old[NET_MAX_IF];
    int nold = s->nif;
    memcpy(old, s->ifs, sizeof old);

    s->nif = 0;
    s->rx_rate = s->tx_rate = 0;
    if (read_file_grow("/proc/net/dev", &g_buf, &g_cap) < 0)
        return -1;

    int lineno = 0;
    char *save = NULL;
    for (char *line = strtok_r(g_buf, "\n", &save); line;
         line = strtok_r(NULL, "\n", &save), lineno++) {
        if (lineno < 2)                       /* two header lines */
            continue;
        char *colon = strchr(line, ':');
        if (!colon)
            continue;
        *colon = '\0';
        char *name = line;
        while (*name == ' ')
            name++;

        unsigned long long rx, tx;
        if (sscanf(colon + 1, "%llu %*u %*u %*u %*u %*u %*u %*u %llu", &rx, &tx) != 2)
            continue;
        if (s->nif >= NET_MAX_IF)
            break;

        net_if_t *e = &s->ifs[s->nif++];
        memset(e, 0, sizeof *e);
        str_copy(e->name, sizeof e->name, name);
        e->rx = rx;
        e->tx = tx;
        e->is_loopback = strcmp(e->name, "lo") == 0;

        for (int i = 0; i < nold && dt > 0; i++) {
            if (strcmp(old[i].name, e->name) == 0) {
                e->rx_rate = (double)counter_delta(rx, old[i].rx) / dt;
                e->tx_rate = (double)counter_delta(tx, old[i].tx) / dt;
                break;
            }
        }
        if (!e->is_loopback) {
            s->rx_rate += e->rx_rate;
            s->tx_rate += e->tx_rate;
        }
    }
    return 0;
}

void net_free(void)
{
    free(g_buf);
    g_buf = NULL;
    g_cap = 0;
}
