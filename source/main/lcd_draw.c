// WardriveESP — the color screens' scenes: boot splash (radar sweep), live dashboard, alert banner, firmware update,
// offline runs going to the phone, each in a 240x320, a narrow 172x320 and a compact 128x128 layout.
// Anti-aliased text from lcd_fonts.h; everything is drawn per 16-row strip, clipped, straight into the wire buffer.
// SPDX-License-Identifier: MIT

#include <stdio.h>
#include <string.h>
#include "lcd_draw.h"
#include "lcd_fonts.h"
#include "lcd_sprites.h"
static uint16_t gps_text(char *b, size_t n, const lcd_status_t *st);
#ifdef ESP_PLATFORM
#include "esp_timer.h"
static uint32_t s_scene_us;   // time spent in the radar this frame (lcd_draw_scene_us)
uint32_t lcd_draw_scene_us(void) { uint32_t v = s_scene_us; s_scene_us = 0; return v; }
#else
uint32_t lcd_draw_scene_us(void) { return 0; }
#endif
#if defined(__has_include)
#if __has_include("sdkconfig.h")
#include "sdkconfig.h"
#endif
#endif
#if defined(CONFIG_IDF_TARGET_ESP32S3) || defined(CONFIG_IDF_TARGET_ESP32) || defined(MURDER_AWOK_HUB)
#define HAVE_HUB 1    // the hub's own screens (roost nest, splash): S3 and ESP32 (ThingPulse Grande) builds
#include <math.h>
#include <stdint.h>
// The crow Scope background: only when crow/tools/crow_export.py has made main/crow_art.h from art you're allowed
// to ship (~330 KB). The file isn't in the repo: without it the hub draws a plain radar instead.
#if defined(__has_include) && __has_include("crow_art.h")
#define HAVE_CROW 1
#include "crow_art.h"
#else
#define HAVE_CROW 0
#define CROW_SCX 160   // no crow: the radar alone, centered where he'd sit
#define CROW_SCY 240
#endif
static void crow_scene(uint32_t t, uint32_t period, int lvl);
#else
#define HAVE_HUB 0
#define HAVE_CROW 0
#endif

#define W  s_w
#define H  s_h
#define SH LCD_SH

#define RGB(r, g, b) ((uint16_t)((((r) & 0xF8) << 8) | (((g) & 0xFC) << 3) | ((b) >> 3)))
#define C_BLACK  RGB(0, 0, 0)
#define C_WHITE  RGB(255, 255, 255)

// Color themes: the colors that set the look (backgrounds, panels, the cyan→magenta accents). Theme 0 is the stock
// palette, so every board that never picks one looks as it always did. Status colors below stay fixed.
typedef struct {
    const char *name;
    uint16_t navy, head0, head1, panel, edge, faint, dim, cyan, teal, mag;
} theme_t;
static const theme_t THEMES[LCD_THEMES] = {
    { "cyan",   RGB(8, 18, 34),  RGB(12, 28, 50), RGB(4, 10, 20), RGB(14, 24, 38), RGB(34, 52, 76),  RGB(44, 58, 78),
      RGB(122, 142, 164), RGB(0, 229, 255),   RGB(0, 96, 120),  RGB(255, 46, 214) },
    { "amber",  RGB(22, 13, 4),  RGB(44, 26, 6),  RGB(14, 8, 2),  RGB(34, 21, 8),  RGB(86, 58, 22),  RGB(92, 68, 36),
      RGB(186, 160, 120), RGB(255, 178, 36),  RGB(120, 72, 0),  RGB(255, 96, 32) },
    { "green",  RGB(4, 18, 10),  RGB(8, 36, 18),  RGB(2, 12, 6),  RGB(10, 30, 16), RGB(28, 72, 42),  RGB(40, 76, 52),
      RGB(136, 176, 146), RGB(60, 255, 140),  RGB(0, 110, 50),  RGB(200, 255, 60) },
    { "red",    RGB(22, 2, 4),   RGB(48, 4, 8),   RGB(14, 0, 2),  RGB(36, 6, 8),   RGB(110, 18, 24), RGB(96, 26, 30),
      RGB(196, 120, 120), RGB(255, 40, 40),   RGB(130, 8, 14),  RGB(255, 140, 40) },
    { "violet", RGB(14, 8, 30),  RGB(28, 14, 52), RGB(8, 4, 20),  RGB(24, 14, 44), RGB(62, 42, 100), RGB(68, 52, 100),
      RGB(160, 146, 196), RGB(180, 124, 255), RGB(70, 40, 130), RGB(255, 80, 200) },
};
static const theme_t *s_th = &THEMES[0];
#define C_NAVY   (s_th->navy)
#define C_HEAD0  (s_th->head0)
#define C_HEAD1  (s_th->head1)
#define C_PANEL  (s_th->panel)
#define C_EDGE   (s_th->edge)
#define C_FAINT  (s_th->faint)
#define C_DIM    (s_th->dim)
#define C_CYAN   (s_th->cyan)
#define C_TEAL   (s_th->teal)
#define C_MAG    (s_th->mag)
#define S_BLE    RGB(0, 229, 255)    // a node held over Bluetooth: the same cyan in every theme
#define S_UPD    RGB(255, 46, 214)   // a node taking an update
#define C_GREEN  RGB(60, 255, 140)
#define C_AMBER  RGB(255, 178, 36)
#define C_YEL    RGB(255, 232, 0)
#define C_BLUE   RGB(86, 146, 255)
#define C_RED    RGB(255, 36, 60)
#define C_BLOOD  RGB(96, 0, 14)
#define C_PINK   RGB(255, 79, 163)
#define C_PLUM   RGB(64, 0, 38)
#define C_GOLD   RGB(255, 196, 40)   // the Murder's banner
#define C_CROWBOX RGB(14, 28, 60)    // a crow tile's dark blue

static uint16_t *s_px;
static int s_y0, s_w = LCD_W, s_h = LCD_H;

// Angle of (dx, dy) in 1/256 turns, counterclockwise from +x with y down (within about a quarter of a step).
static int iatan2(int dy, int dx) {
    int ax = dx < 0 ? -dx : dx, ay = dy < 0 ? -dy : dy;
    if (!ax && !ay) return 0;
    int mx = ax > ay ? ax : ay, mn = ax > ay ? ay : ax;
    int z = mn * 256 / mx;
    int a = (32 * z + 11 * z * (256 - z) / 256) / 256;   // atan(z), 0-32
    if (ay > ax) a = 64 - a;
    if (dx < 0) a = 128 - a;
    if (dy < 0) a = 256 - a;
    return a & 255;
}

// ── pixels ──
static inline uint16_t sw(uint16_t c) { return (uint16_t)((c >> 8) | (c << 8)); }
static inline bool in_strip(int x, int y) { return (unsigned)x < (unsigned)W && y >= s_y0 && y < s_y0 + SH; }

static uint16_t mix(uint16_t a, uint16_t b, int t, int n) {   // a → b, step t of n
    if (n <= 0 || t >= n) return b;
    if (t <= 0) return a;
    int r = ((a >> 11) * (n - t) + (b >> 11) * t) / n, g = (((a >> 5) & 63) * (n - t) + ((b >> 5) & 63) * t) / n,
        bl = ((a & 31) * (n - t) + (b & 31) * t) / n;
    return (uint16_t)((r << 11) | (g << 5) | bl);
}

// `a` is coverage 0-16.
static inline void blend(int x, int y, uint16_t c, int a) {
    if (a <= 0 || !in_strip(x, y)) return;
    uint16_t *p = &s_px[(y - s_y0) * W + x];
    *p = a >= 16 ? sw(c) : sw(mix(sw(*p), c, a, 16));
}

static void fill(int x, int y, int w, int h, uint16_t c) {
    if (x < 0) { w += x; x = 0; }
    if (x + w > W) w = W - x;
    int ya = y < s_y0 ? s_y0 : y, yb = y + h > s_y0 + SH ? s_y0 + SH : y + h;
    if (w <= 0 || ya >= yb) return;
    uint16_t v = sw(c);
    for (int j = ya; j < yb; j++) {
        uint16_t *row = s_px + (j - s_y0) * W + x;
        for (int i = 0; i < w; i++) row[i] = v;
    }
}
static void fill_a(int x, int y, int w, int h, uint16_t c, int a) {
    int ya = y < s_y0 ? s_y0 : y, yb = y + h > s_y0 + SH ? s_y0 + SH : y + h;
    for (int j = ya; j < yb; j++) for (int i = x; i < x + w; i++) blend(i, j, c, a);
}
// Vertical gradient c1 (row y) → c2 (row y + h - 1).
static void vgrad(int x, int y, int w, int h, uint16_t c1, uint16_t c2) {
    int ya = y < s_y0 ? s_y0 : y, yb = y + h > s_y0 + SH ? s_y0 + SH : y + h;
    for (int j = ya; j < yb; j++) fill(x, j, w, 1, mix(c1, c2, j - y, h - 1));
}
static void hgrad(int x, int y, int w, int h, uint16_t c1, uint16_t c2) {
    if (y + h <= s_y0 || y >= s_y0 + SH) return;
    for (int i = 0; i < w; i++) fill(x + i, y, 1, h, mix(c1, c2, i, w - 1));
}

// Coverage (0-16, 4×4 samples) of pixel (i, j) by a rounded rectangle.
static int rr_cov(int i, int j, int x, int y, int w, int h, int r) {
    if (i < x || i >= x + w || j < y || j >= y + h) return 0;
    int cx = i < x + r ? x + r : i >= x + w - r ? x + w - r : -1;
    int cy = j < y + r ? y + r : j >= y + h - r ? y + h - r : -1;
    if (cx < 0 || cy < 0) return 16;
    int n = 0, rr = r * 8 * r * 8;
    for (int sy = 0; sy < 4; sy++)
        for (int sx = 0; sx < 4; sx++) {
            int dx = i * 8 + sx * 2 + 1 - cx * 8, dy = j * 8 + sy * 2 + 1 - cy * 8;
            if (dx * dx + dy * dy <= rr) n++;
        }
    return n;
}
static void rrect(int x, int y, int w, int h, int r, uint16_t c, int a) {
    int ya = y < s_y0 ? s_y0 : y, yb = y + h > s_y0 + SH ? s_y0 + SH : y + h;
    for (int j = ya; j < yb; j++)
        for (int i = x; i < x + w; i++) {
            int cov = rr_cov(i, j, x, y, w, h, r);
            if (cov) blend(i, j, c, cov * a / 16);
        }
}
static void rrect_line(int x, int y, int w, int h, int r, int t, uint16_t c, int a) {
    int ya = y < s_y0 ? s_y0 : y, yb = y + h > s_y0 + SH ? s_y0 + SH : y + h;
    for (int j = ya; j < yb; j++)
        for (int i = x; i < x + w; i++) {
            if (i >= x + t + r && i < x + w - t - r && j >= y + t && j < y + h - t) { i = x + w - t - r - 1; continue; }
            int cov = rr_cov(i, j, x, y, w, h, r) - rr_cov(i, j, x + t, y + t, w - 2 * t, h - 2 * t, r > t ? r - t : 0);
            if (cov > 0) blend(i, j, c, cov * a / 16);
        }
}
// Disc (th = 0) or ring of thickness th, anti-aliased.
static void circle(int cx, int cy, int r, int th, uint16_t c, int a) {
    if (cy + r < s_y0 || cy - r >= s_y0 + SH) return;
    int ya = cy - r - 1 < s_y0 ? s_y0 : cy - r - 1, yb = cy + r + 1 >= s_y0 + SH ? s_y0 + SH - 1 : cy + r + 1;
    int ro = r * 8 * r * 8, ri = th ? (r - th) * 8 * (r - th) * 8 : -1;
    int out2 = (r + 2) * (r + 2), in2 = th && r - th - 2 > 0 ? (r - th - 2) * (r - th - 2) : 0;
    for (int j = ya; j <= yb; j++)
        for (int i = cx - r - 1; i <= cx + r + 1; i++) {
            int qx = i - cx, qy = j - cy, q2 = qx * qx + qy * qy;
            if (q2 > out2 || q2 < in2) continue;   // nowhere near the edge: no sample can land in it
            int n = 0;
            for (int sy = 0; sy < 4; sy++)
                for (int sx = 0; sx < 4; sx++) {
                    int dx = i * 8 + sx * 2 + 1 - cx * 8 - 4, dy = j * 8 + sy * 2 + 1 - cy * 8 - 4, d = dx * dx + dy * dy;
                    if (d <= ro && d > ri) n++;
                }
            if (n) blend(i, j, c, n * a / 16);
        }
}

// ── text ──
static const lcd_glyph_t *glyph_of(const lcd_font_t *f, char c) {
    if ((uint8_t)c < f->first || (uint8_t)c > f->last) c = '?';
    if ((uint8_t)c < f->first || (uint8_t)c > f->last) return NULL;
    return &f->g[(uint8_t)c - f->first];
}
static int text_w(const lcd_font_t *f, const char *s, int sp) {
    int w = 0;
    for (; *s; s++) { const lcd_glyph_t *g = glyph_of(f, *s); if (g) w += g->adv + sp; }
    return w > 0 ? w - sp : 0;
}
enum { SOLID, VERT, HORIZ };
// Text with its baseline at `base`. VERT shades c1 (cap top) → c2 (baseline), HORIZ c1 (left) → c2 (right end).
static void text_ex(const lcd_font_t *f, int x, int base, const char *s, int sp, uint16_t c1, uint16_t c2, int mode, int a) {
    int top = base - f->ascent, span = text_w(f, s, sp), x0 = x, cap = f->ascent * 3 / 4;
#ifdef LCD_MARGIN_CHECK
    int bold = f == &font_small;   // its glyphs carry a baked 1 px bold (gen.py): ink 1 px past the advance
    if (base - 1 >= s_y0 && base - 1 < s_y0 + SH && (x < LCD_MARGIN_CHECK || x + span + bold > W - LCD_MARGIN_CHECK))
        fprintf(stderr, "  %dx%d text '%s' spans x %d..%d (y %d)\n", W, H, s, x, x + span + bold, base);
#endif
    if (top + f->height <= s_y0 || top >= s_y0 + SH) return;
    for (; *s; s++) {
        const lcd_glyph_t *g = glyph_of(f, *s);
        if (!g) continue;
        int gy = top + g->yo, gx = x + g->xo;
        if (g->w && gy < s_y0 + SH && gy + g->h > s_y0) {
            int ra = s_y0 - gy > 0 ? s_y0 - gy : 0, rb = s_y0 + SH - gy < g->h ? s_y0 + SH - gy : g->h;
            for (int row = ra; row < rb; row++) {
                uint16_t c = c1;
                if (mode == VERT) c = mix(c1, c2, gy + row - (base - cap), cap);
                for (int col = 0; col < g->w; col++) {
                    int k = row * g->w + col;
                    int v = (f->bits[g->off + k / 2] >> ((k & 1) ? 0 : 4)) & 15;
                    if (!v) continue;
                    if (mode == HORIZ) c = mix(c1, c2, gx + col - x0, span);
                    blend(gx + col, gy + row, c, (v * a + 7) / 15);
                }
            }
        }
        x += g->adv + sp;
    }
}
static void text(const lcd_font_t *f, int x, int base, const char *s, uint16_t c) { text_ex(f, x, base, s, 0, c, c, SOLID, 16); }
static void text_r(const lcd_font_t *f, int xr, int base, const char *s, uint16_t c) { text(f, xr - text_w(f, s, 0), base, s, c); }
// A soft halo: the text smeared around itself, faint.
static void glow(const lcd_font_t *f, int x, int base, const char *s, uint16_t c, int a) {
    static const int8_t D[][2] = { {-3,0},{3,0},{0,-3},{0,3},{-2,-2},{2,-2},{-2,2},{2,2},{-1,0},{1,0},{0,-1},{0,1} };
    for (size_t i = 0; i < sizeof(D) / sizeof(D[0]); i++) text_ex(f, x + D[i][0], base + D[i][1], s, 0, c, c, SOLID, a);
}

// ── pieces ──
// Navy at the top to black at the bottom, dithered: 16-bit color has only a handful of shades this dark, so a plain
// gradient showed as bands with hard edges (bench 2026-12-16, Freenove 4.0). A 4x4 ordered pattern mixes the two
// nearest shades so the fade reads as smooth.
static void background(void) {
    static const uint8_t BAYER[4][4] = { { 0, 8, 2, 10 }, { 12, 4, 14, 6 }, { 3, 11, 1, 9 }, { 15, 7, 13, 5 } };
    const uint16_t a = C_NAVY, b = C_BLACK;
    const int ar = a >> 11, ag = (a >> 5) & 63, ab = a & 31, br = b >> 11, bg = (b >> 5) & 63, bb = b & 31;
    for (int y = s_y0; y < s_y0 + SH && y < H; y++) {
        const int t = y, n = H > 1 ? H - 1 : 1;
        const int r16 = (ar * (n - t) + br * t) * 16 / n, g16 = (ag * (n - t) + bg * t) * 16 / n, b16 = (ab * (n - t) + bb * t) * 16 / n;
        uint16_t *row = s_px + (y - s_y0) * W;
        const uint8_t *bay = BAYER[y & 3];
        for (int x = 0; x < W; x++) {
            int d = bay[x & 3], r = (r16 + d) >> 4, g = (g16 + d) >> 4, bl = (b16 + d) >> 4;
            if (r > 31) r = 31;
            if (g > 63) g = 63;
            if (bl > 31) bl = 31;
            row[x] = sw((uint16_t)((r << 11) | (g << 5) | bl));
        }
    }
    for (int y = 8; y < H; y += 16) {   // HUD dot grid
        if (y < s_y0 || y >= s_y0 + SH) continue;
        for (int x = 8; x < W; x += 16) blend(x, y, C_FAINT, 9);
    }
}

static void esp_pill(int x, int y) {
    int pw = text_w(&font_title, "ESP", 0) + 10;
    rrect(x, y, pw, 20, 5, C_CYAN, 16);
    text(&font_title, x + 5, y + 16, "ESP", C_BLACK);
}

// The hub's battery as a row value: "87%  3.92V" (the voltage when the gauge reads one).
static void batt_text(char *b, size_t n, const lcd_status_t *st) {
    if (st->batt_mv > 0) snprintf(b, n, "%d%%  %d.%02dV", st->batt_pct, st->batt_mv / 1000, st->batt_mv % 1000 / 10);
    else snprintf(b, n, "%d%%", st->batt_pct);
}
static void battery(int pct, int x, int y) {
    if (pct < 0) return;
    if (pct > 100) pct = 100;
    uint16_t c = pct > 40 ? C_GREEN : pct > 15 ? C_AMBER : C_RED;
    rrect_line(x, y, 36, 18, 4, 1, C_DIM, 16);
    rrect(x + 36, y + 5, 3, 8, 1, C_DIM, 16);
    int lw = 32 * pct / 100;
    if (lw > 0) rrect(x + 2, y + 2, lw, 14, 3, mix(c, C_BLACK, 7, 16), 16);
    if (lw > 0) rrect(x + 2, y + 2, lw, 3, 2, c, 10);
    char b[8];
    snprintf(b, sizeof(b), "%d", pct);
    text(&font_small, x + 18 - text_w(&font_small, b, 0) / 2, y + 14, b, C_WHITE);
}

static void seg(int x0, int y0, int x1, int y1, int r, uint16_t c, int a);
// No battery connected: the board runs on USB. The battery's outline in cyan, a bolt and "USB" in it.
static void usb_power(int x, int y) {
    rrect_line(x, y, 36, 18, 4, 1, C_CYAN, 16);
    rrect(x + 36, y + 5, 3, 8, 1, C_CYAN, 16);
    seg(x + 9, y + 3, x + 5, y + 10, 2, C_AMBER, 16);   // the bolt
    seg(x + 5, y + 10, x + 9, y + 9, 2, C_AMBER, 16);
    seg(x + 9, y + 9, x + 5, y + 16, 2, C_AMBER, 16);
    text(&font_small, x + 13, y + 14, "USB", C_WHITE);
}

static void header(const lcd_frame_t *f) {
    vgrad(0, 0, W, 42, C_HEAD0, C_HEAD1);
    if (f->st.head) text_ex(&font_term, 9, 30, "MURDERNET", 1, C_GOLD, C_GOLD, SOLID, 16);   // the hub's own name
    else {
        text_ex(&font_head, 9, 29, "WARDRIVE", 0, C_CYAN, C_MAG, HORIZ, 16);
        esp_pill(9 + text_w(&font_head, "WARDRIVE", 0) + 6, 11);
    }
    if (!f->st.head) battery(f->st.batt_pct, W - 44, 12);   // the hub shows its battery on the board page
    hgrad(0, 41, W, 2, C_CYAN, C_MAG);
    int gx = (int)((f->now / 6) % (W + 80)) - 40;   // a glint runs along the edge
    for (int i = -40; i <= 40; i++) {
        int a = 12 - (i < 0 ? -i : i) * 12 / 40;
        blend(gx + i, 41, C_WHITE, a);
        blend(gx + i, 42, C_WHITE, a / 2);
    }
}

static void status_pill(const lcd_frame_t *f) {
    const lcd_status_t *st = &f->st;
    bool sd = !st->usb && !st->ble && st->sd_log;   // offline run going to the microSD card
    uint16_t c = st->usb ? C_GREEN : st->ble ? C_CYAN : sd ? C_MAG : C_AMBER;
    rrect(8, 50, 224, 28, 14, c, 3);
    rrect_line(8, 50, 224, 28, 14, 1, c, 11);
    bool linked = st->usb || st->ble;
    int pulse = linked ? 16 : (int)((f->now / 90) % 16);
    if (!linked && pulse > 8) pulse = 16 - pulse;
    circle(25, 64, 9, 0, c, linked ? 4 : pulse / 2);
    circle(25, 64, 5, 0, c, linked ? 16 : 8 + pulse);
    uint32_t up = (f->now - f->t0) / 1000;
    char b[12];
    if (up < 3600) snprintf(b, sizeof(b), "%lu:%02lu", (unsigned long)(up / 60), (unsigned long)(up % 60));
    else snprintf(b, sizeof(b), "%luh%02lu", (unsigned long)(up / 3600), (unsigned long)((up / 60) % 60));
    int clock_x = 222 - text_w(&font_small, b, 0);
    text(&font_small, clock_x, 69, b, C_DIM);
    const char *what = st->usb ? "USB" : st->ble ? "BLUETOOTH" : sd ? "SAVING TO SD" :
                       st->sd_wait_gps ? "NO GPS FIX" : st->no_slot ? "SCANNING" : "NOT SAVING";   // no phone and no card: nothing is kept
    char h[sizeof(st->holder) + 3] = "";
    if (linked && st->holder[0]) {
        // The holder's name beside the link: "BLUETOOTH" gives way to "BT" when the whole name won't fit beside it,
        // a long name is cut back to whole words, and a name that would show only a few letters is left off.
        int room_full = clock_x - 8 - (38 + text_w(&font_mid, what, 1) + 7);
        if (st->ble && text_w(&font_mid, st->holder, 0) > room_full) what = "BT";
        int room = clock_x - 8 - (38 + text_w(&font_mid, what, 1) + 7);
        strlcpy(h, st->holder, sizeof(h));
        if (text_w(&font_mid, h, 0) > room) {
            char *sp = strrchr(h, ' ');
            while (sp && text_w(&font_mid, h, 0) > room) { *sp = 0; sp = strrchr(h, ' '); }
            size_t hl = strlen(h);   // "RocketGod's" cut from "RocketGod's iPad" reads better as "RocketGod"
            if (hl > 2 && hl < strlen(st->holder) && h[hl - 1] == 's' && h[hl - 2] == 0x27) h[hl - 2] = 0;
            if (text_w(&font_mid, h, 0) > room) {   // one long word: shortened with an ellipsis
                char t[sizeof(h) + 3];
                for (size_t n = strlen(h); n > 0; n--) {
                    h[n - 1] = 0;
                    snprintf(t, sizeof(t), "%s...", h);
                    if (text_w(&font_mid, t, 0) <= room) break;
                }
                strlcpy(h, strlen(h) >= 4 ? t : "", sizeof(h));
            }
        }
    }
    text_ex(&font_mid, 38, 71, what, 1, c, c, SOLID, 16);
    if (h[0]) text(&font_mid, 38 + text_w(&font_mid, what, 1) + 7, 71, h, C_WHITE);
}

/// Saving an offline run to the card: the board itself is collecting (linked, the phone is).
static bool collecting(const lcd_status_t *st) { return !st->usb && !st->ble && st->sd_log; }

