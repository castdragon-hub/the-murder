// MurderNet — Murder Sync v1 over Bluetooth. See murdersync.h.
// SPDX-License-Identifier: MIT

#include <ctype.h>
#include <dirent.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/stream_buffer.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "host/ble_hs.h"

#include "hublog.h"
#include "murdersync.h"

static const char *TAG = "WardriveESP";

#define LINE_MAX_LEN 200
#define CHUNK_MAX    512
#define SEND_WAIT_MS 2000

// Nordic UART Service, least-significant byte first: 6e40000x-b5a3-f393-e0a9-e50e24dcca9e
#define NUS_UUID(x) BLE_UUID128_INIT(0x9e, 0xca, 0xdc, 0x24, 0x0e, 0xe5, 0xa9, 0xe0, \
                                     0x93, 0xf3, 0xa3, 0xb5, (x), 0x00, 0x40, 0x6e)
static const ble_uuid128_t SVC = NUS_UUID(0x01);
static const ble_uuid128_t RX  = NUS_UUID(0x02);
static const ble_uuid128_t TX  = NUS_UUID(0x03);

static uint16_t s_tx_handle;
static volatile uint16_t s_conn = BLE_HS_CONN_HANDLE_NONE;
static volatile bool s_sub;          // the app turned TX notifications on
static volatile bool s_bt_down;      // Bluetooth is stopping: never touch the stack
static volatile bool s_abort;        // the link went: stop the transfer
static volatile bool s_busy;
static volatile bool s_new_link;     // the inbox holds the last link's leftovers
static bool s_authed;
static char s_fw[40] = "murder";
static char s_pin[16];
static StreamBufferHandle_t s_inbox;
static SemaphoreHandle_t s_lock;     // one notification at a time against murdersync_bt_down
static TaskHandle_t s_task;
static uint8_t s_buf[CHUNK_MAX];

static int on_rx(uint16_t conn, uint16_t attr, struct ble_gatt_access_ctxt *ctxt, void *arg) {
    (void)conn; (void)attr; (void)arg;
    if (ctxt->op != BLE_GATT_ACCESS_OP_WRITE_CHR) return BLE_ATT_ERR_UNLIKELY;
    if (!s_inbox) return 0;
    uint8_t b[LINE_MAX_LEN];
    uint16_t got = 0;
    if (ble_hs_mbuf_to_flat(ctxt->om, b, sizeof(b), &got) != 0) return BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN;
    (void)xStreamBufferSend(s_inbox, b, got, 0);   // never blocks the host task; a full inbox drops the write
    if (s_task) xTaskNotifyGive(s_task);
    return 0;
}

static int on_tx(uint16_t conn, uint16_t attr, struct ble_gatt_access_ctxt *ctxt, void *arg) {
    (void)conn; (void)attr; (void)ctxt; (void)arg;
    return 0;
}

static const struct ble_gatt_chr_def CHARS[] = {
    { .uuid = &RX.u, .access_cb = on_rx, .flags = BLE_GATT_CHR_F_WRITE | BLE_GATT_CHR_F_WRITE_NO_RSP },
    { .uuid = &TX.u, .access_cb = on_tx, .flags = BLE_GATT_CHR_F_NOTIFY, .val_handle = &s_tx_handle },
    { 0 },
};
const struct ble_gatt_svc_def murdersync_svcs[] = {
    { .type = BLE_GATT_SVC_TYPE_PRIMARY, .uuid = &SVC.u, .characteristics = CHARS },
    { 0 },
};

void murdersync_gap_event(const struct ble_gap_event *event) {
    switch (event->type) {
    case BLE_GAP_EVENT_CONNECT:
        if (event->connect.status != 0) return;
        s_conn = event->connect.conn_handle;
        s_sub = false;
        s_bt_down = false;
        s_new_link = true;
        break;
    case BLE_GAP_EVENT_DISCONNECT:
        s_conn = BLE_HS_CONN_HANDLE_NONE;
        s_sub = false;
        s_abort = true;
        break;
    case BLE_GAP_EVENT_SUBSCRIBE:
        if (event->subscribe.attr_handle == s_tx_handle) s_sub = event->subscribe.cur_notify;
        break;
    default:
        return;
    }
    if (s_task) xTaskNotifyGive(s_task);
}

void murdersync_bt_down(void) {
    if (!s_lock) return;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_bt_down = true;
    s_conn = BLE_HS_CONN_HANDLE_NONE;
    s_sub = false;
    s_abort = true;
    xSemaphoreGive(s_lock);
}

bool murdersync_busy(void) { return s_busy; }

static bool linked(void) { return !s_bt_down && s_conn != BLE_HS_CONN_HANDLE_NONE && s_sub; }

