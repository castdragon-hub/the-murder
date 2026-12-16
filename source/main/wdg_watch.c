// MurderNet — WDG Wars node watch. See wdg_watch.h.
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
#include "wiglelog.h"

static const char *TAG = "wdg";

#define WDG_MAX     LCD_NODES_MAX
#define WDG_DEAD_MS 90000   // like a crow: quiet this long, it's dropped (kept, dimmed)
#define WDG_FLEET_MS 600000 // a unicast frame this recent: it's in a fleet, not just asking to join (nodes send records
                            // in bursts minutes apart, so a short window made fleet nodes flicker back to "joining")
#define WDG_TEMP_MS 60000   // a temperature older than this is shown as unknown
#define DUMP_N      12
#define DUMP_BYTES  216     // a whole frame (the largest WDG frames are 216 bytes)

// The node's status beacon, read from the node firmware v42 (WDGNODEFW:0042): every ~8 s each node switches to the
// control channel and broadcasts 45 bytes: "WDG1", type 06, its MAC (5-10), ... firmware version (31) ... chip
// temperature in °C as a signed byte (40, -128 = no reading), then 4 bytes signed with the fleet key (41-44), which
// we can't check without the key; the other fields are checked instead.
#define WDG_ST_LEN  45
#define WDG_ST_TYPE 0x06
#define WDG_ST_FW   31
#define WDG_ST_TEMP 40

typedef struct {
    uint8_t  mac[6];          // transmitter (addr2), as on the air
    int8_t   rssi;
    uint32_t frames;          // ESP-NOW frames heard from it
    uint32_t bcast, ucast;    // of those: to everyone (join requests, chunks) / to one board (fleet traffic)
    uint32_t to_me;           // fleet frames other boards sent to this one
    uint16_t dst[4];          // the boards it sends to (their MACs' last two bytes): a core talks to every node, a node only to its core
    uint8_t  n_dst;
    uint32_t last_ms, last_ucast_ms;
    uint16_t last_len;        // its last payload's length
    int8_t   temp;            // °C from its status beacon, -128 = none yet
    uint8_t  fw;              // node firmware version from the beacon, 0 = none yet
    uint32_t temp_ms;
    uint64_t ch_cur, ch_prev; // channels (bit i = COVER_CH[i]) its wardrive records came from: this minute, the last
    uint32_t ch_roll_ms;      // when ch_cur last rolled over into ch_prev
} wdg_node_t;

// The hub's coverage order (lcd.h LCD_COVER_N): 2.4 GHz 1-14, then 5 GHz.
static const uint8_t COVER_CH[LCD_COVER_N] = { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14,
                                               36, 40, 44, 48, 52, 56, 60, 64, 100, 104, 108, 112, 116, 120, 124, 128,
                                               132, 136, 140, 144, 149, 153, 157, 161, 165, 169, 173, 177 };
#define WDG_REC     0x04    // node -> core: wardrive records. "WDG1" 04, 4 bytes, text length (u16 LE) at 9, CSV at 11
#define WDG_REC_TXT 11
#define WDG_CH_MS   180000  // a channel counts as swept while a record from it is this recent (up to twice this):
                            // a node sends its records in bursts minutes apart