// Two counts side by side at one size: APs in range now, and this run's unique APs (SENT to the phone, SAVED to the
// card, or only SEEN). Both step down a font together when either gets long.
/// A count that stays big: exact to 99999, then 100K-9999K, then 10M up. The count fonts hold digits only, so the
/// K / M is drawn after in the title font.
static const char *count_short(char *b, size_t n, unsigned long v) {
    if (v < 100000) { snprintf(b, n, "%lu", v); return ""; }
    if (v < 10000000) { snprintf(b, n, "%lu", v / 1000); return "K"; }
    snprintf(b, n, "%lu", v / 1000000);
    return "M";
}

static int count_w(const lcd_font_t *nf, const char *b, const char *unit) {
    return text_w(nf, b, 1) + (*unit ? 2 + text_w(&font_title, unit, 0) : 0);
}

static void ap_count(const lcd_font_t *nf, int x, int base, const char *b, const char *unit) {
    glow(nf, x, base, b, C_TEAL, 3);
    text_ex(nf, x, base, b, 1, C_WHITE, C_CYAN, VERT, 16);
    if (*unit) text(&font_title, x + text_w(nf, b, 1) + 2, base, unit, C_CYAN);
}

static void ap_block(const lcd_frame_t *f) {
    bool col = collecting(&f->st);
    const int cw = 106, rx = 126;   // column width, right column x
    fill(10, 87, 3, 11, C_CYAN);
    text_ex(&font_small, 18, 97, "IN RANGE", 1, C_DIM, C_DIM, SOLID, 16);
    fill(rx - 8, 87, 3, 11, col ? C_MAG : C_TEAL);
    bool linked = f->st.usb || f->st.ble;
    const char *rl = linked ? "SENT" : col ? "SAVED" : "SEEN";
    text_ex(&font_small, rx, 97, rl, 1, C_DIM, C_DIM, SOLID, 16);
    if (f->fresh) {   // new in the last 10 s, after the right label
        char p[12];
        snprintf(p, sizeof(p), "+%lu", (unsigned long)f->fresh);
        int px = rx + text_w(&font_small, rl, 1) + 6, pw = text_w(&font_small, p, 0) + 10;
        if (px + pw <= W - 4) {
            rrect(px, 85, pw, 15, 7, C_GREEN, 4);
            rrect_line(px, 85, pw, 15, 7, 1, C_GREEN, 14);
            text(&font_small, px + 5, 97, p, C_GREEN);
        }
    }
    char a[16], b[16];
    const char *ua = count_short(a, sizeof(a), f->live), *ub = count_short(b, sizeof(b), f->run);
    static const lcd_font_t *const FS[] = { &font_huge, &font_big, &font_num, &font_head };
    static const int BASE[] = { 158, 150, 144, 140 };
    int k = 0;
    while (k < 3 && (count_w(FS[k], a, ua) > cw || count_w(FS[k], b, ub) > cw)) k++;
    fill_a(rx - 10, 106, 1, 52, C_EDGE, 10);
    ap_count(FS[k], 10, BASE[k], a, ua);
    ap_count(FS[k], rx - 2, BASE[k], b, ub);
}

static void tile(int x, int y, const char *label, const char *value, const char *unit, uint16_t accent) {
    rrect(x, y, 112, 36, 7, C_PANEL, 16);
    rrect_line(x, y, 112, 36, 7, 1, C_EDGE, 16);
    rrect(x + 4, y + 8, 3, 20, 1, accent, 16);
    text_ex(&font_small, x + 14, y + 14, label, 1, C_DIM, C_DIM, SOLID, 16);
    text(&font_med, x + 14, y + 32, value, C_WHITE);
    if (unit && *unit) text(&font_small, x + 18 + text_w(&font_med, value, 0), y + 31, unit, accent);
}

static void tiles(const lcd_frame_t *f) {
    const lcd_status_t *st = &f->st;
    char b[16];
    uint16_t mc = !strcmp(st->mode, "BT") ? C_BLUE : !strcmp(st->mode, "CAP") ? C_MAG : !strcmp(st->mode, "CSI") ? C_AMBER : C_CYAN;
    tile(6, 168, "MODE", st->mode[0] ? st->mode : "--", NULL, mc);
    if (st->channel) snprintf(b, sizeof(b), "%u", st->channel);
    else snprintf(b, sizeof(b), "--");
    tile(122, 168, "CHANNEL", b, st->channel ? (st->channel <= 14 ? "2.4 GHz" : "5 GHz") : NULL, C_YEL);
    snprintf(b, sizeof(b), "%lu", (unsigned long)st->captures);
    tile(6, 208, "CAPTURES", b, NULL, st->captures ? C_MAG : C_EDGE);
    snprintf(b, sizeof(b), "%lu", (unsigned long)st->bt_devices);
    tile(122, 208, "BT DEVICES", b, NULL, C_BLUE);
}

// Touch boards (Koko V8, AWOK Dual C5): which of the three pages shows, as dots at the bottom right.
static void reg_dots(const lcd_frame_t *f) {
    if (!f->touch) return;
    for (int i = 0; i < 3; i++) {
        int cx = 210 + i * 12;
        if (i == f->page) circle(cx, 310, 4, 0, C_CYAN, 16);
        else circle(cx, 310, 3, 1, C_DIM, 12);
    }
}

static void spectrum(const lcd_frame_t *f) {
    const int base = 296, top = 40;
    hgrad(6, base + 1, 228, 1, C_EDGE, C_EDGE);
    for (int i = 0; i < LCD_ACT_N; i++) {
        int x = i < 14 ? 8 + i * 6 : 96 + (i - 14) * 5, bw = i < 14 ? 5 : 4;
        int h = f->act[i] * top / 250;
        if (i == f->cur) {
            if (h < 4) h = 4;
            vgrad(x, base - h, bw, h, C_YEL, C_AMBER);
            fill_a(x - 1, base - h - 2, bw + 2, h + 2, C_YEL, 3);
            for (int k = 0; k < 3; k++) fill(x + k * bw / 6, base + 3 + k, bw - k * bw / 3, 1, C_YEL);
        } else if (f->act[i] < 6) {
            fill(x, base - 2, bw, 2, C_FAINT);
        } else {
            for (int y = 0; y < h; y++) fill(x, base - 1 - y, bw, 1, mix(C_TEAL, C_MAG, y, top));
            fill_a(x, base - h - 1, bw, 1, C_WHITE, 8);
        }
    }
    text(&font_small, 8, 314, "2.4 GHz", C_DIM);
    text(&font_small, 96, 314, "5 GHz", C_DIM);
    if (f->touch) {   // touch boards: the page dots at the right, the runs on the card beside them (version: BOARD page)
        if (f->st.sd_waiting) {
            char b[32];
            snprintf(b, sizeof(b), "%lu ON SD", (unsigned long)f->st.sd_waiting);
            text_r(&font_small, 196, 314, b, C_MAG);
        }
        reg_dots(f);
    } else if (f->st.sd_waiting) {   // runs on the card for the app to take, in the version's place
        char b[24];
        snprintf(b, sizeof(b), "%lu RUN%s ON SD", (unsigned long)f->st.sd_waiting, f->st.sd_waiting == 1 ? "" : "S");
        text_r(&font_small, 234, 314, b, C_MAG);
    } else {
        text_r(&font_small, 234, 314, f->version, C_FAINT);
    }
}

static void dashboard(const lcd_frame_t *f) {
    background();
    header(f);
    status_pill(f);
    ap_block(f);
    tiles(f);
    spectrum(f);
}

// The radar beam (one turn in 1.6 s) leading a fading wedge.
static void sweep(int cx, int cy, int R, uint32_t t) {
    int ang = (int)(t * 256 / 1600) & 255;
    const int TRAIL = 48;
    int ya = cy - R > s_y0 ? cy - R : s_y0, yb = cy + R < s_y0 + SH ? cy + R : s_y0 + SH;
    for (int y = ya; y < yb; y++)
        for (int x = cx - R; x < cx + R; x++) {
            int dx = x - cx, dy = y - cy, d2 = dx * dx + dy * dy;
            if (d2 > R * R || d2 < 9) continue;
            int behind = (ang - iatan2(dy, dx)) & 255;
            if (behind < 2) blend(x, y, C_WHITE, 14);
            else if (behind < TRAIL) blend(x, y, C_CYAN, (TRAIL - behind) * 9 / TRAIL);
        }
}

static void splash(const lcd_frame_t *f) {
    background();
    uint32_t t = f->now - f->t0;
    const int cx = W / 2, cy = 124;
    for (int r = 34; r <= 102; r += 34) circle(cx, cy, r, 1, C_TEAL, 12);
    fill_a(cx - 104, cy, 208, 1, C_TEAL, 8);
    fill_a(cx, cy - 104, 1, 208, C_TEAL, 8);
    sweep(cx, cy, 102, t);
    circle(cx, cy, 4, 0, C_WHITE, 16);
    int hw = text_w(&font_logo, "WARDRIVE", 2);
    glow(&font_logo, (W - hw) / 2, 266, "WARDRIVE", C_TEAL, 2);
    text_ex(&font_logo, (W - hw) / 2, 266, "WARDRIVE", 2, C_CYAN, C_MAG, HORIZ, 16);
    esp_pill((W - text_w(&font_title, "ESP", 0) - 10) / 2, 274);
    char b[48];
    snprintf(b, sizeof(b), "%s  %s", f->board, f->version);
    text(&font_small, (W - text_w(&font_small, b, 0)) / 2, 314, b, C_DIM);
}

// Filled warning triangle (apex at tx, ty), edges in quarter pixels for smooth sides, with its exclamation mark.
static void warn_triangle(int tx, int ty, int th, int half, uint16_t fg, uint16_t mark) {
    for (int j = 0; j < th; j++) {
        int hw4 = (j * half * 4) / th;
        int full = hw4 / 4, part = hw4 % 4;
        fill(tx - full, ty + j, 2 * full + 1, 1, fg);
        blend(tx - full - 1, ty + j, fg, part * 4);
        blend(tx + full + 1, ty + j, fg, part * 4);
    }
    int bw = th / 9 | 1;
    rrect(tx - bw / 2, ty + th * 31 / 100, bw, th * 40 / 100, bw / 2, mark, 16);
    circle(tx, ty + th * 83 / 100, bw * 6 / 10 + 1, 0, mark, 16);
}

// The alert's color: the app's banner color, so the screen, the LED ring and the phone's banner match. Police swaps
// red and blue every blink, like the banner's light bar. [dark] = the same hue, dimmed, for the gradient's far end.
static void alert_colors(const lcd_frame_t *f, uint16_t *c, uint16_t *dark) {
    uint32_t rgb = f->alert_rgb;
    if (f->alert_police) *c = f->alert_on ? C_RED : C_BLUE;
    else *c = rgb ? RGB((rgb >> 16) & 0xFF, (rgb >> 8) & 0xFF, rgb & 0xFF) : C_RED;
    *dark = mix(*c, C_BLACK, 62, 100);
}

static void alert(const lcd_frame_t *f) {
    uint16_t c, dark;
    alert_colors(f, &c, &dark);
    const int oy = H > 400 ? (H - 320) / 2 : 0;   // the 320-row layout, centered on a taller panel
    bool lit = f->alert_on || f->alert_police;   // police lights stay lit, they swap color instead of blinking
    uint16_t fg = lit ? C_WHITE : c;
    if (lit) vgrad(0, s_y0, W, SH, mix(c, dark, s_y0, H), mix(c, dark, s_y0 + SH - 1, H));
    else { background(); vgrad(0, s_y0, W, SH, mix(dark, C_BLACK, s_y0, H), mix(dark, C_BLACK, s_y0 + SH - 1, H)); }
    rrect_line(6, 6, W - 12, H - 12, 16, 3, fg, 16);
    // warning triangle
    warn_triangle(W / 2, 62 + oy, 84, 48, fg, lit ? c : C_BLACK);
    const lcd_font_t *lf = text_w(&font_head, f->alert, 1) <= W - 36 ? &font_head : &font_title;
    int from_y = 236 + oy;
    const char *sp = strchr(f->alert, ' ');
    if (text_w(lf, f->alert, 1) > W - 36 && sp) {
        char a[sizeof(f->alert)], *b = NULL;
        snprintf(a, sizeof(a), "%s", f->alert);
        int best = 1 << 30;
        for (char *q = strchr(a, ' '); q; q = strchr(q + 1, ' ')) {   // the split with the shorter longest line
            *q = 0;
            int wa = text_w(&font_head, a, 1), wb = text_w(&font_head, q + 1, 1), m = wa > wb ? wa : wb;
            if (m < best) { best = m; b = q; }
            *q = ' ';
        }
        *b = 0;
        lf = best <= W - 36 ? &font_head : &font_title;
        text_ex(lf, (W - text_w(lf, a, 1)) / 2, 192 + oy, a, 1, fg, fg, SOLID, 16);
        text_ex(lf, (W - text_w(lf, b + 1, 1)) / 2, 220 + oy, b + 1, 1, fg, fg, SOLID, 16);
        from_y = 250 + oy;
    } else {
        if (text_w(lf, f->alert, 1) > W - 36) lf = &font_small;
        text_ex(lf, (W - text_w(lf, f->alert, 1)) / 2, 202 + oy, f->alert, 1, fg, fg, SOLID, 16);
    }
    const char *from = text_w(&font_small, "ALERT FROM THE APP", 1) <= W - 40 ? "ALERT FROM THE APP" : "ALERT";
    text_ex(&font_small, (W - text_w(&font_small, from, 1)) / 2, from_y, from, 1, fg, fg, SOLID, 10);
    if (f->touch) text_ex(&font_small, (W - text_w(&font_small, "TAP TO DISMISS", 1)) / 2, H - 26, "TAP TO DISMISS", 1, fg,
                          fg, SOLID, 12);
}

// ── adult-toy alert: the app's toy-shower sprite raining down a hot pink screen ──
static void sprite(const lcd_sprite_t *sp, int x, int y) {
    if (y + sp->h <= s_y0 || y >= s_y0 + SH) return;
    int ra = s_y0 - y > 0 ? s_y0 - y : 0, rb = s_y0 + SH - y < sp->h ? s_y0 + SH - y : sp->h;
    for (int row = ra; row < rb; row++)
        for (int col = 0; col < sp->w; col++) {
            int k = row * sp->w + col;
            int a = (sp->alpha[k / 2] >> ((k & 1) ? 0 : 4)) & 15;
            if (a) blend(x + col, y + row, sp->px[k], (a * 16 + 7) / 15);
        }
}

static bool is_toy(const char *label) { return strstr(label, "TOY") != NULL; }

static void toy_alert(const lcd_frame_t *f) {
    bool mini = H < 200;
    const lcd_sprite_t *sp = mini ? &spr_toy_s : &spr_toy;
    vgrad(0, s_y0, W, SH, mix(C_PINK, C_PLUM, s_y0, H), mix(C_PINK, C_PLUM, s_y0 + SH - 1, H));
    int n = mini ? 6 : 9;
    for (int k = 0; k < n; k++) {   // each one its own lane, speed and start, falling and wrapping around
        uint32_t seed = (uint32_t)(k + 1) * 2654435761u;
        int lane = (W - sp->w) * k / (n - 1);
        int x = lane + (int)((seed >> 9) % 9) - 4;
        int speed = (mini ? 45 : 90) + (int)((seed >> 15) % 70);   // px per second
        int span = H + sp->h;
        int y = (int)(((f->now + (seed >> 3) % 5000) * (uint32_t)speed / 1000) % (uint32_t)span) - sp->h;
        sprite(sp, x, y);
    }
    if (mini) {
        rrect(4, 44, W - 8, 40, 10, C_BLACK, 10);
        rrect_line(4, 44, W - 8, 40, 10, 1, C_PINK, 16);
        const lcd_font_t *lf = text_w(&font_title, f->alert, 0) <= W - 14 ? &font_title : &font_small;
        text(lf, (W - text_w(lf, f->alert, 0)) / 2, 64, f->alert, C_WHITE);
        text_ex(&font_small, (W - text_w(&font_small, "NEARBY", 1)) / 2, 79, "NEARBY", 1, C_PINK, C_PINK, SOLID, 16);
    } else {
        const int oy = H > 400 ? (H - 320) / 2 : 0;
        rrect(14, 128 + oy, W - 28, 66, 16, C_BLACK, 10);
        rrect_line(14, 128 + oy, W - 28, 66, 16, 2, C_PINK, 16);
        const lcd_font_t *lf = text_w(&font_head, f->alert, 1) <= W - 40 ? &font_head : &font_title;
        int lx = (W - text_w(lf, f->alert, 1)) / 2;
        glow(lf, lx, 164 + oy, f->alert, C_PINK, 4);
        text_ex(lf, lx, 164 + oy, f->alert, 1, C_WHITE, C_WHITE, SOLID, 16);
        text_ex(&font_small, (W - text_w(&font_small, "DETECTED NEARBY", 1)) / 2, 184 + oy, "DETECTED NEARBY", 1, C_PINK,
                C_PINK, SOLID, 16);
    }
}

// ── 128x128 ──
static uint16_t link_color(const lcd_status_t *st) {
    return st->usb ? C_GREEN : st->ble ? C_CYAN : st->sd_log ? C_MAG : C_AMBER;
}

static void mini_dashboard(const lcd_frame_t *f) {
    const lcd_status_t *st = &f->st;
    char b[24];
    background();
    vgrad(0, 0, W, 19, C_HEAD0, C_HEAD1);
    uint16_t lc = link_color(st);   // who holds the board: green USB, cyan Bluetooth, magenta saving to SD, amber nobody
    bool linked = st->usb || st->ble, col = collecting(st);
    text_ex(&font_title, 4, 15, "WARDRIVE", 0, C_CYAN, C_MAG, HORIZ, 16);
    hgrad(0, 19, W, 1, C_CYAN, C_MAG);
    int pulse = linked ? 16 : (int)((f->now / 90) % 16);
    if (!linked && pulse > 8) pulse = 16 - pulse;
    circle(118, 9, 6, 0, lc, linked ? 4 : pulse / 2);
    circle(118, 9, 3, 0, lc, linked ? 16 : 8 + pulse);

    // What the board is doing, in a pill like the big screens' (in the link's color).
    const char *state = st->usb ? "USB" : st->ble ? "BLUETOOTH" : col ? "SAVING TO SD" :
                        st->sd_wait_gps ? "NO GPS FIX" : st->no_slot ? "SCANNING" : "NOT SAVING";
    rrect(3, 23, W - 6, 15, 7, lc, 3);
    rrect_line(3, 23, W - 6, 15, 7, 1, lc, 11);
    text_ex(&font_small, (W - text_w(&font_small, state, 1)) / 2, 35, state, 1, lc, lc, SOLID, 16);

    // The line above names the big number (what this run saved while saving to the card, APs in range otherwise) and
    // puts the other count beside it.
    char o[12];
    const char *ou = count_short(o, sizeof(o), col ? f->live : f->run);
    const char *big_label = col ? "SAVED" : "IN RANGE";
    text(&font_small, 4, 52, big_label, col ? C_MAG : C_DIM);
    if (linked || col) {
        snprintf(b, sizeof(b), "%s%s %s", o, ou, col ? "NEAR" : "SENT");
        if (text_w(&font_small, b, 0) > 124 - 4 - text_w(&font_small, big_label, 0) - 6) snprintf(b, sizeof(b), "%s%s", o, ou);
        text_r(&font_small, 124, 52, b, C_DIM);
    }
    const char *bu = count_short(b, sizeof(b), col ? f->run : f->live);
    const lcd_font_t *nf = count_w(&font_big, b, bu) <= W - 8 ? &font_big : count_w(&font_num, b, bu) <= W - 8 ? &font_num : &font_head;
    int base = nf == &font_big ? 88 : nf == &font_num ? 84 : 80;
    ap_count(nf, 4, base, b, bu);

    // Bottom line: the mode and its channel ("WIFI CH 36"), captures or Bluetooth devices at the right. Whether the
    // right side fits is judged on the widest channel, so it never comes and goes as the channel changes.
    uint16_t mc = !strcmp(st->mode, "BT") ? C_BLUE : !strcmp(st->mode, "CAP") ? C_MAG : !strcmp(st->mode, "CSI") ? C_AMBER : C_CYAN;
    const char *mode = st->mode[0] ? st->mode : "--";
    text_ex(&font_mid, 4, 103, mode, 1, mc, mc, SOLID, 16);
    int used = 4 + text_w(&font_mid, mode, 1), worst = used;
    if (st->channel && strcmp(st->mode, "BT")) {
        text(&font_small, used + 5, 102, "CH", C_DIM);
        used += 5 + text_w(&font_small, "CH", 0);
        snprintf(b, sizeof(b), "%u", st->channel);
        text(&font_mid, used + 4, 103, b, C_WHITE);
        worst = used + 4 + text_w(&font_mid, "177", 0);
    }
    uint16_t rc = C_MAG;
    b[0] = 0;
    if (st->captures) snprintf(b, sizeof(b), "%lu CAP", (unsigned long)st->captures);
    else if (!strcmp(st->mode, "BT")) { snprintf(b, sizeof(b), "%lu DEV", (unsigned long)st->bt_devices); rc = C_BLUE; }
    if (b[0] && 124 - text_w(&font_small, b, 0) > worst + 6) text_r(&font_small, 124, 102, b, rc);

    const int sb = 125, top = 21;
    fill(2, sb + 1, W - 4, 1, C_EDGE);
    for (int i = 0; i < LCD_ACT_N; i++) {
        int x = i < 14 ? 3 + i * 3 : 49 + (i - 14) * 27 / 10;
        int h = f->act[i] * top / 250;
        if (i == f->cur) { if (h < 4) h = 4; vgrad(x, sb - h, 2, h, C_YEL, C_AMBER); }
        else if (f->act[i] < 6) fill(x, sb - 1, 2, 1, C_FAINT);
        else for (int y = 0; y < h; y++) fill(x, sb - 1 - y, 2, 1, mix(C_TEAL, C_MAG, y, top));
    }
}

static void mini_splash(const lcd_frame_t *f) {
    background();
    const int cx = W / 2, cy = 50;
    for (int r = 15; r <= 45; r += 15) circle(cx, cy, r, 1, C_TEAL, 12);
    fill_a(cx - 46, cy, 92, 1, C_TEAL, 8);
    fill_a(cx, cy - 46, 1, 92, C_TEAL, 8);
    sweep(cx, cy, 45, f->now - f->t0);
    circle(cx, cy, 3, 0, C_WHITE, 16);
    int hw = text_w(&font_title, "WARDRIVE", 1);
    text_ex(&font_title, (W - hw) / 2, 112, "WARDRIVE", 1, C_CYAN, C_MAG, HORIZ, 16);
    text(&font_small, (W - text_w(&font_small, f->version, 0)) / 2, 126, f->version, C_DIM);
}

static void mini_alert(const lcd_frame_t *f) {
    uint16_t c, dark;
    alert_colors(f, &c, &dark);
    bool lit = f->alert_on || f->alert_police;
    uint16_t fg = lit ? C_WHITE : c;
    if (lit) vgrad(0, s_y0, W, SH, mix(c, dark, s_y0, H), mix(c, dark, s_y0 + SH - 1, H));
    else { background(); vgrad(0, s_y0, W, SH, mix(dark, C_BLACK, s_y0, H), mix(dark, C_BLACK, s_y0 + SH - 1, H)); }
    rrect_line(2, 2, W - 4, H - 4, 9, 2, fg, 16);
    warn_triangle(W / 2, 12, 50, 28, fg, lit ? c : C_BLACK);
    const lcd_font_t *lf = text_w(&font_head, f->alert, 0) <= W - 10 ? &font_head :
                           text_w(&font_title, f->alert, 0) <= W - 10 ? &font_title : &font_small;
    text(lf, (W - text_w(lf, f->alert, 0)) / 2, 94, f->alert, fg);
    text_ex(&font_small, (W - text_w(&font_small, "ALERT", 1)) / 2, 114, "ALERT", 1, fg, fg, SOLID, 10);
}

