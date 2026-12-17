// WardriveESP — color status screens over SPI: the Koko Marauder V8's 240x320 ILI9341, the Marauder Mini v3's
// 128x128 ST7735 and the Waveshare ESP32-C6-LCD-1.47's 172x320 ST7789. Boot splash, live dashboard, alerts (scenes in lcd_draw.c). Drawn in 16-row strips into one small DMA
// buffer; a strip goes to the panel only when its pixels changed.
// SPDX-License-Identifier: MIT

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "driver/gpio.h"
#include "driver/spi_master.h"
#include "driver/ledc.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_rom_sys.h"
#include "esp_timer.h"
#include "esp_efuse.h"
#include "esp_sleep.h"
#include "esp_idf_version.h"
// IDF 6.1 renamed the deep-sleep GPIO wake call (PlatformIO builds use 6.1; idf.py builds use 6.0.1)
#if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(6, 1, 0)
#define esp_deep_sleep_enable_gpio_wakeup esp_sleep_enable_gpio_wakeup_on_hp_periph_powerdown
#endif
#include "soc/soc_caps.h"
#if CONFIG_IDF_TARGET_ESP32S3 || CONFIG_IDF_TARGET_ESP32C5 || CONFIG_IDF_TARGET_ESP32
#include "driver/i2c_master.h"
#endif
#if CONFIG_IDF_TARGET_ESP32S3
#include "esp_lcd_panel_io.h"
#endif
#include "lcd.h"
#include "lcd_draw.h"

static const char *TAG = "WardriveESP";

// Each board's bus: panel, microSD slot (and the Koko's XPT2046 touch). -1 = not on this board.
typedef struct { int miso, mosi, sclk, cs, dc, rst, touch_cs, sd_cs; } pins_t;
// Koko V8, Mini v3, AWOK Dual C5 (ESP32-C5): one layout on 6 / 2 / 7.
#if defined(MURDER_AWOK_HUB)   // the AWOK Dual C5's touch is on CS 3, and only answers while GPIO 9 is held low
static const pins_t PINS_C5 = { 2, 7, 6, 23, 24, -1, 3, 10 };
#else
static const pins_t PINS_C5 = { 2, 7, 6, 23, 24, -1, 9, 10 };
#endif
// Waveshare ESP32-C6-LCD-1.47: panel and microSD share MOSI 6 / SCLK 7, the card's MISO on 5; the panel has a reset line.
__attribute__((unused)) static const pins_t PINS_WS147 = { 5, 6, 7, 14, 15, 21, -1, 4 };
// Waveshare ESP32-C5-LCD-1.47: the same board on the C5, panel CS 23 / DC 24 / reset 26 (backlight on 10).
__attribute__((unused)) static const pins_t PINS_WS147_C5 = { 5, 6, 7, 23, 24, 26, -1, 4 };
// LilyGO T-Display C5: write-only panel bus, SCLK 7 / MOSI 9, CS 26, DC 8, reset 23.
__attribute__((unused)) static const pins_t PINS_TDC5 = { -1, 9, 7, 26, 8, 23, -1, -1 };
// Freenove ESP32-S3 Display 4.0" (FNK0104S): panel on MOSI 11 / SCLK 12, CS 10, DC 46, no reset line (the panel comes
// up with power). MISO 13 is the PCB's read-back trace (the 2.8" sibling wires it); the microSD is SDMMC, not this bus.
__attribute__((unused)) static const pins_t PINS_FNV40 = { 13, 11, 12, 10, 46, -1, -1, -1 };
// ThingPulse Color Kit Grande (ESP32-WROVER): 3.5" ILI9488 on MISO 19 / MOSI 18 / SCLK 5, CS 15, DC 2, reset 4
// (the pins SquachWatch's thingpulse_grande_user_setup.h drives it on). No card slot on the panel's bus.
__attribute__((unused)) static const pins_t PINS_TPG = { 19, 18, 5, 15, 2, 4, -1, -1 };
// "Cheap Yellow Display" 2.8" (ESP32-2432S028): ILI9341 on HSPI's own pins, MISO 12 / MOSI 13 / SCLK 14, CS 15, DC 2,
// no reset line. Its XPT2046 touch sits on separate pins (bit-banged, see CYD28_T_*); the microSD has its own bus.
__attribute__((unused)) static const pins_t PINS_CYD28 = { 12, 13, 14, 15, 2, -1, -1, -1 };
// CYD 3.5" (ESP32-3248S035): ST7796 on the same pins. The resistive (R) model's XPT2046 shares the bus on CS 33; the
// capacitive (C) model has a GT911 on I2C 33 / 32 instead.
__attribute__((unused)) static const pins_t PINS_CYD35 = { 12, 13, 14, 15, 2, -1, 33, -1 };
// Marauder v6.1 layout (the 4-in-1's screen ESP32, AWOK 2.4"): ILI9341 on VSPI's pins MISO 19 / MOSI 23 / SCLK 18,
// CS 17, DC 16, reset 5; the XPT2046 shares the bus on CS 21 (SquachWatch's awok_user_setup.h). The microSD on CS 14
// shares it too, but stays unused: on this board a card on the bus stops the touch panel answering (SquachWatch).
__attribute__((unused)) static const pins_t PINS_MV6 = { 19, 23, 18, 17, 16, 5, 21, -1 };
static const pins_t *s_pins = &PINS_C5;
#define PIN_MISO     (s_pins->miso)
#define PIN_MOSI     (s_pins->mosi)
#define PIN_SCLK     (s_pins->sclk)
#define PIN_CS       (s_pins->cs)
#define PIN_DC       (s_pins->dc)
#define PIN_RST      (s_pins->rst)
#define PIN_TOUCH_CS (s_pins->touch_cs)
#define PIN_SD_CS    (s_pins->sd_cs)
#define HOST         SPI2_HOST
#define CLK_READ_HZ  1000000
#define CLK_WRITE_HZ 20000000

#define SH LCD_SH
#define FRAME_MS     200
#define ALERT_BLINK_MS 250
#define BL_ON   255   // always full: an offline board is still working, and the screen is how you tell

typedef struct { uint8_t c, n; uint8_t p[16]; uint16_t ms; } init_t;

// ILI9341 power-up (no reset line: software reset), 16-bit color, portrait with BGR order.
__attribute__((unused)) static const init_t INIT_ILI9341[] = {
    { 0x01, 0, {0}, 150 },
    { 0xCF, 3, { 0x00, 0xC1, 0x30 }, 0 },
    { 0xED, 4, { 0x64, 0x03, 0x12, 0x81 }, 0 },
    { 0xE8, 3, { 0x85, 0x00, 0x78 }, 0 },
    { 0xCB, 5, { 0x39, 0x2C, 0x00, 0x34, 0x02 }, 0 },
    { 0xF7, 1, { 0x20 }, 0 },
    { 0xEA, 2, { 0x00, 0x00 }, 0 },
    { 0xC0, 1, { 0x23 }, 0 },             // power control 1
    { 0xC1, 1, { 0x10 }, 0 },             // power control 2
    { 0xC5, 2, { 0x3E, 0x28 }, 0 },       // VCOM 1
    { 0xC7, 1, { 0x86 }, 0 },             // VCOM 2
    { 0x36, 1, { 0x48 }, 0 },             // MADCTL: MX + BGR (portrait)
    { 0x3A, 1, { 0x55 }, 0 },             // 16 bits per pixel
    { 0xB1, 2, { 0x00, 0x18 }, 0 },       // frame rate
    { 0xB6, 3, { 0x08, 0x82, 0x27 }, 0 }, // display function
    { 0xF2, 1, { 0x00 }, 0 },
    { 0x26, 1, { 0x01 }, 0 },             // gamma curve 1
    { 0xE0, 15, { 0x0F, 0x31, 0x2B, 0x0C, 0x0E, 0x08, 0x4E, 0xF1, 0x37, 0x07, 0x10, 0x03, 0x0E, 0x09, 0x00 }, 0 },
    { 0xE1, 15, { 0x00, 0x0E, 0x14, 0x03, 0x11, 0x07, 0x31, 0xC1, 0x48, 0x08, 0x0F, 0x0C, 0x31, 0x36, 0x0F }, 0 },
    { 0x20, 0, {0}, 0 },                  // inversion off
    { 0x11, 0, {0}, 120 },                // sleep out
};

// ST7735 (green tab, 128x128) power-up, the same register values the board's stock firmware sends.
__attribute__((unused)) static const init_t INIT_ST7735[] = {
    { 0x01, 0, {0}, 150 },                // software reset
    { 0x11, 0, {0}, 255 },                // sleep out
    { 0xB1, 3, { 0x01, 0x2C, 0x2D }, 0 }, // frame rate: normal
    { 0xB2, 3, { 0x01, 0x2C, 0x2D }, 0 }, // idle
    { 0xB3, 6, { 0x01, 0x2C, 0x2D, 0x01, 0x2C, 0x2D }, 0 },   // partial
    { 0xB4, 1, { 0x07 }, 0 },             // no inversion
    { 0xC0, 3, { 0xA2, 0x02, 0x84 }, 0 }, // power control 1-5
    { 0xC1, 1, { 0xC5 }, 0 },
    { 0xC2, 2, { 0x0A, 0x00 }, 0 },
    { 0xC3, 2, { 0x8A, 0x2A }, 0 },
    { 0xC4, 2, { 0x8A, 0xEE }, 0 },
    { 0xC5, 1, { 0x0E }, 0 },             // VCOM
    { 0x20, 0, {0}, 0 },                  // inversion off
    { 0x36, 1, { 0xC8 }, 0 },             // MADCTL: MX + MY + BGR
    { 0x3A, 1, { 0x05 }, 0 },             // 16 bits per pixel
    { 0xE0, 16, { 0x02, 0x1C, 0x07, 0x12, 0x37, 0x32, 0x29, 0x2D, 0x29, 0x25, 0x2B, 0x39, 0x00, 0x01, 0x03, 0x10 }, 0 },
    { 0xE1, 16, { 0x03, 0x1D, 0x07, 0x06, 0x2E, 0x2C, 0x29, 0x2D, 0x2E, 0x2E, 0x37, 0x3F, 0x00, 0x00, 0x02, 0x10 }, 0 },
    { 0x13, 0, {0}, 10 },                 // normal display on
};

// ST7789 (Waveshare 1.47" IPS, 172x320 in the controller's 240x320): portrait, RGB order, 16-bit color, inverted
// (an IPS panel shows true colors with inversion on).
__attribute__((unused)) static const init_t INIT_ST7789[] = {
    { 0x01, 0, {0}, 150 },                // software reset
    { 0x11, 0, {0}, 120 },                // sleep out
    { 0x36, 1, { 0x00 }, 0 },             // MADCTL: portrait, RGB
    { 0x3A, 1, { 0x55 }, 0 },             // 16 bits per pixel
    { 0xB2, 5, { 0x0C, 0x0C, 0x00, 0x33, 0x33 }, 0 },   // porch
    { 0xB7, 1, { 0x35 }, 0 },             // gate control
    { 0xBB, 1, { 0x35 }, 0 },             // VCOM
    { 0xC0, 1, { 0x2C }, 0 },
    { 0xC2, 1, { 0x01 }, 0 },
    { 0xC3, 1, { 0x13 }, 0 },             // VRH
    { 0xC4, 1, { 0x20 }, 0 },             // VDV
    { 0xC6, 1, { 0x0F }, 0 },             // 60 Hz
    { 0xD0, 2, { 0xA4, 0xA1 }, 0 },       // power control
    { 0xE0, 14, { 0xF0, 0x00, 0x04, 0x04, 0x04, 0x05, 0x29, 0x33, 0x3E, 0x38, 0x12, 0x12, 0x28, 0x30 }, 0 },
    { 0xE1, 14, { 0xF0, 0x07, 0x0A, 0x0D, 0x0B, 0x07, 0x28, 0x33, 0x3E, 0x36, 0x14, 0x14, 0x29, 0x32 }, 0 },
    { 0x21, 0, {0}, 0 },                  // inversion on
    { 0x13, 0, {0}, 10 },                 // normal display on
};

// ST7796 (Waveshare ESP32-S3-Touch-LCD-3.5, 320x480 IPS): Waveshare's own vendor sequence (its factory firmware's
// esp_lcd_st7796), portrait, BGR order, 16-bit color, inverted (IPS).
__attribute__((unused)) static const init_t INIT_ST7796[] = {
    { 0x01, 0, {0}, 120 },                // software reset
    { 0x11, 0, {0}, 120 },                // sleep out
    { 0x36, 1, { 0x48 }, 0 },             // MADCTL: portrait, mirrored in x (the factory firmware's mirror_x), BGR
    { 0x3A, 1, { 0x55 }, 0 },             // 16 bits per pixel
    { 0xF0, 1, { 0xC3 }, 0 },             // command set unlock
    { 0xF0, 1, { 0x96 }, 0 },
    { 0xB4, 1, { 0x01 }, 0 },
    { 0xB7, 1, { 0xC6 }, 0 },
    { 0xC0, 2, { 0x80, 0x45 }, 0 },
    { 0xC1, 1, { 0x13 }, 0 },
    { 0xC2, 1, { 0xA7 }, 0 },
    { 0xC5, 1, { 0x0A }, 0 },
    { 0xE8, 8, { 0x40, 0x8A, 0x00, 0x00, 0x29, 0x19, 0xA5, 0x33 }, 0 },
    { 0xE0, 14, { 0xD0, 0x08, 0x0F, 0x06, 0x06, 0x33, 0x30, 0x33, 0x47, 0x17, 0x13, 0x13, 0x2B, 0x31 }, 0 },
    { 0xE1, 14, { 0xD0, 0x0A, 0x11, 0x0B, 0x09, 0x07, 0x2F, 0x33, 0x47, 0x38, 0x15, 0x16, 0x2C, 0x32 }, 0 },
    { 0xF0, 1, { 0x3C }, 0 },             // command set lock
    { 0xF0, 1, { 0x69 }, 120 },
    { 0x21, 0, {0}, 0 },                  // inversion on
};

// The Freenove ESP32-S3 Display 4.0"'s ST7796 (FNK0104S, 320x480 IPS): the same vendor sequence, two panel
// difference confirmed on a board: MX only (0x00 showed mirrored text on the bench, 2026-12-06). Color order is BGR
// like the Waveshare's: with RGB, the red theme showed blue (2026-12-06).
__attribute__((unused)) static const init_t INIT_ST7796_FNV[] = {
    { 0x01, 0, {0}, 120 },                // software reset
    { 0x11, 0, {0}, 120 },                // sleep out
    { 0x36, 1, { 0x48 }, 0 },             // MADCTL: portrait, mirrored in x, BGR
    { 0x3A, 1, { 0x55 }, 0 },             // 16 bits per pixel
    { 0xF0, 1, { 0xC3 }, 0 },             // command set unlock
    { 0xF0, 1, { 0x96 }, 0 },
    { 0xB4, 1, { 0x01 }, 0 },
    { 0xB7, 1, { 0xC6 }, 0 },
    { 0xC0, 2, { 0x80, 0x45 }, 0 },
    { 0xC1, 1, { 0x13 }, 0 },
    { 0xC2, 1, { 0xA7 }, 0 },
    { 0xC5, 1, { 0x0A }, 0 },
    { 0xE8, 8, { 0x40, 0x8A, 0x00, 0x00, 0x29, 0x19, 0xA5, 0x33 }, 0 },
    { 0xE0, 14, { 0xD0, 0x08, 0x0F, 0x06, 0x06, 0x33, 0x30, 0x33, 0x47, 0x17, 0x13, 0x13, 0x2B, 0x31 }, 0 },
    { 0xE1, 14, { 0xD0, 0x0A, 0x11, 0x0B, 0x09, 0x07, 0x2F, 0x33, 0x47, 0x38, 0x15, 0x16, 0x2C, 0x32 }, 0 },
    { 0xF0, 1, { 0x3C }, 0 },             // command set lock
    { 0xF0, 1, { 0x69 }, 120 },
    { 0x21, 0, {0}, 0 },                  // inversion on (IPS)
};

