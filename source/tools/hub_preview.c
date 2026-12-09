// Renders the Murder hub's screens (320x480) on a PC with the firmware's own drawing code, as PPM images, filled with
// made-up crows of every type, so the hub's layout can be checked without flashing.
//   zig cc -O2 -DCONFIG_IDF_TARGET_ESP32S3 -I main tools/hub_preview.c main/lcd_draw.c -o hub_preview && ./hub_preview <dir>
// SPDX-License-Identifier: MIT

#include <stdio.h>
#include <string.h>
#include "lcd_draw.h"

static void save(const char *dir, const char *name, const lcd_frame_t *f) {
    static uint16_t strip[LCD_W * LCD_SH];
    char path[512];
    snprintf(path, sizeof(path), "%s/%s.ppm", dir, name);
    FILE *o = fopen(path, "wb");
    if (!o) { perror(path); return; }
    fprintf(o, "P6\n%d %d\n255\n", f->w, f->h);
    for (int y0 = 0; y0 < f->h; y0 += LCD_SH) {
        lcd_draw_strip(strip, y0, f);
        for (int i = 0; i < f->w * LCD_SH; i++) {
            uint16_t c = (uint16_t)((strip[i] >> 8) | (strip[i] << 8));
            unsigned char px[3] = { (unsigned char)((c >> 11) * 255 / 31), (unsigned char)(((c >> 5) & 63) * 255 / 63),
                                    (unsigned char)((c & 31) * 255 / 31) };
            fwrite(px, 1, 3, o);
        }
    }
    fclose(o);
    printf("%s\n", path);
}

static void crow(lcd_node_t *n, const char *name, bool named, int type, int mode, int bands, int count, int rssi,
                 int temp_c, int age, int batt, uint8_t mac_lo) {
    memset(n, 0, sizeof(*n));
    snprintf(n->name, sizeof(n->name), "%s", name);
    snprintf(n->id, sizeof(n->id), "WD-%02X%02X", 0xA9, mac_lo);
    n->named = named;
    n->type = (uint8_t)type;
    n->mode = (uint8_t)mode;
    n->bands = (uint8_t)bands;
    n->count = (uint16_t)count;
    n->rssi = (int8_t)rssi;
    n->temp = (int8_t)temp_c;
    n->age_s = (uint8_t)age;
    n->batt = (uint8_t)batt;
    n->flags = LCD_NODE_SCANNING;
    const uint8_t mac[6] = { mac_lo, 0xA9, 0x8C, 0xC7, 0x68, 0xCC };
    memcpy(n->mac, mac, 6);
}

int main(int argc, char **argv) {
    const char *dir = argc > 1 ? argv[1] : ".";
    static lcd_frame_t f;
    memset(&f, 0, sizeof(f));
    f.w = 320; f.h = 480; f.touch = true;
    f.board = "Freenove ESP32-S3 Display 4.0";
    f.version = "Murder 1.2.0";
    f.t0 = 1000;
    f.theme = 3;   // red
    f.zoom = -1;
    f.st.head = true;
    f.st.batt_pct = 87;
    strcpy(f.st.dash_ssid, "TheMurder");
    strcpy(f.st.dash_pass, "k7mq2xr9tp");

    lcd_node_t *c = f.st.nodes;
    crow(&c[0], "C5DEV2", true,  CROW_DUAL, 0, 3, 214, -58, 41, 2, 76, 0x01);
    crow(&c[1], "TRUCK",  true,  CROW_24,   0, 1, 87,  -71, 38, 1, 0xFF, 0x02);
    crow(&c[2], "ROOF",   true,  CROW_5,    0, 2, 132, -66, 52, 3, 54, 0x03);
    crow(&c[3], "1BC6",   false, CROW_BT,   1, 1, 41,  -62, 36, 1, 90, 0x04);
    crow(&c[4], "MESH1",  true,  CROW_MESH, 3, 1, 3,   -77, 44, 4, 33, 0x05);
    crow(&c[5], "WD-ISS", true,  CROW_ISS,  0, 0, 0,   -69, -128, 2, 0xFF, 0x06);
    crow(&c[6], "BAG",    true,  CROW_24,   2, 1, 12,  -84, 63, 2, 12, 0x07);
    crow(&c[7], "OLD",    true,  CROW_5,    0, 2, 310, -90, 40, 140, 22, 0x08);   // dropped
    crow(&c[8], "7F2A",   false, CROW_UNKNOWN, 0, 0, 0, -80, -128, 5, 0xFF, 0x09);
    crow(&c[9], "SPARE",  true,  CROW_DUAL, 0, 3, 1234, -60, 39, 1, 80, 0x0A);
    f.st.n_nodes = 10;
    f.pages = (uint8_t)(lcd_murder_pages(f.st.n_nodes, f.w) + 2);
    for (int i = 0; i < LCD_COVER_N; i++) f.st.cover[i] = (uint8_t)(i % 5 ? 1 : 0);

    f.now = f.t0 + 1500;
    save(dir, "1-splash", &f);

    f.now = f.t0 + 60000;
    f.page = 0;
    save(dir, "2-murder-page1", &f);
    f.page = 1;
    save(dir, "3-murder-page2", &f);

    f.page = 0;
    f.roost_tap = 2;
    save(dir, "4-roost-countdown", &f);
    f.roost_tap = 0;

    f.zoom = 0;
    f.edit = c[0];
    save(dir, "5-crow-detail", &f);
    f.edit = c[7];
    save(dir, "6-crow-detail-dropped", &f);
    f.edit = c[0];
    f.renaming = true;
    strcpy(f.edit_buf, "C5DE");
    save(dir, "7-rename", &f);
    f.renaming = false;
    f.zoom = -1;

    f.page = 2;
    save(dir, "8-coverage", &f);
    f.page = 3;
    save(dir, "9-board", &f);

    f.page = 0;
    f.iss = true;   // the ISS overhead: its splash takes the grid
    f.st.iss_state = LCD_ISS_TRACKING;
    f.st.iss_khz = 145825;
    f.st.iss_el = 54;
    f.st.iss_pkts = 12;
    save(dir, "10-iss-overhead", &f);
    f.iss = false;

    f.roost = 1;
    save(dir, "11-roost", &f);
    return 0;
}
