// MurderNet — the hub's master log on its microSD card. See hublog.h.
// SPDX-License-Identifier: MIT

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "sdkconfig.h"
#include "hublog.h"

#if !CONFIG_IDF_TARGET_ESP32S3 && !CONFIG_IDF_TARGET_ESP32 && !defined(MURDER_AWOK_HUB)
// Only the hubs (S3, ESP32, the AWOK hub build) keep a log.
void hublog_start_shared(void) {}
void hublog_lock(void) {}
void hublog_unlock(void) {}
void hublog_start_sdmmc(int clk, int cmd, int d0) { (void)clk; (void)cmd; (void)d0; }
void hublog_start_spi(int sck, int miso, int mosi, int cs) { (void)sck; (void)miso; (void)mosi; (void)cs; }
void hublog_set_header(const char *header) { (void)header; }
bool hublog_ready(void) { return false; }
const char *hublog_file(void) { return ""; }
uint32_t hublog_lines(void) { return 0; }
uint32_t hublog_dropped(void) { return 0; }
void hublog_printf(const char *fmt, ...) { (void)fmt; }
bool hublog_rotate(void) { return false; }
bool hublog_csv(const char *row) { (void)row; return false; }
const char *hublog_csv_file(void) { return ""; }
#else

#include <dirent.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "freertos/idf_additions.h"
#include "esp_heap_caps.h"
#include "driver/gpio.h"
#include "driver/sdspi_host.h"
#include "driver/spi_master.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_vfs_fat.h"
#include "sdmmc_cmd.h"
#include "soc/soc_caps.h"
#include "lcd.h"
#if CONFIG_IDF_TARGET_ESP32S3   // SDMMC: the Freenove 4.0 only (on the ESP32 its driver costs IRAM the CYDs lack)
#include "driver/sdmmc_host.h"
#endif

static const char *TAG = "WardriveESP";

#define MOUNT    "/hub"
#define DIRNAME  HUBLOG_DIR
#define HL_LINE 160
#define Q_LEN    32
#define CQ_LEN   24      // WiGLE CSV rows waiting for the card
#define RETRY_MS 60000   // no card: look again a minute later (a card put in after boot)
#define SYNC_MS  5000    // lines reach the card at least this often

typedef enum { SLOT_NONE, SLOT_SDMMC, SLOT_SPI, SLOT_SHARED } slot_t;
static slot_t s_slot = SLOT_NONE;
static int s_p[4];                 // SDMMC: clk, cmd, d0 / SPI: sck, miso, mosi, cs
static bool s_spi_up;
static sdmmc_card_t *s_card;
static QueueHandle_t s_q;
static volatile bool s_ready;
static FILE *s_f;
static char s_path[40];
static char s_header[120] = "MurderNet hub";
static volatile uint32_t s_lines, s_dropped;
static volatile uint32_t s_in_file;              // lines in the open file
static QueueHandle_t s_cq;                       // WiGLE CSV rows
static FILE *s_cf;                               // the open WiGLE CSV, NULL until its first row
static char s_cpath[40];
static volatile uint32_t s_rot_req, s_rot_done;  // hublog_rotate() asks, the writer task answers

static uint32_t now_ms(void) { return (uint32_t)(esp_timer_get_time() / 1000); }

// The screen's bus, when the card shares it: held around every card access (the writer task's and Murder Sync's).
void hublog_lock(void) { if (s_slot == SLOT_SHARED) lcd_bus_lock(); }
void hublog_unlock(void) { if (s_slot == SLOT_SHARED) lcd_bus_unlock(); }