// ILI9488 (ThingPulse Grande): over SPI it takes 18-bit color only (3 bytes a pixel), portrait with BGR order, as
// TFT_eSPI's ILI9488 setup sends it. The reset line is pulsed before this runs.
__attribute__((unused)) static const init_t INIT_ILI9488[] = {
    { 0x01, 0, {0}, 120 },                // software reset
    { 0xE0, 15, { 0x00, 0x03, 0x09, 0x08, 0x16, 0x0A, 0x3F, 0x78, 0x4C, 0x09, 0x0A, 0x08, 0x16, 0x1A, 0x0F }, 0 },
    { 0xE1, 15, { 0x00, 0x16, 0x19, 0x03, 0x0F, 0x05, 0x32, 0x45, 0x46, 0x04, 0x0E, 0x0D, 0x35, 0x37, 0x0F }, 0 },
    { 0xC0, 2, { 0x17, 0x15 }, 0 },       // power control 1
    { 0xC1, 1, { 0x41 }, 0 },             // power control 2
    { 0xC5, 3, { 0x00, 0x12, 0x80 }, 0 }, // VCOM
    { 0x36, 1, { 0x48 }, 0 },             // MADCTL: MX + BGR (portrait)
    { 0x3A, 1, { 0x66 }, 0 },             // 18 bits per pixel (the only SPI depth it takes)
    { 0xB0, 1, { 0x00 }, 0 },             // interface mode
    { 0xB1, 1, { 0xA0 }, 0 },             // frame rate 60 Hz
    { 0xB4, 1, { 0x02 }, 0 },             // 2-dot inversion
    { 0xB6, 3, { 0x02, 0x02, 0x3B }, 0 }, // display function
    { 0xB7, 1, { 0xC6 }, 0 },             // entry mode
    { 0xF7, 4, { 0xA9, 0x51, 0x2C, 0x82 }, 0 },
    { 0x20, 0, {0}, 0 },                  // inversion off
    { 0x11, 0, {0}, 120 },                // sleep out
};

// ST7796 on the CYD 3.5: the generic power-up (TFT_eSPI's ST7796 sequence), portrait, BGR order, 16-bit color,
// inversion off. Some batches want it on: `lcd invert on`.
__attribute__((unused)) static const init_t INIT_ST7796_CYD[] = {
    { 0x01, 0, {0}, 120 },                // software reset
    { 0x11, 0, {0}, 120 },                // sleep out
    { 0xF0, 1, { 0xC3 }, 0 },             // command set control: unlock
    { 0xF0, 1, { 0x96 }, 0 },
    { 0x36, 1, { 0x48 }, 0 },             // MADCTL: MX + BGR (portrait)
    { 0x3A, 1, { 0x55 }, 0 },             // 16 bits per pixel
    { 0xB4, 1, { 0x01 }, 0 },             // 1-dot inversion
    { 0xB6, 3, { 0x80, 0x02, 0x3B }, 0 }, // display function
    { 0xE8, 8, { 0x40, 0x8A, 0x00, 0x00, 0x29, 0x19, 0xA5, 0x33 }, 0 },
    { 0xC1, 1, { 0x06 }, 0 },             // power control 2
    { 0xC2, 1, { 0xA7 }, 0 },             // power control 3
    { 0xC5, 1, { 0x18 }, 120 },           // VCOM
    { 0xE0, 14, { 0xF0, 0x09, 0x0B, 0x06, 0x04, 0x15, 0x2F, 0x54, 0x42, 0x3C, 0x17, 0x14, 0x18, 0x1B }, 0 },
    { 0xE1, 14, { 0xE0, 0x09, 0x0B, 0x06, 0x04, 0x03, 0x2B, 0x43, 0x42, 0x3B, 0x16, 0x14, 0x17, 0x1B }, 120 },
    { 0xF0, 1, { 0x3C }, 0 },             // lock again
    { 0xF0, 1, { 0x69 }, 120 },
    { 0x20, 0, {0}, 0 },                  // inversion off
};

typedef struct {
    const char *name, *size;
    int w, h, xofs, yofs;                 // panel size and where it sits in the controller's memory
    int bl;                               // backlight GPIO
    bool bl_low;                          // backlight on when the pin is low
    int hz;                               // write clock
    const init_t *init;
    size_t n_init;
    bool rgb666;                          // 18-bit color on the wire (ILI9488 over SPI)
} panel_t;

__attribute__((unused)) static const panel_t KOKO = { "240x320 ILI9341", "240x320", 240, 320, 0, 0, 8, false, CLK_WRITE_HZ, INIT_ILI9341,
                              sizeof(INIT_ILI9341) / sizeof(INIT_ILI9341[0]), false };
__attribute__((unused)) static const panel_t MINI = { "128x128 ST7735", "128x128", 128, 128, 2, 3, 5, true, CLK_WRITE_HZ, INIT_ST7735,
                              sizeof(INIT_ST7735) / sizeof(INIT_ST7735[0]), false };
__attribute__((unused)) static const panel_t WS147 = { "172x320 ST7789", "172x320", 172, 320, 34, 0, 22, false, 40000000,
                              INIT_ST7789, sizeof(INIT_ST7789) / sizeof(INIT_ST7789[0]), false };
__attribute__((unused)) static const panel_t WS35 = { "320x480 ST7796", "320x480", 320, 480, 0, 0, 6, false, 40000000,
                              INIT_ST7796, sizeof(INIT_ST7796) / sizeof(INIT_ST7796[0]), false };
__attribute__((unused)) static const panel_t WS147_C5 = { "172x320 ST7789", "172x320", 172, 320, 34, 0, 10, false, 40000000,
                              INIT_ST7789, sizeof(INIT_ST7789) / sizeof(INIT_ST7789[0]), false };
// LilyGO T-Display C5: 1.9" 170x320 ST7789, centered at column 35 of the controller's 240; pin 25 powers the backlight.
__attribute__((unused)) static const panel_t TDC5 = { "170x320 ST7789", "170x320", 170, 320, 35, 0, 25, false, 40000000,
                              INIT_ST7789, sizeof(INIT_ST7789) / sizeof(INIT_ST7789[0]), false };
// Freenove ESP32-S3 Display 4.0": backlight GPIO 45, high is on (Freenove's own setup). 40 MHz to start — Freenove
// run the panel at 80, but 5 fps of 16-row strips never needs it, and 40 is what the WS35's same controller ships at.
__attribute__((unused)) static const panel_t FNV40 = { "320x480 ST7796", "320x480", 320, 480, 0, 0, 45, false, 40000000,
                              INIT_ST7796_FNV, sizeof(INIT_ST7796_FNV) / sizeof(INIT_ST7796_FNV[0]), false };
// ThingPulse Grande: backlight GPIO 32, high is on. 26 MHz: its pins go through the GPIO matrix (not SPI2's own).
__attribute__((unused)) static const panel_t TPG = { "320x480 ILI9488", "320x480", 320, 480, 0, 0, 32, false, 26666666,
                              INIT_ILI9488, sizeof(INIT_ILI9488) / sizeof(INIT_ILI9488[0]), true };
// CYD 2.8: backlight GPIO 21, high is on. 40 MHz: its panel pins are HSPI's own (IO_MUX), not routed.
__attribute__((unused)) static const panel_t CYD28 = { "240x320 ILI9341", "240x320", 240, 320, 0, 0, 21, false, 40000000,
                              INIT_ILI9341, sizeof(INIT_ILI9341) / sizeof(INIT_ILI9341[0]), false };
// The USB-C CYD 2.8's ST7789: the generic ST7789 setup, but inversion off (bench 2026-12-16: on showed reversed colors).
__attribute__((unused)) static const init_t INIT_ST7789_CYD[] = {
    { 0x01, 0, {0}, 150 },                // software reset
    { 0x11, 0, {0}, 120 },                // sleep out
    { 0x36, 1, { 0x00 }, 0 },             // MADCTL: portrait, RGB
    { 0x3A, 1, { 0x55 }, 0 },             // 16 bits per pixel
    { 0xB2, 5, { 0x0C, 0x0C, 0x00, 0x33, 0x33 }, 0 },   // porch
    { 0xB7, 1, { 0x35 }, 0 },             // gate control
    { 0xBB, 1, { 0x35 }, 0 },             // VCOM
    { 0xC0, 1, { 0x2C }, 0 },
    { 0xC2, 1, { 0x01 }, 0 },
    { 0xC3, 1, { 0x13 }, 0 },             // VRH
    { 0xC4, 1, { 0x20 }, 0 },             // VDV
    { 0xC6, 1, { 0x0F }, 0 },             // 60 Hz
    { 0xD0, 2, { 0xA4, 0xA1 }, 0 },       // power control
    { 0xE0, 14, { 0xF0, 0x00, 0x04, 0x04, 0x04, 0x05, 0x29, 0x33, 0x3E, 0x38, 0x12, 0x12, 0x28, 0x30 }, 0 },
    { 0xE1, 14, { 0xF0, 0x07, 0x0A, 0x0D, 0x0B, 0x07, 0x28, 0x33, 0x3E, 0x36, 0x14, 0x14, 0x29, 0x32 }, 0 },
    { 0x20, 0, {0}, 0 },                  // inversion off
    { 0x13, 0, {0}, 10 },                 // normal display on
};
// CYD 2.8 with USB-C (panel marked TPM408-2.8): an ST7789, not an ILI9341. Its ID read (0xD3) comes back all zeros,
// where the ILI9341 answers 9341. RGB order, inversion off (bench 2026-12-16). Same pins and backlight as the CYD 2.8.
__attribute__((unused)) static const panel_t CYD28_ST = { "240x320 ST7789", "240x320", 240, 320, 0, 0, 21, false, 40000000,
                              INIT_ST7789_CYD, sizeof(INIT_ST7789_CYD) / sizeof(INIT_ST7789_CYD[0]), false };
// Marauder v6.1 (4-in-1 screen chip): backlight GPIO 32, high is on. 26 MHz: SPI2 reaches VSPI's pins through the
// GPIO matrix, as on the Grande.
__attribute__((unused)) static const panel_t MV6 = { "240x320 ILI9341", "240x320", 240, 320, 0, 0, 32, false, 26666666,
                              INIT_ILI9341, sizeof(INIT_ILI9341) / sizeof(INIT_ILI9341[0]), false };
// CYD 3.5: backlight GPIO 27, high is on.
__attribute__((unused)) static const panel_t CYD35 = { "320x480 ST7796", "320x480", 320, 480, 0, 0, 27, false, 40000000,
                              INIT_ST7796_CYD, sizeof(INIT_ST7796_CYD) / sizeof(INIT_ST7796_CYD[0]), false };

static const panel_t *s_panel;
/// Either Waveshare 1.47 (C6 or C5): its card slot stays unused.
__attribute__((unused)) static bool is_ws147(void) { return s_panel == &WS147 || s_panel == &WS147_C5; }
static spi_device_handle_t s_dev;
static bool s_bus;
static bool s_sd_cs;                 // the microSD slot's chip select read pulled up when the bus opened
static bool s_touch_cs;              // the XPT2046 touch select read pulled up when the bus opened (Koko V8, AWOK)
static SemaphoreHandle_t s_bus_lock; // the panel and the microSD card take turns on the bus (sdrun.c)
static uint16_t *s_strip;            // SH rows of pixels, byte-swapped for the wire
static uint8_t *s_strip3;            // the same strip as 18-bit color, 3 bytes a pixel (rgb666 panels)
static uint32_t s_hash[LCD_STRIPS];  // what each strip on the panel holds now
static TaskHandle_t s_task;
static lcd_fill_fn s_fill;
static const char *s_board = "", *s_version = "";
static volatile bool s_stealth;
static volatile uint32_t s_alert_since, s_alert_until;
static char s_alert_label[13];
static volatile uint32_t s_alert_rgb;
static volatile bool s_alert_police;
static uint32_t s_t0;
static volatile uint8_t s_page;      // touch boards: which page shows (swipe), 0 = the dashboard
static bool s_touch_ok;              // a touch panel answered: the pages and the hints show
static lcd_touch_fn s_touch_fn;
static volatile uint8_t s_theme;     // color theme (lcd_set_theme)
static volatile int8_t s_zoom = -1;  // head: the crow being renamed (index into the list), -1 = none
static volatile bool s_edit_take;    // head: a crow was just tapped; the next frame copies it into s_edit
static lcd_node_t s_edit;            // head: the crow being renamed, as it was at the tap
static char s_edit_buf[CROW_NICK + 1];
static volatile bool s_renaming;     // head: the open crow's rename screen shows (else its details)
static lcd_rename_fn s_rename_fn;
static volatile uint8_t s_pages = 3; // touch boards: pages a swipe goes through (head: crow pages + 2)
static volatile uint8_t s_roost_taps;      // head: taps on the title bar so far (5 = roost)
static volatile bool s_iss_show;           // head: the ISS splash is on the grid (the station is overhead)
static volatile bool s_iss_hidden;         // head: a tap put it away for this pass
static volatile uint32_t s_roost_tap_ms;   // the last of them
static volatile uint32_t s_roost_at;   // the head's roost began (ms), 0 = not roosting
static volatile bool s_head;         // the last frame was the head's (node grid on page 0, theme tap on page 2)
static volatile uint8_t s_head_nodes;
#define SAVER_IDLE_MS 60000u
static volatile uint32_t s_input_ms;  // head: the last touch (or alert): the MurderNet screensaver starts 1 min after it
static volatile bool s_saver_on;      // head: the screensaver is showing
static volatile bool s_saver_tap;     // head: the touch now down woke the screensaver: its release does nothing else
static bool s_tp_flip_x, s_tp_flip_y;
static volatile bool s_rot180, s_rot_dirty;   // hub screens turned 180 degrees; dirty = the panel hasn't been told yet
static volatile bool s_invert;       // colors inverted (0x21): some CYD batches' panels need it
static volatile bool s_invert_set;   // s_invert was set (saved or typed): send it at start, even "off" over an init's 0x21
static bool s_tp_loose;               // the CYD 2.8's bit-banged resistive touch: lighter presses count, looser swipes
static bool s_tp_mirror_x;           // the panel's own touch runs right to left (the USB-C CYD 2.8): taps and swipes
static bool s_tp_mirror_y;           // the panel's own touch runs bottom to top (the CYD 3.5's XPT2046)
static bool s_tp_swap;               // resistive touch: X and Y swapped (some CYD batches)
static volatile bool s_tp_want;      // the touch waits for the shared bus: the screen lets it in between strips

// Channel activity from AP sightings (14 × 2.4 GHz, then 28 × 5 GHz). The counts themselves come from apcount via the
// fill callback; "+N new" is the session count now minus ten seconds ago.
static volatile uint8_t s_act[LCD_ACT_N];
static uint32_t s_session_at[10];   // session count at the start of each of the last ten seconds

static uint32_t now_ms(void) { return (uint32_t)(esp_timer_get_time() / 1000); }

#if CONFIG_IDF_TARGET_ESP32S3
// The S3 3.5's panel goes through ESP-IDF's LCD panel IO, the way Waveshare's factory firmware drives it (a plain
// spi_master path sent the same bytes and the panel stayed dark on the bench, 2026-11-10).
static esp_lcd_panel_io_handle_t s_io;
static volatile bool s_io_busy;          // a strip is on the wire (DMA)
static uint16_t *s_io_buf[2];            // drawn into in turn: the next strip draws while the last one sends
static const uint16_t *s_io_inflight;
static bool io_done_cb(esp_lcd_panel_io_handle_t io, esp_lcd_panel_io_event_data_t *ed, void *ctx) {
    s_io_busy = false;
    return false;
}
// A strip takes about a millisecond on the wire: spinning beats sleeping until the next tick (10 ms).
static void io_wait(void) {
    int64_t t0 = esp_timer_get_time();
    while (s_io_busy && esp_timer_get_time() - t0 < 100000) { }
    s_io_busy = false;
}
#endif