static size_t payload(void) {
    uint16_t conn = s_conn;
    uint16_t mtu = conn != BLE_HS_CONN_HANDLE_NONE ? ble_att_mtu(conn) : 23;
    size_t p = mtu > 23 ? (size_t)mtu - 3 : 20;
    return p > CHUNK_MAX ? CHUNK_MAX : p;
}

// One notification, retried while the stack's buffers are full (up to 2 s). False once the link is gone.
static bool send(const uint8_t *d, size_t n) {
    TickType_t t0 = xTaskGetTickCount();
    for (;;) {
        int rc = BLE_HS_ENOTCONN;
        xSemaphoreTake(s_lock, portMAX_DELAY);
        if (linked() && !s_abort) {
            struct os_mbuf *om = ble_hs_mbuf_from_flat(d, (uint16_t)n);
            rc = om ? ble_gatts_notify_custom(s_conn, s_tx_handle, om) : BLE_HS_ENOMEM;   // frees om either way
        }
        xSemaphoreGive(s_lock);
        if (rc == 0) return true;
        if (rc != BLE_HS_ENOMEM && rc != BLE_HS_EBUSY && rc != BLE_HS_EAGAIN) return false;
        if (xTaskGetTickCount() - t0 > pdMS_TO_TICKS(SEND_WAIT_MS)) return false;
        vTaskDelay(pdMS_TO_TICKS(5));
    }
}

