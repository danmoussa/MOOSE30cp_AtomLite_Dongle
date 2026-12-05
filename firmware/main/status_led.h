// SK6812 RGB status LED on GPIO27.
//   white   booting
//   blue    hotspot up, Car Thing not linked
//   yellow  Car Thing linked, no phone on the hotspot
//   green   Car Thing linked and a phone joined
//   magenta music playing
//   red     error (Wi-Fi failed to start)
#pragma once

#include <stdbool.h>

void status_led_start(void);
void status_set_ap_up(bool up);
void status_set_stations(int count);
void status_set_linked(bool linked);
void status_note_audio(void);
void status_set_error(bool error);