// ── SPI ──
static esp_err_t send(bool data, const void *buf, size_t n) {
    if (!n) return ESP_OK;
    gpio_set_level(PIN_DC, data);
    spi_transaction_t t = { .length = n * 8, .tx_buffer = buf };
    return spi_device_polling_transmit(s_dev, &t);
}
static esp_err_t cmd(uint8_t c, const uint8_t *p, size_t n) {
#if CONFIG_IDF_TARGET_ESP32S3
    if (s_io) return esp_lcd_panel_io_tx_param(s_io, c, n ? p : NULL, n);
#endif
    esp_err_t e = send(false, &c, 1);
    return e == ESP_OK ? send(true, p, n) : e;
}

// Command `c`, then `n` (≤ 4) bytes back with CS held low across both. On a 3-wire device the answer comes back on MOSI.
__attribute__((unused)) static esp_err_t read_reg(uint8_t c, uint8_t *out, size_t n, bool three_wire) {
    if (spi_device_acquire_bus(s_dev, portMAX_DELAY) != ESP_OK) return ESP_FAIL;
    gpio_set_level(PIN_DC, 0);
    spi_transaction_t t = { .length = 8, .flags = SPI_TRANS_USE_TXDATA | SPI_TRANS_CS_KEEP_ACTIVE };
    t.tx_data[0] = c;
    esp_err_t e = spi_device_polling_transmit(s_dev, &t);
    if (e == ESP_OK) {
        gpio_set_level(PIN_DC, 1);
        spi_transaction_t r = { .length = three_wire ? 0 : n * 8, .rxlength = n * 8,
                                .flags = SPI_TRANS_USE_RXDATA | (three_wire ? 0 : SPI_TRANS_USE_TXDATA) };
        e = spi_device_polling_transmit(s_dev, &r);
        memcpy(out, r.rx_data, n);
    }
    spi_device_release_bus(s_dev);
    return e;
}

__attribute__((unused)) static esp_err_t add_device(int hz, bool three_wire) {
    if (s_dev) { spi_bus_remove_device(s_dev); s_dev = NULL; }
    spi_device_interface_config_t dc = { .clock_speed_hz = hz, .mode = 0, .spics_io_num = PIN_CS, .queue_size = 1,
                                         .flags = three_wire ? SPI_DEVICE_3WIRE | SPI_DEVICE_HALFDUPLEX : 0 };
    return spi_bus_add_device(HOST, &dc, &s_dev);
}

__attribute__((unused)) static void bus_release(void) {
    if (s_dev) { spi_bus_remove_device(s_dev); s_dev = NULL; }
    if (s_bus) { spi_bus_free(HOST); s_bus = false; }
    s_sd_cs = false;
    const int PINS[] = { PIN_MISO, PIN_MOSI, PIN_SCLK, PIN_CS, PIN_DC, PIN_RST, PIN_TOUCH_CS, PIN_SD_CS };
    for (size_t i = 0; i < sizeof(PINS) / sizeof(PINS[0]); i++) if (PINS[i] >= 0) gpio_reset_pin(PINS[i]);
}

// Input only, internal pull-down: a pin that still reads high has an external pull-up (a chip select's idle state).
__attribute__((unused)) static bool pulled_up(int gpio) {
    if (gpio < 0) return false;
    gpio_config_t io = { .pin_bit_mask = 1ULL << gpio, .mode = GPIO_MODE_INPUT, .pull_down_en = GPIO_PULLDOWN_ENABLE };
    gpio_config(&io);
    esp_rom_delay_us(200);
    int high = 0;
    for (int i = 0; i < 5; i++) { high += gpio_get_level(gpio); esp_rom_delay_us(50); }
    gpio_reset_pin(gpio);
    return high >= 4;
}

// Only when one of the bus's chip selects already reads pulled up: never drive these pins on a board without them.
// Opens the bus and holds every pulled-up select other than the panel's at its resting (deselected) level.
// `hand_picked`: the owner picked this board by hand (`board <id>`), or its chip and flash match the Mini v3 MK. Some builds of a board leave the pull-ups off (the
// Marauder Mini v3 MK: panel CS 23 and SD CS 10 both float, bench 2026-11-24), so the pick is trusted and the bus opened
// with the board's own panel and card selects.
__attribute__((unused)) static bool bus_open(const char *who, bool touch_too, bool hand_picked) {
    bool cs = pulled_up(PIN_CS), tcs = touch_too && pulled_up(PIN_TOUCH_CS), sdcs = pulled_up(PIN_SD_CS);
    ESP_LOGI(TAG, "%s probe: pulled up CS %d=%d, touch CS %d=%d, SD CS %d=%d", who, PIN_CS, cs, PIN_TOUCH_CS, tcs,
             PIN_SD_CS, sdcs);
    if (!cs && !tcs && !sdcs) {
        if (!hand_picked) return false;
        ESP_LOGI(TAG, "%s: no pull-ups, picked by hand or a Mini v3 MK signature: opening the bus anyway", who);
        cs = true;
        sdcs = PIN_SD_CS >= 0;
    }
    if (tcs) { gpio_set_direction(PIN_TOUCH_CS, GPIO_MODE_OUTPUT); gpio_set_level(PIN_TOUCH_CS, 1); }
    if (sdcs) { gpio_set_direction(PIN_SD_CS, GPIO_MODE_OUTPUT); gpio_set_level(PIN_SD_CS, 1); }
    s_sd_cs = sdcs;
    s_touch_cs = tcs;
    if (sdcs) {
        // A microSD card that the last boot put in SPI mode (a warm reset never powers it down) can keep driving MISO
        // and garble the panel's ID read. Clocks with every select high make it let go of the line.
        gpio_set_direction(PIN_CS, GPIO_MODE_OUTPUT); gpio_set_level(PIN_CS, 1);
        gpio_set_direction(PIN_MOSI, GPIO_MODE_OUTPUT); gpio_set_level(PIN_MOSI, 1);
        gpio_set_direction(PIN_SCLK, GPIO_MODE_OUTPUT);
        for (int i = 0; i < 80; i++) {
            gpio_set_level(PIN_SCLK, 1); esp_rom_delay_us(4);
            gpio_set_level(PIN_SCLK, 0); esp_rom_delay_us(4);
        }
    }
    spi_bus_config_t bc = { .mosi_io_num = PIN_MOSI, .miso_io_num = PIN_MISO, .sclk_io_num = PIN_SCLK,
                            .quadwp_io_num = -1, .quadhd_io_num = -1, .max_transfer_sz = LCD_W * SH * 2 + 16 };
    if (spi_bus_initialize(HOST, &bc, SPI_DMA_CH_AUTO) != ESP_OK) { bus_release(); return false; }
    s_bus = true;
    gpio_set_direction(PIN_DC, GPIO_MODE_OUTPUT);
    gpio_set_level(PIN_DC, 1);
    return true;
}

__attribute__((unused)) static bool is_ili9341(const uint8_t *id) { return id[1] == 0x93 && id[2] == 0x41; }

bool lcd_probe_koko(bool stored) {
#if !CONFIG_IDF_TARGET_ESP32C5
    (void)stored;
    return false;
#else
    if (s_bus) return s_panel == &KOKO;
#if defined(MURDER_AWOK_HUB)
    // AWOK hub build (env awok-hub): that board, no probing. Its XPT2046 (CS 3) reads all ones unless GPIO 9 is low
    // (bench 2026-12-13); CS 3 may float, so the touch select is driven whether or not it reads pulled up.
    // Set up as input and output so it can be read back in a log.
    gpio_config_t g9 = { .pin_bit_mask = 1ULL << 9, .mode = GPIO_MODE_INPUT_OUTPUT, .pull_down_en = GPIO_PULLDOWN_ENABLE };
    gpio_config(&g9);
    gpio_set_level(9, 0);
    if (!bus_open("awok lcd", true, true)) return false;
    gpio_set_direction(PIN_TOUCH_CS, GPIO_MODE_OUTPUT);
    gpio_set_level(PIN_TOUCH_CS, 1);
    s_touch_cs = true;
    stored = true;
#else
    if (!bus_open("koko lcd", true, false)) return false;
#endif
    if (add_device(CLK_READ_HZ, false) != ESP_OK) { bus_release(); return false; }
    uint8_t id[4] = {0};
    read_reg(0xD3, id, 4, false);   // ID4: dummy, 00, 93, 41
    bool ok = is_ili9341(id + 1) || is_ili9341(id);
    if (!ok) {
        // Panels that only answer ID4 one byte at a time, indexed through the undocumented 0xD9 register.
        uint8_t b[3] = {0};
        for (int i = 0; i < 3; i++) {
            const uint8_t idx = (uint8_t)(0x10 + i + 1);
            cmd(0xD9, &idx, 1);
            uint8_t v = 0;
            read_reg(0xD3, &v, 1, false);
            b[i] = v;
        }
        ESP_LOGI(TAG, "koko lcd probe: ID4 indexed %02x %02x %02x", b[0], b[1], b[2]);
        ok = is_ili9341(b);
    }
    ESP_LOGI(TAG, "koko lcd probe: ID4 %02x %02x %02x %02x -> %s", id[0], id[1], id[2], id[3],
             ok ? "ILI9341" : stored ? "no ID read, picked by hand" : "none");
    // A board picked by hand (`board koko_v8` / `board awok_dual_c5`) drives the panel even when it can't be read back.
    if ((!ok && !stored) || add_device(KOKO.hz, false) != ESP_OK) { bus_release(); return false; }
    s_panel = &KOKO;
    return true;
#endif
}

bool lcd_probe_mini(bool stored, bool hand_picked) {
#if !CONFIG_IDF_TARGET_ESP32C5
    (void)stored; (void)hand_picked;
    return false;
#else
    if (s_bus) return s_panel == &MINI;
    if (!bus_open("mini lcd", false, hand_picked)) return false;
    // The ST7735 answers only on its one data line: 3-wire on the bus's MOSI. RDID1 (DAh) is one byte with no dummy
    // clock; RDDID (04h) is one dummy clock, then 24 bits. Some modules also bring it out on MISO (4-wire).
    uint8_t r[4] = {0};
    bool ok = false;
    if (add_device(CLK_READ_HZ / 2, true) == ESP_OK) {
        read_reg(0xDA, r, 1, true);
        ok = r[0] == 0x7C;
        ESP_LOGI(TAG, "mini lcd probe: RDID1 3-wire %02x", r[0]);
        if (!ok) {
            read_reg(0x04, r, 4, true);
            uint32_t raw = (uint32_t)r[0] << 24 | (uint32_t)r[1] << 16 | (uint32_t)r[2] << 8 | r[3];
            ok = ((raw >> 23) & 0xFF) == 0x7C;
            ESP_LOGI(TAG, "mini lcd probe: RDDID 3-wire raw %08lx", (unsigned long)raw);
        }
    }
    if (!ok && add_device(CLK_READ_HZ / 2, false) == ESP_OK) {
        read_reg(0xDA, r, 1, false);
        ok = r[0] == 0x7C;
        ESP_LOGI(TAG, "mini lcd probe: RDID1 4-wire %02x", r[0]);
    }
    // A panel that can't be read back still counts when the board was told it is a Mini (`board marauder_mini_v3`).
    ESP_LOGI(TAG, "mini lcd probe: %s", ok ? "ST7735" : stored ? "no ID read, stored identity says Mini" : "none");
    if ((!ok && !stored) || add_device(MINI.hz, false) != ESP_OK) { bus_release(); return false; }
    s_panel = &MINI;
    return true;
#endif
}

// What a pin reads with each internal pull, never driven: L = held low, H = held high, F = floating (follows the pull).
__attribute__((unused)) static char pin_state(int gpio) {
    int v[2];
    for (int k = 0; k < 2; k++) {
        gpio_config_t io = { .pin_bit_mask = 1ULL << gpio, .mode = GPIO_MODE_INPUT,
                             .pull_up_en = k ? GPIO_PULLUP_ENABLE : GPIO_PULLUP_DISABLE,
                             .pull_down_en = k ? GPIO_PULLDOWN_DISABLE : GPIO_PULLDOWN_ENABLE };
        gpio_config(&io);
        esp_rom_delay_us(200);
        int high = 0;
        for (int i = 0; i < 5; i++) { high += gpio_get_level(gpio); esp_rom_delay_us(50); }
        v[k] = high >= 3;
    }
    gpio_reset_pin(gpio);
    return v[0] && v[1] ? 'H' : !v[0] && !v[1] ? 'L' : 'F';
}

static char s_probe_note[112];   // what the last board probe saw, for `board`
const char *lcd_probe_note(void) { return s_probe_note; }

bool lcd_probe_waveshare(bool stored) {
#if !CONFIG_IDF_TARGET_ESP32C6 && !CONFIG_IDF_TARGET_ESP32C5
    (void)stored;
    return false;
#else
    if (s_bus) return is_ws147();
#if CONFIG_IDF_TARGET_ESP32C6
    const panel_t *panel = &WS147;
    s_pins = &PINS_WS147;
    static const int SENSE[] = { 4, 5, 14, 15, 21, 22 };
#else
    const panel_t *panel = &WS147_C5;
    s_pins = &PINS_WS147_C5;
    static const int SENSE[] = { 4, 5, 6, 10, 23, 24 };
#endif
    char line[64], st[sizeof(SENSE)];
    int n = 0;
    for (size_t i = 0; i < sizeof(SENSE) / sizeof(SENSE[0]); i++) {
        st[i] = pin_state(SENSE[i]);
        n += snprintf(line + n, sizeof(line) - (size_t)n, " %d=%c", SENSE[i], st[i]);
    }
    // The board's signature without its panel's help (its data line is write-only, so the ID read gets nothing back):
    // the card slot's pull-ups on SD CS 4 and MISO 5, the backlight transistor's pull-down on 22, and the C6FH4
    // (QFN32, flash in the package) Waveshare builds it on. Bench 2026-11-05.
    uint32_t pkg = esp_efuse_get_pkg_ver();
#if CONFIG_IDF_TARGET_ESP32C6
    bool sig = st[0] == 'H' && st[1] == 'H' && st[5] == 'L' && pkg == 1;
#else
    // C5: the same slot pull-ups on 4 and 5 plus the card's DI pull-up on MOSI 6, while the backlight (10), panel CS
    // (23) and DC (24) float. Every other C5 screen board (AWOK Dual C5, Koko V8, Mini v3) has a pull-up on 23 and
    // never gets this far. Bench 2026-11-10.
    bool sig = st[0] == 'H' && st[1] == 'H' && st[2] == 'H' && st[3] == 'F' && st[4] == 'F' && st[5] == 'F';
#endif
    n += snprintf(line + n, sizeof(line) - (size_t)n, " pkg=%lu", (unsigned long)pkg);
    ESP_LOGI(TAG, "waveshare lcd probe: pins%s", line);
    snprintf(s_probe_note, sizeof(s_probe_note), "waveshare pins%s", line);
    if (!bus_open("waveshare lcd", false, false)) {
        strlcat(s_probe_note, " gate closed", sizeof(s_probe_note));
        s_pins = &PINS_C5;
        return false;
    }
    // The panel's reset line: a hardware reset, then the ID read. RDDID (04h) is one dummy clock, then 24 bits; RDID1
    // (DAh) one byte. The ST7789 answers on its one data line (3-wire on the bus's MOSI).
    gpio_set_direction(PIN_RST, GPIO_MODE_OUTPUT);
    gpio_set_level(PIN_RST, 1); esp_rom_delay_us(1000);
    gpio_set_level(PIN_RST, 0); esp_rom_delay_us(10000);
    gpio_set_level(PIN_RST, 1); vTaskDelay(pdMS_TO_TICKS(120));
    uint8_t r[4] = {0};
    bool ok = false;
    if (add_device(CLK_READ_HZ / 2, true) == ESP_OK) {
        read_reg(0xDA, r, 1, true);
        uint8_t id1 = r[0];
        read_reg(0x04, r, 4, true);
        uint32_t raw = (uint32_t)r[0] << 24 | (uint32_t)r[1] << 16 | (uint32_t)r[2] << 8 | r[3];
        uint32_t id = (raw >> 7) & 0xFFFFFF;
        ok = id1 == 0x85 || (id >> 16) == 0x85;   // an ST7789 that answers
        ESP_LOGI(TAG, "waveshare lcd probe: RDID1 %02x, RDDID raw %08lx (id %06lx)", id1, (unsigned long)raw, (unsigned long)id);
        size_t k = strlen(s_probe_note);
        snprintf(s_probe_note + k, sizeof(s_probe_note) - k, " id1=%02x rddid=%08lx", id1, (unsigned long)raw);
    }
    ESP_LOGI(TAG, "waveshare lcd probe: %s", ok ? "ST7789" : sig ? "board signature" :
             stored ? "no ID read, stored identity says Waveshare" : "none");
    {
        size_t k = strlen(s_probe_note);
        snprintf(s_probe_note + k, sizeof(s_probe_note) - k, " -> %s", ok ? "id" : sig ? "signature" : stored ? "stored" : "none");
    }
    ok = ok || sig;
    if ((!ok && !stored) || add_device(panel->hz, false) != ESP_OK) { bus_release(); s_pins = &PINS_C5; return false; }
    s_panel = panel;
    return true;
#endif
}

