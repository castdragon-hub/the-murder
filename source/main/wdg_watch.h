// MurderNet — WDG Wars node watch: listen-only, the WDG Wars cluster's ESP-NOW frames (LOCOSP's WDGWMarauderV8).
// SPDX-License-Identifier: MIT
#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "lcd.h"

/// Start listening on `channel` (the WDG fleet's control channel; nodes ask to join on 1). Wi-Fi must be started.
/// Promiscuous receive of management frames only; nothing is ever sent.
bool wdg_watch_start(uint8_t channel);
/// The channel listened on (0 = not started).
uint8_t wdg_watch_channel(void);
/// Copy the WDG nodes heard into `out` (at most `max`), newest state; returns how many.
int wdg_watch_fill(lcd_node_t *out, int max);
/// Add each live node's recent channels (from the wardrive records it sends its core) to the hub's coverage counts.
void wdg_watch_cover(uint8_t *cover);
/// Console: one line per node, totals, and (dump on) every WDG frame's first bytes as hex, to learn the format.
void wdg_watch_report(void (*line)(const char *fmt, ...));
void wdg_watch_set_dump(bool on);
