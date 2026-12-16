// MurderNet — the hub's master log on its microSD card: every crow's joins, drops and finds, one text line each.
// Freenove 4.0: the card on SDMMC (1-bit). CYD 2.8 / 3.5: the card on an SPI bus of its own. Other boards, or no card:
// nothing here runs. A card put in later is found within a minute. Format the card FAT32.
// SPDX-License-Identifier: MIT
#pragma once

#include <stdbool.h>
#include <stdint.h>

/// Look for a card on the SDMMC slot (1-bit) and log to it when one mounts. Pins: CLK, CMD, D0.
void hublog_start_sdmmc(int clk, int cmd, int d0);
/// Look for a card on an SPI bus of its own (SPI3) and log to it when one mounts.
void hublog_start_spi(int sck, int miso, int mosi, int cs);
/// The folder the logs go to on the card (Murder Sync shares the files in it with the Companion app).
#define HUBLOG_DIR "/hub/murder"

/// `header` goes first in each new file (board, firmware).
void hublog_set_header(const char *header);
/// A card is mounted and the log is open.
bool hublog_ready(void);
/// The log file's path on the card ("" = none).
const char *hublog_file(void);
/// Lines written, and lines dropped (queue full or no card).
uint32_t hublog_lines(void);
uint32_t hublog_dropped(void);
/// Queue one line (no newline; at most 159 characters). Never blocks. Ignored without a card.
void hublog_printf(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
/// Close the log being written and start the next one (Murder Sync's ROTATE), so every other file is complete. Waits
/// up to 2 s for the writer task. Nothing happens when the open file has no lines yet. False without a card.
bool hublog_rotate(void);
