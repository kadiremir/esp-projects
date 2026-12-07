/* Wi-Fi station manager. All functions are safe to call from any task; the UI
 * polls them from an LVGL timer instead of being called back. */
#pragma once
#include <stdbool.h>
#include <stdint.h>

typedef enum {
    NET_OFF,          /* no network saved */
    NET_CONNECTING,
    NET_CONNECTED,
    NET_FAILED,       /* could not join; keeps retrying slowly in the background */
} net_state_t;

typedef struct {
    net_state_t state;
    char ssid[33];    /* saved network, "" if none */
    char ip[16];
    int8_t rssi;      /* dBm, valid while connected */
} net_status_t;

typedef struct {
    char ssid[33];
    int8_t rssi;
    bool secure;
} net_ap_t;

#define NET_MAX_APS 20

void net_init(void);                      /* starts Wi-Fi and rejoins the saved network */
void net_get_status(net_status_t *out);
bool net_connected(void);

void net_scan(void);                      /* asynchronous; poll net_scanning() */
bool net_scanning(void);
int  net_scan_results(net_ap_t *out, int max);   /* strongest first, one entry per name */

void net_connect(const char *ssid, const char *password);   /* remembered across reboots */
void net_forget(void);