static bool line(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static bool line(const char *fmt, ...) {
    char l[LINE_MAX_LEN + 2];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(l, sizeof(l) - 1, fmt, ap);
    va_end(ap);
    if (n < 0) return false;
    if (n > (int)sizeof(l) - 2) n = sizeof(l) - 2;
    l[n++] = '\n';
    size_t p = payload();
    for (int i = 0; i < n; i += p)
        if (!send((const uint8_t *)l + i, (size_t)(n - i) < p ? (size_t)(n - i) : p)) return false;
    return true;
}

static uint32_t crc32_update(uint32_t crc, const uint8_t *d, size_t n) {
    crc = ~crc;
    while (n--) {
        crc ^= *d++;
        for (int k = 0; k < 8; k++) crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
    }
    return ~crc;
}

static bool safe_name(const char *n) { return n[0] && !strchr(n, '/') && !strchr(n, '\\') && !strstr(n, ".."); }

static bool ends_with(const char *s, const char *tail) {
    size_t a = strlen(s), b = strlen(tail);
    return a >= b && !strcasecmp(s + a - b, tail);
}

/// The file being written, by name only ("" = none).
static const char *base(const char *p) {
    const char *s = strrchr(p, '/');
    return s ? s + 1 : p;
}
static bool is_active(const char *name) {
    const char *a = base(hublog_file()), *c = base(hublog_csv_file());
    return (a[0] && !strcmp(name, a)) || (c[0] && !strcmp(name, c));
}

static void path_of(char *out, size_t sz, const char *name) { snprintf(out, sz, HUBLOG_DIR "/%s", name); }

static void cmd_list(void) {
    if (!hublog_ready()) { line("ERR no card"); return; }
    // Card access holds the screen's bus where the card shares it (AWOK hub): never across a send.
    hublog_lock();
    DIR *d = opendir(HUBLOG_DIR);
    hublog_unlock();
    if (!d) { line("ERR no log folder"); return; }
    struct dirent *e;
    char p[300];
    for (;;) {
        hublog_lock();
        e = s_abort ? NULL : readdir(d);
        bool show = false;
        struct stat st;
        if (e && (ends_with(e->d_name, ".csv") || ends_with(e->d_name, ".txt")) && !is_active(e->d_name)) {
            path_of(p, sizeof(p), e->d_name);
            show = stat(p, &st) == 0 && S_ISREG(st.st_mode) && st.st_size > 0;
        }
        hublog_unlock();
        if (!e) break;
        if (show && !line("F %lu %s", (unsigned long)st.st_size, e->d_name)) break;
    }
    hublog_lock();
    closedir(d);
    hublog_unlock();
    line("END");
}

static void cmd_get(char *arg) {
    // GET <name> <offset>: the name may hold spaces, the offset is the last word
    uint32_t off = 0;
    char *sp = strrchr(arg, ' ');
    if (sp) { off = strtoul(sp + 1, NULL, 10); *sp = 0; }
    if (!safe_name(arg)) { line("ERR bad name"); return; }
    char p[300];
    path_of(p, sizeof(p), arg);
    hublog_lock();
    FILE *f = fopen(p, "rb");
    struct stat st;
    const bool found = f && stat(p, &st) == 0;
    if (!found && f) { fclose(f); f = NULL; }
    uint32_t size = found ? (uint32_t)st.st_size : 0;
    if (off > size) off = size;
    const bool sought = !found || !off || fseek(f, off, SEEK_SET) == 0;
    if (found && !sought) fclose(f);
    hublog_unlock();
    if (!found) { line("ERR not found"); return; }
    if (!sought) { line("ERR read failed"); return; }
    uint32_t left = size - off, crc = 0;
    s_busy = true;
    ESP_LOGI(TAG, "murdersync: sending %s from %lu (%lu bytes)", arg, (unsigned long)off, (unsigned long)left);
    if (!line("BEGIN %s %lu", arg, (unsigned long)left)) left = 0, s_abort = true;
    while (left && !s_abort) {
        size_t want = payload();
        if (want > left) want = left;
        hublog_lock();
        size_t got = fread(s_buf, 1, want, f);
        if (got == 0) fclose(f);
        hublog_unlock();
        if (got == 0) { s_busy = false; line("ERR read failed"); return; }
        crc = crc32_update(crc, s_buf, got);
        if (!send(s_buf, got)) { s_abort = true; break; }
        left -= got;
    }
    hublog_lock();
    fclose(f);
    hublog_unlock();
    s_busy = false;
    if (!s_abort) line("DONE %08lx", (unsigned long)crc);
    else ESP_LOGI(TAG, "murdersync: transfer of %s stopped", arg);
}

static void cmd_mark(const char *arg) {
    if (!safe_name(arg)) { line("ERR bad name"); return; }
    if (is_active(arg)) { line("ERR file is being written"); return; }
    char from[300], to[304];
    path_of(from, sizeof(from), arg);
    snprintf(to, sizeof(to), "%s.up", from);
    hublog_lock();
    const bool ok = rename(from, to) == 0;
    hublog_unlock();
    line(ok ? "OK" : "ERR rename failed");
}

static void handle(char *cmd) {
    char *arg = strchr(cmd, ' ');
    if (arg) { *arg++ = 0; while (*arg == ' ') arg++; } else arg = cmd + strlen(cmd);
    for (char *c = cmd; *c; c++) *c = (char)toupper((unsigned char)*c);

    if (!strcmp(cmd, "HELLO")) { line("MURDER %d %s", MURDERSYNC_PROTO, s_fw); return; }
    if (!strcmp(cmd, "AUTH")) { s_authed = !strcmp(arg, s_pin); line(s_authed ? "OK" : "ERR bad pin"); return; }
    if (!s_authed) { line("ERR pin required"); return; }
    if (!strcmp(cmd, "ROTATE")) { (void)hublog_rotate(); line("OK"); }
    else if (!strcmp(cmd, "LIST")) cmd_list();
    else if (!strcmp(cmd, "GET")) cmd_get(arg);
    else if (!strcmp(cmd, "MARK")) cmd_mark(arg);
    else line("ERR unknown command");
}

static void task(void *a) {
    (void)a;
    static char l[LINE_MAX_LEN + 1];
    size_t n = 0;
    bool skip = false;   // an overlong line: drop it up to its newline
    for (;;) {
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(1000));
        if (s_new_link) {   // a new phone: nothing from the last one runs
            s_new_link = false;
            s_abort = false;
            s_authed = s_pin[0] == 0;
            n = 0; skip = false;
            uint8_t junk[32];
            while (xStreamBufferReceive(s_inbox, junk, sizeof(junk), 0) > 0) {}
        }
        uint8_t c;
        while (xStreamBufferReceive(s_inbox, &c, 1, 0) == 1) {
            if (c == '\n' || c == '\r') {
                if (!skip && n) {
                    l[n] = 0;
                    if (linked()) handle(l);
                }
                n = 0; skip = false;
                continue;
            }
            if (skip) continue;
            if (n < LINE_MAX_LEN) l[n++] = (char)c; else skip = true;
        }
    }
}

void murdersync_init(const char *fw, const char *pin) {
    if (s_task) return;
    snprintf(s_fw, sizeof(s_fw), "%s", fw);
    for (char *c = s_fw; *c; c++) if (*c == ' ') *c = '-';   // the app splits the reply on spaces
    snprintf(s_pin, sizeof(s_pin), "%s", pin ? pin : "");
    s_lock = xSemaphoreCreateMutex();
    s_inbox = xStreamBufferCreate(512, 1);
    if (!s_lock || !s_inbox || xTaskCreate(task, "murdersync", 4096, NULL, 2, &s_task) != pdPASS) {
        ESP_LOGW(TAG, "murdersync: no memory");
        return;
    }
    ESP_LOGI(TAG, "murdersync: Bluetooth log sharing on (%s)", HUBLOG_DIR);
}