static bool mount(void) {
    esp_vfs_fat_sdmmc_mount_config_t mc = { .format_if_mount_failed = false, .max_files = 3,   // the log, and a file Murder Sync reads
                                            .allocation_unit_size = 16 * 1024 };
    esp_err_t e = ESP_FAIL;
    if (s_slot == SLOT_SDMMC) {
#if CONFIG_IDF_TARGET_ESP32S3   // SDMMC: the Freenove 4.0 only (on the ESP32 its driver costs IRAM the CYDs lack)
        sdmmc_host_t h = SDMMC_HOST_DEFAULT();
        sdmmc_slot_config_t sc = SDMMC_SLOT_CONFIG_DEFAULT();
        sc.width = 1;
#if SOC_SDMMC_USE_GPIO_MATRIX
        sc.clk = (gpio_num_t)s_p[0];
        sc.cmd = (gpio_num_t)s_p[1];
        sc.d0 = (gpio_num_t)s_p[2];
#endif
        sc.flags |= SDMMC_SLOT_FLAG_INTERNAL_PULLUP;
        e = esp_vfs_fat_sdmmc_mount(MOUNT, &h, &sc, &mc, &s_card);
#endif
#if !CONFIG_IDF_TARGET_ESP32C5   // a bus of its own (the CYDs: SPI3; the C5 has one general SPI bus, the screen's)
    } else if (s_slot == SLOT_SPI) {
        if (!s_spi_up) {
            gpio_set_direction(s_p[3], GPIO_MODE_OUTPUT);   // the card stays deselected while the bus comes up
            gpio_set_level(s_p[3], 1);
            spi_bus_config_t bc = { .mosi_io_num = s_p[2], .miso_io_num = s_p[1], .sclk_io_num = s_p[0],
                                    .quadwp_io_num = -1, .quadhd_io_num = -1, .max_transfer_sz = 4096 };
            if (spi_bus_initialize(SPI3_HOST, &bc, SPI_DMA_CH_AUTO) != ESP_OK) return false;
            s_spi_up = true;
        }
        sdmmc_host_t h = SDSPI_HOST_DEFAULT();
        h.slot = SPI3_HOST;
        sdspi_device_config_t d = SDSPI_DEVICE_CONFIG_DEFAULT();
        d.host_id = SPI3_HOST;
        d.gpio_cs = (gpio_num_t)s_p[3];
        e = esp_vfs_fat_sdspi_mount(MOUNT, &h, &d, &mc, &s_card);
#endif
    } else if (s_slot == SLOT_SHARED) {   // the screen's bus (the caller holds it): its host, the card's select
        int host, cs;
        if (!lcd_sd_slot(&host, &cs)) return false;
        sdmmc_host_t h = SDSPI_HOST_DEFAULT();
        h.slot = host;
        h.max_freq_khz = 10000;   // kind to a bus the screen shares (sdrun's speed on these boards)
        sdspi_device_config_t d = SDSPI_DEVICE_CONFIG_DEFAULT();
        d.host_id = (spi_host_device_t)host;
        d.gpio_cs = (gpio_num_t)cs;
        e = esp_vfs_fat_sdspi_mount(MOUNT, &h, &d, &mc, &s_card);
        if (e != ESP_OK) { gpio_set_direction(cs, GPIO_MODE_OUTPUT); gpio_set_level(cs, 1); }   // off the screen's bus
    }
    if (e != ESP_OK) {
        ESP_LOGI(TAG, "hublog: no card (%s)", esp_err_to_name(e));
        return false;
    }
    ESP_LOGI(TAG, "hublog: card mounted (%s)", s_card->cid.name);
    return true;
}

static void unmount(void) {
    if (s_f) { fclose(s_f); s_f = NULL; }
    if (s_cf) { fclose(s_cf); s_cf = NULL; }
    s_cpath[0] = 0;
    s_ready = false;
    if (s_card) { esp_vfs_fat_sdcard_unmount(MOUNT, s_card); s_card = NULL; }
    s_path[0] = 0;
}

// A new file each boot (and each time a card goes in): murder/log_<n>.txt, one past the highest on the card.
static bool open_log(void) {
    mkdir(DIRNAME, 0777);
    int top = 0;
    DIR *d = opendir(DIRNAME);
    if (d) {
        struct dirent *e;
        while ((e = readdir(d))) {
            int n;
            if (sscanf(e->d_name, "log_%d.txt", &n) == 1 && n > top) top = n;
        }
        closedir(d);
    }
    snprintf(s_path, sizeof(s_path), DIRNAME "/log_%03d.txt", top + 1);
    s_f = fopen(s_path, "a");
    if (!s_f) { ESP_LOGW(TAG, "hublog: can't open %s", s_path); s_path[0] = 0; return false; }
    fprintf(s_f, "# %s\n", s_header);
    fprintf(s_f, "# uptime_s,event,id,name,mac,type,band,count,rssi,temp_c,batt,state\n");
    fflush(s_f);
    fsync(fileno(s_f));
    s_in_file = 0;
    ESP_LOGI(TAG, "hublog: writing %s", s_path);
    return true;
}

