// WardriveESP — color status screens over SPI: the Koko Marauder V8's 240x320 ILI9341 and the Marauder Mini v3's
// 128x128 ST7735. Only ever driven once a probe has read the panel's ID; every other board never touches these pins.
// SPDX-License-Identifier: MIT
#pragma once

#include <stdbool.h>
#include <stdint.h>

/// One nearby WardriveESP node, read off the adverts every board already sends (PROTOCOL.md "Status beacon" and
/// "Advert extras"): the head screen shows them all at once. Kept small — a frame carries LCD_NODES_MAX of these
/// on the screen task's stack.
#define LCD_NODES_MAX 18   // three pages of six crows
/// Fleet channel coverage, one slot per advert-extras channel bit (14 x 2.4 GHz, then 28 x 5 GHz): how many
/// boards (this one included) are sweeping that channel right now. 0 = nobody — a missed channel.
#define LCD_COVER_N 42
#define LCD_NODE_LINKED   0x01
#define LCD_NODE_SCANNING 0x02
#define LCD_NODE_USB      0x04
#define LCD_NODE_GPS      0x08
#define LCD_NODE_UPDATING 0x10
#define LCD_NODE_SCREEN   0x20
#define LCD_NODE_CORE     0x40   // a WDG Wars node that is its fleet's core (the one the nodes send to)
/// A crow's type, as the Murder colors it (the advert's mode and channel plan). Mesh = the Wi-Fi radar (CSI) mode;
/// ISS = a Raspberry Pi ISS tracker node (no protocol for it yet, reserved).
/// WDG = a WDG Wars node (LOCOSP's WDGWMarauderV8 cluster), heard by its ESP-NOW frames, not a WardriveESP advert.
typedef enum { CROW_UNKNOWN, CROW_24, CROW_5, CROW_DUAL, CROW_MESH, CROW_BT, CROW_ISS, CROW_WDG } crow_type_t;
#define CROW_NICK 6      // nickname length on the hub
typedef struct {
    char    name[13];    // what the card says: the crow's nickname, else the MAC's last 4
    char    id[10];      // "WD-XXXX" from the beacon's address bytes (or the advert's name)
    char    holder[14];  // who holds it, "" = free
    uint8_t board;       // protocol board id (advert extras byte 1)
    uint8_t batt;        // %, 0xFF = no gauge / not heard yet
    uint8_t mode;        // 0 Wi-Fi, 1 Bluetooth, 2 capture, 3 CSI
    uint8_t flags;       // LCD_NODE_*
    int8_t  temp;        // °C, -128 = unknown
    int8_t  rssi;
    uint16_t count;      // APs last sweep / BT devices last window
    uint8_t age_s;       // seconds since last heard, capped at 250
    uint8_t bands;       // channel plan: bit 0 = 2.4 GHz, bit 1 = 5 GHz
    uint8_t type;        // crow_type_t
    uint8_t mac[6];      // the crow's BLE address, as received (nicknames are keyed by it)
    bool    named;       // name is a nickname set on the hub
} lcd_node_t;

