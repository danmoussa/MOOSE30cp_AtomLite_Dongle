// Wi-Fi SoftAP that bridges raw Ethernet frames to and from the serial link.
// No IP stack runs on the Atom Lite: the Car Thing (Prelude's dnsmasq) hands out
// addresses, and MOOSE30 only moves frames.
#pragma once

#include <stdint.h>

void wifi_ap_start(void);
void wifi_ap_get_mac(uint8_t mac[6]);
int wifi_ap_station_count(void);