bool lcd_probe_tdisplay_c5(void) {
#if !CONFIG_IDF_TARGET_ESP32C5
    return false;
#else
    if (s_bus) return s_panel == &TDC5;
    s_pins = &PINS_TDC5;
    spi_bus_config_t bc = { .mosi_io_num = PIN_MOSI, .miso_io_num = -1, .sclk_io_num = PIN_SCLK,
                            .quadwp_io_num = -1, .quadhd_io_num = -1, .max_transfer_sz = LCD_W * SH * 2 + 16 };
    if (spi_bus_initialize(HOST, &bc, SPI_DMA_CH_AUTO) != ESP_OK) { s_pins = &PINS_C5; return false; }
    s_bus = true;
    gpio_set_direction(PIN_DC, GPIO_MODE_OUTPUT);
    gpio_set_level(PIN_DC, 1);
    gpio_set_direction(PIN_RST, GPIO_MODE_OUTPUT);
    gpio_set_level(PIN_RST, 1); esp_rom_delay_us(1000);
    gpio_set_level(PIN_RST, 0); esp_rom_delay_us(10000);
    gpio_set_level(PIN_RST, 1); vTaskDelay(pdMS_TO_TICKS(120));
    // Logged only: the gauge already proved the board, the panel ID just helps a bench read.
    if (add_device(CLK_READ_HZ / 2, true) == ESP_OK) {
        uint8_t r[4] = {0};
        read_reg(0xDA, r, 1, true);
        uint8_t id1 = r[0];
        read_reg(0x04, r, 4, true);
        uint32_t raw = (uint32_t)r[0] << 24 | (uint32_t)r[1] << 16 | (uint32_t)r[2] << 8 | r[3];
        ESP_LOGI(TAG, "t-display c5 lcd: RDID1 %02x, RDDID raw %08lx", id1, (unsigned long)raw);
        snprintf(s_probe_note, sizeof(s_probe_note), "tdisplay_c5 id1=%02x rddid=%08lx", id1, (unsigned long)raw);
    }
    if (add_device(TDC5.hz, false) != ESP_OK) { bus_release(); s_pins = &PINS_C5; return false; }
    s_panel = &TDC5;
    return true;
#endif
}

// ── Waveshare ESP32-S3-Touch-LCD-3.5: I2C fingerprint, the panel through esp_lcd, touch and battery ──
// (The I2C helpers here also serve the ThingPulse Grande's FT6236 on the ESP32.)
#if CONFIG_IDF_TARGET_ESP32S3 || CONFIG_IDF_TARGET_ESP32
#define WS35_SDA 8
#define WS35_SCL 7
#define WS35_MOSI 1
#define WS35_SCLK 5
#define WS35_DC 3
#define FT6336_ADDR  0x38
#define AXP2101_ADDR 0x34
#define TCA9554_ADDR 0x20
static i2c_master_bus_handle_t s_i2c;
static i2c_master_dev_handle_t s_ft;
__attribute__((unused)) static i2c_master_dev_handle_t s_axp, s_tca;

static esp_err_t i2c_rd(i2c_master_dev_handle_t d, uint8_t reg, uint8_t *out, size_t n) {
    return i2c_master_transmit_receive(d, &reg, 1, out, n, 30);
}
__attribute__((unused)) static esp_err_t i2c_wr(i2c_master_dev_handle_t d, uint8_t reg, uint8_t v) {
    uint8_t b[2] = { reg, v };
    return i2c_master_transmit(d, b, 2, 30);
}
static i2c_master_dev_handle_t i2c_dev(uint8_t addr) {
    i2c_master_dev_handle_t d = NULL;
    i2c_device_config_t dc = { .dev_addr_length = I2C_ADDR_BIT_LEN_7, .device_address = addr, .scl_speed_hz = 400000 };
    return i2c_master_bus_add_device(s_i2c, &dc, &d) == ESP_OK ? d : NULL;
}
// Both lines read high against the internal pull-downs: the bus's own pull-ups. Nothing is clocked on a board without.
__attribute__((unused)) static bool ws35_i2c_pulled_up(void) {
    gpio_config_t io = { .pin_bit_mask = (1ULL << WS35_SDA) | (1ULL << WS35_SCL), .mode = GPIO_MODE_INPUT,
                         .pull_down_en = GPIO_PULLDOWN_ENABLE };
    gpio_config(&io);
    esp_rom_delay_us(50);
    bool up = gpio_get_level(WS35_SDA) && gpio_get_level(WS35_SCL);
    gpio_reset_pin(WS35_SDA);
    gpio_reset_pin(WS35_SCL);
    return up;
}

#endif

// ── touch: tap (dismiss an alert), swipe left / right (pages), hold (stealth on / off) ──
// FT6336 (S3 3.5) and CST816 (T-Display C5) report the same way from register 0x02: points, X high / low, Y high / low.
#if CONFIG_IDF_TARGET_ESP32S3 || CONFIG_IDF_TARGET_ESP32C5 || CONFIG_IDF_TARGET_ESP32
#define TOUCH_PAGES 3
static i2c_master_dev_handle_t s_tp;
#endif
#if CONFIG_IDF_TARGET_ESP32S3 || CONFIG_IDF_TARGET_ESP32C5 || CONFIG_IDF_TARGET_ESP32
// One touch reading in screen pixels: 1 = pressed at x, y; 0 = not pressed; -1 = no reading this time.
typedef int (*touch_read_fn)(int *x, int *y);
static touch_read_fn s_tp_read;
static bool s_tp_any_axis;   // resistive panels whose axes aren't mapped: a swipe either way flips the page
static bool s_tp_awake;   // the CST816 answered once and was told to stay awake
static int i2c_touch_read(int *x, int *y) {
    uint8_t t[5], reg = 0x02;
    if (i2c_master_transmit_receive(s_tp, &reg, 1, t, 5, 30) != ESP_OK) return -1;
    if (!s_tp_awake) {
        s_tp_awake = true;
        const uint8_t no_sleep[2] = { 0xFE, 0x01 };   // CST816: no auto sleep from now on (FT6336 ignores it)
#if CONFIG_IDF_TARGET_ESP32C5
        (void)i2c_master_transmit(s_tp, no_sleep, 2, 30);
#endif
        ESP_LOGI(TAG, "touch: panel answered");
    }
    int n = t[0] & 0x0F;
    if (n < 1 || n > 2) return 0;
    *x = ((t[1] & 0x0F) << 8) | t[2];
    *y = ((t[3] & 0x0F) << 8) | t[4];
    return 1;
}
static int s_tp_n;   // readings in the current press (the release log)
static void touch_task(void *arg) {
    (void)arg;
    bool down = false, held = false;
    int x0 = 0, y0 = 0, x = 0, y = 0;
    uint32_t t0 = 0, last_seen = 0;
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(25));
        int px = 0, py = 0, r = s_tp_read(&px, &py);
        const int PW = s_panel ? s_panel->w : LCD_W, PH = s_panel ? s_panel->h : LCD_H;   // this panel's size
        if (r == 1 && s_tp_mirror_x) px = PW - 1 - px;
        if (r == 1 && s_tp_mirror_y) py = PH - 1 - py;
        if (r == 1 && s_rot180) { px = PW - 1 - px; py = PH - 1 - py; }   // the panel is turned over
        uint32_t now = now_ms();
        if (r < 0 && down && now - last_seen > 150) r = 0;   // gone quiet mid-touch: the finger lifted
        if (r < 0) continue;
        if (r == 0 && down && now - last_seen < 120) continue;   // contact flickers mid-swipe on resistive glass: not a lift yet
        if (s_roost_at) continue;   // roosting: nothing more to do
        if (r == 1) last_seen = now;
        if (r == 1) {
            x = px;
            y = py;
            if (!down && s_saver_on) { s_saver_tap = true; if (s_task) xTaskNotifyGive(s_task); }
            s_input_ms = now;
            if (!down) { down = true; held = false; x0 = x; y0 = y; t0 = now; s_tp_n = 0; ESP_LOGI(TAG, "touch: down %d,%d", x, y); }
            s_tp_n++;
            int mx = x - x0, my = y - y0;
            // The head: hold 5 s to go dark (roost is five taps on the title bar). Other boards: 1.2 s.
            if (!held && now - t0 >= (s_head ? 5000u : 1200u) && mx * mx + my * my < 30 * 30) {   // a long press, still held: stealth
                held = true;
                if (s_touch_fn) s_touch_fn(LCD_TOUCH_STEALTH);
                else s_stealth = !s_stealth;
                if (s_task) xTaskNotifyGive(s_task);
            }
            continue;
        }
        if (!down) continue;
        down = false;
        if (held || s_stealth) { s_saver_tap = false; continue; }   // dark: only a long press does anything
        if (s_saver_tap) { s_saver_tap = false; continue; }          // the tap that woke the screensaver
        int dx = x - x0, dy = y - y0, adx = dx < 0 ? -dx : dx, ady = dy < 0 ? -dy : dy;
        ESP_LOGI(TAG, "touch: release dx %d dy %d in %u ms, %d readings, page %u", dx, dy, (unsigned)(now - t0), s_tp_n,
                 (unsigned)s_page);
        bool alerting = (int32_t)(s_alert_until - now) > 0;
        if (s_tp_any_axis && ady > adx) { dx = dy; int t = adx; adx = ady; ady = t; }
        // Resistive glass reads a slide in few, drifting points (bench 2026-12-16: left swipes read dx -66 dy -34): looser there.
        if (s_tp_loose ? adx >= 45 && adx * 10 > ady * 14 : adx >= 60 && adx > 2 * ady) {   // a swipe: the next page leftward, the one before rightward
            if (!alerting && s_zoom < 0) { uint8_t np = s_pages ? s_pages : TOUCH_PAGES; s_page = (uint8_t)((s_page + (dx < 0 ? 1 : np - 1)) % np); }
        } else if (adx < (s_tp_loose ? 40 : 30) && ady < (s_tp_loose ? 40 : 30) && now - t0 < 800) {   // a tap (resistive glass drifts ~30 under a still finger)
            if (alerting) {                                     // ends the alert
                if (s_touch_fn) s_touch_fn(LCD_TOUCH_DISMISS);
                else s_alert_until = now;
            } else if (s_head && s_zoom >= 0 && !s_renaming) {  // a crow's details: RENAME, or back
                int sx = s_tp_flip_x ? PW - 1 - x0 : x0, sy = s_tp_flip_y ? PH - 1 - y0 : y0;
                if (lcd_detail_key(sx, sy, PW) == 'r') {
                    s_edit_buf[0] = 0;
                    if (s_edit.named) { memcpy(s_edit_buf, s_edit.name, CROW_NICK); s_edit_buf[CROW_NICK] = 0; }
                    for (char *p = s_edit_buf; *p; p++) if (*p >= 'a' && *p <= 'z') *p = (char)(*p - 32);
                    s_renaming = true;
                } else s_zoom = -1;
            } else if (s_head && s_zoom >= 0) {                 // the rename screen: a key
                int sx = s_tp_flip_x ? PW - 1 - x0 : x0, sy = s_tp_flip_y ? PH - 1 - y0 : y0;
                char k = lcd_rename_key(sx, sy, PW);
                size_t n = strlen(s_edit_buf);
                if (k == 0x1B) s_renaming = false;   // CANCEL: back to its details
                else if (k == '\r') {
                    if (!s_edit_take && s_rename_fn) s_rename_fn(s_edit.mac, s_edit_buf);
                    s_renaming = false;               // SAVE: back to its details, new name and all
                } else if (k == '\b') { if (n) s_edit_buf[n - 1] = 0; }
                else if (k && n < CROW_NICK) { s_edit_buf[n] = k; s_edit_buf[n + 1] = 0; }
            } else if (s_head && (s_tp_flip_y ? PH - 1 - y0 : y0) < lcd_title_h(PW)) {   // the title bar: five taps roost
                if (now - s_roost_tap_ms > 2000) s_roost_taps = 0;
                s_roost_tap_ms = now;
                if (++s_roost_taps >= 5) {
                    s_roost_taps = 0;
                    if (s_touch_fn) s_touch_fn(LCD_TOUCH_ROOST);
                    else lcd_roost();
                }
            } else if (s_head && s_iss_show && s_page < s_pages - 2) {   // the ISS splash on the grid: a tap puts it away
                s_iss_hidden = true;
                s_iss_show = false;
            } else if (s_head && s_page < s_pages - 2) {        // the Murder screen: open a crow to rename it
                int sx = s_tp_flip_x ? PW - 1 - x0 : x0, sy = s_tp_flip_y ? PH - 1 - y0 : y0;
                int k = lcd_node_slot(sx, sy, PW);
                ESP_LOGI(TAG, "touch: tap %d,%d -> tile %d", sx, sy, k);
                if (k >= 0) k += s_page * lcd_murder_per_page(PW);
                if (k >= 0 && k < s_head_nodes) { s_renaming = false; s_edit_take = true; s_zoom = (int8_t)k; }
            } else if (s_head && s_page == s_pages - 1) {       // the head's board page: the next color theme
                int sy = s_tp_flip_y ? PH - 1 - y0 : y0;
                const int ry = lcd_info_rot_y(PW), gy = lcd_info_gps_y(PW), iy = lcd_info_inv_y(PW);
                if (LCD_HUB_SMALL(PW) ? sy >= gy - 16 && sy < gy + 6 : sy >= gy - 24 && sy < gy + 8) {   // its GPS row: the next pin
                    if (s_touch_fn) s_touch_fn(LCD_TOUCH_GPS);
                } else if (LCD_HUB_SMALL(PW) ? sy >= ry - 16 && sy < ry + 6 : sy >= ry - 24 && sy < ry + 16) {   // its SCREEN row: flip the screen
                    if (s_touch_fn) s_touch_fn(LCD_TOUCH_ROTATE);
                    else lcd_set_rotate(!s_rot180);
                } else if (LCD_HUB_SMALL(PW) ? sy >= iy - 16 && sy < iy + 6 : sy >= iy - 16 && sy < iy + 16) {   // its COLORS row: invert
                    if (s_touch_fn) s_touch_fn(LCD_TOUCH_INVERT);
                    else lcd_set_invert(!s_invert);
                } else if (s_touch_fn) s_touch_fn(LCD_TOUCH_THEME);
                else s_theme = (uint8_t)((s_theme + 1) % LCD_THEMES);
            }
        }
        if (s_task) xTaskNotifyGive(s_task);
    }
}
#endif

