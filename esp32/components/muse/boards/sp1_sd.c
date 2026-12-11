/* SP1 microSD (TF) probe, Waveshare ESP32-S3-Touch-AMOLED-1.8.
 * Pins per Waveshare docs: SCK=GPIO2, MOSI/CMD=GPIO1, MISO/D0=GPIO3,
 * CS on TCA9554 EXIO7 (SPI mode). SDMMC 1-bit uses CLK/CMD/D0 only.
 * Mounts FAT at /sdcard, never formats. Status for Settings > SP1. */
#include "sp1_sd.h"
#include <dirent.h>
#include <stdio.h>
#include <string.h>
#include "driver/sdmmc_host.h"
#include "esp_log.h"
#include "esp_vfs_fat.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "sdmmc_cmd.h"

static const char *TAG = "sp1-sd";
static char s_status[64] = "probing...";
static bool s_mounted;

bool sp1_sd_mounted(void) { return s_mounted; }
void sp1_sd_status(char *buf, int n) { snprintf(buf, n, "%s", s_status); }

static void probe_task(void *arg)
{
    (void)arg;
    vTaskDelay(pdMS_TO_TICKS(3000)); /* let Wi-Fi/BLE settle first */
    sdmmc_host_t host = SDMMC_HOST_DEFAULT();
    host.max_freq_khz = SDMMC_FREQ_DEFAULT;
    sdmmc_slot_config_t slot = SDMMC_SLOT_CONFIG_DEFAULT();
    slot.width = 1;
    slot.clk = 2;
    slot.cmd = 1;
    slot.d0 = 3;
    slot.flags |= SDMMC_SLOT_FLAG_INTERNAL_PULLUP;
    const esp_vfs_fat_sdmmc_mount_config_t cfg = {
        .format_if_mount_failed = false,
        .max_files = 4,
        .allocation_unit_size = 16 * 1024,
    };
    sdmmc_card_t *card = NULL;
    esp_err_t err = esp_vfs_fat_sdmmc_mount("/sdcard", &host, &slot, &cfg, &card);
    if (err != ESP_OK || !card) {
        /* Mount fail may be exFAT (FR_NO_FILESYSTEM): probe the card
         * raw so Settings still shows capacity. Never format. */
        ESP_LOGW(TAG, "SD mount failed: %s; raw probe", esp_err_to_name(err));
        sdmmc_host_t h2 = SDMMC_HOST_DEFAULT();
        sdmmc_slot_config_t s2 = SDMMC_SLOT_CONFIG_DEFAULT();
        s2.width = 1; s2.clk = 2; s2.cmd = 1; s2.d0 = 3;
        s2.flags |= SDMMC_SLOT_FLAG_INTERNAL_PULLUP;
        sdmmc_card_t raw = {0};
        esp_err_t e2 = sdmmc_host_init();
        if (e2 == ESP_OK) e2 = sdmmc_host_init_slot(SDMMC_HOST_SLOT_1, &s2);
        if (e2 == ESP_OK) e2 = sdmmc_card_init(&h2, &raw);
        if (e2 == ESP_OK) {
            uint64_t mb = ((uint64_t)raw.csd.capacity) * raw.csd.sector_size / (1024 * 1024);
            snprintf(s_status, sizeof(s_status), "%llu MB, no FAT (exFAT?)",
                     (unsigned long long)mb);
            ESP_LOGW(TAG, "SD raw ok: %s name=%s", s_status, raw.cid.name);
        } else {
            snprintf(s_status, sizeof(s_status), "no card (%s)", esp_err_to_name(e2));
            ESP_LOGW(TAG, "SD raw probe failed: %s", esp_err_to_name(e2));
        }
        sdmmc_host_deinit();
        vTaskDelete(NULL);
        return;
    }
    s_mounted = true;
    uint64_t mb = ((uint64_t)card->csd.capacity) * card->csd.sector_size / (1024 * 1024);
    int files = 0;
    DIR *d = opendir("/sdcard");
    if (d) {
        struct dirent *e;
        while ((e = readdir(d)) != NULL) {
            if (e->d_name[0] != '.') files++;
        }
        closedir(d);
    }
    snprintf(s_status, sizeof(s_status), "%llu MB, %d root entries",
             (unsigned long long)mb, files);
    ESP_LOGI(TAG, "SD mounted: %s name=%s", s_status, card->cid.name);
    vTaskDelete(NULL);
}

esp_err_t sp1_sd_start(void)
{
    BaseType_t ok = xTaskCreatePinnedToCoreWithCaps(
        probe_task, "sp1_sd", 8192, NULL, 3, NULL, 0,
        MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    return ok == pdPASS ? ESP_OK : ESP_FAIL;
}
