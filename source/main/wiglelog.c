// MurderNet — WiGLE CSV from the WDG Wars nodes' records. See wiglelog.h.
// SPDX-License-Identifier: MIT

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>

#include "freertos/FreeRTOS.h"
#include "freertos/stream_buffer.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_timer.h"

#include "hublog.h"
#include "wiglelog.h"

static const char *TAG = "WardriveESP";

// The nodes are somewhere within ESP-NOW range of the hub, not at it: every row says so in AccuracyMeters, so WiGLE
// weighs these sightings as rough ones. Raise it if your nodes roam far from the hub.
#define NODE_RANGE_M   100.0f
#define DEDUP_N        256        // one slot per BSSID hash
#define DEDUP_MS       60000      // the same network again within a minute: skipped
#define INBOX_BYTES    4096

static wiglelog_fix_fn s_fix;
static StreamBufferHandle_t s_inbox;
static TaskHandle_t s_task;
static volatile unsigned long s_rows, s_skipped;
static struct { uint32_t key, ms; } s_seen[DEDUP_N];

static uint32_t now_ms(void) { uint32_t t = (uint32_t)(esp_timer_get_time() / 1000); return t ? t : 1; }

void wiglelog_records(const char *txt, int len) {
    if (!s_inbox || len <= 0) return;
    if (!s_fix(NULL, NULL, NULL, NULL) || !hublog_ready() || time(NULL) < 1700000000) { s_skipped++; return; }
    if (xStreamBufferSpacesAvailable(s_inbox) < (size_t)len + 1) { s_skipped++; return; }
    (void)xStreamBufferSend(s_inbox, txt, (size_t)len, 0);
    (void)xStreamBufferSend(s_inbox, "\n", 1, 0);
    if (s_task) xTaskNotifyGive(s_task);
}

static void fixed(char *b, size_t cap, double v, long scale, int dec) {   // no %f: the build may use nano printf
    bool neg = v < 0;
    if (neg) v = -v;
    long s = (long)(v * (double)scale + 0.5);
    snprintf(b, cap, "%s%ld.%0*ld", neg ? "-" : "", s / scale, dec, s % scale);
}

/// The node's auth field as WiGLE capabilities: the WD:AP tokens, wifi_auth_mode_t numbers, or brackets as they are.
static const char *wigle_auth(const char *t) {
    if (t[0] == '[') return t;
    if (!strcasecmp(t, "OPEN") || !strcmp(t, "0")) return "[ESS]";
    if (!strcasecmp(t, "WEP") || !strcmp(t, "1")) return "[WEP][ESS]";
    if (!strcasecmp(t, "WPA") || !strcasecmp(t, "WPA_PSK") || !strcmp(t, "2")) return "[WPA-PSK-TKIP][ESS]";
    if (!strcasecmp(t, "WPA2") || !strcasecmp(t, "WPA2_PSK") || !strcmp(t, "3")) return "[WPA2-PSK-CCMP][ESS]";
    if (!strcasecmp(t, "WPA_WPA2") || !strcasecmp(t, "WPA_WPA2_PSK") || !strcmp(t, "4")) return "[WPA-PSK-TKIP][WPA2-PSK-CCMP][ESS]";
    if (!strcasecmp(t, "WPA2_ENTERPRISE") || !strcasecmp(t, "WPA2-EAP") || !strcmp(t, "5")) return "[WPA2-EAP-CCMP][ESS]";
    if (!strcasecmp(t, "WPA3") || !strcasecmp(t, "WPA3_PSK") || !strcmp(t, "6")) return "[WPA3-SAE-CCMP][ESS]";
    if (!strcasecmp(t, "WPA2_WPA3") || !strcasecmp(t, "WPA2_WPA3_PSK") || !strcmp(t, "7")) return "[WPA2-PSK-CCMP][WPA3-SAE-CCMP][ESS]";
    return "[ESS]";
}

static int frequency(int ch) {
    if (ch == 14) return 2484;
    if (ch >= 1 && ch <= 13) return 2407 + 5 * ch;
    if (ch >= 32 && ch <= 177) return 5000 + 5 * ch;
    return 0;
}

static bool parse_mac(const char *s, uint8_t m[6]) {
    unsigned v[6];
    if (sscanf(s, "%2x:%2x:%2x:%2x:%2x:%2x", &v[0], &v[1], &v[2], &v[3], &v[4], &v[5]) != 6) return false;
    for (int i = 0; i < 6; i++) m[i] = (uint8_t)v[i];
    return true;
}

