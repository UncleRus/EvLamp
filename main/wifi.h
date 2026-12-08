#ifndef EVLAMP_WIFI_H_
#define EVLAMP_WIFI_H_

#include "common.h"
#include <esp_wifi.h>

typedef struct
{
    const char *mode;        // "ap", "sta" or "apsta" (rescue access point is up)
    bool rescue_ap;
    bool connected;          // the station has an address
    char ip[16];
    char ssid[33];
    char ap_ip[16];
    char ap_ssid[33];
    int8_t rssi;
    uint32_t attempts;
} wifi_status_t;

esp_err_t wifi_init();
void wifi_get_status(wifi_status_t *status);

#endif /* EVLAMP_WIFI_H_ */
