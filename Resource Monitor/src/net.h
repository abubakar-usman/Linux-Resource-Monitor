/*
 * net.h - network speed per interface from /proc/net/dev
 *
 * Each line holds total bytes/packets received and sent since boot:
 *   enp0s3: 123456 789 0 0 0 0 0 0   654321 456 0 0 0 0 0 0
 * Two readings one interval apart give bytes per second.
 */
#ifndef NET_H
#define NET_H

#define NET_MAX_IF 16

typedef struct {
    char name[32];
    unsigned long long rx, tx;   /* bytes since boot */
    double rx_rate, tx_rate;     /* bytes per second */
    int is_loopback;
} net_if_t;

typedef struct {
    net_if_t ifs[NET_MAX_IF];
    int nif;
    double rx_rate, tx_rate;     /* total, loopback excluded */
} net_state_t;

int  net_update(net_state_t *s, double dt);
void net_free(void);

#endif