static bool seen_lately(const uint8_t m[6]) {
    uint32_t key = 2166136261u;
    for (int i = 0; i < 6; i++) key = (key ^ m[i]) * 16777619u;
    key |= 1;
    uint32_t t = now_ms();
    uint32_t i = key % DEDUP_N;
    if (s_seen[i].key == key && t - s_seen[i].ms < DEDUP_MS) return true;
    s_seen[i].key = key; s_seen[i].ms = t;
    return false;
}

// One record line: "MAC,SSID,auth,channel,RSSI,W,n". Read from the right, since the SSID may hold commas.
static void one(char *l) {
    char *f[5];   // n, W, RSSI, channel, auth (from the right)
    char *end = l + strlen(l);
    for (int k = 0; k < 5; k++) {
        char *c = end;
        while (c > l && *(c - 1) != ',') c--;
        if (c == l) return;
        f[k] = c;
        *(c - 1) = 0;
        end = c - 1;
    }
    char *comma = strchr(l, ',');
    if (!comma) return;
    *comma = 0;
    const char *ssid = comma + 1, *auth = f[4];
    int ch = atoi(f[3]), rssi = atoi(f[2]);
    uint8_t m[6];
    if (!parse_mac(l, m) || ch <= 0 || rssi >= 0 || rssi < -120) return;
    if (f[1][0] != 'W' && f[1][0] != 'w') return;   // Wi-Fi only (WiGLE's WIFI rows)
    if (seen_lately(m)) return;

    double lat, lon, alt;
    float acc;
    time_t now = time(NULL);
    if (!s_fix(&lat, &lon, &alt, &acc) || now < 1700000000) { s_skipped++; return; }
    if (acc < NODE_RANGE_M) acc = NODE_RANGE_M;

    char q[2 * 33 + 3];
    size_t n = 0;
    bool quote = strpbrk(ssid, ",\"") != NULL;
    if (quote) q[n++] = '"';
    for (const char *s = ssid; *s && n < sizeof(q) - 3; s++) {
        if (*s == '"') q[n++] = '"';
        q[n++] = *s;
    }
    if (quote) q[n++] = '"';
    q[n] = 0;

    char when[24], la[16], lo[16], al[16], ac[12];
    struct tm tm;
    gmtime_r(&now, &tm);
    strftime(when, sizeof(when), "%Y-%m-%d %H:%M:%S", &tm);
    fixed(la, sizeof(la), lat, 1000000, 6);
    fixed(lo, sizeof(lo), lon, 1000000, 6);
    fixed(al, sizeof(al), alt, 10, 1);
    fixed(ac, sizeof(ac), acc, 10, 1);
    char row[HUBLOG_CSV_LINE];
    snprintf(row, sizeof(row), "%02x:%02x:%02x:%02x:%02x:%02x,%s,%s,%s,%d,%d,%d,%s,%s,%s,%s,,,WIFI",
             m[0], m[1], m[2], m[3], m[4], m[5], q, wigle_auth(auth), when, ch, frequency(ch), rssi, la, lo, al, ac);
    if (hublog_csv(row)) s_rows++; else s_skipped++;
}

static void task(void *a) {
    (void)a;
    static char l[160];
    size_t n = 0;
    bool skip = false;
    for (;;) {
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(1000));
        char c;
        while (xStreamBufferReceive(s_inbox, &c, 1, 0) == 1) {
            if (c == '\n' || c == '\r') {
                if (!skip && n) { l[n] = 0; one(l); }
                n = 0; skip = false;
            } else if (!skip) {
                if (n < sizeof(l) - 1) l[n++] = c; else skip = true;
            }
        }
    }
}

void wiglelog_init(wiglelog_fix_fn fix) {
    if (s_task || !fix) return;
    s_fix = fix;
    s_inbox = xStreamBufferCreate(INBOX_BYTES, 1);
    if (!s_inbox || xTaskCreate(task, "wiglelog", 3072, NULL, 1, &s_task) != pdPASS) {
        ESP_LOGW(TAG, "wiglelog: no memory");
        return;
    }
    ESP_LOGI(TAG, "wiglelog: WDG node records go to WiGLE CSV while the GPS has a fix");
}

unsigned long wiglelog_rows(void) { return s_rows; }
unsigned long wiglelog_skipped(void) { return s_skipped; }