// ── firmware update: a progress ring filling cyan → magenta, a dashed ring spinning around it, the percent inside ──
enum { RING_FILL, RING_DASH };
// The band r-th..r around (cx, cy), anti-aliased. Each pixel's angle (0 at 12 o'clock, clockwise, 0-255) picks it:
// RING_FILL draws angles below `upto` (256 = all), shaded c0 → c1 along the way; RING_DASH draws 16 dashes, turned by `upto`.
static void ring(int cx, int cy, int r, int th, int kind, int upto, uint16_t c0, uint16_t c1, int a) {
    if (cy + r < s_y0 || cy - r >= s_y0 + SH) return;
    int ya = cy - r - 1 < s_y0 ? s_y0 : cy - r - 1, yb = cy + r + 1 >= s_y0 + SH ? s_y0 + SH - 1 : cy + r + 1;
    int ro = r * 8 * r * 8, ri = (r - th) * 8 * (r - th) * 8;
    int out2 = (r + 2) * (r + 2), in2 = r - th - 2 > 0 ? (r - th - 2) * (r - th - 2) : 0;
    for (int j = ya; j <= yb; j++)
        for (int i = cx - r - 1; i <= cx + r + 1; i++) {
            int dx = i - cx, dy = j - cy, d2 = dx * dx + dy * dy;
            if (d2 > out2 || d2 < in2) continue;   // only the band gets sampled
            int p = (iatan2(dy, dx) - 192) & 255;
            if (kind == RING_FILL ? p >= upto : ((p + upto) & 15) >= 9) continue;
            int n = 0;
            for (int sy = 0; sy < 4; sy++)
                for (int sx = 0; sx < 4; sx++) {
                    int ex = i * 8 + sx * 2 + 1 - cx * 8 - 4, ey = j * 8 + sy * 2 + 1 - cy * 8 - 4, d = ex * ex + ey * ey;
                    if (d <= ro && d > ri) n++;
                }
            if (n) blend(i, j, kind == RING_FILL ? mix(c0, c1, p, 255) : c0, n * a / 16);
        }
}

// The ring's colors: cyan → magenta while it fills, green pulsing once it's installing.
// `gap`: outer dashes this far out from the ring; `inner`: the inner dashes too (only where the number clears them).
static void update_ring(const lcd_frame_t *f, int cx, int cy, int r, int th, int gap, bool inner) {
    const lcd_status_t *st = &f->st;
    int pulse = (int)((f->now / 60) % 16);
    if (pulse > 8) pulse = 16 - pulse;
    ring(cx, cy, r, th, RING_FILL, 256, C_EDGE, C_EDGE, 16);                            // the track
    if (st->ota_installing) {
        ring(cx, cy, r + th / 2 + 2, th + 4, RING_FILL, 256, C_GREEN, C_GREEN, 2 + pulse / 2);   // halo
        ring(cx, cy, r, th, RING_FILL, 256, C_GREEN, C_GREEN, 10 + pulse * 3 / 4);
    } else {
        int upto = st->ota_pct * 256 / 100;
        ring(cx, cy, r + 3, th + 6, RING_FILL, upto, C_TEAL, C_PLUM, 5);                 // soft glow under the fill
        ring(cx, cy, r, th, RING_FILL, upto, C_CYAN, C_MAG, 16);
    }
    // the spinner: 16 dashes turning one way, a thinner set the other way
    ring(cx, cy, r + th / 2 + gap, 3, RING_DASH, (int)(f->now / 14), st->ota_installing ? C_GREEN : C_CYAN, 0, 9);
    if (inner) ring(cx, cy, r - th - 5, 2, RING_DASH, (int)(256 - (f->now / 22) % 256), C_TEAL, 0, 10);
}

// The percent, big, centered on (cx, base) with a small "%" after it; a smaller font when it's wider than `maxw`.
static void update_pct(const lcd_frame_t *f, const lcd_font_t *nf, const lcd_font_t *small, const lcd_font_t *pf, int cx,
                       int base, int maxw) {
    char b[8];
    snprintf(b, sizeof(b), "%u", f->st.ota_pct);
    int pw = text_w(pf, "%", 0);
    if (text_w(nf, b, 1) + 3 + pw > maxw) { base -= (nf->ascent - small->ascent) / 2; nf = small; }
    int nw = text_w(nf, b, 1), x = cx - (nw + 3 + pw) / 2;
    uint16_t top = f->st.ota_installing ? C_GREEN : C_WHITE, bottom = f->st.ota_installing ? C_GREEN : C_CYAN;
    glow(nf, x, base, b, f->st.ota_installing ? C_GREEN : C_TEAL, 3);
    text_ex(nf, x, base, b, 1, top, bottom, VERT, 16);
    text(pf, x + nw + 3, base, "%", f->st.ota_installing ? C_GREEN : C_MAG);
}

// "KEEP POWER ON" breathing in amber (the one thing to know), "RESTARTS BY ITSELF" in green once installing.
static void update_warning(const lcd_frame_t *f, const lcd_font_t *wf, int base) {
    const char *s = f->st.ota_installing ? "RESTARTS BY ITSELF" : "KEEP POWER ON";
    if (text_w(wf, s, 1) > W - (W < 200 && H > 200 ? 24 : 6)) s = f->st.ota_installing ? "RESTARTING" : "POWER ON";
    int breathe = (int)((f->now / 70) % 16);
    if (breathe > 8) breathe = 16 - breathe;
    uint16_t c = f->st.ota_installing ? C_GREEN : C_AMBER;
    int x = (W - text_w(wf, s, 1)) / 2;
    glow(wf, x, base, s, c, 1 + breathe / 4);
    text_ex(wf, x, base, s, 1, c, c, SOLID, 9 + breathe * 7 / 8);
}

// A data stream along a row: packets of four blocks running left to right while bytes arrive.
static void update_stream(const lcd_frame_t *f, int y, int x0, int x1, int bs) {
    if (f->st.ota_installing) return;
    int step = bs * 6, off = (int)((f->now / 10) % (uint32_t)step);
    for (int x = x0 - step + off; x < x1; x += step)
        for (int k = 0; k < 4; k++) {
            int xx = x + k * (bs + 2);
            if (xx >= x0 && xx + bs <= x1) fill_a(xx, y, bs, bs, k == 3 ? C_WHITE : C_CYAN, 3 + k * 4);
        }
}

static void update_scene(const lcd_frame_t *f) {
    const lcd_status_t *st = &f->st;
    background();
    header(f);
    const char *title = st->ota_installing ? "INSTALLING" : "FIRMWARE UPDATE";
    const int oy = H > 400 ? (H - 320) / 2 : 0;
    int tw = text_w(&font_title, title, 2);
    text_ex(&font_title, (W - tw) / 2, 72 + oy, title, 2, C_CYAN, C_MAG, HORIZ, 16);
    const int cx = W / 2, cy = 168 + oy;
    update_ring(f, cx, cy, 70, 12, 8, true);
    update_pct(f, &font_big, &font_num, &font_head, cx, cy + 18, 2 * (70 - 12 - 5 - 2 - 6));   // clears the inner dashes
    char b[32];
    if (st->ota_installing) snprintf(b, sizeof(b), "CHECKING THE IMAGE");
    else snprintf(b, sizeof(b), "%lu / %lu KB", (unsigned long)st->ota_kb, (unsigned long)st->ota_total_kb);
    text_ex(&font_small, (W - text_w(&font_small, b, 1)) / 2, 270 + oy, b, 1, C_DIM, C_DIM, SOLID, 16);
    update_warning(f, &font_title, 296 + oy);
    update_stream(f, 308 + oy, 12, W - 12, 4);
}

static void mini_update(const lcd_frame_t *f) {
    const lcd_status_t *st = &f->st;
    background();
    vgrad(0, 0, W, 19, C_HEAD0, C_HEAD1);
    const char *title = st->ota_installing ? "INSTALLING" : "UPDATING";
    text_ex(&font_title, (W - text_w(&font_title, title, 1)) / 2, 15, title, 1, C_CYAN, C_MAG, HORIZ, 16);
    hgrad(0, 19, W, 1, C_CYAN, C_MAG);
    const int cx = W / 2, cy = 63;
    update_ring(f, cx, cy, 33, 7, 5, false);   // no inner dashes: the number fills the ring
    update_pct(f, &font_num, &font_mid, &font_small, cx, cy + 11, 2 * (33 - 7 - 3));
    update_warning(f, &font_small, 120);
    update_stream(f, 124, 8, W - 8, 2);
}

// ── offline runs going to the phone: a card, a phone, packets flowing between them, a progress bar, then SENT ──
// A line from (x0, y0) to (x1, y1) with round ends, `r` pixels either side, anti-aliased.
static void seg(int x0, int y0, int x1, int y1, int r, uint16_t c, int a) {
    int ya = (y0 < y1 ? y0 : y1) - r - 1, yb = (y0 > y1 ? y0 : y1) + r + 1;
    int xa = (x0 < x1 ? x0 : x1) - r - 1, xb = (x0 > x1 ? x0 : x1) + r + 1;
    if (ya < s_y0) ya = s_y0;
    if (yb > s_y0 + SH - 1) yb = s_y0 + SH - 1;
    int64_t dx = (x1 - x0) * 8, dy = (y1 - y0) * 8, l2 = dx * dx + dy * dy, rr = (int64_t)(r * 8 + 4) * (r * 8 + 4);
    for (int j = ya; j <= yb; j++)
        for (int i = xa; i <= xb; i++) {
            int n = 0;
            for (int sy = 0; sy < 4; sy++)
                for (int sx = 0; sx < 4; sx++) {
                    int64_t px = i * 8 + sx * 2 + 1 - x0 * 8 - 4, py = j * 8 + sy * 2 + 1 - y0 * 8 - 4;
                    int64_t t = l2 ? px * dx + py * dy : 0;
                    if (t < 0) t = 0;
                    if (t > l2) t = l2;
                    int64_t qx = l2 ? px - dx * t / l2 : px, qy = l2 ? py - dy * t / l2 : py;
                    if (qx * qx + qy * qy <= rr) n++;
                }
            if (n) blend(i, j, c, n * a / 16);
        }
}

// A microSD card: a rounded rectangle with its top right corner cut off by `notch`.
static void card_shape(int x, int y, int w, int h, int notch, uint16_t c, int a) {
    int ya = y < s_y0 ? s_y0 : y, yb = y + h > s_y0 + SH ? s_y0 + SH : y + h;
    for (int j = ya; j < yb; j++)
        for (int i = x; i < x + w; i++) {
            int n = 0;
            for (int sy = 0; sy < 4; sy++)
                for (int sx = 0; sx < 4; sx++) {
                    int px = i * 8 + sx * 2 + 1, py = j * 8 + sy * 2 + 1;
                    if ((x + w) * 8 - px + py - y * 8 >= notch * 8) n++;
                }
            int rc = rr_cov(i, j, x, y, w, h, 2);
            if (rc < n) n = rc;
            if (n) blend(i, j, c, n * a / 16);
        }
}

static void sd_card_icon(const lcd_frame_t *f, int x, int y, int w, int h, bool big) {
    int notch = w / 4, t = big ? 2 : 1;
    card_shape(x - 2, y - 2, w + 4, h + 4, notch + 1, C_CYAN, 3);           // soft glow
    card_shape(x, y, w, h, notch, C_CYAN, 16);
    card_shape(x + t, y + t, w - 2 * t, h - 2 * t, notch - t + 1, C_PANEL, 16);
    vgrad(x + t + 1, y + h / 2, w - 2 * t - 2, h / 2 - t - 1, C_PANEL, C_HEAD0);
    int n = big ? 4 : 3, cw = big ? 4 : 2, x0 = x + t + 3, x1 = x + w - notch - 1;   // gold contacts beside the cut
    for (int k = 0; k < n; k++) fill(x0 + k * (x1 - x0) / n, y + t + 2, cw, h / 4, C_AMBER);
    const lcd_font_t *lf = big ? &font_title : &font_small;
    text(lf, x + (w - text_w(lf, "SD", 0)) / 2, y + h - (big ? 9 : 3), "SD", C_WHITE);
    bool blink = (f->now / 120) & 1;   // the card's activity light
    if (big) circle(x + w - 8, y + h - 7, 2, 0, C_MAG, blink ? 16 : 4);
}

// A phone: its screen fills with rows as the run arrives, the newest row lit.
static void phone_icon(int x, int y, int w, int h, int pct, bool big) {
    int r = big ? 7 : 3;
    rrect(x - 2, y - 2, w + 4, h + 4, r + 2, C_MAG, 3);
    rrect(x, y, w, h, r, C_MAG, 16);
    rrect(x + 2, y + 2, w - 4, h - 4, r - 1, C_BLACK, 16);
    int top = y + (big ? 9 : 4), bot = y + h - (big ? 9 : 4), sx = x + (big ? 4 : 3), sww = w - (big ? 8 : 6);
    vgrad(sx, top, sww, bot - top, C_NAVY, C_HEAD1);
    if (big) {
        rrect(x + w / 2 - 6, y + 4, 12, 2, 1, C_FAINT, 16);    // speaker
        rrect(x + w / 2 - 7, y + h - 6, 14, 2, 1, C_FAINT, 16); // home bar
    }
    int step = big ? 5 : 3, rows = (bot - top - 2) / step, lit = rows * pct / 100;
    for (int k = 0; k < lit; k++) {
        int len = sww - 4 - (int)((k * 7u + 3) % 5) * sww / 10;   // ragged, like lines of text
        fill_a(sx + 2, top + 2 + k * step, len, big ? 2 : 1, k == lit - 1 ? C_WHITE : C_CYAN, k == lit - 1 ? 16 : 9);
    }
}

// Packets running left to right between the card and the phone, shading cyan → magenta along the way; they fade in and
// out at the ends. `go`: still sending (packets move), else the lane rests.
static void packet_stream(const lcd_frame_t *f, int x0, int x1, int cy, int bs, bool go) {
    for (int x = x0; x < x1; x += 4) blend(x, cy, C_FAINT, 12);
    int h = bs / 2 + 2;   // a chevron at the phone's end
    seg(x1 + 2 - h, cy - h, x1 + 2, cy, 0, go ? C_MAG : C_FAINT, 16);
    seg(x1 + 2 - h, cy + h, x1 + 2, cy, 0, go ? C_MAG : C_FAINT, 16);
    x1 -= h + 2;
    if (!go) return;
    // ~30 px/s: the panel redraws every ~200-300 ms, and packets moving more than half a step per frame read as running
    // backward (phone to card), as they did at 125 px/s (owner 2026-11-03).
    int step = bs * 5 + 6, off = (int)((f->now / 32) % (uint32_t)step), fade = bs * 2;
    for (int x = x0 - step + off; x < x1; x += step)
        for (int k = 0; k < 3; k++) {
            int xx = x + k * (bs + 2);
            if (xx < x0 || xx + bs > x1) continue;
            int edge = xx - x0 < x1 - xx - bs ? xx - x0 : x1 - xx - bs, a = 6 + k * 5;
            if (edge < fade) a = a * edge / fade;
            uint16_t c = k == 2 ? C_WHITE : mix(C_CYAN, C_MAG, xx - x0, x1 - x0);
            rrect(xx, cy - bs / 2, bs, bs, bs / 3, c, a);
        }
}

// A right arrow (→) centered on (cx, cy).
static void arrow(int cx, int cy, int len, uint16_t c) {
    int h = len / 3;
    seg(cx - len / 2, cy, cx + len / 2, cy, 0, c, 16);
    seg(cx + len / 2 - h, cy - h, cx + len / 2, cy, 0, c, 16);
    seg(cx + len / 2 - h, cy + h, cx + len / 2, cy, 0, c, 16);
}

// "SD → PHONE" centered on `cx`.
static void sd_to_phone(const lcd_font_t *lf, int cx, int base, int alen, uint16_t c) {
    int gap = 5, w = text_w(lf, "SD", 1) + gap + alen + gap + text_w(lf, "PHONE", 1), x = cx - w / 2;
    text_ex(lf, x, base, "SD", 1, c, c, SOLID, 16);
    x += text_w(lf, "SD", 1) + gap;
    arrow(x + alen / 2, base - lf->ascent * 4 / 10, alen, c);
    text_ex(lf, x + alen + gap, base, "PHONE", 1, c, c, SOLID, 16);
}

/// KB with thousands separators: 0.4, 6.1, 412, 1,280 (one decimal under 10 KB).
static void kb_str(char *b, size_t n, uint32_t bytes) {
    uint32_t kb = bytes / 1024;
    if (kb < 10) snprintf(b, n, "%lu.%lu", (unsigned long)kb, (unsigned long)(bytes % 1024 * 10 / 1024));
    else if (kb < 1000) snprintf(b, n, "%lu", (unsigned long)kb);
    else snprintf(b, n, "%lu,%03lu", (unsigned long)(kb / 1000), (unsigned long)(kb % 1000));
}

// "812 KB", "23.4 MB", "1.24 GB" (the transfer screen: runs can be hundreds of MB).
static void size_str(char *b, size_t n, uint32_t bytes) {
    if (bytes >= 1073741824u) snprintf(b, n, "%lu.%02lu GB", (unsigned long)(bytes / 1073741824u),
                                       (unsigned long)((uint64_t)(bytes % 1073741824u) * 100 / 1073741824u));
    else if (bytes >= 1048576u) snprintf(b, n, "%lu.%lu MB", (unsigned long)(bytes / 1048576u),
                                         (unsigned long)((bytes % 1048576u) * 10 / 1048576u));
    else { char k[16]; kb_str(k, sizeof(k), bytes); snprintf(b, n, "%s KB", k); }
}

// Time left: "45 S LEFT", "11 MIN LEFT", "1 H 20 MIN LEFT" (short: "45S", "11M", "1H20M").
static void eta_str(char *b, size_t n, char *sb, size_t sn, uint32_t sec) {
    if (sec < 60) { snprintf(b, n, "%lu S LEFT", (unsigned long)sec); snprintf(sb, sn, "%luS", (unsigned long)sec); }
    else if (sec < 3600) { snprintf(b, n, "%lu MIN LEFT", (unsigned long)(sec / 60)); snprintf(sb, sn, "%luM", (unsigned long)(sec / 60)); }
    else {
        snprintf(b, n, "%lu H %lu MIN LEFT", (unsigned long)(sec / 3600), (unsigned long)(sec % 3600 / 60));
        snprintf(sb, sn, "%luH%luM", (unsigned long)(sec / 3600), (unsigned long)(sec % 3600 / 60));
    }
}

// Parts in a row with a dot (the "|") between them, from x; returns the width. `draw` = false only measures.
static int dotted(const lcd_font_t *lf, int x, int base, const char *const *parts, const uint16_t *cols, int n, bool draw) {
    int gap = lf == &font_small ? 11 : 13, w = 0;
    for (int i = 0; i < n; i++) {
        if (!parts[i] || !parts[i][0]) continue;
        if (w) {
            if (draw) circle(x + w + gap / 2 + (lf == &font_small), base - lf->ascent * 4 / 10, 2, 0, C_DIM, 16);   // mono glyphs fill their cell
            w += gap;
        }
        if (draw) text(lf, x + w, base, parts[i], cols[i]);
        w += text_w(lf, parts[i], 0);
    }
    return w;
}
// The first of `n` alternatives (`per` parts each) that fits `maxw`, centered on cx.
static void dotted_fit(const lcd_font_t *lf, int cx, int base, int maxw, const char *const *alts, const uint16_t *cols,
                       int n, int per) {
    for (int k = 0; k < n; k++) {
        const char *const *p = alts + k * per;
        int w = dotted(lf, 0, base, p, cols, per, false);
        if (w <= maxw || k == n - 1) { dotted(lf, cx - w / 2, base, p, cols, per, true); return; }
    }
}

// The big bar: cyan → magenta fill with a gloss on top, a glint running through it and a bright leading edge, the
// percent inside.
static void sd_bar(const lcd_frame_t *f, int x, int y, int w, int h, int pct, const lcd_font_t *pf) {
    int r = h / 2;
    rrect(x, y, w, h, r, C_PANEL, 16);
    rrect_line(x, y, w, h, r, 1, C_EDGE, 16);
    int fw = (w - 4) * pct / 100;
    if (fw > 0) {
        int fx = x + 2, fy = y + 2, fh = h - 4, fr = fh / 2;
        if (fw < 2 * fr) fw = 2 * fr;
        int ya = fy < s_y0 ? s_y0 : fy, yb = fy + fh > s_y0 + SH ? s_y0 + SH : fy + fh;
        int gx = fx + (int)((f->now / 3) % (uint32_t)(fw + 60)) - 30;
        for (int j = ya; j < yb; j++)
            for (int i = fx; i < fx + fw; i++) {
                int cov = rr_cov(i, j, fx, fy, fw, fh, fr);
                if (!cov) continue;
                uint16_t c = mix(C_CYAN, C_MAG, i - fx, w - 5);
                if (j < fy + fh / 3) c = mix(c, C_WHITE, 5, 16);                      // gloss
                int d = i - gx < 0 ? gx - i : i - gx;
                if (d < 30 && pct < 100) c = mix(c, C_WHITE, (30 - d) * 7 / 30, 16);   // the glint
                blend(i, j, c, cov);
            }
    }
    char b[16];
    snprintf(b, sizeof(b), "%d%%", pct);
    int tx = x + (w - text_w(pf, b, 1)) / 2, base = y + (h + pf->ascent * 3 / 4) / 2;
    glow(pf, tx, base, b, C_BLACK, 7);
    text_ex(pf, tx, base, b, 1, C_WHITE, C_WHITE, SOLID, 16);
}

// One dot a run: green taken, the current one pulsing, the rest waiting (only when they fit).
static void run_dots(const lcd_frame_t *f, int cx, int cy, int r, int sp) {
    const lcd_status_t *st = &f->st;
    int n = st->sd_runs;
    if (n < 2 || n * sp > W - 16) return;
    int x0 = cx - (n - 1) * sp / 2, pulse = (int)((f->now / 60) % 16);
    if (pulse > 8) pulse = 16 - pulse;
    for (int k = 0; k < n; k++) {
        int x = x0 + k * sp;
        if (k + 1 < st->sd_run) circle(x, cy, r, 0, C_GREEN, 16);
        else if (k + 1 == st->sd_run) { circle(x, cy, r + 2, 0, C_CYAN, 2 + pulse / 2); circle(x, cy, r, 0, C_CYAN, 16); }
        else circle(x, cy, r, 1, C_FAINT, 16);
    }
}

static int sd_pct(const lcd_status_t *st) {
    return st->sd_size ? (int)((uint64_t)(st->sd_bytes > st->sd_size ? st->sd_size : st->sd_bytes) * 100 / st->sd_size) : 0;
}
static bool sd_all_read(const lcd_status_t *st) { return st->sd_size && st->sd_bytes >= st->sd_size; }

// The run line ("RUN 2 OF 3 | run_12.csv") and the bytes line ("23.4 / 58.0 MB | 52 KB/s | 11 MIN LEFT"), shortened
// to fit.
static void sd_lines(const lcd_frame_t *f, const lcd_font_t *rf, int rbase, int kbase, int maxw) {
    const lcd_status_t *st = &f->st;
    char run[20], run_s[12], a[16], b[16], kb[40], kb_s[40], rate[24], eta[24], eta_s[12];
    snprintf(run, sizeof(run), "RUN %u OF %u", st->sd_run, st->sd_runs);
    snprintf(run_s, sizeof(run_s), "%u/%u", st->sd_run, st->sd_runs);
    const char *alts[] = { run, st->sd_file, run_s, st->sd_file, run, "" };
    const uint16_t rc[] = { C_WHITE, C_CYAN };
    dotted_fit(rf, W / 2, rbase, maxw, alts, rc, 3, 2);
    uint32_t have = st->sd_bytes > st->sd_size ? st->sd_size : st->sd_bytes;
    size_str(a, sizeof(a), have);
    size_str(b, sizeof(b), st->sd_size);
    snprintf(kb, sizeof(kb), "%s / %s", a, b);
    snprintf(kb_s, sizeof(kb_s), "%s/%s", a, b);
    bool done = sd_all_read(st);   // every byte read: the phone is saving it
    eta[0] = eta_s[0] = 0;
    if (done) snprintf(rate, sizeof(rate), "SAVING");
    else if (st->sd_rate) {
        char r[16];
        if (st->sd_rate >= 1048576u) snprintf(r, sizeof(r), "%lu.%lu MB", (unsigned long)(st->sd_rate / 1048576u),
                                              (unsigned long)((st->sd_rate % 1048576u) * 10 / 1048576u));
        else { kb_str(r, sizeof(r), st->sd_rate); strlcat(r, " KB", sizeof(r)); }
        snprintf(rate, sizeof(rate), "%s/s", r);
        eta_str(eta, sizeof(eta), eta_s, sizeof(eta_s), (st->sd_size - have) / st->sd_rate);
    } else rate[0] = 0;
    // Widest first: all three, then shorter forms, then the bytes alone.
    const char *kalts[] = { kb, rate, eta, kb_s, rate, eta_s, kb_s, eta_s, "", kb_s, "", "" };
    const uint16_t kc[] = { C_DIM, done ? C_GREEN : C_CYAN, C_WHITE };
    dotted_fit(&font_small, W / 2, kbase, maxw, kalts, kc, 4, 3);
}