/// The channels in a node's record frame: one network a line, "MAC,SSID,auth,channel,RSSI,W,n" (node fw v42, seen
/// 2026-12-15; no time or place, the core adds those). Read from the right, since an SSID may hold commas: the
/// channel is the fourth field from the end. Bit i = COVER_CH[i].
static uint64_t rec_channels(const uint8_t *t, int n) {
    uint64_t bits = 0;
    int ls = 0;
    while (ls < n) {
        int le = ls;
        while (le < n && t[le] != '\n') le++;
        int commas = 0, ce = le, cs = -1;
        for (int i = le - 1; i >= ls; i--)
            if (t[i] == ',' && ++commas == 3) ce = i;          // the channel field ends here
            else if (t[i] == ',' && commas == 4) { cs = i + 1; break; }
        if (cs > 0 && ce > cs && ce - cs <= 3) {
            int ch = 0;
            for (int i = cs; i < ce; i++) ch = t[i] >= '0' && t[i] <= '9' ? ch * 10 + (t[i] - '0') : -1000;
            for (int j = 0; ch > 0 && j < LCD_COVER_N; j++) if (COVER_CH[j] == ch) { bits |= 1ULL << j; break; }
        }
        ls = le + 1;
    }
    return bits;
}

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
    const uint8_t *rec = NULL;   // a wardrive record frame's text, for the WiGLE log once the lock is let go
    int rec_len = 0;
    portENTER_CRITICAL_ISR(&s_mux);
    s_total++;
    // MurderNet's own Wi-Fi radar sends ESP-NOW too ("WDCSI" in its body): not a WDG node.
    bool ours = plen >= 5 && !memcmp(pl, "WDCSI", 5);
    if (ours) s_other++;
    else {
        wdg_node_t *n = NULL, *old = &s_n[0];
        for (int i = 0; i < WDG_MAX; i++) {
            if (s_n[i].last_ms && !memcmp(s_n[i].mac, src, 6)) { n = &s_n[i]; break; }
            if (!s_n[i].last_ms) { if (old->last_ms) old = &s_n[i]; }
            else if (old->last_ms && s_n[i].last_ms < old->last_ms) old = &s_n[i];
        }
        if (!n) { n = old; memset(n, 0, sizeof(*n)); memcpy(n->mac, src, 6); n->temp = -128; }
        n->frames++;
        if (bcast && plen == WDG_ST_LEN && !memcmp(pl, "WDG1", 4) && pl[4] == WDG_ST_TYPE && !memcmp(pl + 5, src, 6)) {
            const int8_t c = (int8_t)pl[WDG_ST_TEMP];
            if (c > -40 && c < 125) { n->temp = c; n->temp_ms = t; }
            n->fw = pl[WDG_ST_FW];
        }
        if (!bcast && plen > WDG_REC_TXT && !memcmp(pl, "WDG1", 4) && pl[4] == WDG_REC) {
            int tl = pl[9] | pl[10] << 8;
            if (tl > plen - WDG_REC_TXT) tl = plen - WDG_REC_TXT;
            const uint64_t chs = rec_channels(pl + WDG_REC_TXT, tl);
            if (t - n->ch_roll_ms >= WDG_CH_MS) { n->ch_prev = n->ch_cur; n->ch_cur = 0; n->ch_roll_ms = t; }
            n->ch_cur |= chs;
            rec = pl + WDG_REC_TXT; rec_len = tl;
        }
        if (bcast) n->bcast++; else { n->ucast++; n->last_ucast_ms = t; }
        n->rssi = p->rx_ctrl.rssi;
        n->last_ms = t;
        n->last_len = (uint16_t)plen;
        if (!bcast) {   // who it was sent to
            for (int i = 0; i < WDG_MAX; i++)
                if (s_n[i].last_ms && !memcmp(s_n[i].mac, f + 4, 6)) { s_n[i].to_me++; break; }
            const uint16_t d = (uint16_t)(f[8] << 8 | f[9]);
            bool known = false;
            for (int j = 0; j < n->n_dst; j++) if (n->dst[j] == d) { known = true; break; }
            if (!known && n->n_dst < 4) n->dst[n->n_dst++] = d;
        }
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
    if (rec) wiglelog_records((const char *)rec, rec_len);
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

/// The fleet's core: the board that sends to two or more others (each node talks only to its core). With one node
/// in the fleet: the one fleet talker that never broadcast (nodes broadcast to ask to join; bench 2026-12-10, the
/// AWOK core sent 83 frames, every one to a node). -1 = none seen. Under s_mux.
static int core_index(const wdg_node_t *n) {
    int best = -1, quiet = -1, n_quiet = 0;
    for (int i = 0; i < WDG_MAX; i++) {
        if (!n[i].last_ms) continue;
        if (n[i].n_dst >= 2 && (best < 0 || n[i].n_dst > n[best].n_dst ||
                                (n[i].n_dst == n[best].n_dst && n[i].ucast > n[best].ucast))) best = i;
        if (!n[i].bcast && n[i].ucast >= 3) { quiet = i; n_quiet++; }
    }
    return best >= 0 ? best : n_quiet == 1 ? quiet : -1;
}

/// The channels a node's records came from lately (none once it has been quiet two windows). Under s_mux.
static uint64_t node_channels(const wdg_node_t *n, uint32_t t) {
    const uint32_t age = t - n->ch_roll_ms;
    return age < WDG_CH_MS ? n->ch_cur | n->ch_prev : age < 2 * WDG_CH_MS ? n->ch_cur : 0;
}

int wdg_watch_fill(lcd_node_t *out, int max) {
    const uint32_t t = now_ms();
    int k = 0;
    portENTER_CRITICAL(&s_mux);
    const int core = core_index(s_n);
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
        o->temp = n->temp_ms && t - n->temp_ms <= WDG_TEMP_MS ? n->temp : -128;
        o->rssi = n->rssi;
        o->count = n->frames > 65535 ? 65535 : (uint16_t)n->frames;
        uint32_t age = (t - n->last_ms) / 1000;
        o->age_s = (uint8_t)(age > 250 ? 250 : age);
        if (n->last_ucast_ms && t - n->last_ucast_ms <= WDG_FLEET_MS) o->flags |= LCD_NODE_LINKED;
        if (t - n->last_ms <= WDG_DEAD_MS) o->flags |= LCD_NODE_SCANNING;
        if (i == core) { o->flags |= LCD_NODE_CORE | LCD_NODE_LINKED; strlcpy(o->name, "CORE", sizeof(o->name)); }
        const uint64_t ch = node_channels(n, t);
        o->bands = (uint8_t)((ch & 0x3FFF ? 1 : 0) | (ch >> 14 ? 2 : 0));
    }
    portEXIT_CRITICAL(&s_mux);
    return k;
}