#if CONFIG_IDF_TARGET_ESP32C5
#define CST816_ADDR 0x15
#endif
bool lcd_touch_start(void *i2c_bus) {
#if !CONFIG_IDF_TARGET_ESP32C5
    (void)i2c_bus;
    return false;
#else
    if (!i2c_bus || s_tp || s_panel != &TDC5) return s_tp != NULL;
    // The CST816 sleeps until a finger wakes it (LilyGO's own example uses no reset line), so it may not answer yet:
    // polled from now on; the first answer keeps it awake (i2c_touch_read).
    i2c_master_bus_handle_t bus = (i2c_master_bus_handle_t)i2c_bus;
    i2c_device_config_t dc = { .dev_addr_length = I2C_ADDR_BIT_LEN_7, .device_address = CST816_ADDR, .scl_speed_hz = 100000 };
    if (i2c_master_bus_add_device(bus, &dc, &s_tp) != ESP_OK) { s_tp = NULL; return false; }
    esp_log_level_set("i2c.master", ESP_LOG_NONE);   // a sleeping CST816 NACKs every poll until it is touched
    ESP_LOGI(TAG, "t-display c5 touch: CST816 at 0x15, waits for the first touch");
    s_tp_read = i2c_touch_read;
    s_touch_ok = true;
    if (xTaskCreate(touch_task, "wd_touch", 2560, NULL, 2, NULL) != pdPASS) { s_touch_ok = false; return false; }
    return true;
#endif
}

#if CONFIG_IDF_TARGET_ESP32C5 || CONFIG_IDF_TARGET_ESP32
// ── XPT2046 resistive touch (Koko Marauder V8, AWOK Dual C5, CYD 3.5 R): on the panel's SPI bus, its own select.
// The CYD 2.8 wires it to pins of its own (CLK 25, MOSI 32, MISO 39, CS 33): there it's bit-banged. ──
static spi_device_handle_t s_xpt;
static int s_bb_clk = -1, s_bb_mosi, s_bb_miso, s_bb_cs;
static bool s_xpt_cal;   // CYD panels: raw readings span ~200-3900, mapped onto the screen
static int xpt_bb(uint8_t c) {
    gpio_set_level(s_bb_cs, 0);
    uint32_t in = 0;
    for (int i = 0; i < 24; i++) {
        gpio_set_level(s_bb_mosi, i < 8 ? (c >> (7 - i)) & 1 : 0);
        esp_rom_delay_us(1);
        gpio_set_level(s_bb_clk, 1);
        esp_rom_delay_us(1);
        in = (in << 1) | (uint32_t)gpio_get_level(s_bb_miso);
        gpio_set_level(s_bb_clk, 0);
    }
    gpio_set_level(s_bb_cs, 1);
    return (int)((in >> 3) & 0xFFF);
}
static int xpt_cmd(uint8_t c) {
    if (s_bb_clk >= 0) return xpt_bb(c);
    spi_transaction_t t = { .length = 24, .flags = SPI_TRANS_USE_TXDATA | SPI_TRANS_USE_RXDATA };
    t.tx_data[0] = c;
    if (spi_device_polling_transmit(s_xpt, &t) != ESP_OK) return -1;
    return ((t.rx_data[1] << 8) | t.rx_data[2]) >> 3 & 0xFFF;
}
// Pressure first (Z1, Z2): untouched reads near zero. Then X and Y, averaged over three, scaled to screen pixels.
static int xpt_read(int *x, int *y) {
    const bool own = s_bb_clk >= 0;   // the CYD 2.8's touch has pins of its own: no need to wait for the screen's bus
    if (!own) { s_tp_want = true; lcd_bus_lock(); s_tp_want = false; }
    int z1 = xpt_cmd(0xB1), z2 = xpt_cmd(0xC1);
    int sx = 0, sy = 0, ok = 1;
    int z = (z1 < 0 || z2 < 0) ? -1 : 4095 + z1 - z2;
    const int zmin = s_tp_loose ? 200 : 350;   // a slide presses lighter than a tap
    if (z > zmin) {
        for (int i = 0; i < 3; i++) {
            int a = xpt_cmd(0xD1), b = xpt_cmd(0x91);
            if (a < 0 || b < 0) { ok = 0; break; }
            sx += a; sy += b;
        }
    }
    (void)xpt_cmd(0xD0);   // power down between readings, pen interrupt on
    if (!own) lcd_bus_unlock();
    if (z < 0 || !ok) return -1;
#if defined(MURDER_AWOK_HUB)
    // The AWOK's panel gives phantom presses, and its Z1 reading can't be trusted: it sticks at a few values (3615,
    // 1021, 31) whether pressed or not. Z2 is steady: 4075+ untouched or phantom, below ~3750 under a finger (bench
    // 2026-12-16; no phantom read below 4074). So pressure is Z2 alone, from the first reading: the busy pages (the radar
    // redraws all the time) leave the touch few readings on the shared bus, and a swipe needs every one.
    const bool pressed = z2 >= 0 && z2 < 3900;
    if (!pressed) return 0;
    if (!(z > 350)) {   // the Z1-based sum skipped the position reads above: take them now
        lcd_bus_lock();
        sx = sy = 0;
        for (int i = 0; i < 3; i++) {
            int a = xpt_cmd(0xD1), b = xpt_cmd(0x91);
            if (a < 0 || b < 0) { (void)xpt_cmd(0xD0); lcd_bus_unlock(); return -1; }
            sx += a; sy += b;
        }
        (void)xpt_cmd(0xD0);
        lcd_bus_unlock();
    }
    z = 4095;   // pressed: fall through to the position below
    sx = 3 * 4095 - sx;   // X runs right to left on this panel (bench 2026-12-16: the top-left corner read x ~3430)
#endif
    if (z <= zmin) return 0;
    int rx = sx / 3, ry = sy / 3;
    // A light touch (mid-swipe) can read an axis at its rail: no real place on the glass reads there (bench 2026-12-16,
    // USB-C CYD 2.8: swipes broke up into presses at y 319). No reading, not a lift.
    if (rx < 100 || rx > 4000 || ry < 100 || ry > 4000) return -1;
    if (s_tp_swap) { int t = rx; rx = ry; ry = t; }
    if (s_xpt_cal) {   // 200-3900 raw across the glass
        rx = (rx - 200) * 4096 / 3700; ry = (ry - 200) * 4096 / 3700;
        rx = rx < 0 ? 0 : rx > 4095 ? 4095 : rx; ry = ry < 0 ? 0 : ry > 4095 ? 4095 : ry;
    }
    *x = rx * s_panel->w / 4096;
    *y = ry * s_panel->h / 4096;
    return 1;
}

#if CONFIG_IDF_TARGET_ESP32
// ── GT911 capacitive touch (CYD 3.5 C): I2C 33 / 32, at 0x5D or 0x14 (whichever its reset latched) ──
#define CYD_TP_SDA 33
#define CYD_TP_SCL 32
static i2c_master_dev_handle_t s_gt;
static int gt911_read(int *x, int *y) {
    uint8_t reg[2] = { 0x81, 0x4E }, st = 0, p[4];
    if (i2c_master_transmit_receive(s_gt, reg, 2, &st, 1, 30) != ESP_OK) return -1;
    if (!(st & 0x80)) return 0;   // no fresh reading yet
    int n = st & 0x0F;
    int r = 0;
    if (n >= 1) {
        uint8_t r2[2] = { 0x81, 0x50 };
        if (i2c_master_transmit_receive(s_gt, r2, 2, p, 4, 30) == ESP_OK) {
            *x = p[0] | (p[1] << 8);
            *y = p[2] | (p[3] << 8);
            r = 1;
        }
    }
    const uint8_t clr[3] = { 0x81, 0x4E, 0 };   // reading taken: the chip may write the next
    (void)i2c_master_transmit(s_gt, clr, 3, 30);
    return r;
}
#endif
#endif

// ── Buttons (T-Display C5: IO0 and BOOT 28, both to ground): the same pages without touch ──
// Next: a press shows the next page (or ends an alert), a hold (1.2 s) goes dark / comes back. Prev: a press shows the
// page before, a hold (2 s) powers the board off (deep sleep; a press on the same button wakes it, a fresh boot).
static int s_btn_next = -1, s_btn_prev = -1;
static void power_off(void) {
    ESP_LOGI(TAG, "power off: deep sleep, the back button wakes the board");
    s_stealth = true;   // the screen goes dark first
    if (s_task) xTaskNotifyGive(s_task);
    vTaskDelay(pdMS_TO_TICKS(300));
    while (gpio_get_level(s_btn_prev) == 0) vTaskDelay(pdMS_TO_TICKS(20));   // released, or it would wake at once
    vTaskDelay(pdMS_TO_TICKS(50));
    if (s_panel && s_panel->bl >= 0) { gpio_reset_pin(s_panel->bl); gpio_set_direction(s_panel->bl, GPIO_MODE_OUTPUT); gpio_set_level(s_panel->bl, 0); }
#if SOC_GPIO_SUPPORT_DEEPSLEEP_WAKEUP
    esp_deep_sleep_enable_gpio_wakeup(1ULL << s_btn_prev, ESP_GPIO_WAKEUP_GPIO_LOW);
#else
#if CONFIG_IDF_TARGET_ESP32
    esp_sleep_enable_ext0_wakeup(s_btn_prev, 0);   // the classic ESP32 has no any-low ext1 wake
#else
    esp_sleep_enable_ext1_wakeup(1ULL << s_btn_prev, ESP_EXT1_WAKEUP_ANY_LOW);
#endif
#endif
    esp_deep_sleep_start();
}
static void button_task(void *arg) {
    (void)arg;
    bool was_n = false, was_p = false, held = false, p_held = false;
    uint32_t t0 = 0, tp = 0;
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(25));
        uint32_t now = now_ms();
        bool n = gpio_get_level(s_btn_next) == 0, p = s_btn_prev >= 0 && gpio_get_level(s_btn_prev) == 0;
        if (n && !was_n) { t0 = now; held = false; }
        if (n && !held && now - t0 >= 1200) {
            held = true;
            if (s_touch_fn) s_touch_fn(LCD_TOUCH_STEALTH);
            else s_stealth = !s_stealth;
            if (s_task) xTaskNotifyGive(s_task);
        }
        bool alerting = (int32_t)(s_alert_until - now) > 0;
        if (!n && was_n && !held && !s_stealth && now - t0 >= 30) {   // a press, released before the hold
            if (alerting) { if (s_touch_fn) s_touch_fn(LCD_TOUCH_DISMISS); else s_alert_until = now; }
            else s_page = (uint8_t)((s_page + 1) % 3);
            if (s_task) xTaskNotifyGive(s_task);
        }
        if (p && !was_p) { tp = now; p_held = false; }
        if (p && !p_held && now - tp >= 2000) { p_held = true; power_off(); }
        if (!p && was_p && !p_held && !s_stealth && !alerting && now - tp >= 30) {   // a press, released before the hold
            s_page = (uint8_t)((s_page + 2) % 3);
            if (s_task) xTaskNotifyGive(s_task);
        }
        was_n = n; was_p = p;
    }
}

bool lcd_buttons_start(int next_gpio, int prev_gpio) {
    if (next_gpio < 0 || s_btn_next >= 0) return false;
    gpio_config_t io = { .pin_bit_mask = 1ULL << next_gpio | (prev_gpio >= 0 ? 1ULL << prev_gpio : 0), .mode = GPIO_MODE_INPUT,
                         .pull_up_en = GPIO_PULLUP_ENABLE };
    if (gpio_config(&io) != ESP_OK) return false;
    s_btn_next = next_gpio; s_btn_prev = prev_gpio;
    s_touch_ok = true;   // the pages and their dots show
    return xTaskCreate(button_task, "wd_btn", 2560, NULL, 2, NULL) == pdPASS;
}

// The Koko V8's / AWOK's touch panel, when its select read pulled up as the bus opened. Called after lcd_start.
bool lcd_touch_start_spi(void) {
#if !CONFIG_IDF_TARGET_ESP32C5
    return false;
#else
    if (s_xpt || s_tp_read || s_panel != &KOKO || !s_touch_cs || PIN_TOUCH_CS < 0) return s_xpt != NULL;
    spi_device_interface_config_t dc = { .clock_speed_hz = 1000000, .mode = 0, .spics_io_num = PIN_TOUCH_CS, .queue_size = 1 };
    if (spi_bus_add_device(HOST, &dc, &s_xpt) != ESP_OK) { s_xpt = NULL; return false; }
    // An untouched XPT2046 reads (almost) no pressure; a select with nothing behind it reads all ones or all zeros.
    lcd_bus_lock();
    int z1 = xpt_cmd(0xB1), x = xpt_cmd(0xD1);
    (void)xpt_cmd(0xD0);
    lcd_bus_unlock();
    ESP_LOGI(TAG, "xpt2046 touch: z1 %d x %d", z1, x);
#if defined(MURDER_AWOK_HUB)
    // No check on this board: its idle reading is as likely x 4095 as anything else (bench 2026-12-16: the boots that
    // read x 4095 here left the touch off, and taps did nothing).
    s_xpt_cal = true;   // raw readings span ~200-3900 across the glass (bench 2026-12-16), like the CYDs
#else
    if (z1 < 0 || z1 >= 4000 || x >= 4095) { spi_bus_remove_device(s_xpt); s_xpt = NULL; return false; }
#endif
    s_tp_read = xpt_read;
    s_tp_any_axis = true;
    s_touch_ok = true;
    if (xTaskCreate(touch_task, "wd_touch", 2560, NULL, 2, NULL) != pdPASS) { s_touch_ok = false; return false; }
    return true;
#endif
}

// ── CYD ("Cheap Yellow Display", ESP32): the 2.8 (ILI9341, 240x320) and the 3.5 (ST7796, 320x480). Picked by the
// build (env cyd28 / cyd35), not found by probing: a CYD has no chip of its own to tell it apart. The panel's ID is
// read and logged, then the panel is taken either way. ──
bool lcd_probe_cyd(bool big) {
#if !CONFIG_IDF_TARGET_ESP32
    (void)big;
    return false;
#else
    const panel_t *pn = big ? &CYD35 : &CYD28;
    if (s_bus) return s_panel == pn;
    s_pins = big ? &PINS_CYD35 : &PINS_CYD28;
    if (PIN_TOUCH_CS >= 0) { gpio_set_direction(PIN_TOUCH_CS, GPIO_MODE_OUTPUT); gpio_set_level(PIN_TOUCH_CS, 1); }
    spi_bus_config_t sb = { .mosi_io_num = PIN_MOSI, .miso_io_num = PIN_MISO, .sclk_io_num = PIN_SCLK,
                            .quadwp_io_num = -1, .quadhd_io_num = -1, .max_transfer_sz = LCD_W * SH * 2 + 16 };
    if (spi_bus_initialize(HOST, &sb, SPI_DMA_CH_AUTO) != ESP_OK) { s_pins = &PINS_C5; return false; }
    s_bus = true;
    gpio_set_direction(PIN_DC, GPIO_MODE_OUTPUT);
    gpio_set_level(PIN_DC, 1);
    uint8_t r4[4] = {0};
    if (add_device(CLK_READ_HZ, false) == ESP_OK) read_reg(0xD3, r4, 4, false);
    snprintf(s_probe_note, sizeof(s_probe_note), "cyd%s: id4 %02x%02x%02x%02x", big ? "35" : "28", r4[0], r4[1], r4[2], r4[3]);
    ESP_LOGI(TAG, "%s", s_probe_note);
    if (add_device(pn->hz, false) != ESP_OK) { bus_release(); s_pins = &PINS_C5; return false; }
    if (!big && !r4[0] && !r4[1] && !r4[2] && !r4[3]) {   // no ILI9341 answer: the USB-C 2.8's ST7789
        pn = &CYD28_ST;
        ESP_LOGI(TAG, "cyd28: no ILI9341 id, taking the ST7789 (USB-C CYD 2.8)");
        s_tp_mirror_x = true;   // its touch reads right to left (bench 2026-12-16: four corners, Y as drawn)
    }
    s_panel = pn;
    s_xpt_cal = true;
    s_tp_any_axis = false;
    if (big) {
        // The capacitive model first: a GT911 answering on I2C 33 / 32. Else the resistive model's XPT2046 on CS 33.
        i2c_master_bus_config_t bc = { .i2c_port = -1, .sda_io_num = CYD_TP_SDA, .scl_io_num = CYD_TP_SCL,
                                       .clk_source = I2C_CLK_SRC_DEFAULT, .glitch_ignore_cnt = 7,
                                       .flags.enable_internal_pullup = true };
        uint8_t addr = 0;
        if (i2c_new_master_bus(&bc, &s_i2c) == ESP_OK) {
            if (i2c_master_probe(s_i2c, 0x5D, 30) == ESP_OK) addr = 0x5D;
            else if (i2c_master_probe(s_i2c, 0x14, 30) == ESP_OK) addr = 0x14;
            if (addr) s_gt = i2c_dev(addr);
            if (!s_gt) { i2c_del_master_bus(s_i2c); s_i2c = NULL; gpio_reset_pin(CYD_TP_SDA); gpio_reset_pin(CYD_TP_SCL); }
        }
        ESP_LOGI(TAG, "cyd35 touch: gt911 %s", s_gt ? (addr == 0x5D ? "at 0x5d" : "at 0x14") : "none, trying xpt2046 on CS 33");
        if (s_gt) {
            s_tp_read = gt911_read;
            s_touch_ok = true;
        } else {
            gpio_set_direction(PIN_TOUCH_CS, GPIO_MODE_OUTPUT);
            gpio_set_level(PIN_TOUCH_CS, 1);
            spi_device_interface_config_t dc = { .clock_speed_hz = 1000000, .mode = 0, .spics_io_num = PIN_TOUCH_CS, .queue_size = 1 };
            // Its Y runs bottom to top (bench 2026-12-17: top-left read 32,415, top-right 286,454; X as drawn).
            if (spi_bus_add_device(HOST, &dc, &s_xpt) == ESP_OK) { s_tp_read = xpt_read; s_tp_loose = true; s_tp_mirror_y = true; s_touch_ok = true; }
            else s_xpt = NULL;
        }
    } else {
        s_bb_clk = 25; s_bb_mosi = 32; s_bb_miso = 39; s_bb_cs = 33;
        gpio_config_t out = { .pin_bit_mask = (1ULL << s_bb_clk) | (1ULL << s_bb_mosi) | (1ULL << s_bb_cs), .mode = GPIO_MODE_OUTPUT };
        gpio_config(&out);
        gpio_config_t in = { .pin_bit_mask = 1ULL << s_bb_miso, .mode = GPIO_MODE_INPUT };
        gpio_config(&in);
        gpio_set_level(s_bb_cs, 1);
        gpio_set_level(s_bb_clk, 0);
        int z1 = xpt_cmd(0xB1), x = xpt_cmd(0xD1);
        (void)xpt_cmd(0xD0);
        ESP_LOGI(TAG, "cyd28 touch: xpt2046 z1 %d x %d", z1, x);
        s_tp_read = xpt_read;
        s_tp_loose = true;
        s_touch_ok = true;
    }
    if (s_touch_ok && xTaskCreate(touch_task, "wd_touch", 2560, NULL, 2, NULL) != pdPASS) s_touch_ok = false;
    return true;
#endif
}