// The WiGLE CSV: wigle_<n>.csv, one past the highest on the card (shared ones, .csv.up, count too).
static bool open_csv(void) {
    int top = 0;
    DIR *d = opendir(DIRNAME);
    if (d) {
        struct dirent *e;
        while ((e = readdir(d))) {
            int n;
            if (sscanf(e->d_name, "wigle_%d", &n) == 1 && n > top) top = n;
        }
        closedir(d);
    }
    snprintf(s_cpath, sizeof(s_cpath), DIRNAME "/wigle_%03d.csv", top + 1);
    s_cf = fopen(s_cpath, "a");
    if (!s_cf) { ESP_LOGW(TAG, "hublog: can't open %s", s_cpath); s_cpath[0] = 0; return false; }
    fprintf(s_cf, "WigleWifi-1.6,appRelease=MurderNet,model=MurderNet hub,release=1,device=MurderNet,display=,"
                  "board=ESP32,brand=MurderNet,star=Sol,body=3,subBody=0\n"
                  "MAC,SSID,AuthMode,FirstSeen,Channel,Frequency,RSSI,CurrentLatitude,CurrentLongitude,AltitudeMeters,"
                  "AccuracyMeters,RCOIs,MfgrId,Type\n");
    ESP_LOGI(TAG, "hublog: WiGLE rows to %s", s_cpath);
    return true;
}

/// Every queued WiGLE row onto the card. False when the card stopped answering.
static bool drain_csv(char *row) {
    while (xQueueReceive(s_cq, row, 0) == pdTRUE) {
        if (!s_cf && !open_csv()) return false;
        if (fputs(row, s_cf) < 0 || fputc('\n', s_cf) == EOF) return false;
    }
    return true;
}

static void task(void *arg) {
    (void)arg;
    static char line[HL_LINE];
    static char row[HUBLOG_CSV_LINE];
    uint32_t next_try = now_ms() + 3000, last_sync = now_ms();
    bool dirty = false;
    for (;;) {
        if (!s_ready) {
            // No card: drop what queues up, look again now and then
            while (xQueueReceive(s_q, line, 0) == pdTRUE) s_dropped++;
            while (xQueueReceive(s_cq, row, 0) == pdTRUE) {}
            if ((int32_t)(now_ms() - next_try) >= 0) {
                next_try = now_ms() + RETRY_MS;
                hublog_lock();
                if (mount()) {
                    if (open_log()) s_ready = true;
                    else unmount();
                }
                hublog_unlock();
            }
            vTaskDelay(pdMS_TO_TICKS(1000));
            continue;
        }
        if (s_rot_req != s_rot_done) {
            // Murder Sync: what is queued goes into the old file, then the next file opens
            hublog_lock();
            while (xQueueReceive(s_q, line, 0) == pdTRUE) {
                if (fputs(line, s_f) < 0 || fputc('\n', s_f) == EOF) break;
                s_lines++; s_in_file++;
            }
            if (!drain_csv(row)) { unmount(); hublog_unlock(); next_try = now_ms() + 2000; s_rot_done = s_rot_req; continue; }
            if (s_cf) { fclose(s_cf); s_cf = NULL; s_cpath[0] = 0; }   // the next row starts the next file
            if (s_in_file) {
                fclose(s_f); s_f = NULL;
                if (!open_log()) { unmount(); next_try = now_ms() + 2000; }
                dirty = false;
            }
            hublog_unlock();
            s_rot_done = s_rot_req;
            continue;
        }
        if (xQueueReceive(s_q, line, pdMS_TO_TICKS(200)) == pdTRUE) {
            hublog_lock();
            const bool bad = fputs(line, s_f) < 0 || fputc('\n', s_f) == EOF;
            if (bad) unmount();
            hublog_unlock();
            if (bad) {
                ESP_LOGW(TAG, "hublog: write failed, card gone?");
                next_try = now_ms() + 2000;
                continue;
            }
            s_lines++;
            s_in_file++;
            dirty = true;
        }
        if (uxQueueMessagesWaiting(s_cq)) {
            hublog_lock();
            const bool bad = !drain_csv(row);
            if (bad) unmount();
            hublog_unlock();
            if (bad) {
                ESP_LOGW(TAG, "hublog: WiGLE write failed, card gone?");
                next_try = now_ms() + 2000;
                continue;
            }
            dirty = true;
        }
        if (dirty && now_ms() - last_sync >= SYNC_MS) {
            last_sync = now_ms();
            dirty = false;
            hublog_lock();
            const bool bad = fflush(s_f) != 0 || fsync(fileno(s_f)) != 0 ||
                             (s_cf && (fflush(s_cf) != 0 || fsync(fileno(s_cf)) != 0));
            if (bad) unmount();
            hublog_unlock();
            if (bad) {
                ESP_LOGW(TAG, "hublog: sync failed, card gone?");
                next_try = now_ms() + 2000;
            }
        }
    }
}