static void sd_send_scene(const lcd_frame_t *f) {
    const lcd_status_t *st = &f->st;
    int pct = sd_pct(st);
    background();
    header(f);
    int tw = text_w(&font_title, "SENDING RUNS", 2);
    glow(&font_title, (W - tw) / 2, 72, "SENDING RUNS", C_TEAL, 2);
    text_ex(&font_title, (W - tw) / 2, 72, "SENDING RUNS", 2, C_CYAN, C_MAG, HORIZ, 16);
    sd_to_phone(&font_small, W / 2, 92, 16, C_DIM);
    const int cy = 142;
    sd_card_icon(f, 22, cy - 30, 46, 60, true);
    phone_icon(180, cy - 36, 40, 72, pct, true);
    packet_stream(f, 78, 172, cy, 8, !sd_all_read(st));
    sd_lines(f, &font_mid, 208, 268, W - 16);
    sd_bar(f, 12, 220, W - 24, 28, pct, &font_title);
    run_dots(f, W / 2, 290, 4, 16);
    text_r(&font_small, 234, 314, f->version, C_FAINT);
}

static void mini_sd_send(const lcd_frame_t *f) {
    const lcd_status_t *st = &f->st;
    int pct = sd_pct(st);
    background();
    vgrad(0, 0, W, 19, C_HEAD0, C_HEAD1);
    const char *title = text_w(&font_title, "SENDING RUNS", 0) <= W - 6 ? "SENDING RUNS" : "SENDING";
    text_ex(&font_title, (W - text_w(&font_title, title, 0)) / 2, 15, title, 0, C_CYAN, C_MAG, HORIZ, 16);
    hgrad(0, 19, W, 1, C_CYAN, C_MAG);
    sd_to_phone(&font_small, W / 2, 33, 12, C_DIM);
    const int cy = 54;
    sd_card_icon(f, 6, cy - 13, 21, 26, false);
    phone_icon(104, cy - 15, 18, 30, pct, false);
    packet_stream(f, 31, 100, cy, 4, !sd_all_read(st));
    sd_lines(f, &font_small, 84, 115, W - 8);
    sd_bar(f, 4, 89, W - 8, 15, pct, &font_small);
    run_dots(f, W / 2, 123, 2, 9);
}

// A check mark in a ring that draws itself around once as the screen comes up, a ripple going out.
static void sent_check(const lcd_frame_t *f, int cx, int cy, int r, int th) {
    uint32_t age = f->st.sd_sent_ms;
    int upto = age >= 400 ? 256 : (int)(age * 256 / 400);
    int span = r / 2 + 8, rip = r + 4 + (int)((age / 8) % (uint32_t)span), ra = 6 - (rip - r - 4) * 6 / span;
    if (ra > 0) circle(cx, cy, rip, 2, C_GREEN, ra);
    circle(cx, cy, r - th, 0, C_GREEN, 3);
    ring(cx, cy, r + 3, th + 6, RING_FILL, upto, C_GREEN, C_GREEN, 4);
    ring(cx, cy, r, th, RING_FILL, upto, C_GREEN, C_GREEN, 16);
    int s = r * 10 / 22, k = s / 5 > 1 ? s / 5 : 1;   // the ✓
    seg(cx - s, cy + s / 8, cx - s / 3, cy + s * 3 / 4, k + 2, C_TEAL, 6);
    seg(cx - s / 3, cy + s * 3 / 4, cx + s, cy - s * 2 / 3, k + 2, C_TEAL, 6);
    seg(cx - s, cy + s / 8, cx - s / 3, cy + s * 3 / 4, k, C_WHITE, 16);
    seg(cx - s / 3, cy + s * 3 / 4, cx + s, cy - s * 2 / 3, k, C_WHITE, 16);
}

// "3 RUNS | 1,280 KB" centered on the screen.
static void sent_summary(const lcd_frame_t *f, int base) {
    const lcd_status_t *st = &f->st;
    char runs[16], kb[16], kbu[20];
    snprintf(runs, sizeof(runs), "%u RUN%s", st->sd_runs, st->sd_runs == 1 ? "" : "S");
    kb_str(kb, sizeof(kb), st->sd_sent_bytes);
    snprintf(kbu, sizeof(kbu), "%s KB", kb);
    const char *parts[] = { runs, kbu };
    const uint16_t cols[] = { C_WHITE, C_DIM };
    int w = dotted(&font_small, 0, base, parts, cols, 2, false);
    dotted(&font_small, (W - w) / 2, base, parts, cols, 2, true);
}

static void sd_sent_scene(const lcd_frame_t *f) {
    background();
    header(f);
    sent_check(f, W / 2, 140, 56, 6);
    int tw = text_w(&font_head, "SENT", 4);
    glow(&font_head, (W - tw) / 2, 246, "SENT", C_TEAL, 2);
    text_ex(&font_head, (W - tw) / 2, 246, "SENT", 4, C_GREEN, C_GREEN, SOLID, 16);
    sent_summary(f, 272);
    sd_to_phone(&font_small, W / 2, 294, 16, C_GREEN);
    text_r(&font_small, 234, 314, f->version, C_FAINT);
}

static void mini_sd_sent(const lcd_frame_t *f) {
    background();
    sent_check(f, W / 2, 46, 30, 4);
    int tw = text_w(&font_head, "SENT", 3);
    glow(&font_head, (W - tw) / 2, 103, "SENT", C_TEAL, 2);
    text_ex(&font_head, (W - tw) / 2, 103, "SENT", 3, C_GREEN, C_GREEN, SOLID, 16);
    sent_summary(f, 121);
}

// ── 172x320 (Waveshare ESP32-C6-LCD-1.47): the big screens' scenes, restacked for a narrow portrait panel ──
static void bars(const lcd_frame_t *f, int from, int n, int x0, int slot, int bw, int base, int top);

static void slim_header(const lcd_frame_t *f) {
    vgrad(0, 0, W, 30, C_HEAD0, C_HEAD1);
    const lcd_status_t *st = &f->st;
    text_ex(&font_title, 7, 21, "WARDRIVE", 1, C_CYAN, C_MAG, HORIZ, 16);
    int px = 7 + text_w(&font_title, "WARDRIVE", 1) + 5, pw = text_w(&font_small, "ESP", 0) + 8;
    if (st->batt_pct < 0 || px + pw + 46 <= W) {
        rrect(px, 8, pw, 16, 4, C_CYAN, 16);
        text(&font_small, px + 4, 21, "ESP", C_BLACK);
    }
    if (st->batt_pct >= 0) battery(st->batt_pct, W - 42, 6);
    else {   // who holds the board, as a dot: lit when linked, breathing when not
        uint16_t lc = link_color(st);
        bool linked = st->usb || st->ble;
        int pulse = linked ? 16 : (int)((f->now / 90) % 16);
        if (!linked && pulse > 8) pulse = 16 - pulse;
        circle(W - 13, 15, 8, 0, lc, linked ? 4 : pulse / 2);
        circle(W - 13, 15, 4, 0, lc, linked ? 16 : 8 + pulse);
    }
    hgrad(0, 29, W, 2, C_CYAN, C_MAG);
    int gx = (int)((f->now / 6) % (W + 80)) - 40;
    for (int i = -40; i <= 40; i++) {
        int a = 12 - (i < 0 ? -i : i) * 12 / 40;
        blend(gx + i, 29, C_WHITE, a);
        blend(gx + i, 30, C_WHITE, a / 2);
    }
}

// What the board is doing, in its link color, and how long it has been up; under it the phone holding the board.
// The narrow board keeps nothing without a host (no GPS, so no offline runs): unlinked it is just SCANNING.
static void slim_status(const lcd_frame_t *f) {
    const lcd_status_t *st = &f->st;
    bool linked = st->usb || st->ble;
    uint16_t c = st->usb ? C_GREEN : st->ble ? C_CYAN : C_AMBER;
    rrect(4, 36, W - 8, 38, 12, c, 3);
    rrect_line(4, 36, W - 8, 38, 12, 1, c, 11);
    const char *what = st->usb ? "USB" : st->ble ? "BLUETOOTH" : "SCANNING";
    uint32_t up = (f->now - f->t0) / 1000;
    char b[24];
    if (up < 3600) snprintf(b, sizeof(b), "%lu:%02lu", (unsigned long)(up / 60), (unsigned long)(up % 60));
    else snprintf(b, sizeof(b), "%luh%02lu", (unsigned long)(up / 3600), (unsigned long)((up / 60) % 60));
    int clock_x = W - 13 - text_w(&font_small, b, 0);
    const lcd_font_t *wf = 13 + text_w(&font_mid, what, 1) <= clock_x - 6 ? &font_mid : &font_small;
    text_ex(wf, 13, 54, what, 1, c, c, SOLID, 16);
    text(&font_small, clock_x, 53, b, C_DIM);
    char h[sizeof(st->holder) + 4];
    uint16_t hc = C_WHITE;
    if (linked && st->holder[0]) snprintf(h, sizeof(h), "%s", st->holder);
    else if (linked) snprintf(h, sizeof(h), "%s", st->usb ? "HOST CONNECTED" : "PHONE LINKED");
    else { snprintf(h, sizeof(h), "%s", "NO PHONE LINKED"); hc = C_DIM; }
    while (h[0] && text_w(&font_small, h, 0) > W - 34) h[strlen(h) - 1] = 0;
    circle(16, 65, 3, 0, c, linked ? 16 : 8);
    text(&font_small, 24, 69, h, hc);
}

// The big number: APs in range now (what this run saved while saving to the card), "+N" new in the last 10 s.
static void slim_count(const lcd_frame_t *f) {
    const lcd_status_t *st = &f->st;
    bool linked = st->usb || st->ble;
    const int top = 80;   // under the status pill
    const char *label = "IN RANGE";
    fill(6, top, 3, 11, C_CYAN);
    text_ex(&font_small, 13, top + 10, label, 1, C_DIM, C_DIM, SOLID, 16);
    if (f->fresh) {
        char p[12];
        snprintf(p, sizeof(p), "+%lu", (unsigned long)f->fresh);
        int pw = text_w(&font_small, p, 0) + 10;
        rrect(W - 6 - pw, top - 2, pw, 15, 7, C_GREEN, 4);
        rrect_line(W - 6 - pw, top - 2, pw, 15, 7, 1, C_GREEN, 14);
        text(&font_small, W - 1 - pw, top + 10, p, C_GREEN);
    }
    char a[16];
    const char *ua = count_short(a, sizeof(a), f->live);
    static const lcd_font_t *const FS[] = { &font_huge, &font_big, &font_num };
    int k = 0;
    while (k < 2 && count_w(FS[k], a, ua) > W - 22) k++;
    int base = top + 16 + FS[k]->ascent;
    int x = (W - count_w(FS[k], a, ua)) / 2;
    ap_count(FS[k], x, base, a, ua);

    // The run's unique APs on a strip under it: SENT to the phone, or only SEEN with nobody linked.
    int sy = 160;
    rrect(4, sy, W - 8, 24, 6, C_PANEL, 16);
    rrect_line(4, sy, W - 8, 24, 6, 1, C_EDGE, 16);
    const char *rl = linked ? "SENT" : "SEEN";
    text_ex(&font_small, 12, sy + 16, rl, 1, C_DIM, C_DIM, SOLID, 16);
    char o[16], ob[20];
    const char *ou = count_short(o, sizeof(o), f->run);
    snprintf(ob, sizeof(ob), "%s%s", o, ou);
    text_r(&font_med, W - 12, sy + 20, ob, linked ? C_CYAN : C_WHITE);
}

static void slim_tile(int x, int y, int w, const char *label, const char *value, const char *unit, uint16_t accent) {
    rrect(x, y, w, 34, 6, C_PANEL, 16);
    rrect_line(x, y, w, 34, 6, 1, C_EDGE, 16);
    rrect(x + 3, y + 7, 3, 20, 1, accent, 16);
    text(&font_small, x + 11, y + 12, label, C_DIM);
    const lcd_font_t *vf = text_w(&font_med, value, 0) <= w - 14 ? &font_med : &font_mid;
    text(vf, x + 11, y + 31, value, C_WHITE);
    if (unit && *unit && x + 15 + text_w(vf, value, 0) + text_w(&font_small, unit, 0) <= x + w - 3)
        text(&font_small, x + 15 + text_w(vf, value, 0), y + 30, unit, accent);
}

static void slim_tiles(const lcd_frame_t *f, int y) {
    const lcd_status_t *st = &f->st;
    char b[16];
    int tw = (W - 12) / 2, x2 = 8 + tw;
    uint16_t mc = !strcmp(st->mode, "BT") ? C_BLUE : !strcmp(st->mode, "CAP") ? C_MAG : !strcmp(st->mode, "CSI") ? C_AMBER : C_CYAN;
    slim_tile(4, y, tw, "MODE", st->mode[0] ? st->mode : "--", NULL, mc);
    if (st->channel) snprintf(b, sizeof(b), "%u", st->channel);
    else snprintf(b, sizeof(b), "--");
    slim_tile(x2, y, tw, "CHANNEL", b, st->channel ? (st->channel <= 14 ? "2.4G" : "5G") : NULL, C_YEL);
    snprintf(b, sizeof(b), "%lu", (unsigned long)st->captures);
    slim_tile(4, y + 38, tw, "CAPTURES", b, NULL, st->captures ? C_MAG : C_EDGE);
    snprintf(b, sizeof(b), "%lu", (unsigned long)st->bt_devices);
    slim_tile(x2, y + 38, tw, "BT DEV", b, NULL, C_BLUE);
}

static void slim_spectrum(const lcd_frame_t *f) {
    const int base = 300, top = 32;
    hgrad(4, base + 1, W - 8, 1, C_EDGE, C_EDGE);
    for (int i = 0; i < LCD_ACT_N; i++) {
        int x = i < 14 ? 5 + i * 5 : 78 + (i - 14) * 33 / 10, bw = i < 14 ? 4 : 2;
        int h = f->act[i] * top / 250;
        if (i == f->cur) {
            if (h < 4) h = 4;
            vgrad(x, base - h, bw, h, C_YEL, C_AMBER);
            fill_a(x - 1, base - h - 2, bw + 2, h + 2, C_YEL, 3);
            fill(x, base + 3, bw, 1, C_YEL);
        } else if (f->act[i] < 6) {
            fill(x, base - 2, bw, 2, C_FAINT);
        } else {
            for (int y = 0; y < h; y++) fill(x, base - 1 - y, bw, 1, mix(C_TEAL, C_MAG, y, top));
            fill_a(x, base - h - 1, bw, 1, C_WHITE, 8);
        }
    }
    text(&font_small, 7, 316, "2.4", C_DIM);
    text(&font_small, 78, 316, "5 GHz", C_DIM);
    if (!f->touch) text_r(&font_small, W - 8, 316, f->version, C_FAINT);
}

// Touch boards (T-Display C5): which of the three pages shows, as dots at the bottom right, the current one lit.
static void slim_dots(const lcd_frame_t *f) {
    if (!f->touch) return;
    for (int i = 0; i < 3; i++) {
        int cx = W - 34 + i * 12;
        if (i == f->page) circle(cx, 312, 4, 0, C_CYAN, 16);
        else circle(cx, 312, 3, 1, C_DIM, 12);
    }
}

// A page title under the header, with an optional right-hand value in its own color.
static void slim_title(const char *t, const char *right, uint16_t rc) {
    text_ex(&font_title, 7, 54, t, 1, C_CYAN, C_MAG, HORIZ, 16);
    if (right) text_r(&font_small, W - 8, 53, right, rc);
}

// Page 2: every channel on its own bar. 2.4 GHz numbered at 1 / 6 / 11 / 14, 5 GHz at its band edges; the channel
// being scanned right now lit in yellow with its number.
static void slim_channels(const lcd_frame_t *f) {
    background();
    slim_header(f);
    char cb[12] = "";
    if (f->st.channel) snprintf(cb, sizeof(cb), "CH %u", f->st.channel);
    slim_title("CHANNELS", cb[0] ? cb : NULL, C_YEL);

    rrect(4, 64, W - 8, 116, 8, C_PANEL, 16);
    rrect_line(4, 64, W - 8, 116, 8, 1, C_EDGE, 16);
    text_ex(&font_small, 11, 79, "2.4 GHz", 1, C_DIM, C_DIM, SOLID, 16);
    bars(f, 0, 14, 11, 11, 8, 158, 66);
    static const int N24[] = { 1, 6, 11, 14 };
    for (size_t i = 0; i < sizeof(N24) / sizeof(N24[0]); i++) {
        char n[4];
        snprintf(n, sizeof(n), "%d", N24[i]);
        int idx = N24[i] - 1;
        int x = 11 + idx * 11 + 4 - text_w(&font_small, n, 0) / 2;
        if (x > W - 11 - text_w(&font_small, n, 0)) x = W - 11 - text_w(&font_small, n, 0);
        text(&font_small, x, 174, n, idx == f->cur ? C_YEL : C_DIM);
    }

    rrect(4, 186, W - 8, 114, 8, C_PANEL, 16);
    rrect_line(4, 186, W - 8, 114, 8, 1, C_EDGE, 16);
    text_ex(&font_small, 11, 201, "5 GHz", 1, C_DIM, C_DIM, SOLID, 16);
    bars(f, 14, 28, 11, 5, 4, 278, 62);
    static const struct { int idx; const char *n; } L5[] = { {14, "36"}, {22, "100"}, {34, "149"} };
    for (size_t i = 0; i < sizeof(L5) / sizeof(L5[0]); i++) {
        int x = 11 + (L5[i].idx - 14) * 5 + 2 - text_w(&font_small, L5[i].n, 0) / 2;
        if (x < 9) x = 9;
        text(&font_small, x, 294, L5[i].n, L5[i].idx == f->cur ? C_YEL : C_DIM);
    }
    slim_dots(f);
}

// Page 3: the board itself, one fact a row.
static void slim_row(int y, const char *label, const char *value, uint16_t vc) {
    fill_a(8, y + 7, W - 16, 1, C_EDGE, 10);
    text(&font_small, 9, y, label, C_DIM);
    char v[32];
    snprintf(v, sizeof(v), "%s", value);
    int lw = text_w(&font_small, label, 0) + 18;
    while (v[0] && text_w(&font_small, v, 0) > W - 9 - lw) v[strlen(v) - 1] = 0;
    text_r(&font_small, W - 9, y, v, vc);
}

static void slim_info(const lcd_frame_t *f) {
    background();
    slim_header(f);
    slim_title("BOARD", NULL, 0);
    const lcd_status_t *st = &f->st;
    bool linked = st->usb || st->ble;
    char a[40], *b2 = NULL, b[32];
    snprintf(a, sizeof(a), "%s", f->board);
    if (text_w(&font_mid, a, 0) > W - 16 && (b2 = strchr(a, ' '))) *b2++ = 0;
    const lcd_font_t *nf = text_w(&font_mid, a, 0) <= W - 16 && (!b2 || text_w(&font_mid, b2, 0) <= W - 16) ? &font_mid : &font_small;
    text(nf, 8, 82, a, C_WHITE);
    if (b2) text(nf, 8, 102, b2, C_WHITE);
    int y = 128;
    slim_row(y, "FIRMWARE", f->version, C_CYAN); y += 21;
    slim_row(y, "LINK", st->usb ? "USB" : st->ble ? "BLUETOOTH" : "NONE", st->usb ? C_GREEN : st->ble ? C_CYAN : C_AMBER); y += 21;
    slim_row(y, "HELD BY", linked && st->holder[0] ? st->holder : linked ? "A HOST" : "NOBODY", linked ? C_WHITE : C_DIM); y += 21;
    uint32_t up = (f->now - f->t0) / 1000;
    snprintf(b, sizeof(b), "%luh %02lum", (unsigned long)(up / 3600), (unsigned long)((up / 60) % 60));
    slim_row(y, "UPTIME", b, C_WHITE); y += 21;
    snprintf(b, sizeof(b), "%lu", (unsigned long)f->run);
    slim_row(y, linked ? "SENT" : "SEEN", b, C_WHITE); y += 21;
    snprintf(b, sizeof(b), "%lu", (unsigned long)f->session);
    slim_row(y, "SESSION", b, C_WHITE); y += 21;
    snprintf(b, sizeof(b), "%lu", (unsigned long)st->captures);
    slim_row(y, "CAPTURES", b, st->captures ? C_MAG : C_WHITE); y += 21;
    if (st->batt_pct >= 0) batt_text(b, sizeof(b), st);
    else snprintf(b, sizeof(b), "USB");
    slim_row(y, "BATTERY", b, st->batt_pct < 0 ? C_DIM : st->batt_pct > 40 ? C_GREEN : st->batt_pct > 15 ? C_AMBER : C_RED);
    if (f->touch) text(&font_small, 8, 316, "HOLD TO GO DARK", C_FAINT);
    slim_dots(f);
}

static void slim_dashboard(const lcd_frame_t *f) {
    background();
    slim_header(f);
    slim_status(f);
    slim_count(f);
    slim_tiles(f, 190);
    slim_spectrum(f);
    slim_dots(f);
}

static void slim_splash(const lcd_frame_t *f) {
    background();
    const int cx = W / 2, cy = 116, R = 76;
    for (int r = 25; r <= R; r += 25) circle(cx, cy, r, 1, C_TEAL, 12);
    fill_a(cx - R - 2, cy, 2 * R + 4, 1, C_TEAL, 8);
    fill_a(cx, cy - R - 2, 1, 2 * R + 4, C_TEAL, 8);
    sweep(cx, cy, R, f->now - f->t0);
    circle(cx, cy, 4, 0, C_WHITE, 16);
    int hw = text_w(&font_head, "WARDRIVE", 2);
    glow(&font_head, (W - hw) / 2, 232, "WARDRIVE", C_TEAL, 2);
    text_ex(&font_head, (W - hw) / 2, 232, "WARDRIVE", 2, C_CYAN, C_MAG, HORIZ, 16);
    esp_pill((W - text_w(&font_title, "ESP", 0) - 10) / 2, 242);
    // The board's name on one or two lines: split at the first space when it doesn't fit.
    char a[40], *b2 = NULL;
    strncpy(a, f->board, sizeof(a) - 1);
    a[sizeof(a) - 1] = 0;
    if (text_w(&font_small, a, 0) > W - 20 && (b2 = strchr(a, ' '))) *b2++ = 0;
    text(&font_small, (W - text_w(&font_small, a, 0)) / 2, b2 ? 282 : 296, a, C_DIM);
    if (b2) text(&font_small, (W - text_w(&font_small, b2, 0)) / 2, 298, b2, C_DIM);
    text(&font_small, (W - text_w(&font_small, f->version, 0)) / 2, 314, f->version, C_FAINT);
}

// ── 240x320 touch boards (Koko V8, AWOK Dual C5): two more pages a swipe away ──
static void reg_title(const char *t, const char *right, uint16_t rc) {
    text_ex(&font_title, 10, 60, t, 2, C_CYAN, C_MAG, HORIZ, 16);
    if (right) text_r(&font_title, W - 10, 60, right, rc);
}

static void reg_channels(const lcd_frame_t *f) {
    background();
    header(f);
    char cb[12] = "";
    if (f->st.channel) snprintf(cb, sizeof(cb), "CH %u", f->st.channel);
    reg_title("CHANNELS", cb[0] ? cb : NULL, C_YEL);

    rrect(6, 70, W - 12, 112, 8, C_PANEL, 16);
    rrect_line(6, 70, W - 12, 112, 8, 1, C_EDGE, 16);
    text_ex(&font_small, 14, 86, "2.4 GHz", 1, C_DIM, C_DIM, SOLID, 16);
    bars(f, 0, 14, 15, 15, 11, 162, 66);
    for (int i = 0; i < 14; i++) {
        if ((i % 2 || i == 12) && i != 13 && i != f->cur) continue;   // 1 3 5 7 9 11, 14 and the current one numbered
        char n[4];
        snprintf(n, sizeof(n), "%d", i + 1);
        int x = 15 + i * 15 + 5 - text_w(&font_small, n, 0) / 2;
        if (x > W - 13 - text_w(&font_small, n, 0)) x = W - 13 - text_w(&font_small, n, 0);
        text(&font_small, x, 177, n, i == f->cur ? C_YEL : C_DIM);
    }

    rrect(6, 188, W - 12, 112, 8, C_PANEL, 16);
    rrect_line(6, 188, W - 12, 112, 8, 1, C_EDGE, 16);
    text_ex(&font_small, 14, 204, "5 GHz", 1, C_DIM, C_DIM, SOLID, 16);
    bars(f, 14, 28, 14, 7, 5, 280, 64);
    static const struct { int idx; const char *n; } L5[] = { {14, "36"}, {18, "52"}, {22, "100"}, {28, "124"}, {34, "149"}, {38, "165"} };
    for (size_t i = 0; i < sizeof(L5) / sizeof(L5[0]); i++) {
        int x = 14 + (L5[i].idx - 14) * 7 + 2 - text_w(&font_small, L5[i].n, 0) / 2;
        if (x < 12) x = 12;
        text(&font_small, x, 295, L5[i].n, L5[i].idx == f->cur ? C_YEL : C_DIM);
    }
    reg_dots(f);
}

