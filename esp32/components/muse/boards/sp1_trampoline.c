/* SP1 trampoline counting task: polls the QMI8658 at ~100 Hz in the
 * counting config (+/-4 g, 125 Hz ODR) and runs the frozen v1 recipe
 * (sp1_count.h). Counts and session summaries go to serial (tag sp1);
 * a rest-magnitude line every 5 s proves the IMU is alive and sane.
 * Priority 7: above the input task (6) so UI/audio can't starve it. */
#include "sp1_trampoline.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "qmi8658_motion.h"
#include "sp1_count.h"

static const char *TAG = "sp1";
static i2c_master_bus_handle_t s_bus;

static void trampoline_task(void *arg)
{
    (void)arg;
    esp_err_t err = muse_qmi8658_enable_counting(s_bus);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "QMI8658 counting enable failed: %s", esp_err_to_name(err));
        vTaskDelete(NULL);
        return;
    }
    ESP_LOGI(TAG, "counting armed: +/-4g 125Hz ODR, arm<0.80g count>1.40g "
                  "lockout 300ms auto-end 20s discard<5");
    sp1_count_t count;
    sp1_count_init(&count);
    uint32_t last_rest_log_ms = 0;
    uint32_t i2c_errors = 0;
    TickType_t wake = xTaskGetTickCount();
    for (;;) {
        vTaskDelayUntil(&wake, pdMS_TO_TICKS(10));
        muse_motion_sample_t a;
        err = muse_qmi8658_read(&a);
        if (err == ESP_ERR_NOT_FINISHED) continue;
        uint32_t now_ms = (uint32_t)(esp_timer_get_time() / 1000);
        if (err != ESP_OK) {
            if (++i2c_errors % 100 == 1)
                ESP_LOGW(TAG, "IMU read error %s (total %u)",
                         esp_err_to_name(err), (unsigned)i2c_errors);
            continue;
        }
        int32_t mag = sp1_magnitude_mg(a.x, a.y, a.z);
        if (a.x > 3900 || a.x < -3900 || a.y > 3900 || a.y < -3900 ||
            a.z > 3900 || a.z < -3900)
            ESP_LOGW(TAG, "axis near +/-4g saturation: %d %d %d mg", a.x, a.y, a.z);
        sp1_session_t ended;
        unsigned ev = sp1_count_update(&count, mag, now_ms, &ended);
        if (ev & SP1_EV_SESSION_END)
            ESP_LOGI(TAG, "session end: %u bounces, %u ms, peak %d mg%s",
                     (unsigned)ended.count, (unsigned)ended.duration_ms,
                     (int)ended.peak_mg, ended.discarded ? " (discarded <5)" : "");
        if (ev & SP1_EV_COUNTED)
            ESP_LOGI(TAG, "count %u (mag %d mg, t=%u ms)",
                     (unsigned)count.count, (int)mag, (unsigned)now_ms);
        if (!count.active && now_ms - last_rest_log_ms >= 5000) {
            last_rest_log_ms = now_ms;
            ESP_LOGI(TAG, "rest mag %d mg (x %d y %d z %d)", (int)mag, a.x, a.y, a.z);
        }
    }
}

esp_err_t sp1_trampoline_start(i2c_master_bus_handle_t bus)
{
    s_bus = bus;
    return xTaskCreatePinnedToCore(trampoline_task, "sp1_count", 4096, NULL, 7,
                                   NULL, 1) == pdPASS ? ESP_OK : ESP_FAIL;
}