/// What the dashboard shows, filled by wardrive_bridge.c a few times a second.
typedef struct {
    uint8_t  channel;        // channel being scanned (0 = none)
    char     mode[5];        // "WIFI", "CAP", "BT", "CSI"
    bool     ble, usb;       // who holds the board
    char     holder[17];     // the app's nickname ("" = didn't say)
    uint32_t captures;       // handshakes + PMKIDs this session
    uint32_t bt_devices;     // Bluetooth devices last window (BT mode)
    int      batt_pct;       // -1 = no gauge
    int      batt_mv;        // battery voltage in mV, 0 = unknown
    uint32_t aps_live;       // APs heard in the last 20-30 s
    uint32_t aps_session;    // unique APs since boot
    uint32_t aps_run;        // unique APs this run: since the board last linked to a host or lost it
    bool     ota;            // a firmware update is coming in: its screen replaces everything else
    bool     ota_installing; // every byte arrived: the board checks the image, installs it and restarts
    uint8_t  ota_pct;        // 0-100 received
    uint32_t ota_kb, ota_total_kb;
    bool     sd_log;         // no host linked and a run is going to the microSD card
    bool     no_slot;        // the board keeps nothing without a host (no card slot in use): unlinked reads SCANNING
    bool     sd_wait_gps;    // no host linked, a card in, no run because the GPS has no fix yet
    uint32_t sd_rows;        // rows in that run so far
    uint32_t sd_waiting;     // closed runs on the card waiting for an app to take them
    bool     sd_send;        // the app is taking offline runs off the card: their transfer screen replaces the dashboard
    bool     sd_sent;        // it deleted the last one: SENT for a moment, then back to the dashboard
    uint8_t  sd_run, sd_runs;// run sd_run of sd_runs this time (SENT: sd_runs = runs taken)
    char     sd_file[24];    // the file going now
    uint32_t sd_bytes;       // of that file: the furthest the app has read
    uint32_t sd_size;        // its size on the card
    uint32_t sd_rate;        // bytes a second for this file (0 = not known yet)
    uint32_t sd_sent_ms;     // how long SENT has shown
    uint32_t sd_sent_bytes;  // every run taken this time
    bool     head;           // this board is a node head: its front page lists the nodes it hears
    uint8_t  n_nodes;        // nodes heard in the last while (up to LCD_NODES_MAX shown)
    lcd_node_t nodes[LCD_NODES_MAX];
    uint8_t  cover[LCD_COVER_N];   // head boards: boards sweeping each channel (see LCD_COVER_N)
    char     dash_ssid[16], dash_pass[17];   // the hub: its Wi-Fi dashboard's network and password ("" = off)
    // The ISS tracker crow (a Raspberry Pi's WD-ISS beacon), when one is heard: its pass state and the pass
    uint8_t  iss_state;      // LCD_ISS_*: 0xFF = no tracker heard lately
    uint8_t  iss_el;         // max elevation of this / the next pass, degrees
    uint16_t iss_mins;       // minutes until the next rise (0xFFFF unknown)
    uint32_t iss_khz;        // downlink it listens on, kHz
    uint16_t iss_pkts;       // packets heard this pass
    bool     log_card;       // the hub's master log is going to its microSD card
    uint32_t saved_aps;      // the padlock: APs saved to the card as WiGLE CSV rows since boot
    bool     gps;            // a GPS module is talking to this board
    bool     gps_fix;        // it has had a valid fix in the last 5 s
    uint8_t  gps_sats;       // satellites in that fix
    int8_t   gps_rx;         // the pin the GPS is read on, -1 = GPS off
} lcd_status_t;
#define LCD_ISS_NONE       0xFF
#define LCD_ISS_IDLE       0
#define LCD_ISS_ALERT      1
#define LCD_ISS_TRACKING   2   // the station is overhead: the hub's grid shows the ISS splash
#define LCD_ISS_PROCESSING 3

typedef void (*lcd_fill_fn)(lcd_status_t *st);

/// Koko Marauder V8 check: only when a pin of its shared SPI bus already reads pulled up (input-only sense), reads the
/// panel ID over SPI and keeps the bus when it is an ILI9341. Logs what it saw either way.
bool lcd_probe_koko(bool stored);
/// Marauder Mini v3 check: same pulled-up gate, then reads the ST7735's ID (3-wire on the bus's MOSI, then MISO). `stored`:
/// the board was told it is a Mini, which stands in for an ID the panel can't give back. `hand_picked`: the Mini was picked
/// by hand, which also opens the gate on a build without the pull-ups (the Mini v3 MK).
bool lcd_probe_mini(bool stored, bool hand_picked);   // hand_picked: open the bus even without its pull-ups
/// Waveshare ESP32-C6-LCD-1.47 check (ESP32-C6): same pulled-up gate on its own pins, a hardware reset, then the
/// ST7789's ID read on the bus's MOSI. `stored`: the board was told it is one (`board waveshare_c6_lcd147`).
bool lcd_probe_waveshare(bool stored);
// LilyGO T-Display C5 (identity already proven by its I2C gauge, or picked by hand): its 170x320 ST7789.
bool lcd_probe_tdisplay_c5(void);
// The T-Display C5's CST816 touch on the I2C bus its gauge probe kept open (an i2c_master_bus_handle_t): swipe pages,
// tap to dismiss, hold for stealth. False when it doesn't answer.
bool lcd_touch_start(void *i2c_bus);
// The Koko V8's / AWOK Dual C5's XPT2046 resistive touch on the panel's bus (call after lcd_start). Same gestures.
bool lcd_touch_start_spi(void);
// Two buttons for the pages (active low, internal pull-ups): next (press = next page / end an alert, hold = dark) and
// prev (-1 = none).
bool lcd_buttons_start(int next_gpio, int prev_gpio);
/// Waveshare ESP32-S3-Touch-LCD-3.5 check (ESP32-S3): only when its I2C bus (SDA 8 / SCL 7) reads pulled up, and only
/// when the FT6336 touch chip, the AXP2101 power chip and the TCA9554 expander all answer with their own IDs. Never
/// touches a screen pin unless they do. Keeps the I2C bus (touch, battery) and the panel when it is one.
bool lcd_probe_ws35(void);
/// Freenove ESP32-S3 Display 4.0" check (ESP32-S3): only when its I2C bus (SDA 16 / SCL 15) reads pulled up, and only
/// when the FT6336 touch chip answers with its ID (or the board was told it is one with `board freenove_s3_disp40`).
/// The panel's own ID read then tells the 4.0" ST7796 from the 2.8" sibling's ILI9341 on the same pins. Keeps the
/// I2C bus (touch) and the panel when it is one.
bool lcd_probe_freenove40(bool stored);
/// ThingPulse Color Kit Grande (ESP32): its FT6236 on I2C 23/22 (or the ILI9488 answering its ID read), or `stored`
/// (`board thingpulse_grande`). Opens the 320x480 panel at 18-bit color and starts the touch task.
bool lcd_probe_grande(bool stored);
/// CYD (ESP32 "Cheap Yellow Display"): `big` = the 3.5" ST7796 (320x480), else the 2.8" ILI9341 (240x320). Chosen by
/// the build, not probed. Opens the panel and starts its touch (XPT2046, or the 3.5 C's GT911).
bool lcd_probe_cyd(bool big);
/// The Marauder v6.1 layout (the 4-in-1's screen ESP32, env marauder-v6): ILI9341 + XPT2046 on VSPI's pins. ESP32 only.
bool lcd_probe_mv6(void);
/// The S3 3.5's battery through its AXP2101: false when no battery is connected (or on any other board).
bool lcd_battery(int *pct, int *mv);
/// What a touch on the screen asks for (touch boards only); the firmware acts on it so the LED and the saved
/// settings follow too.
typedef enum { LCD_TOUCH_DISMISS, LCD_TOUCH_STEALTH, LCD_TOUCH_THEME, LCD_TOUCH_ROOST, LCD_TOUCH_ROTATE,
               LCD_TOUCH_GPS, LCD_TOUCH_INVERT } lcd_touch_ev_t;   // GPS: the board page's GPS row, the next RX pin; INVERT: its COLORS row