static void reg_row(int y, const char *label, const char *value, uint16_t vc) {
    fill_a(10, y + 8, W - 20, 1, C_EDGE, 10);
    text_ex(&font_small, 12, y, label, 1, C_DIM, C_DIM, SOLID, 16);
    char v[36];
    snprintf(v, sizeof(v), "%s", value);
    int lw = text_w(&font_small, label, 1) + 22;
    const lcd_font_t *vf = text_w(&font_mid, v, 0) <= W - 12 - lw ? &font_mid : &font_small;
    while (v[0] && text_w(vf, v, 0) > W - 12 - lw) v[strlen(v) - 1] = 0;
    text_r(vf, W - 12, y + 1, v, vc);
}

static void reg_info(const lcd_frame_t *f) {
    background();
    header(f);
    reg_title("BOARD", NULL, 0);
    const lcd_status_t *st = &f->st;
    bool linked = st->usb || st->ble;
    char b[32];
    text(text_w(&font_mid, f->board, 0) <= W - 20 ? &font_mid : &font_small, 10, 90, f->board, C_WHITE);
    int y = 116;
    reg_row(y, "FIRMWARE", f->version, C_CYAN); y += 22;
    reg_row(y, "LINK", st->usb ? "USB" : st->ble ? "BLUETOOTH" : "NONE", st->usb ? C_GREEN : st->ble ? C_CYAN : C_AMBER); y += 22;
    reg_row(y, "HELD BY", linked && st->holder[0] ? st->holder : linked ? "A HOST" : "NOBODY", linked ? C_WHITE : C_DIM); y += 22;
    uint32_t up = (f->now - f->t0) / 1000;
    snprintf(b, sizeof(b), "%luh %02lum", (unsigned long)(up / 3600), (unsigned long)((up / 60) % 60));
    reg_row(y, "UPTIME", b, C_WHITE); y += 22;
    snprintf(b, sizeof(b), "%lu", (unsigned long)f->run);
    reg_row(y, linked ? "SENT THIS RUN" : "SEEN THIS RUN", b, C_WHITE); y += 22;
    snprintf(b, sizeof(b), "%lu", (unsigned long)f->session);
    reg_row(y, "SESSION APS", b, C_WHITE); y += 22;
    snprintf(b, sizeof(b), "%lu", (unsigned long)st->captures);
    reg_row(y, "CAPTURES", b, st->captures ? C_MAG : C_WHITE); y += 22;
    snprintf(b, sizeof(b), "%lu", (unsigned long)st->sd_waiting);
    reg_row(y, "RUNS ON SD", b, st->sd_waiting ? C_MAG : C_DIM); y += 22;
    if (st->batt_pct >= 0) batt_text(b, sizeof(b), st);
    else snprintf(b, sizeof(b), "USB POWER");
    reg_row(y, "BATTERY", b, st->batt_pct < 0 ? C_DIM : st->batt_pct > 40 ? C_GREEN : st->batt_pct > 15 ? C_AMBER : C_RED);
    text(&font_small, 10, 314, "HOLD TO GO DARK", C_FAINT);
    reg_dots(f);
}

static void slim_update(const lcd_frame_t *f) {
    const lcd_status_t *st = &f->st;
    background();
    slim_header(f);
    const char *title = st->ota_installing ? "INSTALLING" : "UPDATING";
    int tw = text_w(&font_title, title, 2);
    text_ex(&font_title, (W - tw) / 2, 62, title, 2, C_CYAN, C_MAG, HORIZ, 16);
    const int cx = W / 2, cy = 156;
    update_ring(f, cx, cy, 60, 11, 6, true);
    update_pct(f, &font_big, &font_num, &font_title, cx, cy + 16, 2 * (60 - 11 - 5 - 2 - 4));
    char b[32];
    if (st->ota_installing) snprintf(b, sizeof(b), "CHECKING");
    else snprintf(b, sizeof(b), "%lu / %lu KB", (unsigned long)st->ota_kb, (unsigned long)st->ota_total_kb);
    text_ex(&font_small, (W - text_w(&font_small, b, 1)) / 2, 254, b, 1, C_DIM, C_DIM, SOLID, 16);
    update_warning(f, &font_title, 284);
    update_stream(f, 302, 8, W - 8, 4);
}

// ── 320x480 (Waveshare ESP32-S3-Touch-LCD-3.5): the big dashboard and two more pages a swipe away ──
static void xl_tile(int x, int y, int w, int h, const char *label, const char *value, const char *unit, uint16_t accent) {
    rrect(x, y, w, h, 8, C_PANEL, 16);
    rrect_line(x, y, w, h, 8, 1, C_EDGE, 16);
    rrect(x + 5, y + 9, 3, h - 18, 1, accent, 16);
    text_ex(&font_small, x + 16, y + 16, label, 1, C_DIM, C_DIM, SOLID, 16);
    const lcd_font_t *vf = text_w(&font_med, value, 0) <= w - 24 ? &font_med : &font_mid;
    text(vf, x + 16, y + h - 9, value, C_WHITE);
    if (unit && *unit && x + 22 + text_w(vf, value, 0) + text_w(&font_small, unit, 0) <= x + w - 8)
        text(&font_small, x + 22 + text_w(vf, value, 0), y + h - 10, unit, accent);
}

// Which page shows, as dots: the current one lit.
static void xl_dots(const lcd_frame_t *f, int cy) {
    if (!f->touch) return;
    int np = f->pages ? f->pages : 3;
    for (int i = 0; i < np; i++) {
        int cx = W / 2 + i * 16 - (np - 1) * 8;
        if (i == f->page) circle(cx, cy, 4, 0, C_CYAN, 16);
        else circle(cx, cy, 3, 1, C_DIM, 12);
    }
}

// The hub's GPS, bottom right of its node pages: green "GPS 14" with a fix, amber "NO FIX" while it looks. No module: nothing.
static void hub_gps(const lcd_frame_t *f, int baseline) {
    if (!f->st.gps) return;
    char t[12];
    if (f->st.gps_fix) snprintf(t, sizeof(t), "GPS %u", f->st.gps_sats);
    else strlcpy(t, "NO FIX", sizeof(t));
    text_r(&font_small, W - 8, baseline, t, f->st.gps_fix ? C_GREEN : C_AMBER);
}

// The padlock: APs saved to the card (WiGLE rows, what SYNC hands the phone), bottom left opposite the GPS.
static void hub_saved(const lcd_frame_t *f, int baseline) {
    if (!f->st.log_card && !f->st.saved_aps) return;
    uint16_t c = f->st.log_card ? C_GOLD : C_DIM;
    int x = 8, y = baseline - 12;
    circle(x + 6, y + 4, 4, 2, c, 16);              // the shackle (its lower half hides behind the body)
    rrect(x, y + 4, 13, 9, 2, c, 16);               // the body
    fill(x + 6, y + 7, 1, 3, C_BLACK);              // the keyhole
    char t[16];
    snprintf(t, sizeof(t), "%lu", (unsigned long)f->st.saved_aps);
    text(&font_small, x + 18, baseline, t, f->st.saved_aps ? C_WHITE : C_DIM);
}

static void xl_status(const lcd_frame_t *f) {
    const lcd_status_t *st = &f->st;
    bool linked = st->usb || st->ble;
    uint16_t c = st->usb ? C_GREEN : st->ble ? C_CYAN : C_AMBER;
    rrect(8, 52, W - 16, 52, 16, c, 3);
    rrect_line(8, 52, W - 16, 52, 16, 1, c, 11);
    int pulse = linked ? 16 : (int)((f->now / 90) % 16);
    if (!linked && pulse > 8) pulse = 16 - pulse;
    circle(30, 78, 11, 0, c, linked ? 4 : pulse / 2);
    circle(30, 78, 6, 0, c, linked ? 16 : 8 + pulse);
    const char *what = st->usb ? "USB" : st->ble ? "BLUETOOTH" : "SCANNING";
    text_ex(&font_mid, 50, 76, what, 1, c, c, SOLID, 16);
    uint32_t up = (f->now - f->t0) / 1000;
    char b[24];
    if (up < 3600) snprintf(b, sizeof(b), "%lu:%02lu", (unsigned long)(up / 60), (unsigned long)(up % 60));
    else snprintf(b, sizeof(b), "%luh%02lu", (unsigned long)(up / 3600), (unsigned long)((up / 60) % 60));
    text_r(&font_small, W - 22, 74, b, C_DIM);
    char h[sizeof(st->holder) + 4];
    uint16_t hc = C_WHITE;
    if (linked && st->holder[0]) snprintf(h, sizeof(h), "%s", st->holder);
    else if (linked) snprintf(h, sizeof(h), "%s", st->usb ? "HOST CONNECTED" : "PHONE LINKED");
    else { snprintf(h, sizeof(h), "%s", "NO PHONE LINKED"); hc = C_DIM; }
    while (h[0] && text_w(&font_small, h, 0) > W - 72) h[strlen(h) - 1] = 0;
    text(&font_small, 50, 95, h, hc);
}

static void xl_count(const lcd_frame_t *f) {
    const lcd_status_t *st = &f->st;
    bool linked = st->usb || st->ble;
    const int top = 116;
    fill(10, top, 3, 12, C_CYAN);
    text_ex(&font_small, 18, top + 11, "IN RANGE", 1, C_DIM, C_DIM, SOLID, 16);
    if (f->fresh) {
        char p[16];
        snprintf(p, sizeof(p), "+%lu NEW", (unsigned long)f->fresh);
        int pw = text_w(&font_small, p, 0) + 12;
        rrect(W - 10 - pw, top - 2, pw, 16, 8, C_GREEN, 4);
        rrect_line(W - 10 - pw, top - 2, pw, 16, 8, 1, C_GREEN, 14);
        text(&font_small, W - 4 - pw, top + 11, p, C_GREEN);
    }
    char a[16];
    const char *ua = count_short(a, sizeof(a), f->live);
    static const lcd_font_t *const FS[] = { &font_huge, &font_big, &font_num };
    int k = 0;
    while (k < 2 && count_w(FS[k], a, ua) > W - 30) k++;
    int base = 202 - (FS[0]->ascent - FS[k]->ascent) / 2;
    ap_count(FS[k], (W - count_w(FS[k], a, ua)) / 2, base, a, ua);

    // This run (SENT to the phone, or only SEEN) and the whole session, side by side.
    char o[16], ob[20], s2[16], sb[20];
    const char *ou = count_short(o, sizeof(o), f->run), *su = count_short(s2, sizeof(s2), f->session);
    snprintf(ob, sizeof(ob), "%s%s", o, ou);
    snprintf(sb, sizeof(sb), "%s%s", s2, su);
    int tw = (W - 24) / 2;
    xl_tile(8, 214, tw, 44, linked ? "SENT" : "SEEN", ob, NULL, linked ? C_CYAN : C_TEAL);
    xl_tile(16 + tw, 214, tw, 44, "SESSION", sb, NULL, C_TEAL);
}

static void xl_tiles(const lcd_frame_t *f) {
    const lcd_status_t *st = &f->st;
    char b[16];
    int tw = (W - 24) / 2, x2 = 16 + tw;
    uint16_t mc = !strcmp(st->mode, "BT") ? C_BLUE : !strcmp(st->mode, "CAP") ? C_MAG : !strcmp(st->mode, "CSI") ? C_AMBER : C_CYAN;
    xl_tile(8, 266, tw, 44, "MODE", st->mode[0] ? st->mode : "--", NULL, mc);
    if (st->channel) snprintf(b, sizeof(b), "%u", st->channel);
    else snprintf(b, sizeof(b), "--");
    xl_tile(x2, 266, tw, 44, "CHANNEL", b, st->channel ? (st->channel <= 14 ? "2.4 GHz" : "5 GHz") : NULL, C_YEL);
    snprintf(b, sizeof(b), "%lu", (unsigned long)st->captures);
    xl_tile(8, 318, tw, 44, "CAPTURES", b, NULL, st->captures ? C_MAG : C_EDGE);
    snprintf(b, sizeof(b), "%lu", (unsigned long)st->bt_devices);
    xl_tile(x2, 318, tw, 44, "BT DEVICES", b, NULL, C_BLUE);
}

// Channel bars: 14 × 2.4 GHz from x24, 28 × 5 GHz from x5, each `slot` wide (`bw` drawn), up to `top` tall above `base`.
static void bars(const lcd_frame_t *f, int from, int n, int x0, int slot, int bw, int base, int top) {
    for (int i = from; i < from + n; i++) {
        int x = x0 + (i - from) * slot;
        int h = f->act[i] * top / 250;
        if (i == f->cur) {
            if (h < 5) h = 5;
            vgrad(x, base - h, bw, h, C_YEL, C_AMBER);
            fill_a(x - 1, base - h - 2, bw + 2, h + 2, C_YEL, 3);
            for (int k = 0; k < 3; k++) fill(x + k * bw / 6, base + 3 + k, bw - k * bw / 3, 1, C_YEL);
        } else if (f->act[i] < 6) {
            fill(x, base - 2, bw, 2, C_FAINT);
        } else {
            for (int y = 0; y < h; y++) fill(x, base - 1 - y, bw, 1, mix(C_TEAL, C_MAG, y, top));
            fill_a(x, base - h - 1, bw, 1, C_WHITE, 8);
        }
    }
}

static void xl_spectrum(const lcd_frame_t *f) {
    const int base = 436, top = 60;
    hgrad(6, base + 1, W - 12, 1, C_EDGE, C_EDGE);
    bars(f, 0, 14, 10, 9, 7, base, top);
    bars(f, 14, 28, 146, 6, 5, base, top);
    text(&font_small, 10, 456, "2.4 GHz", C_DIM);
    text(&font_small, 146, 456, "5 GHz", C_DIM);
    text_r(&font_small, W - 10, 456, f->version, C_FAINT);
}

static void xl_dashboard(const lcd_frame_t *f) {
    background();
    header(f);
    xl_status(f);
    xl_count(f);
    xl_tiles(f);
    xl_spectrum(f);
    xl_dots(f, 471);
}

// A page title under the header, with the page's own accent.
static void xl_title(const char *t, const char *right, uint16_t rc) {
    text_ex(&font_title, 12, 76, t, 2, C_CYAN, C_MAG, HORIZ, 16);
    if (right) text_r(&font_title, W - 12, 76, right, rc);
}

// Page 2: every channel on its own bar, numbered.
static void xl_channels(const lcd_frame_t *f) {
    background();
    header(f);
    char cb[16] = "";
    if (f->st.channel) snprintf(cb, sizeof(cb), "CH %u", f->st.channel);
    xl_title("CHANNELS", cb[0] ? cb : NULL, C_YEL);

    rrect(8, 90, W - 16, 170, 10, C_PANEL, 16);
    rrect_line(8, 90, W - 16, 170, 10, 1, C_EDGE, 16);
    text_ex(&font_small, 18, 108, "2.4 GHz", 1, C_DIM, C_DIM, SOLID, 16);
    bars(f, 0, 14, 21, 20, 14, 226, 104);
    for (int i = 0; i < 14; i++) {
        char n[4];
        snprintf(n, sizeof(n), "%d", i + 1);
        text(&font_small, 21 + i * 20 + 7 - text_w(&font_small, n, 0) / 2, 250, n, i == f->cur ? C_YEL : C_DIM);
    }

    rrect(8, 270, W - 16, 170, 10, C_PANEL, 16);
    rrect_line(8, 270, W - 16, 170, 10, 1, C_EDGE, 16);
    text_ex(&font_small, 18, 288, "5 GHz", 1, C_DIM, C_DIM, SOLID, 16);
    bars(f, 14, 28, 21, 10, 7, 406, 104);
    static const struct { int idx; const char *n; } L[] = { {14, "36"}, {18, "52"}, {22, "100"}, {28, "124"}, {34, "149"}, {38, "165"} };
    for (size_t i = 0; i < sizeof(L) / sizeof(L[0]); i++) {
        int x = 21 + (L[i].idx - 14) * 10 + 3 - text_w(&font_small, L[i].n, 0) / 2;
        if (x < 14) x = 14;
        text(&font_small, x, 430, L[i].n, L[i].idx == f->cur ? C_YEL : C_DIM);
    }
    text_r(&font_small, W - 10, 456, f->version, C_FAINT);
    xl_dots(f, 471);
}

// Page 3: the board itself, one fact a row.
static void xl_row(int y, const char *label, const char *value, uint16_t vc) {
    fill_a(12, y + 10, W - 24, 1, C_EDGE, 10);
    text_ex(&font_small, 14, y, label, 1, C_DIM, C_DIM, SOLID, 16);
    char v[40];
    snprintf(v, sizeof(v), "%s", value);
    const lcd_font_t *vf = &font_mid;
    while (v[0] && text_w(vf, v, 0) > W - 120) {
        if (vf == &font_mid) vf = &font_small;
        else v[strlen(v) - 1] = 0;
    }
    text_r(vf, W - 14, y + 1, v, vc);
}

static void xl_info(const lcd_frame_t *f) {
    background();
    header(f);
    xl_title("BOARD", NULL, 0);
    if (f->st.batt_pct >= 0) battery(f->st.batt_pct, W - 52, 60);   // the hub's battery lives here now
    else usb_power(W - 52, 60);   // no battery: it runs on USB, say so
    const lcd_status_t *st = &f->st;
    bool linked = st->usb || st->ble;
    char b[40];
    // The board's name on its own, on two lines when it doesn't fit one.
    char a[48], *b2 = NULL;
    snprintf(a, sizeof(a), "%s", f->board);
    if (text_w(&font_mid, a, 0) > W - 28 && (b2 = strchr(a, ' '))) *b2++ = 0;
    text(&font_mid, 14, 110, a, C_WHITE);
    if (b2) text(b2 && text_w(&font_mid, b2, 0) <= W - 28 ? &font_mid : &font_small, 14, 134, b2, C_WHITE);
    int y = 168;
    xl_row(y, "FIRMWARE", f->version, C_CYAN); y += 32;
    xl_row(y, "LINK", st->usb ? "USB" : st->ble ? "BLUETOOTH" : "NONE", st->usb ? C_GREEN : st->ble ? C_CYAN : C_AMBER); y += 32;
    if (st->head) {   // a monitor is never held: its row is the GPS, tap it for the next pin
        uint16_t gc = gps_text(b, sizeof(b), st);
        xl_row(lcd_info_gps_y(W), "GPS  (TAP FOR PIN)", b, gc); y += 32;
    } else {
        xl_row(y, "HELD BY", linked && st->holder[0] ? st->holder : linked ? "A HOST" : "NOBODY", linked ? C_WHITE : C_DIM); y += 32;
    }
    uint32_t up = (f->now - f->t0) / 1000;
    snprintf(b, sizeof(b), "%luh %02lum %02lus", (unsigned long)(up / 3600), (unsigned long)((up / 60) % 60), (unsigned long)(up % 60));
    xl_row(y, "UPTIME", b, C_WHITE); y += 32;
    if (st->head && st->dash_ssid[0]) {   // the hub doesn't scan: its dashboard's Wi-Fi instead
        xl_row(y, "DASH WI-FI", st->dash_ssid, C_WHITE); y += 32;
        xl_row(y, "DASH PASS", st->dash_pass, C_GOLD); y += 32;
    } else {
        snprintf(b, sizeof(b), "%lu", (unsigned long)f->run);
        xl_row(y, linked ? "SENT THIS RUN" : "SEEN THIS RUN", b, C_WHITE); y += 32;
        snprintf(b, sizeof(b), "%lu", (unsigned long)f->session);
        xl_row(y, "SESSION APS", b, C_WHITE); y += 32;
    }
    if (st->head) {   // the hub never captures: its row is the screen's orientation, tap it to flip
        xl_row(lcd_info_rot_y(W), "SCREEN  (TAP TO FLIP)", f->rot180 ? "FLIPPED" : "UPRIGHT", C_CYAN); y += 32;
        xl_row(lcd_info_inv_y(W), "COLORS  (TAP TO INVERT)", f->invert ? "INVERTED" : "NORMAL", C_CYAN); y += 32;
    } else {
        snprintf(b, sizeof(b), "%lu", (unsigned long)st->captures);
        xl_row(y, "CAPTURES", b, st->captures ? C_MAG : C_WHITE); y += 32;
    }
    if (st->batt_pct >= 0) {   // no battery (the Grande, a CYD on USB): no row for one
        batt_text(b, sizeof(b), st);
        xl_row(y, "BATTERY", b, st->batt_pct > 40 ? C_GREEN : st->batt_pct > 15 ? C_AMBER : C_RED);
    }
    if (f->touch && f->st.head && st->batt_pct < 0) {   // the head: a tap here picks the next color theme (a battery row takes its place)
        char t[32];
        snprintf(t, sizeof(t), "TAP FOR COLOR  |  %s", lcd_theme_name(f->theme));
        for (char *p = t; *p; p++) if (*p >= 'a' && *p <= 'z') *p = (char)(*p - 32);
        text_ex(&font_title, (W - text_w(&font_title, t, 1)) / 2, 440, t, 1, C_CYAN, C_MAG, HORIZ, 16);
    }
    if (f->touch) text_ex(&font_small, (W - text_w(&font_small, "HOLD THE SCREEN TO GO DARK", 1)) / 2, 458,
                          "HOLD THE SCREEN TO GO DARK", 1, C_FAINT, C_FAINT, SOLID, 16);
    xl_dots(f, 471);
}

// ── The Murder (the hub): every crow heard, six to a page; tap one to rename it ──
// Order is by name, so the tiles hold still while the radio comes and goes. Data: PROTOCOL.md's status beacon and
// advert extras, gathered by the bridge's node watch.

// The Murder screen: three tiles across, three down. lcd_node_slot maps a tap to a tile with the same numbers.
#define MG_X0  8
#define MG_Y0  62
#define MG_W   98
#define MG_H   124
#define MG_GAP 5

// 240x320 (CYD 2.8): two across, three down, under a slim gold title bar.
#define SG_X0  6
#define SG_Y0  38
#define SG_W   112
#define SG_H   84
#define SG_GAP 4

int lcd_murder_per_page(int w) { return LCD_HUB_SMALL(w) ? 6 : 9; }
int lcd_info_rot_y(int w) { return LCD_HUB_SMALL(w) ? 248 : 360; }
int lcd_info_inv_y(int w) { return LCD_HUB_SMALL(w) ? 270 : 392; }
int lcd_info_gps_y(int w) { return LCD_HUB_SMALL(w) ? 218 : 232; }

// The hub's GPS row: which pin, and what the module says. "RX 22  7 SATS", "RX 22  NO FIX", "RX 22  SILENT", "OFF".
static uint16_t gps_text(char *b, size_t n, const lcd_status_t *st) {
    if (st->gps_rx < 0) { snprintf(b, n, "OFF"); return C_DIM; }
    if (!st->gps) { snprintf(b, n, "RX %d  SILENT", st->gps_rx); return C_AMBER; }
    if (!st->gps_fix) { snprintf(b, n, "RX %d  NO FIX", st->gps_rx); return C_AMBER; }
    snprintf(b, n, "RX %d  %u SATS", st->gps_rx, (unsigned)st->gps_sats);
    return C_GREEN;
}
int lcd_title_h(int w) { return LCD_HUB_SMALL(w) ? 34 : 56; }

int lcd_node_slot(int x, int y, int w) {
    bool sm = LCD_HUB_SMALL(w);
    int x0 = sm ? SG_X0 : MG_X0, y0 = sm ? SG_Y0 : MG_Y0, tw = sm ? SG_W : MG_W, th = sm ? SG_H : MG_H,
        gap = sm ? SG_GAP : MG_GAP, cols = sm ? 2 : 3;
    int cx = x - x0, cy = y - y0;
    if (cx < 0 || cy < 0) return -1;
    int col = cx / (tw + gap), row = cy / (th + gap);
    if (col >= cols || row > 2 || cx % (tw + gap) >= tw || cy % (th + gap) >= th) return -1;
    return row * cols + col;
}

int lcd_murder_pages(int n, int w) {
    int pp = lcd_murder_per_page(w);
    return n <= pp ? 1 : (n + pp - 1) / pp;
}