// ── Marauder v6.1 layout (the 4-in-1's screen ESP32): picked by its build (env marauder-v6), like a CYD. The panel's
// ID is read and logged, then the panel is taken either way; the XPT2046 on the same bus is checked the Koko way. ──
bool lcd_probe_mv6(void) {
#if !CONFIG_IDF_TARGET_ESP32
    return false;
#else
    if (s_bus) return s_panel == &MV6;
    s_pins = &PINS_MV6;
    gpio_set_direction(PIN_TOUCH_CS, GPIO_MODE_OUTPUT);
    gpio_set_level(PIN_TOUCH_CS, 1);
    gpio_set_direction(14, GPIO_MODE_OUTPUT);   // the card slot's select: held high so an inserted card stays off the bus
    gpio_set_level(14, 1);
    spi_bus_config_t sb = { .mosi_io_num = PIN_MOSI, .miso_io_num = PIN_MISO, .sclk_io_num = PIN_SCLK,
                            .quadwp_io_num = -1, .quadhd_io_num = -1, .max_transfer_sz = LCD_W * SH * 2 + 16 };
    if (spi_bus_initialize(HOST, &sb, SPI_DMA_CH_AUTO) != ESP_OK) { s_pins = &PINS_C5; return false; }
    s_bus = true;
    gpio_set_direction(PIN_DC, GPIO_MODE_OUTPUT);
    gpio_set_level(PIN_DC, 1);
    gpio_set_direction(PIN_RST, GPIO_MODE_OUTPUT);   // this board wires the panel's reset: pulse it
    gpio_set_level(PIN_RST, 1); esp_rom_delay_us(1000);
    gpio_set_level(PIN_RST, 0); esp_rom_delay_us(10000);
    gpio_set_level(PIN_RST, 1); vTaskDelay(pdMS_TO_TICKS(120));
    uint8_t r4[4] = {0};
    if (add_device(CLK_READ_HZ, false) == ESP_OK) read_reg(0xD3, r4, 4, false);
    snprintf(s_probe_note, sizeof(s_probe_note), "mv6: id4 %02x%02x%02x%02x", r4[0], r4[1], r4[2], r4[3]);
    ESP_LOGI(TAG, "%s", s_probe_note);
    if (add_device(MV6.hz, false) != ESP_OK) { bus_release(); s_pins = &PINS_C5; return false; }
    s_panel = &MV6;
    s_xpt_cal = true;
    s_tp_any_axis = true;   // axes not mapped on this panel yet: a swipe either way flips the page
    spi_device_interface_config_t dc = { .clock_speed_hz = 1000000, .mode = 0, .spics_io_num = PIN_TOUCH_CS, .queue_size = 1 };
    if (spi_bus_add_device(HOST, &dc, &s_xpt) == ESP_OK) {
        int z1 = xpt_cmd(0xB1), x = xpt_cmd(0xD1);
        (void)xpt_cmd(0xD0);
        ESP_LOGI(TAG, "mv6 touch: xpt2046 z1 %d x %d", z1, x);
        // Untouched, this one reads z1 0 and x 4095 (bench 2026-12-10): a working chip, where an empty bus reads 4095 for
        // both. So only a pressure reading of 4000+ (nothing driving MISO) means no touch panel.
        if (z1 < 0 || z1 >= 4000) { spi_bus_remove_device(s_xpt); s_xpt = NULL; }
        else { s_tp_read = xpt_read; s_touch_ok = true; }
    } else s_xpt = NULL;
    if (s_touch_ok && xTaskCreate(touch_task, "wd_touch", 2560, NULL, 2, NULL) != pdPASS) s_touch_ok = false;
    return true;
#endif
}

bool lcd_probe_ws35(void) {
#if !CONFIG_IDF_TARGET_ESP32S3
    return false;
#else
    if (s_io) return s_panel == &WS35;
    if (!ws35_i2c_pulled_up()) {
        snprintf(s_probe_note, sizeof(s_probe_note), "ws35: I2C 8/7 not pulled up");
        ESP_LOGI(TAG, "ws35 probe: I2C on SDA %d / SCL %d not pulled up, not probed", WS35_SDA, WS35_SCL);
        return false;
    }
    i2c_master_bus_config_t bc = { .i2c_port = -1, .sda_io_num = WS35_SDA, .scl_io_num = WS35_SCL,
                                   .clk_source = I2C_CLK_SRC_DEFAULT, .glitch_ignore_cnt = 7 };
    if (i2c_new_master_bus(&bc, &s_i2c) != ESP_OK) return false;
    uint8_t ft = 0, axp = 0, tca = 0;
    bool has_ft = i2c_master_probe(s_i2c, FT6336_ADDR, 30) == ESP_OK, has_axp = i2c_master_probe(s_i2c, AXP2101_ADDR, 30) == ESP_OK,
         has_tca = i2c_master_probe(s_i2c, TCA9554_ADDR, 30) == ESP_OK;
    if (has_ft) { s_ft = i2c_dev(FT6336_ADDR); if (!s_ft || i2c_rd(s_ft, 0xA3, &ft, 1) != ESP_OK) ft = 0; }
    if (has_axp) { s_axp = i2c_dev(AXP2101_ADDR); if (!s_axp || i2c_rd(s_axp, 0x03, &axp, 1) != ESP_OK) axp = 0; }
    if (has_tca) { s_tca = i2c_dev(TCA9554_ADDR); if (!s_tca || i2c_rd(s_tca, 0x03, &tca, 1) != ESP_OK) has_tca = false; }
    // FT6336U (chip id 0x64; FT6236 0x36), AXP2101 (chip id 0x4A) and a TCA9554 together: this board and no other.
    bool ok = (ft == 0x64 || ft == 0x36) && axp == 0x4A && has_tca;
    snprintf(s_probe_note, sizeof(s_probe_note), "ws35 i2c: ft6336 %02x  axp2101 %02x  tca9554 %s -> %s", ft, axp,
             has_tca ? "yes" : "no", ok ? "match" : "none");
    ESP_LOGI(TAG, "%s", s_probe_note);
    if (!ok) {
        if (s_ft) i2c_master_bus_rm_device(s_ft);
        if (s_axp) i2c_master_bus_rm_device(s_axp);
        if (s_tca) i2c_master_bus_rm_device(s_tca);
        s_ft = s_axp = s_tca = NULL;
        i2c_del_master_bus(s_i2c);
        s_i2c = NULL;
        gpio_reset_pin(WS35_SDA);
        gpio_reset_pin(WS35_SCL);
        return false;
    }
    // The panel's reset: TCA9554 pin 1, an output, low then high (as the factory firmware's io_expander_init).
    uint8_t cfg = 0xFF, out = 0xFF;
    i2c_rd(s_tca, 0x03, &cfg, 1);
    i2c_rd(s_tca, 0x01, &out, 1);
    i2c_wr(s_tca, 0x01, out | 0x02);
    i2c_wr(s_tca, 0x03, cfg & ~0x02);
    i2c_wr(s_tca, 0x01, out & ~0x02); vTaskDelay(pdMS_TO_TICKS(20));
    i2c_wr(s_tca, 0x01, out | 0x02);  vTaskDelay(pdMS_TO_TICKS(120));

    spi_bus_config_t sb = { .mosi_io_num = WS35_MOSI, .miso_io_num = -1, .sclk_io_num = WS35_SCLK, .quadwp_io_num = -1,
                            .quadhd_io_num = -1, .max_transfer_sz = LCD_W * SH * 2 + 16 };
    if (spi_bus_initialize(HOST, &sb, SPI_DMA_CH_AUTO) != ESP_OK) return false;
    s_bus = true;
    esp_lcd_panel_io_spi_config_t ioc = { .cs_gpio_num = -1, .dc_gpio_num = WS35_DC, .spi_mode = 0,
                                          .pclk_hz = WS35.hz, .trans_queue_depth = 4, .lcd_cmd_bits = 8,
                                          .lcd_param_bits = 8, .on_color_trans_done = io_done_cb };
    if (esp_lcd_new_panel_io_spi((esp_lcd_spi_bus_handle_t)HOST, &ioc, &s_io) != ESP_OK) {
        spi_bus_free(HOST);
        s_bus = false;
        return false;
    }
    s_panel = &WS35;
    s_tp = s_ft;
    s_tp_read = i2c_touch_read;
    s_touch_ok = s_ft != NULL;
    if (s_touch_ok) xTaskCreate(touch_task, "wd_touch", 2560, NULL, 2, NULL);
    return true;
#endif
}

// ── Freenove ESP32-S3 Display 4.0" (FNK0104S): FT6336 fingerprint on I2C 16/15, the 320x480 ST7796 on 11/12 ──
#if CONFIG_IDF_TARGET_ESP32S3
#define FNV40_SDA 16
#define FNV40_SCL 15
#define FNV40_TP_RST 18
// Both lines read high against the internal pull-downs: the bus's own pull-ups. Nothing is clocked on a board without.
static bool fnv40_i2c_pulled_up(void) {
    gpio_config_t io = { .pin_bit_mask = (1ULL << FNV40_SDA) | (1ULL << FNV40_SCL), .mode = GPIO_MODE_INPUT,
                         .pull_down_en = GPIO_PULLDOWN_ENABLE };
    gpio_config(&io);
    esp_rom_delay_us(50);
    bool up = gpio_get_level(FNV40_SDA) && gpio_get_level(FNV40_SCL);
    gpio_reset_pin(FNV40_SDA);
    gpio_reset_pin(FNV40_SCL);
    return up;
}
static bool is_st7796_id(const uint8_t *r) {   // ID4 (00 77 96), with or without the dummy byte in front
    return (r[1] == 0x77 && r[2] == 0x96) || (r[2] == 0x77 && r[3] == 0x96) || (r[0] == 0x77 && r[1] == 0x96);
}
static bool is_ili9341_id(const uint8_t *r) {   // ID4 (00 93 41): the Freenove 2.8"'s panel, same touch chip and pins
    return (r[1] == 0x93 && r[2] == 0x41) || (r[2] == 0x93 && r[3] == 0x41) || (r[0] == 0x93 && r[1] == 0x41);
}
static bool id_blank(const uint8_t *r) {        // nothing drove MISO: all low or all high
    return (!r[0] && !r[1] && !r[2] && !r[3]) || (r[0] == 0xFF && r[1] == 0xFF && r[2] == 0xFF && r[3] == 0xFF);
}
#endif

bool lcd_probe_freenove40(bool stored) {
#if !CONFIG_IDF_TARGET_ESP32S3
    (void)stored;
    return false;
#else
    if (s_io || s_bus) return s_panel == &FNV40;
    if (!fnv40_i2c_pulled_up()) {
        snprintf(s_probe_note, sizeof(s_probe_note), "fnv40: I2C 16/15 not pulled up");
        ESP_LOGI(TAG, "fnv40 probe: I2C on SDA %d / SCL %d not pulled up, not probed", FNV40_SDA, FNV40_SCL);
        return false;
    }
    // The touch chip's reset line: held low, released, then its start-up time (Freenove's own sketches).
    gpio_set_direction(FNV40_TP_RST, GPIO_MODE_OUTPUT);
    gpio_set_level(FNV40_TP_RST, 0); vTaskDelay(pdMS_TO_TICKS(10));
    gpio_set_level(FNV40_TP_RST, 1); vTaskDelay(pdMS_TO_TICKS(200));
    i2c_master_bus_config_t bc = { .i2c_port = -1, .sda_io_num = FNV40_SDA, .scl_io_num = FNV40_SCL,
                                   .clk_source = I2C_CLK_SRC_DEFAULT, .glitch_ignore_cnt = 7 };
    if (i2c_new_master_bus(&bc, &s_i2c) != ESP_OK) { gpio_reset_pin(FNV40_TP_RST); return false; }
    uint8_t ft = 0;
    if (i2c_master_probe(s_i2c, FT6336_ADDR, 30) == ESP_OK) {
        s_ft = i2c_dev(FT6336_ADDR);
        if (!s_ft || i2c_rd(s_ft, 0xA3, &ft, 1) != ESP_OK) ft = 0;
    }
    bool has_ft = ft == 0x64 || ft == 0x36;   // FT6336U/G (0x64) or FT6236 (0x36)
    if (!has_ft && !stored) {
        snprintf(s_probe_note, sizeof(s_probe_note), "fnv40 i2c: ft6336 %02x -> none", ft);
        ESP_LOGI(TAG, "%s", s_probe_note);
        if (s_ft) { i2c_master_bus_rm_device(s_ft); s_ft = NULL; }
        i2c_del_master_bus(s_i2c);
        s_i2c = NULL;
        gpio_reset_pin(FNV40_SDA); gpio_reset_pin(FNV40_SCL); gpio_reset_pin(FNV40_TP_RST);
        return false;
    }
    // The same touch chip on the same pins sits on the Freenove 2.8" (an ILI9341) and its LCDwiki twin: the panel's
    // own ID (read on MISO 13, the PCB trace the 2.8" wires, then 3-wire on MOSI) says which board this really is.
    s_pins = &PINS_FNV40;
    spi_bus_config_t sb = { .mosi_io_num = PIN_MOSI, .miso_io_num = PIN_MISO, .sclk_io_num = PIN_SCLK,
                            .quadwp_io_num = -1, .quadhd_io_num = -1, .max_transfer_sz = LCD_W * SH * 2 + 16 };
    bool ok = false, loose = false;
    uint8_t r4[4] = {0}, r3[4] = {0};
    if (spi_bus_initialize(HOST, &sb, SPI_DMA_CH_AUTO) == ESP_OK) {
        s_bus = true;
        gpio_set_direction(PIN_DC, GPIO_MODE_OUTPUT);
        gpio_set_level(PIN_DC, 1);
        if (add_device(CLK_READ_HZ, false) == ESP_OK) read_reg(0xD3, r4, 4, false);   // ID4 back on MISO (4-wire)
        ok = is_st7796_id(r4);
        if (!ok && add_device(CLK_READ_HZ / 2, true) == ESP_OK) {   // some modules answer on their one data line
            read_reg(0xD3, r3, 4, true);
            ok = is_st7796_id(r3);
        }
        // Some FNK0104S panels never return 77 96 (one read 00 7f df 00 on the bench, 2026-12-10, and ran fine as an
        // ST7796). The FT6336 already narrows it to the Freenove 4.0 or 2.8, and the 2.8's ILI9341 answers its own ID
        // clearly: an answer that is neither blank nor an ILI9341 is the 4.0.
        loose = !ok && has_ft && !id_blank(r4) && !is_ili9341_id(r4) && !is_ili9341_id(r3);
        ESP_LOGI(TAG, "fnv40 probe: ID4 4-wire %02x %02x %02x %02x, 3-wire %02x %02x %02x %02x -> %s",
                 r4[0], r4[1], r4[2], r4[3], r3[0], r3[1], r3[2], r3[3],
                 ok ? "ST7796" : loose ? "not an ILI9341, FT6336 answered: Freenove 4.0"
                    : stored ? "no ID read, stored identity says Freenove 4.0" : "none");
        ok = ok || loose;
    }
    snprintf(s_probe_note, sizeof(s_probe_note), "fnv40: ft6336 %02x id4 %02x%02x%02x%02x/%02x%02x%02x%02x -> %s",
             ft, r4[0], r4[1], r4[2], r4[3], r3[0], r3[1], r3[2], r3[3], ok ? "match" : stored ? "stored" : "none");
    if ((!ok && !stored) || add_device(FNV40.hz, false) != ESP_OK) {
        bus_release();
        if (s_ft) { i2c_master_bus_rm_device(s_ft); s_ft = NULL; }
        i2c_del_master_bus(s_i2c);
        s_i2c = NULL;
        gpio_reset_pin(FNV40_SDA); gpio_reset_pin(FNV40_SCL); gpio_reset_pin(FNV40_TP_RST);
        s_pins = &PINS_C5;
        return false;
    }
    s_panel = &FNV40;
    s_tp = s_ft;
    s_tp_read = i2c_touch_read;
    s_touch_ok = s_ft != NULL;
    if (s_touch_ok) xTaskCreate(touch_task, "wd_touch", 2560, NULL, 2, NULL);
    return true;
#endif
}