void wdg_watch_cover(uint8_t *cover) {
    const uint32_t t = now_ms();
    portENTER_CRITICAL(&s_mux);
    for (int i = 0; i < WDG_MAX; i++) {
        if (!s_n[i].last_ms || t - s_n[i].last_ms > WDG_DEAD_MS) continue;
        // A node sweeps a whole band (the C5 scans every channel of it), but its records only name the channels a
        // network turned up on, and quiet channels (most of 5 GHz) never would. So a network on a band lights that
        // band: 2.4 GHz 1-13 (14 is Japan-only), and every 5 GHz channel.
        const uint64_t ch = node_channels(&s_n[i], t);
        const uint64_t lit = (ch & 0x3FFF ? 0x1FFFULL : 0) | (ch >> 14 ? ~0ULL << 14 : 0);
        for (int j = 0; j < LCD_COVER_N; j++) if ((lit >> j) & 1 && cover[j] < 250) cover[j]++;
    }
    portEXIT_CRITICAL(&s_mux);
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
    const int core = core_index(n);
    line("WD:WDG ch=%u frames=%lu not_wdg=%lu dump=%s", s_ch, (unsigned long)total, (unsigned long)other, dump ? "on" : "off");
    for (int i = 0; i < WDG_MAX; i++) {
        if (!n[i].last_ms) continue;
        char tc[48] = "";
        if (n[i].temp_ms) snprintf(tc, sizeof(tc), " temp=%dC/%lus", n[i].temp, (unsigned long)((t - n[i].temp_ms) / 1000));
        const uint64_t ch = node_channels(&n[i], t);
        char cc[24];
        snprintf(cc, sizeof(cc), " ch=%d+%d", __builtin_popcountll(ch & 0x3FFF), __builtin_popcountll(ch >> 14));
        strlcat(tc, cc, sizeof(tc));
        line("WD:WDG node=%02X%02X mac=%02x:%02x:%02x:%02x:%02x:%02x rssi=%d frames=%lu bcast=%lu ucast=%lu to_it=%lu dsts=%u len=%u age=%lus fw=%u%s %s",
             n[i].mac[4], n[i].mac[5], n[i].mac[0], n[i].mac[1], n[i].mac[2], n[i].mac[3], n[i].mac[4], n[i].mac[5],
             n[i].rssi, (unsigned long)n[i].frames, (unsigned long)n[i].bcast, (unsigned long)n[i].ucast, (unsigned long)n[i].to_me, n[i].n_dst,
             n[i].last_len, (unsigned long)((t - n[i].last_ms) / 1000), n[i].fw, tc,
             i == core ? "core" : n[i].last_ucast_ms && t - n[i].last_ucast_ms <= WDG_FLEET_MS ? "fleet" : "joining");
    }
    if (!dump) return;
    for (int j = 0; j < DUMP_N; j++) {
        const wdg_dump_t *x = &d[(di + j) % DUMP_N];
        if (!x->ms) continue;
        int k = x->len < DUMP_BYTES ? x->len : DUMP_BYTES;
        line("WD:WDGRAW from=%02X%02X %s rssi=%d len=%u ago=%lums", x->src[4], x->src[5], x->bcast ? "bcast" : "ucast",
             x->rssi, x->len, (unsigned long)(t - x->ms));
        for (int o = 0; o < k; o += 96) {   // 96 bytes a line: the console's lines are 384 characters at most
            char hex[96 * 2 + 1];
            int m = k - o < 96 ? k - o : 96;
            for (int b = 0; b < m; b++) snprintf(hex + 2 * b, 3, "%02x", x->b[o + b]);
            hex[2 * m] = 0;
            line("WD:WDGHEX +%d %s", o, hex);
        }
    }
}