#define CROW_DROP_S 60   // a crow quiet this long shows DROPPED (dimmed)
static bool node_stale(const lcd_node_t *n) { return n->age_s > CROW_DROP_S; }

// A crow's color is its type: 2.4 GHz yellow, 5 GHz blue, both green, mesh orange, Bluetooth purple, ISS gold,
// WDG Wars red.
static uint16_t crow_color(int type) {
    switch (type) {
    case CROW_24:   return RGB(255, 236, 40);
    case CROW_5:    return RGB(48, 128, 255);
    case CROW_DUAL: return RGB(40, 224, 96);
    case CROW_MESH: return RGB(255, 122, 20);
    case CROW_BT:   return RGB(172, 84, 255);
    case CROW_ISS:  return RGB(255, 214, 64);
    case CROW_WDG:  return RGB(255, 56, 72);
    default:        return RGB(132, 140, 152);
    }
}
static const char *crow_type_name(int type);
/// A tile's kind, for the detail pages: a WDG fleet's core says so.
static const char *node_type_name(const lcd_node_t *n) {
    return n->type == CROW_WDG && (n->flags & LCD_NODE_CORE) ? "WDG WARS CORE" : crow_type_name(n->type);
}
static const char *crow_type_name(int type) {
    static const char *const T[] = { "UNKNOWN", "2.4 GHZ WI-FI", "5 GHZ WI-FI", "DUAL-BAND WI-FI", "MESH", "BLUETOOTH",
                                     "ISS TRACKER", "WDG WARS NODE" };
    return type >= 0 && type <= CROW_WDG ? T[type] : T[0];
}
// The band it's searching, short.
static const char *crow_band(const lcd_node_t *n) {
    if (n->type == CROW_BT) return "BT";
    if (n->type == CROW_ISS) return "ISS";
    if (n->type == CROW_WDG) return n->flags & LCD_NODE_CORE ? "CORE" : n->flags & LCD_NODE_LINKED ? "FLEET" : "JOINING";
    return n->bands == 3 ? "2.4+5G" : n->bands == 2 ? "5 GHZ" : n->bands == 1 ? "2.4 GHZ" : "--";
}
// What the count counts, short.
static const char *crow_unit(const lcd_node_t *n) {
    if (n->type == CROW_ISS) return "PKTS";
    if (n->type == CROW_WDG) return "FRAMES";
    static const char *const U[] = { "APS", "BT DEV", "CAPS", "LINKS" };
    return U[n->mode & 3];
}
// Offline crows: every color pulled most of the way into the tile's blue.
static uint16_t dimc(uint16_t c, bool off) { return off ? mix(c, C_CROWBOX, 10, 16) : c; }

static void upper(char *d, size_t n, const char *s) {
    snprintf(d, n, "%s", s);
    for (char *p = d; *p; p++) if (*p >= 'a' && *p <= 'z') *p = (char)(*p - 32);
}

typedef void (*tile_fn)(int x, int y, int w, int h, const lcd_node_t *n);
static void node_tile(tile_fn draw, int x, int y, int w, int h, const lcd_node_t *n);

static void crow_tile(int x, int y, int w, int h, const lcd_node_t *n) {
    bool off = node_stale(n);
    uint16_t tc = dimc(crow_color(n->type), off);
    rrect(x, y, w, h, 8, C_CROWBOX, HAVE_CROW ? 9 : 16);   // see-through: the skull shows behind the grid
    rrect_line(x, y, w, h, 8, 1, dimc(RGB(46, 74, 128), off), 16);
    rrect(x + 4, y + 8, 4, h - 16, 2, tc, 16);   // the type's accent bar
    const int lx = x + 13, rw = w - 18;          // text area right of the bar

    char b[16];
    upper(b, sizeof(b), n->name);
    while (b[0] && text_w(&font_title, b, 0) > rw) b[strlen(b) - 1] = 0;
    text(&font_title, lx, y + 22, b, dimc(C_WHITE, off));

    // The count, big, and what it counts
    char a[12];
    const char *ua = count_short(a, sizeof(a), n->count);
    static const lcd_font_t *const FS[] = { &font_big, &font_num, &font_med };
    int k = 0;
    while (k < 2 && count_w(FS[k], a, ua) > rw) k++;
    if (off) text(FS[k], lx, y + 68, a, dimc(C_WHITE, true));
    else ap_count(FS[k], lx, y + 68, a, ua);
    text(&font_small, lx, y + 85, off ? "DROPPED" : crow_unit(n), off ? C_RED : tc);

    // Band, temperature, signal
    text(&font_small, lx, y + 101, crow_band(n), tc);
    if (n->temp != -128) snprintf(b, sizeof(b), "%dF", (int)n->temp * 9 / 5 + 32);
    else snprintf(b, sizeof(b), "--F");
    text(&font_small, lx, y + 117, b, dimc(n->temp != -128 && n->temp > 60 ? C_RED : C_WHITE, off));
    snprintf(b, sizeof(b), "%d", (int)n->rssi);
    uint16_t rc = n->rssi > -65 ? C_GREEN : n->rssi > -80 ? C_AMBER : C_RED;
    text_r(&font_small, x + w - 7, y + 117, b, dimc(rc, off));
}

// The gold "Murder Status" banner, styled like a node's SCANNING banner.
static void murder_banner(const lcd_frame_t *f, uint16_t c, const char *title, bool bg) {
    if (bg) background();
    rrect(8, 8, W - 16, 44, 10, c, 2);
    rrect_line(8, 8, W - 16, 44, 10, 1, c, 10);
    int pulse = (int)((f->now / 90) % 16);
    if (pulse > 8) pulse = 16 - pulse;
    circle(26, 30, 5, 0, c, 6 + pulse / 2);
    char t[24];
    snprintf(t, sizeof(t), "> %s", title);
    while (t[0] && text_w(&font_term, t, 1) > W - 48 - 64) t[strlen(t) - 1] = 0;
    text_ex(&font_term, 40, 39, t, 1, c, c, SOLID, 16);
    if ((f->now / 530) & 1) fill(40 + text_w(&font_term, t, 1) + 4, 20, 10, 20, c);   // the terminal's cursor
}

static void xl_nodes(const lcd_frame_t *f) {
    if (f->zoom >= 0) return;   // the rename screen draws instead (lcd_draw_strip)
#if HAVE_HUB
    crow_scene(f->now, 12000, 110);   // the dark crow, faint, a slow sweep behind the tiles
#else
    background();
#endif
    // "FLEET STATUS": solid gold with a glow, on a dark band so it reads over the radar (five taps on it roost)
    int tw = text_w(&font_term, "FLEET STATUS", 3);
    rrect(6, 10, W - 12, 42, 10, RGB(4, 6, 14), 12);
    rrect_line(6, 10, W - 12, 42, 10, 1, C_GOLD, 6);
    static const int8_t GD[][2] = { {-2,0},{2,0},{0,-2},{0,2},{-1,-1},{1,-1},{-1,1},{1,1} };   // the glow, same spacing
    for (size_t i = 0; i < sizeof(GD) / sizeof(GD[0]); i++)
        text_ex(&font_term, (W - tw) / 2 + GD[i][0], 42 + GD[i][1], "FLEET STATUS", 3, C_GOLD, C_GOLD, SOLID, 2);
    text_ex(&font_term, (W - tw) / 2, 42, "FLEET STATUS", 3, C_GOLD, C_GOLD, SOLID, 10);
    if (!f->st.n_nodes) {
        const int cy = 250;
        text(&font_title, (W - text_w(&font_title, "LISTENING FOR NODES", 0)) / 2, cy + 70, "LISTENING FOR NODES", C_DIM);
        text(&font_small, (W - text_w(&font_small, "EVERY WDG NODE SHOWS UP AS IT IS HEARD", 0)) / 2, cy + 92,
             "EVERY WDG NODE SHOWS UP AS IT IS HEARD", C_FAINT);
    } else {
        int first = f->page * 9;
        for (int i = 0; i < 9 && first + i < f->st.n_nodes; i++)
            node_tile(crow_tile, MG_X0 + (i % 3) * (MG_W + MG_GAP), MG_Y0 + (i / 3) * (MG_H + MG_GAP), MG_W, MG_H,
                      &f->st.nodes[first + i]);
        if (f->touch)
            text(&font_small, (W - text_w(&font_small, "TAP A NODE FOR ITS DETAILS", 0)) / 2, 456,
                 "TAP A NODE FOR ITS DETAILS", C_FAINT);
    }
    xl_dots(f, 471);
    hub_gps(f, 475);
    hub_saved(f, 475);
}

// ── A crow, full screen: what it's doing, its count, signal, mode, bands, temperature, battery. BACK or RENAME. ──
#define DT_BTN_Y 422
#define DT_BTN_H 48
// 240x320: BACK and RENAME along the bottom.
#define SD_BTN_Y 282
#define SD_BTN_H 34
char lcd_detail_key(int x, int y, int w) {
    if (LCD_HUB_SMALL(w)) return y >= SD_BTN_Y && y < SD_BTN_Y + SD_BTN_H && x >= w / 2 ? 'r' : 'b';
    return y >= DT_BTN_Y && y < DT_BTN_Y + DT_BTN_H && x >= 164 ? 'r' : 'b';
}

static void dt_tile(int x, int y, int w, const char *label, const char *value, uint16_t accent) {
    rrect(x, y, w, 48, 8, C_CROWBOX, 16);
    rrect_line(x, y, w, 48, 8, 1, RGB(46, 74, 128), 16);
    rrect(x + 4, y + 9, 4, 30, 2, accent, 16);
    text(&font_small, x + 15, y + 17, label, C_DIM);
    const lcd_font_t *vf = text_w(&font_med, value, 0) <= w - 20 ? &font_med : &font_mid;
    text(vf, x + 15, y + 41, value, C_WHITE);
}

// The ISS tracker's tiles: the downlink it listens on, and where it is in the pass, in place of BAND and MODE.
static const char *iss_freq(char *b, size_t n, const lcd_frame_t *f) {
    if (f->st.iss_state == LCD_ISS_NONE || !f->st.iss_khz) return "--";
    snprintf(b, n, "%lu.%03lu MHZ", (unsigned long)(f->st.iss_khz / 1000), (unsigned long)(f->st.iss_khz % 1000));
    return b;
}
static const char *iss_pass(const lcd_frame_t *f) {
    static const char *const P[] = { "WAITING", "ALERT", "TRACKING", "PROCESSING" };
    return f->st.iss_state == LCD_ISS_NONE ? "--" : P[f->st.iss_state & 3];
}

static void xl_detail(const lcd_frame_t *f) {
    const lcd_node_t *n = &f->edit;
    bool off = node_stale(n);
    uint16_t c = crow_color(n->type);
    char b[32], nm[16];
    upper(nm, sizeof(nm), n->name);
    murder_banner(f, c, nm, true);

    // What it's doing, and when it was last heard
    const char *what = off ? "DROPPED" : n->flags & LCD_NODE_UPDATING ? "UPDATING" : n->flags & LCD_NODE_USB ? "USB" :
                       n->flags & LCD_NODE_LINKED ? "PHONE LINKED" : n->flags & LCD_NODE_SCANNING ? "SCANNING" : "IDLE";
    uint16_t wc = off ? C_RED : n->flags & LCD_NODE_SCANNING ? C_GREEN : C_AMBER;
    rrect(8, 60, W - 16, 40, 10, wc, 2);
    rrect_line(8, 60, W - 16, 40, 10, 1, wc, 10);
    text_ex(&font_title, 20, 86, what, 1, wc, wc, SOLID, 16);
    if (n->age_s >= 60) snprintf(b, sizeof(b), "%um ago", (unsigned)(n->age_s / 60));
    else snprintf(b, sizeof(b), "%us ago", (unsigned)n->age_s);
    text_r(&font_small, W - 20, 86, b, C_DIM);

    // The count
    char a[12];
    const char *ua = count_short(a, sizeof(a), n->count);
    text(&font_small, 16, 124, crow_unit(n), c);
    const lcd_font_t *bf = count_w(&font_huge, a, ua) <= W - 32 ? &font_huge : &font_big;
    int bx = (W - count_w(bf, a, ua)) / 2;
    if (off) text(bf, bx, 196, a, C_DIM); else ap_count(bf, bx, 196, a, ua);

    // Who it is
    snprintf(b, sizeof(b), "%02X:%02X:%02X:%02X:%02X:%02X", n->mac[5], n->mac[4], n->mac[3], n->mac[2], n->mac[1], n->mac[0]);
    text(&font_small, 16, 226, b, C_DIM);
    text_r(&font_small, W - 16, 226, node_type_name(n), c);
    if (n->holder[0]) {
        snprintf(b, sizeof(b), "HELD BY %s", n->holder);
        text(&font_small, 16, 244, b, C_WHITE);
    }

    // Tiles
    int tw = (W - 22) / 2, x2 = 8 + tw + 6;
    snprintf(b, sizeof(b), "%d DBM", (int)n->rssi);
    dt_tile(8, 254, tw, "SIGNAL", b, n->rssi > -65 ? C_GREEN : n->rssi > -80 ? C_AMBER : C_RED);
    char fq[20];
    const bool iss = n->type == CROW_ISS;
    if (iss) dt_tile(x2, 254, tw, "FREQUENCY", iss_freq(fq, sizeof(fq), f), c);
    else dt_tile(x2, 254, tw, "BAND", crow_band(n), c);
    if (n->temp != -128) snprintf(b, sizeof(b), "%dF", (int)n->temp * 9 / 5 + 32); else snprintf(b, sizeof(b), "--");
    dt_tile(8, 308, tw, "TEMP", b, n->temp != -128 && n->temp > 60 ? C_RED : C_EDGE);
    if (n->batt != 0xFF) snprintf(b, sizeof(b), "%u%%", (unsigned)n->batt); else snprintf(b, sizeof(b), "--");
    dt_tile(x2, 308, tw, "BATTERY", b, n->batt == 0xFF ? C_EDGE : n->batt > 40 ? C_GREEN : n->batt > 15 ? C_AMBER : C_RED);
    static const char *const MODES[] = { "WI-FI", "BLUETOOTH", "CAPTURE", "RADAR" };
    if (iss) dt_tile(8, 362, tw, "PASS", iss_pass(f), f->st.iss_state == LCD_ISS_TRACKING ? C_GREEN : c);
    else dt_tile(8, 362, tw, "MODE", n->flags & LCD_NODE_SCANNING ? MODES[n->mode & 3] : "IDLE", c);
    dt_tile(x2, 362, tw, "ID", n->id, C_EDGE);

    // BACK, RENAME
    rrect(8, DT_BTN_Y, 148, DT_BTN_H, 10, C_CROWBOX, 16);
    rrect_line(8, DT_BTN_Y, 148, DT_BTN_H, 10, 1, C_DIM, 16);
    text(&font_term, 8 + (148 - text_w(&font_term, "BACK", 0)) / 2, DT_BTN_Y + 32, "BACK", C_DIM);
    rrect(164, DT_BTN_Y, 148, DT_BTN_H, 10, c, 3);
    rrect_line(164, DT_BTN_Y, 148, DT_BTN_H, 10, 1, c, 16);
    text(&font_term, 164 + (148 - text_w(&font_term, "RENAME", 0)) / 2, DT_BTN_Y + 32, "RENAME", c);
}

// ── The rename screen: the nickname in a 6-box field, the crow's MAC and type, a small keyboard, Save / Cancel ──
#define KB_Y0  190
#define KB_KH  42
#define KB_GAP 5
#define KB_KW  27
#define KB_KG  4
#define KB_X0  ((320 - (10 * KB_KW + 9 * KB_KG)) / 2)
#define BTN_Y  392
#define BTN_H  50
static const char *const KB_ROWS[4] = { "1234567890", "QWERTYUIOP", "ASDFGHJKL-", "ZXCVBNM_" };   // + DEL on row 4

// The same keyboard on 240x320 (CYD 2.8): smaller keys, Cancel / Save along the bottom.
#define SK_Y0  136
#define SK_KH  30
#define SK_GAP 4
#define SK_KW  20
#define SK_KG  3
#define SK_X0  ((240 - (10 * SK_KW + 9 * SK_KG)) / 2)
#define SBTN_Y 280
#define SBTN_H 34

typedef struct { int x0, y0, kw, kh, kg, gap, btn_y, btn_h, btn_w, btn_x2; } kb_geo_t;
static kb_geo_t kb_geo(int w) {
    if (LCD_HUB_SMALL(w)) return (kb_geo_t){ SK_X0, SK_Y0, SK_KW, SK_KH, SK_KG, SK_GAP, SBTN_Y, SBTN_H, 110, 124 };
    return (kb_geo_t){ KB_X0, KB_Y0, KB_KW, KB_KH, KB_KG, KB_GAP, BTN_Y, BTN_H, 148, 164 };
}

// Key i of row r: its box. The last row's DEL is two keys wide.
static void kb_key(const kb_geo_t *g, int r, int i, int *x, int *y, int *w) {
    *x = g->x0 + i * (g->kw + g->kg);
    *y = g->y0 + r * (g->kh + g->gap);
    *w = g->kw;
    if (r == 3 && i == 8) *w = 2 * g->kw + g->kg;
}

char lcd_rename_key(int x, int y, int w) {
    kb_geo_t g = kb_geo(w);
    const int bx1 = LCD_HUB_SMALL(w) ? 6 : 8;
    if (y >= g.btn_y && y < g.btn_y + g.btn_h) {
        if (x >= bx1 && x < bx1 + g.btn_w) return 0x1B;
        if (x >= g.btn_x2 && x < g.btn_x2 + g.btn_w) return '\r';
        return 0;
    }
    for (int r = 0; r < 4; r++)
        for (int i = 0; i < (r == 3 ? 9 : 10); i++) {
            int kx, ky, kw;
            kb_key(&g, r, i, &kx, &ky, &kw);
            if (x >= kx - g.kg / 2 && x < kx + kw + g.kg / 2 + 1 && y >= ky - g.gap / 2 && y < ky + g.kh + g.gap / 2)
                return r == 3 && i == 8 ? '\b' : KB_ROWS[r][i];
        }
    return 0;
}

static void xl_rename(const lcd_frame_t *f) {
    const lcd_node_t *n = &f->edit;
    uint16_t c = crow_color(n->type);
    murder_banner(f, c, "RENAME NODE", true);

    // The field: six boxes, the cursor's blinking
    int len = (int)strlen(f->edit_buf);
    const int bw = 40, bg = 6, bx0 = (W - (CROW_NICK * bw + (CROW_NICK - 1) * bg)) / 2, by = 66;
    bool blink = (f->now / 450) & 1;
    for (int i = 0; i < CROW_NICK; i++) {
        int x = bx0 + i * (bw + bg);
        rrect(x, by, bw, 54, 8, C_CROWBOX, 16);
        rrect_line(x, by, bw, 54, 8, i == len ? 2 : 1, i == len && blink ? c : mix(c, C_CROWBOX, 9, 16), 16);
        if (i < len) {
            char s[2] = { f->edit_buf[i], 0 };
            text(&font_med, x + (bw - text_w(&font_med, s, 0)) / 2, by + 40, s, C_WHITE);
        }
    }
    if (!len) {
        text(&font_small, (W - text_w(&font_small, "EMPTY = DEFAULT NAME", 0)) / 2, by + 70, "EMPTY = DEFAULT NAME", C_FAINT);
    }

    // Who it is
    char m[24];
    snprintf(m, sizeof(m), "%02X:%02X:%02X:%02X:%02X:%02X", n->mac[5], n->mac[4], n->mac[3], n->mac[2], n->mac[1], n->mac[0]);
    text(&font_title, (W - text_w(&font_title, m, 1)) / 2, 158, m, C_WHITE);
    text_ex(&font_title, (W - text_w(&font_title, node_type_name(n), 1)) / 2, 180, node_type_name(n), 1, c,
            c, SOLID, 16);

    // The keyboard
    const kb_geo_t g = kb_geo(W);
    for (int r = 0; r < 4; r++)
        for (int i = 0; i < (r == 3 ? 9 : 10); i++) {
            int kx, ky, kw;
            kb_key(&g, r, i, &kx, &ky, &kw);
            rrect(kx, ky, kw, KB_KH, 6, RGB(22, 40, 78), 16);
            rrect_line(kx, ky, kw, KB_KH, 6, 1, mix(c, C_CROWBOX, 8, 16), 16);
            char s[4] = { KB_ROWS[r][i], 0 };
            if (r == 3 && i == 8) strcpy(s, "DEL");
            const lcd_font_t *kf = r == 3 && i == 8 ? &font_title : &font_mid;
            text(kf, kx + (kw - text_w(kf, s, 0)) / 2, ky + KB_KH / 2 + kf->ascent / 2, s, C_WHITE);
        }

    // Cancel, Save
    rrect(8, BTN_Y, 148, BTN_H, 12, C_CROWBOX, 16);
    rrect_line(8, BTN_Y, 148, BTN_H, 12, 2, C_DIM, 16);
    text(&font_term, 8 + (148 - text_w(&font_term, "CANCEL", 0)) / 2, BTN_Y + 34, "CANCEL", C_DIM);
    rrect(164, BTN_Y, 148, BTN_H, 12, c, 5);
    rrect_line(164, BTN_Y, 148, BTN_H, 12, 2, c, 16);
    text(&font_term, 164 + (148 - text_w(&font_term, "SAVE", 0)) / 2, BTN_Y + 34, "SAVE", c);
    text(&font_small, (W - text_w(&font_small, "SAVED ON THE HUB, BY MAC", 0)) / 2, 466, "SAVED ON THE HUB, BY MAC", C_FAINT);
}

// ── The head's coverage page: every channel of both bands at once, lit when some board sweeps it ──
static void xl_cover_cell(int x, int y, int w, int h, const char *num, uint8_t n, bool cur) {
    if (n) {
        rrect(x, y, w, h, 5, C_CYAN, n > 1 ? 6 : 3);
        rrect_line(x, y, w, h, 5, 1, cur ? C_YEL : C_CYAN, cur ? 16 : 10);
        text(&font_small, x + (w - text_w(&font_small, num, 0)) / 2, y + h / 2 + 5, num, C_WHITE);
        if (n > 1) {
            char b[4];
            snprintf(b, sizeof(b), "%u", (unsigned)(n > 9 ? 9 : n));
            text(&font_small, x + w - 10, y + 12, b, C_CYAN);
        }
    } else {
        rrect(x, y, w, h, 5, C_BLOOD, 6);
        rrect_line(x, y, w, h, 5, 1, cur ? C_YEL : C_RED, cur ? 16 : 7);
        text(&font_small, x + (w - text_w(&font_small, num, 0)) / 2, y + h / 2 + 5, num, C_RED);
    }
}

static void xl_coverage(const lcd_frame_t *f) {
    static const char *const CH[LCD_COVER_N] = {
        "1", "2", "3", "4", "5", "6", "7", "8", "9", "10", "11", "12", "13", "14",
        "36", "40", "44", "48", "52", "56", "60", "64", "100", "104", "108", "112", "116", "120", "124", "128",
        "132", "136", "140", "144", "149", "153", "157", "161", "165", "169", "173", "177",
    };
    background();
    header(f);
    int c24 = 0, c5 = 0;
    for (int i = 0; i < 14; i++) c24 += f->st.cover[i] != 0;
    for (int i = 14; i < LCD_COVER_N; i++) c5 += f->st.cover[i] != 0;
    int missed = LCD_COVER_N - c24 - c5;
    char r[16];
    if (missed) snprintf(r, sizeof(r), "%d MISSED", missed);
    else snprintf(r, sizeof(r), "ALL ON");
    xl_title("COVERAGE", r, missed ? C_RED : C_GREEN);
    char s[44];
    snprintf(s, sizeof(s), "2.4 GHZ %d/14  |  5 GHZ %d/28", c24, c5);
    text(&font_small, 14, 96, s, C_DIM);

    // 2.4 GHz: 14 cells, seven a row.
    rrect(8, 106, W - 16, 106, 10, C_PANEL, 16);
    rrect_line(8, 106, W - 16, 106, 10, 1, C_EDGE, 16);
    text_ex(&font_small, 18, 122, "2.4 GHz", 1, C_DIM, C_DIM, SOLID, 16);
    for (int i = 0; i < 14; i++)
        xl_cover_cell(16 + (i % 7) * 42, 130 + (i / 7) * 38, 38, 32, CH[i], f->st.cover[i], i == f->cur);

    // 5 GHz: 28 cells, seven a row.
    rrect(8, 222, W - 16, 196, 10, C_PANEL, 16);
    rrect_line(8, 222, W - 16, 196, 10, 1, C_EDGE, 16);
    text_ex(&font_small, 18, 238, "5 GHz", 1, C_DIM, C_DIM, SOLID, 16);
    for (int i = 0; i < 28; i++)
        xl_cover_cell(16 + (i % 7) * 42, 246 + (i / 7) * 38, 38, 32, CH[14 + i], f->st.cover[14 + i], 14 + i == f->cur);

    text(&font_small, 14, 442, "LIT = A NODE SWEEPS IT  |  RED = MISSED", C_FAINT);
    text_r(&font_small, W - 10, 456, f->version, C_FAINT);
    xl_dots(f, 471);
}

