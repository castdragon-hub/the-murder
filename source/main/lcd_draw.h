// WardriveESP — what the color screens (320x480, 240x320, 128x128) draw, one 16-row strip at a time. Plain C with no ESP-IDF
// calls, so the same code renders the panel and the bench preview (tools: lcd_preview.c).
// SPDX-License-Identifier: MIT
#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "lcd.h"

#define LCD_W  320                      // the largest panel: strip buffers and hashes are sized for it
#define LCD_H  480
#define LCD_SH 8                        // rows per strip (8: half the DMA strip buffer, 3.8 KB back on a 240-wide panel)
#define LCD_STRIPS (LCD_H / LCD_SH)
#define LCD_ACT_N 42                    // 14 × 2.4 GHz, then 28 × 5 GHz

/// Everything one frame shows, gathered once so every strip of the frame agrees.
typedef struct {
    int w, h;                           // this panel: 240x320 gets the full dashboard, 128x128 the compact one
    lcd_status_t st;
    uint32_t now, t0;                   // ms
    uint32_t live, session, fresh;      // APs in range now, unique this session, new in the last 10 s
    uint32_t run;                       // unique this run (sent to the phone, or saved to the card)
    int cur;                            // activity index of the channel being scanned (-1 = none)
    uint8_t act[LCD_ACT_N];             // channel activity, 0-250
    bool alerting, alert_on;            // banner showing, and its blink phase
    char alert[13];
    uint32_t alert_rgb;                 // the app's banner color (0 = the default red)
    bool alert_police;                  // police: red and blue, swapping each blink
    const char *board, *version;
    uint8_t page;                       // touch boards: 0 dashboard, 1 channels, 2 board info
    bool touch;                         // a touch panel: page dots and hints show
    uint8_t theme;                      // color theme, 0-LCD_THEMES-1
    uint8_t roost;                      // head: the roost screen (then deep sleep)
    int8_t zoom;                        // head: the crow tapped open for renaming (-1 = the Murder screen)
    uint8_t pages;                      // touch boards: how many pages swipe through (head: crow pages + 2)
    lcd_node_t edit;                    // head: the crow being renamed (a copy taken at the tap)
    char edit_buf[CROW_NICK + 1];       // head: the nickname as typed so far
    bool renaming;                      // head: the open crow shows its rename screen (else its details)
    bool rot180;                        // head: the screen is turned 180 degrees (info page SCREEN row)
    bool invert;                        // head: the panel's colors are inverted (info page COLORS row)
    uint8_t roost_tap;                  // head: taps on the title bar so far toward roosting (0 = none, 5 roosts)
    bool iss;                           // head: the ISS is overhead (its tracker crow says tracking): the grid shows it
    bool saver;                         // head: 1 min untouched: the MurderNet screensaver fills the screen
} lcd_frame_t;

// The hub's screens come in two sizes: 320x480 (Freenove 4.0, ThingPulse Grande, CYD 3.5) and 240x320 (CYD 2.8).
// Every hit test takes the panel's width (`w`) so a tap lands on what that size draws.
#define LCD_HUB_SMALL(w) ((w) < 300)
/// The Murder screen: which tile on the page is under screen point (x, y), or -1.
int lcd_node_slot(int x, int y, int w);
/// Crows to a page: 9 (3x3) on 320x480, 6 (2x3) on 240x320.
int lcd_murder_per_page(int w);
/// The hub info page's SCREEN row (a tap there flips the screen): its text baseline.
int lcd_info_rot_y(int w);
int lcd_info_inv_y(int w);
/// The hub board page's GPS row (tap: the next RX pin), baseline y.
int lcd_info_gps_y(int w);
/// The hub's title bar: taps above this roost.
int lcd_title_h(int w);
/// Crow pages for n crows (at least 1).
int lcd_murder_pages(int n, int w);
/// The rename screen: the key under (x, y): a character, backspace = delete, CR = save, ESC = cancel, 0 = none.
char lcd_rename_key(int x, int y, int w);
/// A crow's detail screen: 'r' the RENAME button, 'b' anywhere else (back to the Murder).
char lcd_detail_key(int x, int y, int w);

/// Activity index of a channel, or -1.
int lcd_act_index(uint8_t ch);
/// Draw rows y0..y0+LCD_SH-1 of the frame into `strip` (f->w pixels a row, RGB565, byte-swapped for the wire).
void lcd_draw_strip(uint16_t *strip, int y0, const lcd_frame_t *f);
/// Time the crow radar took since the last call (us), for the frame stats.
uint32_t lcd_draw_scene_us(void);
