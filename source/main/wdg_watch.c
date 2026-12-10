// The Murder — WDG Wars node watch. See wdg_watch.h.
//
// WDG Wars nodes (LOCOSP's WDGWMarauderV8 cluster) talk to their core over ESP-NOW. Their README: frames are signed
// with the fleet key but NOT encrypted (ESP-NOW encrypts six peers at most, a fleet holds twenty), and broadcasts
// (join requests, update chunks) can't be encrypted at all. So a board in promiscuous mode on the fleet's channel
// hears every node without the key and without joining: it never transmits, it only counts what it hears.
//
// An ESP-NOW frame is an 802.11 action frame (frame control 0xD0): after the 24-byte header, category 127
// (vendor specific), Espressif's OUI 18:FE:34, 4 random bytes, then a vendor element 0xDD <len> 18:FE:34 type 4
// <version> and the payload. The WDG payload's own layout isn't published; `wdg dump` keeps the last frames' first
// bytes so it can be read off a real fleet.
// SPDX-License-Identifier: MIT

#include <string.h>
#include <stdio.h>
#include "esp_attr.h"
#include "esp_wifi.h"
#include "esp_timer.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "wdg_watch.h"

static const char *TAG = "wdg";

#define WDG_MAX     LCD_NODES_MAX
#define WDG_DEAD_MS 90000   // like a crow: quiet this long, it's dropped (kept, dimmed)
#define WDG_FLEET_MS 30000  // a unicast frame this recent: it's talking inside a fleet, not just asking to join
#define DUMP_N      12
#define DUMP_BYTES  40

typedef struct {
    uint8_t  mac[6];          // transmitter (addr2), as on the air
    int8_t   rssi;
    uint32_t frames;          // ESP-NOW frames heard from it
    uint32_t bcast, ucast;    // of those: to everyone (join requests, chunks) / to one board (fleet traffic)
    uint32_t last_ms, last_ucast_ms;
    uint16_t last_len;        // its last payload's length
} wdg_node_t;

typedef struct { uint8_t src[6]; bool bcast; int8_t rssi; uint16_t len; uint8_t b[DUMP_BYTES]; uint32_t ms; } wdg_dump_t;

static wdg_node_t s_n[WDG_MAX];
static wdg_dump_t s_dump[DUMP_N];
static int s_dump_i;
static bool s_dump_on;
static uint8_t s_ch;
static uint32_t s_total, s_other;   // all ESP-NOW frames heard / of those, not counted as WDG (our own radar's)
static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;

static uint32_t now_ms(void) { uint32_t t = (uint32_t)(esp_timer_get_time() / 1000); return t ? t : 1; }

static void IRAM_ATTR on_rx(void *buf, wifi_promiscuous_pkt_type_t type) {
    if (type != WIFI_PKT_MGMT) return;
    const wifi_promiscuous_pkt_t *p = (const wifi_promiscuous_pkt_t *)buf;
    const uint8_t *f = p->payload;
    int len = (int)p->rx_ctrl.sig_len - 4;   // the FCS isn't ours
    if (len < 24 + 1 + 3 + 4 + 2 + 3 + 2 || f[0] != 0xD0) return;   // action frames only
    const uint8_t *a = f + 24;
    if (a[0] != 0x7F || a[1] != 0x18 || a[2] != 0xFE || a[3] != 0x34) return;   // vendor specific, Espressif
    const uint8_t *e = a + 8;   // after category, OUI, 4 random bytes: the vendor element
    if (e[0] != 0xDD || e[2] != 0x18 || e[3] != 0xFE || e[4] != 0x34 || e[5] != 0x04) return;   // ESP-NOW
    int plen = (int)e[1] - 5;   // the element's OUI, type, version
    const uint8_t *pl = e + 7;
    if (plen < 0 || pl + plen > f + len) return;
    const bool bcast = !memcmp(f + 4, "\xff\xff\xff\xff\xff\xff", 6);
    const uint8_t *src = f + 10;
    const uint32_t t = now_ms();
    portENTER_CRITICAL_ISR(&s_mux);
    s_total++;
    // The Murder's own Wi-Fi radar sends ESP-NOW too ("WDCSI" in its body): not a WDG node.
    bool ours = plen >= 5 && !memcmp(pl, "WDCSI", 5);
    if (ours) s_other++;
    else {
        wdg_node_t *n = NULL, *old = &s_n[0];
        for (int i = 0; i < WDG_MAX; i++) {
            if (s_n[i].last_ms && !memcmp(s_n[i].mac, src, 6)) { n = &s_n[i]; break; }
            if (!s_n[i].last_ms) { if (old->last_ms) old = &s_n[i]; }
            else if (old->last_ms && s_n[i].last_ms < old->last_ms) old = &s_n[i];
        }
        if (!n) { n = old; memset(n, 0, sizeof(*n)); memcpy(n->mac, src, 6); }
        n->frames++;
        if (bcast) n->bcast++; else { n->ucast++; n->last_ucast_ms = t; }
        n->rssi = p->rx_ctrl.rssi;
        n->last_ms = t;
        n->last_len = (uint16_t)plen;
        if (s_dump_on) {
            wdg_dump_t *d = &s_dump[s_dump_i];
            s_dump_i = (s_dump_i + 1) % DUMP_N;
            memcpy(d->src, src, 6);
            d->bcast = bcast;
            d->rssi = p->rx_ctrl.rssi;
            d->len = (uint16_t)plen;
            int k = plen < DUMP_BYTES ? plen : DUMP_BYTES;
            memcpy(d->b, pl, k);
            d->ms = t;
        }
    }
    portEXIT_CRITICAL_ISR(&s_mux);
}