static void start(void) {
    if (s_q) return;
#if CONFIG_SPIRAM
    // In PSRAM where there is some (~10 KB): the AWOK's C5 has little internal RAM left once the hub runs, and Bluetooth
    // connections failed with these queues in it (bench 2026-12-16).
    // No PSRAM on the board (the CYDs' builds enable it, their boards have none): internal RAM as before.
    s_q = xQueueCreateWithCaps(Q_LEN, HL_LINE, MALLOC_CAP_SPIRAM);
    if (!s_q) s_q = xQueueCreate(Q_LEN, HL_LINE);
    s_cq = xQueueCreateWithCaps(CQ_LEN, HUBLOG_CSV_LINE, MALLOC_CAP_SPIRAM);
    if (!s_cq) s_cq = xQueueCreate(CQ_LEN, HUBLOG_CSV_LINE);
#else
    s_q = xQueueCreate(Q_LEN, HL_LINE);
    s_cq = xQueueCreate(CQ_LEN, HUBLOG_CSV_LINE);
#endif
    if (!s_q || !s_cq || xTaskCreate(task, "hublog", 4096, NULL, 1, NULL) != pdPASS) {
        ESP_LOGW(TAG, "hublog: no memory");
        s_slot = SLOT_NONE;
    }
}

void hublog_start_sdmmc(int clk, int cmd, int d0) {
    if (s_slot != SLOT_NONE) return;
    s_slot = SLOT_SDMMC;
    s_p[0] = clk; s_p[1] = cmd; s_p[2] = d0;
    start();
}

void hublog_start_spi(int sck, int miso, int mosi, int cs) {
    if (s_slot != SLOT_NONE) return;
    s_slot = SLOT_SPI;
    s_p[0] = sck; s_p[1] = miso; s_p[2] = mosi; s_p[3] = cs;
    start();
}

void hublog_start_shared(void) {
    if (s_slot != SLOT_NONE) return;
    s_slot = SLOT_SHARED;
    start();
}

void hublog_set_header(const char *header) { snprintf(s_header, sizeof(s_header), "%s", header); }
bool hublog_ready(void) { return s_ready; }
const char *hublog_file(void) { return s_ready ? s_path : ""; }
uint32_t hublog_lines(void) { return s_lines; }
uint32_t hublog_dropped(void) { return s_dropped; }

bool hublog_csv(const char *row) {
    if (!s_cq || !s_ready) return false;
    char r[HUBLOG_CSV_LINE];
    snprintf(r, sizeof(r), "%s", row);
    return xQueueSend(s_cq, r, 0) == pdTRUE;
}

const char *hublog_csv_file(void) { return s_ready && s_cf ? s_cpath : ""; }

bool hublog_rotate(void) {
    if (!s_q || !s_ready) return false;
    uint32_t want = ++s_rot_req;
    for (int i = 0; i < 100 && (int32_t)(s_rot_done - want) < 0; i++) vTaskDelay(pdMS_TO_TICKS(20));
    return s_ready;
}

void hublog_printf(const char *fmt, ...) {
    if (!s_q || !s_ready) return;
    char line[HL_LINE];
    int n = snprintf(line, sizeof(line), "%lu,", (unsigned long)(now_ms() / 1000));
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line + n, sizeof(line) - n, fmt, ap);
    va_end(ap);
    if (xQueueSend(s_q, line, 0) != pdTRUE) s_dropped++;
}
#endif
