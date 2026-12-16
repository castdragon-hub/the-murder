// MurderNet — Murder Sync v1: the Murder Companion Android app pulls the hub's logs off its microSD card over Bluetooth.
// Protocol: murder-companion PROTOCOL.md. A Nordic UART service (6e400001-...) next to the board's own service, text
// commands on RX, replies and raw file bytes as notifications on TX. Files in HUBLOG_DIR ending in .csv or .txt are
// offered, except the one being written; MARK renames a file to <name>.up so it isn't offered again. Nothing is deleted.
// The C port of the Arduino MurderSync.h (NimBLE-Arduino), for the ESP-IDF NimBLE host this firmware already runs.
// SPDX-License-Identifier: MIT
#pragma once

#include <stdbool.h>
#include "host/ble_gap.h"
#include "host/ble_gatt.h"

#define MURDERSYNC_PROTO 1

/// The service to register next to the board's own (ble_gatts_count_cfg / ble_gatts_add_svcs), hubs only.
extern const struct ble_gatt_svc_def murdersync_svcs[];

/// Once at boot, on a hub: the task that answers the app. `fw` goes into the HELLO reply (spaces become '-').
/// `pin` "" = no PIN.
void murdersync_init(const char *fw, const char *pin);
/// Every GAP event of the board's handler (connect, disconnect, subscribe).
void murdersync_gap_event(const struct ble_gap_event *event);
/// Bluetooth is about to stop: no more notifications (waits for one in flight).
void murdersync_bt_down(void);
/// A transfer is running.
bool murdersync_busy(void);