/// Color themes (the 320x480 screens): 0 is the stock cyan look. The firmware saves the choice.
#define LCD_THEMES 5
void lcd_set_theme(int t);
int lcd_theme(void);
const char *lcd_theme_name(int t);
/// The head's taps land on node cards by position: mirror the touch axes if a panel reports them flipped.
void lcd_set_touch_flip(bool x, bool y);
typedef void (*lcd_touch_fn)(lcd_touch_ev_t ev);
/// The hub's rename screen saved a nickname ("" = back to the default) for the crow with this BLE address.
typedef void (*lcd_rename_fn)(const uint8_t mac[6], const char *nick);
void lcd_set_rename_handler(lcd_rename_fn fn);
void lcd_set_touch_handler(lcd_touch_fn fn);
/// The hub screens turned 180 degrees (a hub mounted the other way up), touch with them. Applies at once.
void lcd_set_rotate(bool flipped);
bool lcd_rotated(void);
/// Panel colors inverted (some CYD batches need it); saved by the firmware as `lcdinv`.
void lcd_set_invert(bool on);
bool lcd_inverted(void);
/// The panel's orientation register (MADCTL): mirror, swap and color-order bits. -1 = the panel's own default.
void lcd_set_madctl(int m);
int lcd_madctl(void);
/// Resistive touch with X and Y swapped (some CYD batches): `lcd flip ... swap`.
void lcd_set_touch_swap(bool on);
/// What the last board probe read (pins, panel ID), "" when none ran: for `board`.
const char *lcd_probe_note(void);
/// Splash, then the live dashboard on a low-priority task.
void lcd_start(const char *board, const char *version, lcd_fill_fn fill);
/// How the Marauder Mini v3's pin 5 is driven (`lcd mode`, set before lcd_start): 0 = active-low backlight (PWM),
/// 1 = the panel's reset line (pulsed, then held high, no backlight control), 2 = active-high backlight.
void lcd_set_mini_pin5(int mode);
bool lcd_running(void);
/// The head's roost: the nest screen for 3 s, then the panel off and deep sleep (the BOOT button wakes it).
void lcd_roost(void);
/// "240x320" / "128x128" while a screen runs, else "".
const char *lcd_size(void);
/// The screen's frame time (ms, running average) and the strips the last frame sent.
void lcd_frame_stats(int *ms, int *strips, int *scene_ms);
/// A Wi-Fi AP sighting (Wi-Fi scan or capture): unique count, "+new" ticker, channel activity.
void lcd_note_ap(const uint8_t *bssid, uint8_t channel);
/// Full-screen flashing banner for `ms` (0 ends it). `soft` banners never replace one already showing. `rgb`: the
/// app's banner color for this alert (the same one the LED ring and the phone's banner use); `police`: red/blue.
void lcd_alert(const char *label, uint32_t ms, bool soft, uint32_t rgb, bool police);
/// Stealth: panel and backlight off.
void lcd_set_stealth(bool on);
/// The bus's microSD slot, once the ILI9341 screen runs and the slot's chip select read pulled up (Koko V8, AWOK Dual
/// C5): its SPI host and chip select. False on every other board.
bool lcd_sd_slot(int *host, int *cs);
/// The panel and the card never share the bus at once: each side holds this around its transfers.
void lcd_bus_lock(void);
void lcd_bus_unlock(void);