// ── ThingPulse Color Kit Grande (ESP32): FT6236 touch on I2C 23/22 at 0x38, the 320x480 ILI9488 on 18/5 ──
#if CONFIG_IDF_TARGET_ESP32
#define TPG_SDA 23
#define TPG_SCL 22
static bool tpg_i2c_pulled_up(void) {
    gpio_config_t io = { .pin_bit_mask = (1ULL << TPG_SDA) | (1ULL << TPG_SCL), .mode = GPIO_MODE_INPUT,
                         .pull_down_en = GPIO_PULLDOWN_ENABLE };
    gpio_config(&io);
    esp_rom_delay_us(50);
    bool up = gpio_get_level(TPG_SDA) && gpio_get_level(TPG_SCL);
    gpio_reset_pin(TPG_SDA);
    gpio_reset_pin(TPG_SCL);
    return up;
}
static bool is_ili9488_id(const uint8_t *r) {   // ID4 (00 94 88), with or without the dummy byte in front
    return (r[1] == 0x94 && r[2] == 0x88) || (r[2] == 0x94 && r[3] == 0x88) || (r[0] == 0x94 && r[1] == 0x88);
}
#endif

bool lcd_probe_grande(bool stored) {
#if !CONFIG_IDF_TARGET_ESP32
    (void)stored;
    return false;
#else
    if (s_bus) return s_panel == &TPG;
    if (!tpg_i2c_pulled_up() && !stored) {
        snprintf(s_probe_note, sizeof(s_probe_note), "grande: I2C 23/22 not pulled up");
        ESP_LOGI(TAG, "grande probe: I2C on SDA %d / SCL %d not pulled up, not probed", TPG_SDA, TPG_SCL);
        return false;
    }
    i2c_master_bus_config_t bc = { .i2c_port = -1, .sda_io_num = TPG_SDA, .scl_io_num = TPG_SCL,
                                   .clk_source = I2C_CLK_SRC_DEFAULT, .glitch_ignore_cnt = 7,
                                   .flags.enable_internal_pullup = true };
    if (i2c_new_master_bus(&bc, &s_i2c) != ESP_OK) return false;
    uint8_t ft = 0;
    bool ack = i2c_master_probe(s_i2c, FT6336_ADDR, 30) == ESP_OK;
    if (ack) {
        s_ft = i2c_dev(FT6336_ADDR);
        if (!s_ft || i2c_rd(s_ft, 0xA3, &ft, 1) != ESP_OK) ft = 0;
    }
    // The panel: reset pulse, then its ID on MISO 19.
    s_pins = &PINS_TPG;
    gpio_set_direction(PIN_RST, GPIO_MODE_OUTPUT);
    gpio_set_level(PIN_RST, 0); vTaskDelay(pdMS_TO_TICKS(10));
    gpio_set_level(PIN_RST, 1); vTaskDelay(pdMS_TO_TICKS(120));
    spi_bus_config_t sb = { .mosi_io_num = PIN_MOSI, .miso_io_num = PIN_MISO, .sclk_io_num = PIN_SCLK,
                            .quadwp_io_num = -1, .quadhd_io_num = -1, .max_transfer_sz = LCD_W * SH * 3 + 16 };
    bool id = false;
    uint8_t r4[4] = {0};
    if (spi_bus_initialize(HOST, &sb, SPI_DMA_CH_AUTO) == ESP_OK) {
        s_bus = true;
        gpio_set_direction(PIN_DC, GPIO_MODE_OUTPUT);
        gpio_set_level(PIN_DC, 1);
        if (add_device(CLK_READ_HZ, false) == ESP_OK) read_reg(0xD3, r4, 4, false);
        id = is_ili9488_id(r4);
    }
    // The FT6236 answering on these pins is this board's fingerprint on an ESP32; the panel's ID backs it up.
    bool ok = s_bus && (ack || id || stored);
    snprintf(s_probe_note, sizeof(s_probe_note), "grande: ft6236 %s %02x id4 %02x%02x%02x%02x -> %s",
             ack ? "ack" : "none", ft, r4[0], r4[1], r4[2], r4[3], ok ? (ack || id ? "match" : "stored") : "none");
    ESP_LOGI(TAG, "%s", s_probe_note);
    if (!ok || add_device(TPG.hz, false) != ESP_OK) {
        bus_release();
        if (s_ft) { i2c_master_bus_rm_device(s_ft); s_ft = NULL; }
        i2c_del_master_bus(s_i2c);
        s_i2c = NULL;
        gpio_reset_pin(TPG_SDA); gpio_reset_pin(TPG_SCL);
        s_pins = &PINS_C5;
        return false;
    }
    s_panel = &TPG;
    s_tp = s_ft;
    s_tp_read = i2c_touch_read;
    s_touch_ok = s_ft != NULL;
    if (s_touch_ok) xTaskCreate(touch_task, "wd_touch", 2560, NULL, 2, NULL);
    return true;
#endif
}

bool lcd_battery(int *pct, int *mv) {
#if CONFIG_IDF_TARGET_ESP32S3
    if (!s_axp) return false;
    uint8_t st = 0, p = 0, v[2] = {0};
    if (i2c_rd(s_axp, 0x00, &st, 1) != ESP_OK || !(st & 0x08)) return false;   // status 1, bit 3: a battery is there
    if (i2c_rd(s_axp, 0xA4, &p, 1) != ESP_OK) return false;                      // fuel gauge, percent
    if (pct) *pct = p > 100 ? 100 : p;
    if (mv && i2c_rd(s_axp, 0x34, v, 2) == ESP_OK) *mv = ((v[0] & 0x3F) << 8) | v[1];   // battery voltage, 1 mV a step
    return true;
#else
    (void)pct; (void)mv;
    return false;
#endif
}

void lcd_set_touch_handler(lcd_touch_fn fn) { s_touch_fn = fn; }

// ── AP sightings ──
void lcd_note_ap(const uint8_t *bssid, uint8_t channel) {
    (void)bssid;
    if (!s_task) return;
    int a = lcd_act_index(channel);
    if (a >= 0) s_act[a] = s_act[a] > 226 ? 250 : s_act[a] + 24;
}

// ── panel ──
static void window(int y0, int y1) {
    int x0 = s_panel->xofs, x1 = s_panel->xofs + s_panel->w - 1;
    y0 += s_panel->yofs; y1 += s_panel->yofs;
    const uint8_t ca[] = { (uint8_t)(x0 >> 8), (uint8_t)x0, (uint8_t)(x1 >> 8), (uint8_t)x1 };
    const uint8_t ra[] = { (uint8_t)(y0 >> 8), (uint8_t)y0, (uint8_t)(y1 >> 8), (uint8_t)y1 };
    cmd(0x2A, ca, 4);
    cmd(0x2B, ra, 4);
    cmd(0x2C, NULL, 0);
}

// `lock`: take the bus for each changed strip only, so the microSD card (an offline run, or the app reading runs off it)
// waits one strip at most, never a whole frame's drawing.
#if CONFIG_IDF_TARGET_ESP32S3
static void render_io(const lcd_frame_t *f) {
    int w = s_panel->w;
    for (int k = 0; k < s_panel->h / SH; k++) {
        int y0 = k * SH;
        uint16_t *buf = s_io_buf[k & 1];
        if (s_io_busy && s_io_inflight == buf) io_wait();   // never draw into the strip still being sent
        lcd_draw_strip(buf, y0, f);
        uint32_t h = 2166136261u;
        const uint32_t *px = (const uint32_t *)buf;
        for (int i = 0; i < w * SH / 2; i++) h = (h ^ px[i]) * 16777619u;
        if (h == s_hash[k]) continue;
        io_wait();   // the bus is free again
        int x0 = s_panel->xofs, x1 = x0 + w - 1, ya = y0 + s_panel->yofs, yb = ya + SH - 1;
        const uint8_t ca[] = { (uint8_t)(x0 >> 8), (uint8_t)x0, (uint8_t)(x1 >> 8), (uint8_t)x1 };
        const uint8_t ra[] = { (uint8_t)(ya >> 8), (uint8_t)ya, (uint8_t)(yb >> 8), (uint8_t)yb };
        cmd(0x2A, ca, 4);
        cmd(0x2B, ra, 4);
        s_io_busy = true;
        s_io_inflight = buf;
        if (esp_lcd_panel_io_tx_color(s_io, 0x2C, buf, (size_t)w * SH * 2) == ESP_OK) s_hash[k] = h;
        else s_io_busy = false;
    }
    io_wait();
}
#endif

// The strip on the wire goes out by DMA while the next one is drawn: two wire buffers (s_wire[0/1]), one transfer in
// flight at most. Without the second buffer (no memory) each strip is waited for, as before.
static void *s_wire[2];
static spi_transaction_t s_tx;
static int s_tx_k = -1;           // the strip in flight, -1 = none
static uint32_t s_tx_h;
static bool s_tx_lock;
static int s_frame_ms, s_frame_strips, s_scene_ms;   // render time (ms, averaged), strips sent last frame
static void tx_finish(void) {
    if (s_tx_k < 0) return;
    spi_transaction_t *r;
    if (spi_device_get_trans_result(s_dev, &r, portMAX_DELAY) == ESP_OK) s_hash[s_tx_k] = s_tx_h;
    s_tx_k = -1;
    if (s_tx_lock) lcd_bus_unlock();
}

static void render(const lcd_frame_t *f, bool lock) {
#if CONFIG_IDF_TARGET_ESP32S3
    if (s_io) { render_io(f); return; }   // no card on its bus: nothing to share it with
#endif
    const int w = s_panel->w;
    const bool two = s_wire[1] != NULL;
    const size_t n = (size_t)w * SH * (s_strip3 ? 3 : 2);
    int cur = 0, sent = 0;
    for (int k = 0; k < s_panel->h / SH; k++) {
        int y0 = k * SH;
        // 16-bit panels draw straight into the wire buffer: the one not in flight
        uint16_t *px16 = s_strip3 ? s_strip : (uint16_t *)s_wire[cur];
        // The strip in flight holds the bus until tx_finish, which comes after this strip is drawn: a slow page (the
        // radar) then held it all frame. The touch waiting: let that strip finish and the bus go before drawing.
        if (s_tp_want) tx_finish();
        lcd_draw_strip(px16, y0, f);
        uint32_t h = 2166136261u;
        const uint32_t *px = (const uint32_t *)px16;
        for (int i = 0; i < w * SH / 2; i++) h = (h ^ px[i]) * 16777619u;
        if (h == s_hash[k]) continue;
        if (s_strip3) {   // RGB565 (byte-swapped for the wire) out as 18-bit: R, G, B a byte each, top bits used
            uint8_t *o = s_wire[cur];
            for (int i = 0; i < w * SH; i++) {
                uint16_t v = (uint16_t)((px16[i] >> 8) | (px16[i] << 8));
                uint8_t r = (uint8_t)(v >> 11), g = (uint8_t)((v >> 5) & 0x3F), b = (uint8_t)(v & 0x1F);
                *o++ = (uint8_t)((r << 3) | (r >> 2));
                *o++ = (uint8_t)((g << 2) | (g >> 4));
                *o++ = (uint8_t)((b << 3) | (b >> 2));
            }
        }
        tx_finish();   // the strip before has left: the bus is free for this one's window
        // The touch task runs on the other core: a mutex given back and taken again at once never lets it in, and a busy
        // page (the radar) then starved it to a reading every ~150 ms (bench 2026-12-16, CYD 3.5: swipes read 2 points).
        for (int i = 0; lock && s_tp_want && i < 200; i++) esp_rom_delay_us(10);
        if (lock) lcd_bus_lock();
        window(y0, y0 + SH - 1);
        gpio_set_level(PIN_DC, 1);
        memset(&s_tx, 0, sizeof(s_tx));
        s_tx.length = n * 8;
        s_tx.tx_buffer = s_wire[cur];
        if (spi_device_queue_trans(s_dev, &s_tx, portMAX_DELAY) == ESP_OK) {
            s_tx_k = k; s_tx_h = h; s_tx_lock = lock; sent++;
            if (two) cur ^= 1;
            else tx_finish();   // one buffer: it can't be drawn into again until sent
        } else if (lock) lcd_bus_unlock();
    }
    tx_finish();
    s_frame_strips = sent;
}