bool wdg_watch_start(uint8_t channel) {
    if (!channel) channel = 1;
    wifi_promiscuous_filter_t flt = { .filter_mask = WIFI_PROMIS_FILTER_MASK_MGMT };
    esp_err_t e = esp_wifi_set_promiscuous_filter(&flt);
    if (e == ESP_OK) e = esp_wifi_set_promiscuous_rx_cb(on_rx);
    if (e == ESP_OK) e = esp_wifi_set_promiscuous(true);
    if (e == ESP_OK) e = esp_wifi_set_channel(channel, WIFI_SECOND_CHAN_NONE);
    if (e != ESP_OK) { ESP_LOGW(TAG, "watch: %s", esp_err_to_name(e)); return false; }
    s_ch = channel;
    ESP_LOGI(TAG, "watch: listening for WDG Wars nodes on channel %u", channel);
    return true;
}

uint8_t wdg_watch_channel(void) { return s_ch; }

int wdg_watch_fill(lcd_node_t *out, int max) {
    const uint32_t t = now_ms();
    int k = 0;
    portENTER_CRITICAL(&s_mux);
    for (int i = 0; i < WDG_MAX && k < max; i++) {
        const wdg_node_t *n = &s_n[i];
        if (!n->last_ms) continue;
        lcd_node_t *o = &out[k++];
        memset(o, 0, sizeof(*o));
        snprintf(o->name, sizeof(o->name), "%02X%02X", n->mac[4], n->mac[5]);   // the suffix the WDG core shows
        snprintf(o->id, sizeof(o->id), "WDG-%02X%02X", n->mac[4], n->mac[5]);
        for (int j = 0; j < 6; j++) o->mac[j] = n->mac[5 - j];   // stored like a BLE address (the screen reverses it)
        o->type = CROW_WDG;
        o->batt = 0xFF;
        o->temp = -128;
        o->rssi = n->rssi;
        o->count = n->frames > 65535 ? 65535 : (uint16_t)n->frames;
        uint32_t age = (t - n->last_ms) / 1000;
        o->age_s = (uint8_t)(age > 250 ? 250 : age);
        if (n->last_ucast_ms && t - n->last_ucast_ms <= WDG_FLEET_MS) o->flags |= LCD_NODE_LINKED;
        if (t - n->last_ms <= WDG_DEAD_MS) o->flags |= LCD_NODE_SCANNING;
    }
    portEXIT_CRITICAL(&s_mux);
    return k;
}

void wdg_watch_set_dump(bool on) {
    portENTER_CRITICAL(&s_mux);
    s_dump_on = on;
    if (on) { memset(s_dump, 0, sizeof(s_dump)); s_dump_i = 0; }
    portEXIT_CRITICAL(&s_mux);
}

void wdg_watch_report(void (*line)(const char *fmt, ...)) {
    static wdg_node_t n[WDG_MAX];
    static wdg_dump_t d[DUMP_N];
    uint32_t total, other;
    int di;
    bool dump;
    portENTER_CRITICAL(&s_mux);
    memcpy(n, s_n, sizeof(n));
    memcpy(d, s_dump, sizeof(d));
    total = s_total; other = s_other; di = s_dump_i; dump = s_dump_on;
    portEXIT_CRITICAL(&s_mux);
    const uint32_t t = now_ms();
    line("WD:WDG ch=%u frames=%lu not_wdg=%lu dump=%s", s_ch, (unsigned long)total, (unsigned long)other, dump ? "on" : "off");
    for (int i = 0; i < WDG_MAX; i++) {
        if (!n[i].last_ms) continue;
        line("WD:WDG node=%02X%02X mac=%02x:%02x:%02x:%02x:%02x:%02x rssi=%d frames=%lu bcast=%lu ucast=%lu len=%u age=%lus %s",
             n[i].mac[4], n[i].mac[5], n[i].mac[0], n[i].mac[1], n[i].mac[2], n[i].mac[3], n[i].mac[4], n[i].mac[5],
             n[i].rssi, (unsigned long)n[i].frames, (unsigned long)n[i].bcast, (unsigned long)n[i].ucast,
             n[i].last_len, (unsigned long)((t - n[i].last_ms) / 1000),
             n[i].last_ucast_ms && t - n[i].last_ucast_ms <= WDG_FLEET_MS ? "fleet" : "joining");
    }
    if (!dump) return;
    for (int j = 0; j < DUMP_N; j++) {
        const wdg_dump_t *x = &d[(di + j) % DUMP_N];
        if (!x->ms) continue;
        char hex[DUMP_BYTES * 2 + 1];
        int k = x->len < DUMP_BYTES ? x->len : DUMP_BYTES;
        for (int b = 0; b < k; b++) snprintf(hex + 2 * b, 3, "%02x", x->b[b]);
        hex[2 * k] = 0;
        line("WD:WDGRAW from=%02X%02X %s rssi=%d len=%u ago=%lums %s", x->src[4], x->src[5], x->bcast ? "bcast" : "ucast",
             x->rssi, x->len, (unsigned long)(t - x->ms), hex);
    }
}