// ── The ISS overhead (the tracker crow says tracking): a green radar with the station on it, the pass's numbers ──
// The station from the tracker's own splash art (iss_splash.svg), drawn in its coordinates: 300 wide, centered.
static int s_iss_cx, s_iss_cy, s_iss_k;   // center, and scale in 1/1000
static int ix(int v) { return s_iss_cx + v * s_iss_k / 1000; }
static int iy(int v) { return s_iss_cy + v * s_iss_k / 1000; }
static int is(int v) { int r = v * s_iss_k / 1000; return r < 1 ? 1 : r; }
static void iss_rect(int x, int y, int w, int h, uint16_t c) { fill(ix(x), iy(y), is(w), is(h), c); }
static void iss_panel(int x, int y, int w, int h) {   // a solar array: gold, darker cells across it
    vgrad(ix(x), iy(y), is(w), is(h), RGB(217, 178, 90), RGB(138, 100, 32));
    fill_a(ix(x), iy(y), is(w), 1, RGB(90, 66, 16), 12);
    fill_a(ix(x), iy(y) + is(h) - 1, is(w), 1, RGB(90, 66, 16), 12);
    for (int k = 1; k < 4; k++) fill_a(ix(x), iy(y) + is(h) * k / 4, is(w), 1, RGB(90, 66, 16), 9);
}
static void iss_draw(void) {
    static const int XS[8] = { -148, -126, -104, -82, 66, 88, 110, 132 };
    for (int i = 0; i < 8; i++) { iss_panel(XS[i], -78, 16, 72); iss_panel(XS[i], 6, 16, 72); }
    iss_rect(-150, -4, 300, 8, RGB(201, 211, 220));                       // the main truss
    for (int x = -150; x < 150; x += 20) fill_a(ix(x), iy(-4), 1, is(8), RGB(107, 122, 136), 12);
    iss_rect(-50, 8, 10, 34, RGB(238, 243, 247));                         // radiators
    iss_rect(40, 8, 10, 34, RGB(238, 243, 247));
    rrect(ix(-9), iy(-60), is(18), is(120), is(6), RGB(230, 235, 239), 16);   // the pressurised modules
    rrect(ix(-30), iy(-46), is(60), is(14), is(6), RGB(230, 235, 239), 16);
    rrect(ix(-26), iy(30), is(52), is(13), is(6), RGB(230, 235, 239), 16);
    rrect_line(ix(-9), iy(-60), is(18), is(120), is(6), 1, RGB(125, 138, 150), 16);
    iss_panel(-40, 56, 31, 10);                                           // the Russian segment's arrays
    iss_panel(9, 56, 31, 10);
}

static void iss_splash(const lcd_frame_t *f) {
    const uint16_t G = RGB(57, 255, 143), G2 = RGB(159, 255, 200);
    const bool sm = W < 300;
    vgrad(0, 0, W, H, RGB(6, 34, 26), RGB(0, 6, 4));
    const int cx = W / 2, cy = sm ? 124 : 196, R = sm ? 108 : 150;
    for (int k = 1; k <= 4; k++) circle(cx, cy, R * k / 4, 1, G, k == 4 ? 11 : 6);
    fill_a(cx - R, cy, 2 * R, 1, G, 5);
    fill_a(cx, cy - R, 1, 2 * R, G, 5);
    sweep(cx, cy, R, f->now);
    s_iss_cx = cx;
    s_iss_cy = cy + (int)((f->now / 700) % 3) - 1;   // a slow drift: it's moving
    s_iss_k = (W - 34) * 1000 / 300;
    iss_draw();
    if ((f->now / 500) & 1) circle(ix(150) + 2, iy(0), sm ? 2 : 3, 0, RGB(255, 60, 60), 16);   // its light, blinking

    const int ty = sm ? 254 : 388;
    int tw = text_w(&font_term, "ISS OVERHEAD", sm ? 1 : 3);
    for (int dx = -2; dx <= 2; dx += 2)
        for (int dy = -2; dy <= 2; dy += 2)
            if (dx || dy) text_ex(&font_term, (W - tw) / 2 + dx, ty + dy, "ISS OVERHEAD", sm ? 1 : 3, G, G, SOLID, 3);
    text_ex(&font_term, (W - tw) / 2, ty, "ISS OVERHEAD", sm ? 1 : 3, G, G, SOLID, 16);
    char a[24], b[20], c[20], line[64];
    snprintf(a, sizeof(a), "%lu.%03lu MHZ", (unsigned long)(f->st.iss_khz / 1000), (unsigned long)(f->st.iss_khz % 1000));
    snprintf(b, sizeof(b), "MAX EL %u", (unsigned)f->st.iss_el);
    snprintf(c, sizeof(c), "%u PACKETS", (unsigned)f->st.iss_pkts);
    if (sm) {
        snprintf(line, sizeof(line), "%s  |  %s", a, b);
        text(&font_small, (W - text_w(&font_small, line, 0)) / 2, ty + 22, line, G2);
        snprintf(line, sizeof(line), "%s  |  TAP FOR NODES", c);
        text(&font_small, (W - text_w(&font_small, line, 0)) / 2, ty + 40, line, RGB(90, 160, 120));
    } else {
        snprintf(line, sizeof(line), "%s  |  %s  |  %s", a, b, c);
        text(&font_small, (W - text_w(&font_small, line, 0)) / 2, ty + 28, line, G2);
        text(&font_small, (W - text_w(&font_small, "TAP TO SEE THE NODES", 0)) / 2, ty + 52, "TAP TO SEE THE NODES",
             RGB(90, 160, 120));
    }
    xl_dots(f, sm ? 312 : 471);
}

// ── The hub on 240x320 (CYD 2.8): the same pages as the 320x480 hubs, laid out for the smaller screen ──
// A slim banner in the crow's color: its name (or the screen's title) after a terminal prompt.
static void sm_banner(const lcd_frame_t *f, uint16_t c, const char *title) {
    background();
    rrect(4, 4, W - 8, 28, 8, c, 2);
    rrect_line(4, 4, W - 8, 28, 8, 1, c, 10);
    int pulse = (int)((f->now / 90) % 16);
    if (pulse > 8) pulse = 16 - pulse;
    circle(16, 18, 4, 0, c, 6 + pulse / 2);
    char t[24];
    snprintf(t, sizeof(t), "> %s", title);
    while (t[0] && text_w(&font_title, t, 1) > W - 60) t[strlen(t) - 1] = 0;
    text_ex(&font_title, 28, 25, t, 1, c, c, SOLID, 16);
    if ((f->now / 530) & 1) fill(28 + text_w(&font_title, t, 1) + 3, 11, 7, 15, c);   // the terminal's cursor
}

// One crow: name; count and what it counts; band; temperature and signal. Dropped crows dim, as on the big hubs.
static void sm_tile(int x, int y, int w, int h, const lcd_node_t *n) {
    bool off = node_stale(n);
    uint16_t tc = dimc(crow_color(n->type), off);
    rrect(x, y, w, h, 7, C_CROWBOX, 16);
    rrect_line(x, y, w, h, 7, 1, dimc(RGB(46, 74, 128), off), 16);
    rrect(x + 4, y + 7, 4, h - 14, 2, tc, 16);   // the type's accent bar
    const int lx = x + 13, rw = w - 19;

    char b[16];
    upper(b, sizeof(b), n->name);
    while (b[0] && text_w(&font_title, b, 0) > rw) b[strlen(b) - 1] = 0;
    text(&font_title, lx, y + 19, b, dimc(C_WHITE, off));

    char a[12];
    const char *ua = count_short(a, sizeof(a), n->count);
    static const lcd_font_t *const FS[] = { &font_num, &font_med, &font_mid };
    int k = 0;
    while (k < 2 && count_w(FS[k], a, ua) > rw) k++;
    if (off) text(FS[k], lx, y + 50, a, dimc(C_WHITE, true));
    else ap_count(FS[k], lx, y + 50, a, ua);

    text(&font_small, lx, y + 64, off ? "DROPPED" : crow_unit(n), off ? C_RED : tc);
    text_r(&font_small, x + w - 6, y + 64, crow_band(n), tc);
    if (n->temp != -128) snprintf(b, sizeof(b), "%dF", (int)n->temp * 9 / 5 + 32);
    else snprintf(b, sizeof(b), "--F");
    text(&font_small, lx, y + 78, b, dimc(n->temp != -128 && n->temp > 60 ? C_RED : C_WHITE, off));
    snprintf(b, sizeof(b), "%d", (int)n->rssi);
    uint16_t rc = n->rssi > -65 ? C_GREEN : n->rssi > -80 ? C_AMBER : C_RED;
    text_r(&font_small, x + w - 6, y + 78, b, dimc(rc, off));
}

static void node_tile(tile_fn draw, int x, int y, int w, int h, const lcd_node_t *n) { draw(x, y, w, h, n); }

static void sm_nodes(const lcd_frame_t *f) {
    background();
    // The gold "Murder Status" title bar (five taps on it roost the hub)
    rrect(4, 4, W - 8, 28, 8, C_GOLD, 3);
    rrect_line(4, 4, W - 8, 28, 8, 1, C_GOLD, 12);
    int tw = text_w(&font_title, "FLEET STATUS", 2);
    text_ex(&font_title, (W - tw) / 2, 25, "FLEET STATUS", 2, C_GOLD, C_GOLD, SOLID, 11);
    if (!f->st.n_nodes) {
        text(&font_title, (W - text_w(&font_title, "LISTENING FOR NODES", 0)) / 2, 160, "LISTENING FOR NODES", C_DIM);
        text(&font_small, (W - text_w(&font_small, "EVERY WDG NODE, AS HEARD", 0)) / 2, 182,
             "EVERY WDG NODE, AS HEARD", C_FAINT);
        text(&font_small, (W - text_w(&font_small, "AS IT IS HEARD", 0)) / 2, 198, "AS IT IS HEARD", C_FAINT);
    } else {
        int first = f->page * 6;
        for (int i = 0; i < 6 && first + i < f->st.n_nodes; i++)
            node_tile(sm_tile, SG_X0 + (i % 2) * (SG_W + SG_GAP), SG_Y0 + (i / 2) * (SG_H + SG_GAP), SG_W, SG_H,
                      &f->st.nodes[first + i]);
    }
    xl_dots(f, 312);
    hub_gps(f, 316);
    hub_saved(f, 316);
}

static void sm_dt_tile(int x, int y, int w, const char *label, const char *value, uint16_t accent) {
    rrect(x, y, w, 40, 7, C_CROWBOX, 16);
    rrect_line(x, y, w, 40, 7, 1, RGB(46, 74, 128), 16);
    rrect(x + 4, y + 7, 3, 26, 1, accent, 16);
    text(&font_small, x + 12, y + 15, label, C_DIM);
    const lcd_font_t *vf = text_w(&font_mid, value, 0) <= w - 16 ? &font_mid : &font_small;
    text(vf, x + 12, y + 36, value, C_WHITE);
}

static void sm_detail(const lcd_frame_t *f) {
    const lcd_node_t *n = &f->edit;
    bool off = node_stale(n);
    uint16_t c = crow_color(n->type);
    char b[32], nm[16];
    upper(nm, sizeof(nm), n->name);
    sm_banner(f, c, nm);

    const char *what = off ? "DROPPED" : n->flags & LCD_NODE_UPDATING ? "UPDATING" : n->flags & LCD_NODE_USB ? "USB" :
                       n->flags & LCD_NODE_LINKED ? "PHONE LINKED" : n->flags & LCD_NODE_SCANNING ? "SCANNING" : "IDLE";
    uint16_t wc = off ? C_RED : n->flags & LCD_NODE_SCANNING ? C_GREEN : C_AMBER;
    rrect(6, 38, W - 12, 26, 8, wc, 2);
    rrect_line(6, 38, W - 12, 26, 8, 1, wc, 10);
    text_ex(&font_title, 14, 57, what, 1, wc, wc, SOLID, 16);
    if (n->age_s >= 60) snprintf(b, sizeof(b), "%um ago", (unsigned)(n->age_s / 60));
    else snprintf(b, sizeof(b), "%us ago", (unsigned)n->age_s);
    text_r(&font_small, W - 14, 56, b, C_DIM);

    char a[12];
    const char *ua = count_short(a, sizeof(a), n->count);
    text(&font_small, 12, 82, crow_unit(n), c);
    const lcd_font_t *bf = count_w(&font_big, a, ua) <= W - 24 ? &font_big : &font_num;
    int bx = (W - count_w(bf, a, ua)) / 2;
    if (off) text(bf, bx, 124, a, C_DIM); else ap_count(bf, bx, 124, a, ua);

    snprintf(b, sizeof(b), "%02X:%02X:%02X:%02X:%02X:%02X", n->mac[5], n->mac[4], n->mac[3], n->mac[2], n->mac[1], n->mac[0]);
    text(&font_small, 8, 142, b, C_DIM);
    text_r(&font_small, W - 8, 142, n->type == CROW_DUAL ? "DUAL-BAND" : node_type_name(n), c);

    int tw = (W - 16) / 2, x2 = 6 + tw + 4;
    snprintf(b, sizeof(b), "%d DBM", (int)n->rssi);
    sm_dt_tile(6, 150, tw, "SIGNAL", b, n->rssi > -65 ? C_GREEN : n->rssi > -80 ? C_AMBER : C_RED);
    char fq[20];
    const bool iss = n->type == CROW_ISS;
    if (iss) sm_dt_tile(x2, 150, tw, "FREQUENCY", iss_freq(fq, sizeof(fq), f), c);
    else sm_dt_tile(x2, 150, tw, "BAND", crow_band(n), c);
    if (n->temp != -128) snprintf(b, sizeof(b), "%dF", (int)n->temp * 9 / 5 + 32); else snprintf(b, sizeof(b), "--");
    sm_dt_tile(6, 194, tw, "TEMP", b, n->temp != -128 && n->temp > 60 ? C_RED : C_EDGE);
    if (n->batt != 0xFF) snprintf(b, sizeof(b), "%u%%", (unsigned)n->batt); else snprintf(b, sizeof(b), "--");
    sm_dt_tile(x2, 194, tw, "BATTERY", b, n->batt == 0xFF ? C_EDGE : n->batt > 40 ? C_GREEN : n->batt > 15 ? C_AMBER : C_RED);
    static const char *const MODES[] = { "WI-FI", "BLUETOOTH", "CAPTURE", "RADAR" };
    if (iss) sm_dt_tile(6, 238, tw, "PASS", iss_pass(f), f->st.iss_state == LCD_ISS_TRACKING ? C_GREEN : c);
    else sm_dt_tile(6, 238, tw, "MODE", n->flags & LCD_NODE_SCANNING ? MODES[n->mode & 3] : "IDLE", c);
    sm_dt_tile(x2, 238, tw, "ID", n->id, C_EDGE);

    rrect(6, SD_BTN_Y, 110, SD_BTN_H, 9, C_CROWBOX, 16);
    rrect_line(6, SD_BTN_Y, 110, SD_BTN_H, 9, 1, C_DIM, 16);
    text(&font_title, 6 + (110 - text_w(&font_title, "BACK", 0)) / 2, SD_BTN_Y + 24, "BACK", C_DIM);
    rrect(124, SD_BTN_Y, 110, SD_BTN_H, 9, c, 3);
    rrect_line(124, SD_BTN_Y, 110, SD_BTN_H, 9, 1, c, 16);
    text(&font_title, 124 + (110 - text_w(&font_title, "RENAME", 0)) / 2, SD_BTN_Y + 24, "RENAME", c);
}

static void sm_rename(const lcd_frame_t *f) {
    const lcd_node_t *n = &f->edit;
    uint16_t c = crow_color(n->type);
    sm_banner(f, c, "RENAME NODE");

    int len = (int)strlen(f->edit_buf);
    const int bw = 30, bg = 5, bx0 = (W - (CROW_NICK * bw + (CROW_NICK - 1) * bg)) / 2, by = 38;
    bool blink = (f->now / 450) & 1;
    for (int i = 0; i < CROW_NICK; i++) {
        int x = bx0 + i * (bw + bg);
        rrect(x, by, bw, 38, 7, C_CROWBOX, 16);
        rrect_line(x, by, bw, 38, 7, i == len ? 2 : 1, i == len && blink ? c : mix(c, C_CROWBOX, 9, 16), 16);
        if (i < len) {
            char s[2] = { f->edit_buf[i], 0 };
            text(&font_mid, x + (bw - text_w(&font_mid, s, 0)) / 2, by + 29, s, C_WHITE);
        }
    }
    if (!len)
        text(&font_small, (W - text_w(&font_small, "EMPTY = DEFAULT NAME", 0)) / 2, 92, "EMPTY = DEFAULT NAME", C_FAINT);

    char m[24];
    snprintf(m, sizeof(m), "%02X:%02X:%02X:%02X:%02X:%02X", n->mac[5], n->mac[4], n->mac[3], n->mac[2], n->mac[1], n->mac[0]);
    text(&font_small, (W - text_w(&font_small, m, 1)) / 2, 110, m, C_WHITE);
    text_ex(&font_small, (W - text_w(&font_small, node_type_name(n), 1)) / 2, 126, node_type_name(n), 1, c,
            c, SOLID, 16);

    const kb_geo_t g = kb_geo(W);
    for (int r = 0; r < 4; r++)
        for (int i = 0; i < (r == 3 ? 9 : 10); i++) {
            int kx, ky, kw;
            kb_key(&g, r, i, &kx, &ky, &kw);
            rrect(kx, ky, kw, g.kh, 5, RGB(22, 40, 78), 16);
            rrect_line(kx, ky, kw, g.kh, 5, 1, mix(c, C_CROWBOX, 8, 16), 16);
            char s[4] = { KB_ROWS[r][i], 0 };
            if (r == 3 && i == 8) strcpy(s, "DEL");
            const lcd_font_t *kf = r == 3 && i == 8 ? &font_small : &font_title;
            text(kf, kx + (kw - text_w(kf, s, 0)) / 2, ky + g.kh / 2 + kf->ascent / 2, s, C_WHITE);
        }

    rrect(6, SBTN_Y, 110, SBTN_H, 9, C_CROWBOX, 16);
    rrect_line(6, SBTN_Y, 110, SBTN_H, 9, 2, C_DIM, 16);
    text(&font_title, 6 + (110 - text_w(&font_title, "CANCEL", 0)) / 2, SBTN_Y + 24, "CANCEL", C_DIM);
    rrect(124, SBTN_Y, 110, SBTN_H, 9, c, 5);
    rrect_line(124, SBTN_Y, 110, SBTN_H, 9, 2, c, 16);
    text(&font_title, 124 + (110 - text_w(&font_title, "SAVE", 0)) / 2, SBTN_Y + 24, "SAVE", c);
}

static void sm_coverage(const lcd_frame_t *f) {
    static const char *const CH[LCD_COVER_N] = {
        "1", "2", "3", "4", "5", "6", "7", "8", "9", "10", "11", "12", "13", "14",
        "36", "40", "44", "48", "52", "56", "60", "64", "100", "104", "108", "112", "116", "120", "124", "128",
        "132", "136", "140", "144", "149", "153", "157", "161", "165", "169", "173", "177",
    };
    background();
    header(f);
    int c24 = 0, c5 = 0;
    for (int i = 0; i < 14; i++) c24 += f->st.cover[i] != 0;
    for (int i = 14; i < LCD_COVER_N; i++) c5 += f->st.cover[i] != 0;
    int missed = LCD_COVER_N - c24 - c5;
    char r[16];
    if (missed) snprintf(r, sizeof(r), "%d MISSED", missed);
    else snprintf(r, sizeof(r), "ALL ON");
    reg_title("COVERAGE", r, missed ? C_RED : C_GREEN);

    char s[24];
    rrect(6, 70, W - 12, 84, 8, C_PANEL, 16);
    rrect_line(6, 70, W - 12, 84, 8, 1, C_EDGE, 16);
    snprintf(s, sizeof(s), "2.4 GHz  %d/14", c24);
    text_ex(&font_small, 12, 84, s, 1, C_DIM, C_DIM, SOLID, 16);
    for (int i = 0; i < 14; i++)
        xl_cover_cell(10 + (i % 7) * 32, 92 + (i / 7) * 28, 30, 25, CH[i], f->st.cover[i], i == f->cur);

    rrect(6, 160, W - 12, 140, 8, C_PANEL, 16);
    rrect_line(6, 160, W - 12, 140, 8, 1, C_EDGE, 16);
    snprintf(s, sizeof(s), "5 GHz  %d/28", c5);
    text_ex(&font_small, 12, 174, s, 1, C_DIM, C_DIM, SOLID, 16);
    for (int i = 0; i < 28; i++)
        xl_cover_cell(10 + (i % 7) * 32, 182 + (i / 7) * 28, 30, 25, CH[14 + i], f->st.cover[14 + i], 14 + i == f->cur);
    xl_dots(f, 312);
}

static void sm_info(const lcd_frame_t *f) {
    background();
    header(f);
    reg_title("BOARD", NULL, 0);
    const lcd_status_t *st = &f->st;
    char b[40];
    text(text_w(&font_mid, f->board, 0) <= W - 20 ? &font_mid : &font_small, 10, 88, f->board, C_WHITE);
    int y = 108;
    reg_row(y, "FIRMWARE", f->version, C_CYAN); y += 22;
    uint32_t up = (f->now - f->t0) / 1000;
    snprintf(b, sizeof(b), "%luh %02lum", (unsigned long)(up / 3600), (unsigned long)((up / 60) % 60));
    reg_row(y, "UPTIME", b, C_WHITE); y += 22;
    snprintf(b, sizeof(b), "%u", (unsigned)st->n_nodes);
    reg_row(y, "NODES HEARD", b, C_GOLD); y += 22;
    if (st->dash_ssid[0]) {
        reg_row(y, "DASH WI-FI", st->dash_ssid, C_WHITE); y += 22;
        reg_row(y, "DASH PASS", st->dash_pass, C_GOLD); y += 22;
    }
    {
        uint16_t gc = gps_text(b, sizeof(b), st);
        reg_row(lcd_info_gps_y(W), "GPS (TAP)", b, gc);
    }
    reg_row(lcd_info_rot_y(W), "SCREEN (TAP)", f->rot180 ? "FLIPPED" : "UPRIGHT", C_CYAN);
    reg_row(lcd_info_inv_y(W), "COLORS (TAP)", f->invert ? "INVERTED" : "NORMAL", C_CYAN);
    if (st->batt_pct >= 0) {   // no battery on a USB-powered CYD: no row for one
        batt_text(b, sizeof(b), st);
        reg_row(lcd_info_inv_y(W) + 22, "BATTERY", b, st->batt_pct > 40 ? C_GREEN : st->batt_pct > 15 ? C_AMBER : C_RED);
    }
    if (f->touch && st->batt_pct < 0) {   // the theme hint's line holds the battery row when there is one
        char t[32];
        snprintf(t, sizeof(t), "TAP FOR COLOR  |  %s", lcd_theme_name(f->theme));
        for (char *p = t; *p; p++) if (*p >= 'a' && *p <= 'z') *p = (char)(*p - 32);
        text_ex(&font_small, (W - text_w(&font_small, t, 1)) / 2, 296, t, 1, C_CYAN, C_MAG, HORIZ, 16);
    }
    xl_dots(f, 312);
}

#if HAVE_HUB
// ── The crow Scope: a radar sweep centered on the crow; as the beam crosses the outline of his back it lights up and
// throws an echo ring. Drawn per pixel over background(). Angles in 1/256 turns, intensities 0-255. ──
static uint8_t s_trail[256], s_rimfall[256], s_bnc[256];
static bool s_crow_tabs;
static void crow_tabs(void) {
    if (s_crow_tabs) return;
    for (int d = 0; d < 256; d++) {
        s_trail[d] = (uint8_t)(255.0f * expf(-d / 22.4f));     // the beam's afterglow (0.55 rad)
        s_rimfall[d] = (uint8_t)(255.0f * expf(-d / 18.3f));   // the back outline's flash (0.45 rad)
        s_bnc[d] = (uint8_t)(255.0f * expf(-d / 20.4f));       // the echo off his back (0.5 rad)
    }
    s_crow_tabs = true;
}