// One frame's worth of state, gathered once.
static void gather(lcd_frame_t *f, uint32_t now) {
    memset(f, 0, sizeof(*f));
    f->w = s_panel->w;
    f->h = s_panel->h;
    f->st.batt_pct = -1;
    f->st.gps_rx = -1;
    if (s_fill) s_fill(&f->st);
    f->now = now;
    f->t0 = s_t0;
    f->live = f->st.aps_live;
    f->session = f->st.aps_session;
    f->run = f->st.aps_run;
    uint32_t then = s_session_at[(now / 1000 + 1) % 10];   // the oldest of the ten samples
    f->fresh = f->session > then ? f->session - then : 0;
    f->cur = lcd_act_index(f->st.channel);
    for (int i = 0; i < LCD_ACT_N; i++) f->act[i] = s_act[i];
    f->alerting = !f->st.ota && (int32_t)(s_alert_until - now) > 0;   // an update's screen outranks alerts
    f->alert_on = !(((now - s_alert_since) / ALERT_BLINK_MS) & 1);
    memcpy(f->alert, s_alert_label, sizeof(f->alert));
    f->alert_rgb = s_alert_rgb;
    f->alert_police = s_alert_police;
    f->board = s_board;
    f->version = s_version;
    f->page = s_page;
    f->touch = s_touch_ok;
    f->theme = s_theme;
    s_head = f->st.head;
    s_head_nodes = f->st.n_nodes;
    s_pages = (uint8_t)(f->st.head ? lcd_murder_pages(f->st.n_nodes, s_panel->w) + 2 : 3);
    if (s_page >= s_pages) s_page = 0;   // crows dropped off: their page went
    if (s_edit_take) {                   // a crow was tapped: take its copy now
        if (s_zoom >= 0 && s_zoom < (int)f->st.n_nodes) s_edit = f->st.nodes[s_zoom];
        else s_zoom = -1;
        s_edit_take = false;
    } else if (s_zoom >= 0) {            // keep it live: the same crow by MAC, wherever the list moved it
        for (int i = 0; i < f->st.n_nodes; i++)
            if (!memcmp(f->st.nodes[i].mac, s_edit.mac, 6)) { s_edit = f->st.nodes[i]; break; }
    }
    // The ISS overhead: its splash takes the grid (and the hub goes to the grid) until the pass ends or a tap hides it.
    bool overhead = f->st.head && f->st.iss_state == LCD_ISS_TRACKING;
    if (!overhead) s_iss_hidden = false;
    bool show = overhead && !s_iss_hidden;
    if (show && !s_iss_show && s_zoom < 0) s_page = 0;   // a pass just began: to the grid
    s_iss_show = show;
    f->iss = show;
    f->pages = s_pages;
    f->zoom = s_zoom;
    f->renaming = s_renaming;
    if (s_zoom >= 0) { f->edit = s_edit; memcpy(f->edit_buf, s_edit_buf, sizeof(f->edit_buf)); }
    if (s_roost_taps && now - s_roost_tap_ms > 2000) s_roost_taps = 0;
    f->roost_tap = s_roost_taps;
    f->rot180 = s_rot180;
    f->invert = s_invert;
    f->roost = s_roost_at != 0;
    // The MurderNet screensaver: the hub, 1 min untouched, nothing else to show. Alerts, updates and roosting outrank it.
    bool saver = f->st.head && s_touch_ok && now - s_input_ms >= SAVER_IDLE_MS && now - s_t0 >= 5000 && !f->alerting &&
                 !f->st.ota && !f->roost && !f->iss && s_zoom < 0 && !s_roost_taps;
    if (s_saver_on && !saver) { s_page = 0; f->page = 0; }   // woken: back to the grid
    s_saver_on = saver;
    f->saver = saver;
}

// Marauder Mini v3 pin 5 (lcd_set_mini_pin5). The Mini v3 MK lights a solid white screen with pin 5 as a PWM backlight
// while Marauder drives its screen (field 2026-11-20): on some boards pin 5 may be the panel's reset line instead.
static int s_pin5 = 0;
static bool s_no_bl;   // pin 5 is the reset line: nothing to dim
void lcd_set_mini_pin5(int mode) { s_pin5 = mode; }

static void backlight(int duty) {
    if (s_no_bl) return;
    ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_1, (uint32_t)duty);
    ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_1);
}

void lcd_roost(void) {
    if (s_roost_at) return;
    s_stealth = false;   // the nest shows even if the hold went dark first
    s_roost_at = now_ms() | 1;
    if (s_task) xTaskNotifyGive(s_task);
}

// The panel off, then deep sleep until BOOT (GPIO 0, low when pressed). A wake is a fresh boot.
static void roost_sleep(void) {
    ESP_LOGI(TAG, "roost: deep sleep, BOOT wakes the board");
    lcd_bus_lock();
    cmd(0x28, NULL, 0);   // display off
    cmd(0x10, NULL, 0);   // panel sleep
    lcd_bus_unlock();
    backlight(0);
    if (s_panel && s_panel->bl >= 0) { gpio_reset_pin(s_panel->bl); gpio_set_direction(s_panel->bl, GPIO_MODE_OUTPUT); gpio_set_level(s_panel->bl, 0); }
    gpio_set_direction(GPIO_NUM_0, GPIO_MODE_INPUT);
    gpio_set_pull_mode(GPIO_NUM_0, GPIO_PULLUP_ONLY);
    while (gpio_get_level(GPIO_NUM_0) == 0) vTaskDelay(pdMS_TO_TICKS(20));   // released, or it would wake at once
#if SOC_GPIO_SUPPORT_DEEPSLEEP_WAKEUP
    esp_deep_sleep_enable_gpio_wakeup(1ULL << 0, ESP_GPIO_WAKEUP_GPIO_LOW);
#else
    esp_sleep_pd_config(ESP_PD_DOMAIN_RTC_PERIPH, ESP_PD_OPTION_ON);   // keeps the pin's pull-up through sleep
    esp_sleep_enable_ext0_wakeup(GPIO_NUM_0, 0);
#endif
    esp_deep_sleep_start();
}

// The panel's own MADCTL (its init table's 0x36), or one saved with `lcd madctl`; 180 degrees is both mirror bits flipped.
static int s_madctl = -1;
static uint8_t panel_madctl(void) {
    if (s_madctl >= 0) return (uint8_t)s_madctl;
    for (size_t i = 0; s_panel && i < s_panel->n_init; i++)
        if (s_panel->init[i].c == 0x36 && s_panel->init[i].n) return s_panel->init[i].p[0];
    return 0x48;
}
// The panel's own inversion (its init table's last 0x20 / 0x21).
static bool panel_inverts(void) {
    bool on = false;
    for (size_t i = 0; s_panel && i < s_panel->n_init; i++)
        if (s_panel->init[i].c == 0x21) on = true;
        else if (s_panel->init[i].c == 0x20 && !s_panel->init[i].n) on = false;
    return on;
}
static void rot_apply(void) {
    uint8_t m = panel_madctl() ^ (s_rot180 ? 0xC0 : 0);
    cmd(0x36, &m, 1);
    cmd(s_invert ? 0x21 : 0x20, NULL, 0);
}
void lcd_set_rotate(bool flipped) {
    s_rot180 = flipped;
    s_rot_dirty = true;
    if (s_task) xTaskNotifyGive(s_task);
}
bool lcd_rotated(void) { return s_rot180; }
void lcd_set_invert(bool on) {
    s_invert = on;
    s_invert_set = true;
    s_rot_dirty = true;
    if (s_task) xTaskNotifyGive(s_task);
}
bool lcd_inverted(void) { return s_invert; }
void lcd_set_madctl(int m) {
    s_madctl = m < 0 || m > 255 ? -1 : m;
    s_rot_dirty = true;
    if (s_task) xTaskNotifyGive(s_task);
}
int lcd_madctl(void) { return panel_madctl(); }
void lcd_set_touch_swap(bool on) { s_tp_swap = on; }

static void lcd_task(void *arg) {
    (void)arg;
    bool dark = false;
    int bl = -1;
    uint32_t last_decay = now_ms();
    static lcd_frame_t f;   // ~1.5 KB with 18 crows: off the task's stack
    for (;;) {
        uint32_t now = now_ms();
        if (s_stealth != dark) {
            dark = s_stealth;
            lcd_bus_lock();
            cmd(dark ? 0x28 : 0x29, NULL, 0);
            lcd_bus_unlock();
            if (dark) { backlight(0); bl = 0; }
            else memset(s_hash, 0, sizeof(s_hash));   // redraw everything on the way back
        }
        if (dark) { ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(FRAME_MS)); continue; }
        if (s_rot_dirty) {   // turned over: tell the panel, then redraw every strip
            s_rot_dirty = false;
            lcd_bus_lock();
            rot_apply();
            lcd_bus_unlock();
            memset(s_hash, 0, sizeof(s_hash));
        }

        gather(&f, now);
        if (now - last_decay >= 1000) {   // activity fades; a new second's slot starts at zero
            last_decay = now;
            for (int i = 0; i < LCD_ACT_N; i++) s_act[i] = (uint8_t)(s_act[i] * 3 / 4);
            s_session_at[(now / 1000) % 10] = f.session;
        }
        bool alerting = f.alerting;
        int64_t r0 = esp_timer_get_time();
        render(&f, true);
        int fm = (int)((esp_timer_get_time() - r0) / 1000);
        s_frame_ms = s_frame_ms ? (s_frame_ms * 7 + fm) / 8 : fm;   // a running average
        int sm = (int)(lcd_draw_scene_us() / 1000);
        s_scene_ms = s_scene_ms ? (s_scene_ms * 7 + sm) / 8 : sm;
        if (bl != BL_ON) { backlight(BL_ON); bl = BL_ON; }
        if (s_roost_at && now_ms() - s_roost_at >= 3000) roost_sleep();   // the nest showed for 3 s
        // The head (crow radar on screen, nothing else to do) draws back to back so the sweep moves smoothly.
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(alerting ? ALERT_BLINK_MS / 2 : s_head ? 10 : FRAME_MS));   // a touch wakes it early
    }
}

void lcd_start(const char *board, const char *version, lcd_fill_fn fill_fn) {
#if CONFIG_IDF_TARGET_ESP32S3
    if (!s_dev && !s_io) return;
#else
    if (!s_dev) return;
#endif
    if (!s_panel || s_task) return;
    s_strip = heap_caps_malloc((size_t)s_panel->w * SH * 2, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
#if CONFIG_IDF_TARGET_ESP32S3
    if (s_io && s_strip) {
        s_io_buf[0] = s_strip;
        s_io_buf[1] = heap_caps_malloc((size_t)s_panel->w * SH * 2, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
        if (!s_io_buf[1]) s_io_buf[1] = s_strip;   // one buffer: still works, only without the overlap
    }
#endif
    if (s_strip && s_panel->rgb666) {
        s_strip3 = heap_caps_malloc((size_t)s_panel->w * SH * 3, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
        if (!s_strip3) { free(s_strip); s_strip = NULL; }
    }
    if (s_strip) {   // the wire buffers: a second one lets drawing run while the first is sent
        s_wire[0] = s_strip3 ? (void *)s_strip3 : (void *)s_strip;
        s_wire[1] = heap_caps_malloc((size_t)s_panel->w * SH * (s_strip3 ? 3 : 2), MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
        if (!s_wire[1]) ESP_LOGW(TAG, "lcd: one strip buffer (no overlap)");
    }
    if (!s_strip) {
        ESP_LOGW(TAG, "lcd: no memory");
        return;
    }
    s_board = board; s_version = version; s_fill = fill_fn;
    if (!s_bus_lock) s_bus_lock = xSemaphoreCreateMutex();

    s_no_bl = s_panel == &MINI && s_pin5 == 1;
    if (s_no_bl) {
        // Pin 5 as the panel's reset line: one clean pulse, then held high for good.
        gpio_set_direction(s_panel->bl, GPIO_MODE_OUTPUT);
        gpio_set_level(s_panel->bl, 1); esp_rom_delay_us(1000);
        gpio_set_level(s_panel->bl, 0); esp_rom_delay_us(10000);
        gpio_set_level(s_panel->bl, 1); vTaskDelay(pdMS_TO_TICKS(120));
        ESP_LOGI(TAG, "lcd: Mini pin 5 as reset");
    } else {
        ledc_timer_config_t tc = { .speed_mode = LEDC_LOW_SPEED_MODE, .duty_resolution = LEDC_TIMER_8_BIT,
                                   .timer_num = LEDC_TIMER_1, .freq_hz = 5000, .clk_cfg = LEDC_AUTO_CLK };
        bool invert = s_panel->bl_low && !(s_panel == &MINI && s_pin5 == 2);
        ledc_channel_config_t cc = { .gpio_num = s_panel->bl, .speed_mode = LEDC_LOW_SPEED_MODE, .channel = LEDC_CHANNEL_1,
                                     .timer_sel = LEDC_TIMER_1, .duty = 0, .flags.output_invert = invert };
        if (ledc_timer_config(&tc) != ESP_OK || ledc_channel_config(&cc) != ESP_OK) ESP_LOGW(TAG, "lcd: backlight PWM failed");
    }

    lcd_bus_lock();
    for (size_t i = 0; i < s_panel->n_init; i++) {
        const init_t *in = &s_panel->init[i];
        if (cmd(in->c, in->p, in->n) != ESP_OK) { lcd_bus_unlock(); ESP_LOGW(TAG, "lcd didn't take its setup"); return; }
        if (in->ms) vTaskDelay(pdMS_TO_TICKS(in->ms));
    }
    // Orientation and inversion once more after the table, always: an FNK0104S that never answers 77 96 came up white
    // for black with its table's 0x21 not taking, yet took the same 0x21 sent afterwards (bench 2026-12-10). With
    // nothing saved, inversion is what the panel's table asks for; a saved `lcd invert` wins.
    if (!s_invert_set) s_invert = panel_inverts();
    if (s_rot180 || s_madctl >= 0) rot_apply();
    else cmd(s_invert ? 0x21 : 0x20, NULL, 0);
    s_rot_dirty = false;
    s_t0 = now_ms();
    static lcd_frame_t f;
    gather(&f, s_t0);
    render(&f, false);   // the splash is on the panel before it lights up (the bus is already held)
    cmd(0x29, NULL, 0);
    lcd_bus_unlock();
    backlight(BL_ON);
    if (xTaskCreate(lcd_task, "wd_lcd", 4864, NULL, 1, &s_task) != pdPASS) { s_task = NULL; return; }
    ESP_LOGI(TAG, "lcd: %s running", s_panel->name);
}

bool lcd_running(void) { return s_task != NULL; }

// ── microSD slot on the panel's bus (Koko V8 / AWOK Dual C5 / Mini v3: CS 10; Waveshare 1.47: CS 4) ──
bool lcd_sd_slot(int *host, int *cs) {
    // Waveshare 1.47: no GPS, so nothing would ever be saved; its card select is only held idle (bus_open).
    if (!s_task || !s_panel || is_ws147() || PIN_SD_CS < 0 || !s_sd_cs) return false;
    if (host) *host = HOST;
    if (cs) *cs = PIN_SD_CS;
    return true;
}

void lcd_bus_lock(void) { if (s_bus_lock) xSemaphoreTake(s_bus_lock, portMAX_DELAY); }
void lcd_bus_unlock(void) { if (s_bus_lock) xSemaphoreGive(s_bus_lock); }
void lcd_frame_stats(int *ms, int *strips, int *scene_ms) { *ms = s_frame_ms; *strips = s_frame_strips; *scene_ms = s_scene_ms; }
const char *lcd_size(void) { return !s_task ? "" : s_panel->size; }

void lcd_alert(const char *label, uint32_t ms, bool soft, uint32_t rgb, bool police) {
    if (!s_task) return;
    uint32_t now = now_ms();
    if (!ms) { s_alert_until = now; return; }   // `led off`: back to the dashboard
    if (soft && (int32_t)(s_alert_until - now) > 0) return;
    size_t n = 0;
    for (; label[n] && n < sizeof(s_alert_label) - 1; n++)   // one word from the app: '_' stands for a space
        s_alert_label[n] = label[n] == '_' ? ' ' : (char)toupper((unsigned char)label[n]);
    s_alert_label[n] = '\0';
    if (!n) strcpy(s_alert_label, "ALERT");
    s_alert_rgb = rgb;
    s_alert_police = police;
    s_alert_since = now;
    s_alert_until = now + ms;
    s_input_ms = now;   // an alert wakes the screensaver; after it, the grid shows
}

void lcd_set_stealth(bool on) { s_stealth = on; }
void lcd_set_theme(int t) { s_theme = (uint8_t)(t >= 0 && t < LCD_THEMES ? t : 0); if (s_task) xTaskNotifyGive(s_task); }
int lcd_theme(void) { return s_theme; }
void lcd_set_touch_flip(bool x, bool y) { s_tp_flip_x = x; s_tp_flip_y = y; }
void lcd_set_rename_handler(lcd_rename_fn fn) { s_rename_fn = fn; }
