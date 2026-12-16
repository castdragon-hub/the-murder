// MurderNet — WiGLE CSV from what the WDG Wars nodes report, on hubs with a GPS.
// The nodes' wardrive records ("MAC,SSID,auth,channel,RSSI,W,n", no time or place) get the hub's own GPS position and
// UTC time and go to HUBLOG_DIR/wigle_<n>.csv (WigleWifi-1.6), which Murder Sync hands to the Companion app for WiGLE
// and WDG Wars. No fix, no clock or no card: records are skipped (nothing without a place can be uploaded).
// SPDX-License-Identifier: MIT
#pragma once

#include <stdbool.h>

/// Where the hub is now: false without a recent fix. acc_m = the GPS's own accuracy estimate.
typedef bool (*wiglelog_fix_fn)(double *lat, double *lon, double *alt, float *acc_m);

/// Once at boot, on a hub. `fix` reads the GPS.
void wiglelog_init(wiglelog_fix_fn fix);
/// One record frame's text (any number of lines). Never blocks; called from the Wi-Fi receive path.
void wiglelog_records(const char *txt, int len);
/// Rows written, and records skipped for lack of a fix / clock / card.
unsigned long wiglelog_rows(void);
unsigned long wiglelog_skipped(void);