static inline uint16_t add565(uint16_t p, uint16_t c, int i) {   // p + c * i/255, saturating
    if (i <= 0) return p;
    if (i > 255) i = 255;
    int r = (p >> 11) + (((c >> 11) * i) >> 8), g = ((p >> 5) & 63) + ((((c >> 5) & 63) * i) >> 8),
        b = (p & 31) + (((c & 31) * i) >> 8);
    if (r > 31) r = 31;
    if (g > 63) g = 63;
    if (b > 31) b = 31;
    return (uint16_t)((r << 11) | (g << 5) | b);
}

static inline uint16_t over565(uint16_t p, uint16_t c, int a) {   // c over p, a 0-255
    if (a <= 0) return p;
    if (a >= 255) return c;
    int r = ((c >> 11) * a + (p >> 11) * (255 - a)) / 255, g = (((c >> 5) & 63) * a + ((p >> 5) & 63) * (255 - a)) / 255,
        b = ((c & 31) * a + (p & 31) * (255 - a)) / 255;
    return (uint16_t)((r << 11) | (g << 5) | b);
}

// iatan2 at 4096 steps a turn: the beam's edge stays smooth out at the screen's corners (256 steps is ~6 px there).
static inline int iatan2_4k(int dy, int dx) {
    int ax = dx < 0 ? -dx : dx, ay = dy < 0 ? -dy : dy;
    if (!ax && !ay) return 0;
    int mx = ax > ay ? ax : ay, mn = ax > ay ? ay : ax;
    int z = mn * 4096 / mx;
    int a = (512 * z + 176 * (z * (4096 - z) / 4096)) / 4096;   // atan(z), 0-512
    if (ay > ax) a = 1024 - a;
    if (dx < 0) a = 2048 - a;
    if (dy < 0) a = 4096 - a;
    return a & 4095;
}

// Table lookup between entries: d in 1/4096 turns over a 1/256-turn table.
static inline int lerp_tab(const uint8_t *tab, int d) {
    int k = d >> 4;
    if (k >= 255) return tab[255];
    return tab[k] + (((tab[k + 1] - tab[k]) * (d & 15)) >> 4);
}

// Behind the grid the crow is a dark-grey ghost with a lighter edge, so he reads against the navy; the red eye
// and its glow stay red. Full scene (the splash) draws him as he is.
static inline uint16_t crow_ghost(uint16_t c) {
    int r = (c >> 11) << 3, g = ((c >> 5) & 63) << 2, b = (c & 31) << 3;
    if (r > 90 && r > 2 * g) return c;                          // eye, eye glow
    if (r > g && 2 * g > 3 * b && r > 60) return c;              // the brass beak
    if (b > r + 8 && g > r) { r = 84; g = 94; b = 108; }          // the faint edge: lighter, cool grey
    else { int l = (r + g + b) / 3; r = g = 30 + l; b = 34 + l; }   // feathers: dark grey, shading kept
    if (b > 255) b = 255;
    return (uint16_t)(((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3));
}

// Bearings 0-4095 as unit vectors x 1024 (cos, sin), for the wedge test below.
static int16_t s_cs[256][2];
static void cs_tab(void) {
    if (s_cs[0][0]) return;
    for (int k = 0; k < 256; k++) {
        float a = k * 6.2831853f / 256;
        s_cs[k][0] = (int16_t)lroundf(cosf(a) * 1024);
        s_cs[k][1] = (int16_t)lroundf(sinf(a) * 1024);
    }
}
// Behind the beam, past this (1/256 turns), the afterglow, the echo and the outline's flash have all faded to nothing:
// those pixels only need the still parts, not their bearing.
#define WEDGE 106

// `t` ms into the sweep, one turn every `period` ms; `lvl` 0-256 dims the whole scene (256 = full).
// `sx, sy`: where the radar is centered (-1: on the crow, or mid-screen without him).
static void crow_scene_at(uint32_t t, uint32_t period, int lvl, int sx, int sy, uint16_t ac) {
#ifdef ESP_PLATFORM
    const int64_t prof0 = esp_timer_get_time();
#endif
    static const uint8_t RING[8] = { 255, 210, 140, 80, 40, 18, 8, 0 };   // an echo ring's cross-section, by px
    crow_tabs();
    cs_tab();
    background();
    int a4 = (int)((uint64_t)(t % period) * 4096 / period);   // one time per frame: every strip agrees
#if HAVE_CROW
    const bool art = W == 320 && H == 480;   // the art is drawn for 320x480; a 240x320 hub gets the radar alone
    const int side0 = art ? CROW_X + CROW_W * 30 / 100 : W;
#else
    const bool art = false;
    const int side0 = W;
#endif
    const int scx = sx >= 0 ? sx : art ? CROW_SCX : W / 2, scy = sy >= 0 ? sy : art ? CROW_SCY : H / 2;
    // The wedge that moves: from WEDGE+2 behind the beam to 2 ahead of it (a little slack each side), under half a turn,
    // so "inside" is two cross products: left of the trailing edge and right of the leading one.
    const int *lead = (const int[2]){ s_cs[((a4 >> 4) + 2) & 255][0], s_cs[((a4 >> 4) + 2) & 255][1] };
    const int *trail = (const int[2]){ s_cs[((a4 >> 4) - WEDGE - 2) & 255][0], s_cs[((a4 >> 4) - WEDGE - 2) & 255][1] };
    // The range rings by squared distance, as floor(sqrt(d2)) - R would give: 0 on [R, R+1), +-1 on [R-1, R) and [R+1, R+2).
    int rin[5][4];
    for (int n = 0; n < 5; n++) {
        int R = 60 + 50 * n;
        rin[n][0] = (R - 1) * (R - 1);
        rin[n][1] = R * R;
        rin[n][2] = (R + 1) * (R + 1);
        rin[n][3] = (R + 2) * (R + 2);
    }
    for (int y = s_y0; y < s_y0 + SH && y < H; y++) {
        uint16_t *row = &s_px[(y - s_y0) * W];
        int dy = y - scy;
#if HAVE_CROW
        int cy = y - CROW_Y;
#endif
        for (int x = 0; x < W; x++) {
            uint16_t p = sw(row[x]);
            int dx = x - scx, d2 = dx * dx + dy * dy;
#if HAVE_CROW
            int cx = x - CROW_X;
            int al = (art && cx >= 0 && cx < CROW_W && cy >= 0 && cy < CROW_H) ? crow_alpha[cy * CROW_W + cx] : 0;
#else
            const int al = 0;
#endif
            int dist = 255, delta = 255, i = 0;
            if (d2 < 280 * 280) {
                if (d2 >= rin[0][0] && d2 < rin[4][3])
                    for (int n = 0; n < 5; n++) {        // range rings
                        if (d2 < rin[n][0]) break;
                        if (d2 < rin[n][3]) { i += d2 >= rin[n][1] && d2 < rin[n][2] ? 50 : 14; break; }
                    }
                if (dx == 0 || dy == 0) i += 20;        // crosshair
                if (trail[0] * dy - trail[1] * dx >= 0 && dx * lead[1] - dy * lead[0] >= 0) {   // in the moving wedge
#if HAVE_CROW
                    if (art) dist = crow_dist[y * W + x];
#endif
                    int d4 = (a4 - iatan2_4k(dy, dx)) & 4095;
                    delta = d4 >> 4;
                    if (d4 < 40) i += 110 * (40 - d4) / 40; // the beam's leading edge, soft
                    if (al < 110) {
                        i += lerp_tab(s_trail, d4) * 46 >> 8;   // its afterglow
                        int side = (x - side0) * 256 / 60;
                        if (art && side > 0) {                      // the bounce: an echo ring leaving his back
                            if (side > 256) side = 256;
                            int center = 6 + 30 * (delta > 49 ? 49 : delta) / 49, e = dist - center;
                            if (e < 0) e = -e;
                            if (e < 8) i += RING[e] * s_bnc[delta] / 255 * side * 150 >> 16;
                        }
                    }
                }
            }
            p = add565(p, ac, i * lvl >> 8);
#if HAVE_CROW
            if (al) {
                uint16_t cc = crow_rgb[cy * CROW_W + cx];
                int ca = al;
                if (lvl < 256) { cc = crow_ghost(cc); ca = al * 85 >> 8; }   // behind the grid: a grey ghost, plain but behind the tiles
                p = over565(p, cc, ca);
            }
#endif
            if (dist <= 3 && delta < 255) p = add565(p, ac, (3 - dist) * s_rimfall[delta] * 80 / 255 * lvl >> 8);
            row[x] = sw(p);
        }
    }
#ifdef ESP_PLATFORM
    s_scene_us += (uint32_t)(esp_timer_get_time() - prof0);
#endif
}
#endif

#if HAVE_HUB
static void crow_scene(uint32_t t, uint32_t period, int lvl) { crow_scene_at(t, period, lvl, -1, -1, C_CYAN); }

// ── The MurderNet screensaver (the hub, 1 min untouched): the crow Scope's radar spreading from the crow's eye, behind
// him, a red glow breathing in the socket, the name under him. 320x480 draws the art as on the splash; 240x320 scales it.
#define SAVER_EYE_X 165   // the eye socket's centre in the art's own pixels
#define SAVER_EYE_Y 100
static void murdernet_saver(const lcd_frame_t *f) {
    const bool big = W == 320 && H == 480;
    int ex = W / 2, ey = H / 2 - 20, er = W / 14;
#if HAVE_CROW
    const int k = 230;   // 240x320: the art at 0.9 (8.8 fixed point)
    const int dw = CROW_W * k >> 8, dh = CROW_H * k >> 8, ox = (W - dw) / 2, oy = (H - dh) / 2 - 20;
    if (big) { ex = CROW_X + SAVER_EYE_X; ey = CROW_Y + SAVER_EYE_Y; er = 20; }
    else { ex = ox + (SAVER_EYE_X * k >> 8); ey = oy + (SAVER_EYE_Y * k >> 8); er = 18; }
#endif
    crow_scene_at(f->now, 10000, 256, ex, ey, C_RED);   // red whatever the theme; on 320x480 the crow comes with it, over the radar
#if HAVE_CROW
    if (!big) {   // the radar alone came at this size: lay the crow over it, scaled
        for (int y = s_y0 > oy ? s_y0 : oy; y < s_y0 + SH && y < oy + dh && y < H; y++) {
            int ay = (y - oy) * 256 / k;
            if (ay >= CROW_H) break;
            uint16_t *row = &s_px[(y - s_y0) * W];
            for (int x = ox > 0 ? ox : 0; x < ox + dw && x < W; x++) {
                int ax = (x - ox) * 256 / k;
                if (ax >= CROW_W) break;
                int al = crow_alpha[ay * CROW_W + ax];
                if (al) row[x] = sw(over565(sw(row[x]), crow_rgb[ay * CROW_W + ax], al));
            }
        }
    }
#endif
    // The eye: red glow breathing (2.5 s), a hot centre.
    int ph = (int)(f->now % 2500u), tri = ph < 1250 ? ph * 16 / 1250 : (2500 - ph) * 16 / 1250;   // 0..16..0
    circle(ex, ey, er, 0, C_RED, 2 + tri / 4);
    circle(ex, ey, er * 6 / 10, 0, C_RED, 5 + tri / 2);
    circle(ex, ey, er * 3 / 10, 0, RGB(255, 120, 110), 10 + tri / 3);
    circle(ex, ey, er / 8 + 1, 0, C_WHITE, 16);
    const lcd_font_t *lf = &font_term;
    const int sp = big ? 4 : 1, base = big ? H - 54 : H - 22;
    int hw = text_w(lf, "MURDERNET", sp);
    glow(lf, (W - hw) / 2, base, "MURDERNET", C_RED, 2);
    text_ex(lf, (W - hw) / 2, base, "MURDERNET", sp, C_GOLD, C_GOLD, SOLID, 16);
}
#else
static void murdernet_saver(const lcd_frame_t *f) { (void)f; }
#endif

static void xl_splash(const lcd_frame_t *f) {
#if HAVE_HUB
    if (f->st.head) {   // the hub: the crow Scope (or a plain radar), then the name under it
        crow_scene(f->now - f->t0, 3000, 256);
        const lcd_font_t *lf = &font_term;   // font_logo has capitals A-W only
        const int sp = W < 300 ? 1 : 4;
        int hw = text_w(lf, "MURDERNET", sp);
        glow(lf, (W - hw) / 2, H - 54, "MURDERNET", C_TEAL, 2);
        text_ex(lf, (W - hw) / 2, H - 54, "MURDERNET", sp, C_GOLD, C_GOLD, SOLID, 16);
        text(&font_small, (W - text_w(&font_small, f->board, 0)) / 2, H - 30, f->board, C_DIM);
        text(&font_small, (W - text_w(&font_small, f->version, 0)) / 2, H - 10, f->version, C_FAINT);
        return;
    }
#endif
    background();
    const int cx = W / 2, cy = 176, R = 132;
    for (int r = 44; r <= R; r += 44) circle(cx, cy, r, 1, C_TEAL, 12);
    fill_a(cx - R - 4, cy, 2 * R + 8, 1, C_TEAL, 8);
    fill_a(cx, cy - R - 4, 1, 2 * R + 8, C_TEAL, 8);
    sweep(cx, cy, R, f->now - f->t0);
    circle(cx, cy, 5, 0, C_WHITE, 16);
    int hw = text_w(&font_logo, "WARDRIVE", 2);
    glow(&font_logo, (W - hw) / 2, 368, "WARDRIVE", C_TEAL, 2);
    text_ex(&font_logo, (W - hw) / 2, 368, "WARDRIVE", 2, C_CYAN, C_MAG, HORIZ, 16);
    esp_pill((W - text_w(&font_title, "ESP", 0) - 10) / 2, 378);
    char a[48], *b2 = NULL;
    snprintf(a, sizeof(a), "%s", f->board);
    if (text_w(&font_small, a, 0) > W - 24 && (b2 = strchr(a, ' '))) *b2++ = 0;
    text(&font_small, (W - text_w(&font_small, a, 0)) / 2, b2 ? 428 : 440, a, C_DIM);
    if (b2) text(&font_small, (W - text_w(&font_small, b2, 0)) / 2, 446, b2, C_DIM);
    text(&font_small, (W - text_w(&font_small, f->version, 0)) / 2, 466, f->version, C_FAINT);
}

// Five taps on the title bar roost the hub: each tap counts down, over whatever page shows.
static void roost_countdown(const lcd_frame_t *f) {
    const int x = W < 300 ? 20 : 50, y = W < 300 ? 75 : 150, w = W - 2 * x, h = 170;
    rrect(x, y, w, h, 18, RGB(6, 10, 20), 15);
    rrect_line(x, y, w, h, 18, 2, C_GOLD, 16);
    text_ex(&font_head, x + (w - text_w(&font_head, "ROOST IN", 2)) / 2, y + 40, "ROOST IN", 2, C_GOLD, C_GOLD, SOLID, 16);
    char b[12];
    snprintf(b, sizeof(b), "%d", 5 - f->roost_tap);
    glow(&font_huge, x + (w - text_w(&font_huge, b, 0)) / 2, y + 120, b, C_GOLD, 3);
    text(&font_huge, x + (w - text_w(&font_huge, b, 0)) / 2, y + 120, b, C_WHITE);
    text(&font_small, x + (w - text_w(&font_small, "KEEP TAPPING THE TITLE", 0)) / 2, y + 152, "KEEP TAPPING THE TITLE", C_DIM);
}

// ── public ──
const char *lcd_theme_name(int t) { return t >= 0 && t < LCD_THEMES ? THEMES[t].name : "?"; }

int lcd_act_index(uint8_t ch) {
    if (ch >= 1 && ch <= 14) return ch - 1;
    if (ch >= 36 && ch <= 64) return 14 + (ch - 36) / 4;            // 36..64: 8
    if (ch >= 100 && ch <= 144) return 22 + (ch - 100) / 4;         // 100..144: 12
    if (ch >= 149 && ch <= 177) return 34 + (ch - 149) / 4;         // 149..177: 8
    return -1;
}

// ── Roost: a bird's nest with a battery in it, "ROOSTING / BATTERY CHARGING", 3 s before the head sleeps ──
#if HAVE_HUB
static uint32_t s_nest_rng;
static int nest_rand(int n) { s_nest_rng = s_nest_rng * 1103515245u + 12345u; return (int)((s_nest_rng >> 16) % (uint32_t)n); }

static void xl_roost(const lcd_frame_t *f) {
    background();
    static const uint16_t TW[5] = { RGB(92, 60, 30), RGB(122, 82, 42), RGB(150, 106, 58), RGB(70, 46, 24), RGB(182, 140, 84) };
    const bool sm = W < 300;
    const int cx = W / 2, rim = sm ? 130 : 232, RX = sm ? 92 : 120, RY = sm ? 38 : 52;
    s_nest_rng = 0xC0FFEE;   // the same twigs in every strip and every frame

    // the back rim, behind the battery
    for (int k = 0; k < 34; k++) {
        float t = 3.1416f + 3.1416f * (k + nest_rand(100) / 100.0f) / 34.0f, t2 = t + 0.30f;
        int x0 = cx + (int)(RX * cosf(t)), y0 = rim + (int)(16 * sinf(t)) + nest_rand(5) - 2;
        int x1 = cx + (int)(RX * cosf(t2)), y1 = rim + (int)(16 * sinf(t2)) + nest_rand(5) - 2;
        seg(x0, y0, x1, y1, 2, TW[nest_rand(4)], 16);
    }

    // the battery, sunk into the nest, filling up (an empty nest when the board has none)
    const bool has_batt = f->st.batt_pct >= 0;
    const int bw = 96, bh = 66, bx = (W - bw - 8) / 2, by = rim - 62;
    if (has_batt) {
    rrect(bx, by, bw, bh, 10, RGB(20, 28, 36), 16);
    rrect_line(bx, by, bw, bh, 10, 4, RGB(210, 220, 228), 16);
    rrect(bx + bw, by + 20, 10, 26, 3, RGB(210, 220, 228), 16);
    int lit = (int)((f->now / 450) % 5);
    for (int i = 0; i < 4; i++) {
        int sx = bx + 10 + i * 20;
        if (i < lit) { rrect(sx, by + 10, 16, bh - 20, 3, C_GREEN, 16); rrect(sx - 2, by + 8, 20, bh - 16, 4, C_GREEN, 3); }
        else rrect(sx, by + 10, 16, bh - 20, 3, C_GREEN, 3);
    }
    }

    // the bowl, in front: a dark fill, then twigs woven across it, then the lip
    for (int y = rim; y <= rim + RY; y++) {
        float v = (float)(y - rim) / RY;
        int hw = (int)(RX * sqrtf(1.0f - v * v));
        if (y >= s_y0 && y < s_y0 + SH) fill(cx - hw, y, 2 * hw, 1, RGB(52, 34, 18));
    }
    for (int k = 0; k < 90; k++) {
        float v = nest_rand(95) / 100.0f;
        int y0 = rim + (int)(v * RY);
        int hw = (int)(RX * sqrtf(1.0f - v * v)) - 4;
        if (hw < 8) continue;
        int x0 = cx - hw + nest_rand(2 * hw);
        int len = 16 + nest_rand(26), dir = nest_rand(2) ? 1 : -1;
        int x1 = x0 + dir * len, y1 = y0 + nest_rand(11) - 5;
        float v1 = (float)(y1 - rim) / RY;
        int hw1 = v1 >= 1.0f ? 0 : (int)(RX * sqrtf(1.0f - (v1 < 0 ? 0 : v1 * v1)));
        if (x1 < cx - hw1) x1 = cx - hw1;
        if (x1 > cx + hw1) x1 = cx + hw1;
        int c = nest_rand(10);
        seg(x0, y0, x1, y1, c < 7 ? 2 : 1, TW[c < 7 ? nest_rand(4) : 4], 16);
    }
    for (int k = 0; k < 30; k++) {   // the lip
        float t = 3.1416f * (k + nest_rand(100) / 100.0f) / 30.0f, t2 = t + 0.34f;
        int x0 = cx + (int)(RX * cosf(t)), y0 = rim + (int)(10 * sinf(t)) + nest_rand(4) - 2;
        int x1 = cx + (int)(RX * cosf(t2)), y1 = rim + (int)(10 * sinf(t2)) + nest_rand(4) - 2;
        seg(x0, y0, x1, y1, 3, TW[nest_rand(5)], 16);
    }
    for (int k = 0; k < 8; k++) {   // a few strays poking out
        int side = nest_rand(2) ? 1 : -1, y0 = rim + 4 + nest_rand(30);
        int x0 = cx + side * (RX - 20 - nest_rand(20));
        seg(x0, y0, x0 + side * (24 + nest_rand(18)), y0 - 6 - nest_rand(14), 1, TW[nest_rand(5)], 16);
    }

    const int ty = sm ? H - 66 : 340;
    int tw = text_w(&font_head, "ROOSTING", 4);
    glow(&font_head, (W - tw) / 2, ty, "ROOSTING", C_TEAL, 2);
    text_ex(&font_head, (W - tw) / 2, ty, "ROOSTING", 4, C_CYAN, C_MAG, HORIZ, 16);
    const char *sub = has_batt ? "BATTERY CHARGING" : "RESTING";
    tw = text_w(&font_title, sub, sm ? 0 : 2);
    text_ex(&font_title, (W - tw) / 2, ty + (sm ? 26 : 32), sub, sm ? 0 : 2, C_GREEN, C_GREEN, SOLID, 16);
    tw = text_w(&font_small, "PRESS BOOT TO WAKE", 1);
    text_ex(&font_small, (W - tw) / 2, ty + (sm ? 48 : 60), "PRESS BOOT TO WAKE", 1, C_DIM, C_DIM, SOLID, 16);
}
#else
static void xl_roost(const lcd_frame_t *f) { (void)f; background(); }
#endif

void lcd_draw_strip(uint16_t *strip, int y0, const lcd_frame_t *f) {
    s_px = strip;
    s_y0 = y0;
    s_th = &THEMES[f->theme < LCD_THEMES ? f->theme : 0];
    s_w = f->w;
    s_h = f->h;
    bool mini = s_h < 200, slim = !mini && s_w < 200, xl = s_w >= 300;
    bool hub_sm = f->st.head && !mini && !slim && !xl;   // a 240x320 hub (CYD 2.8)
    if (f->roost && (xl || hub_sm)) xl_roost(f);
    else if (f->st.ota) mini ? mini_update(f) : slim ? slim_update(f) : update_scene(f);
    else if (f->alerting && is_toy(f->alert)) toy_alert(f);
    else if (f->alerting) mini ? mini_alert(f) : alert(f);
    else if (f->st.sd_sent && !slim && !xl) mini ? mini_sd_sent(f) : sd_sent_scene(f);   // the Waveshares keep no runs
    else if (f->st.sd_send && !slim && !xl) mini ? mini_sd_send(f) : sd_send_scene(f);
    else if (f->now - f->t0 < (f->st.head ? 5000u : 2200u)) mini ? mini_splash(f) : slim ? slim_splash(f) : xl || hub_sm ? xl_splash(f) : splash(f);
    else if (f->saver && (xl || hub_sm)) murdernet_saver(f);   // the hub, 1 min untouched
    else if (hub_sm) {   // the 240x320 hub: the same pages, its own layout
        int cp = lcd_murder_pages(f->st.n_nodes, W);
        if (f->zoom >= 0) f->renaming ? sm_rename(f) : sm_detail(f);
        else if (f->page < cp) f->iss ? iss_splash(f) : sm_nodes(f);
        else if (f->page == cp) sm_coverage(f);
        else sm_info(f);
        if (f->roost_tap && f->zoom < 0) roost_countdown(f);
    }
    else if (xl && f->st.head) {   // the hub: the crow pages, then coverage, then the board
        int cp = lcd_murder_pages(f->st.n_nodes, W);
        if (f->zoom >= 0) f->renaming ? xl_rename(f) : xl_detail(f);
        else if (f->page < cp) f->iss ? iss_splash(f) : xl_nodes(f);
        else if (f->page == cp) xl_coverage(f);
        else xl_info(f);
        if (f->roost_tap && f->zoom < 0) roost_countdown(f);
    }
    else if (xl) f->page == 1 ? xl_channels(f) : f->page == 2 ? xl_info(f) : xl_dashboard(f);
    else if (slim) f->page == 1 ? slim_channels(f) : f->page == 2 ? slim_info(f) : slim_dashboard(f);
    else if (!mini && f->touch) f->page == 1 ? reg_channels(f) : f->page == 2 ? reg_info(f) : dashboard(f);
    else mini ? mini_dashboard(f) : dashboard(f);
}
