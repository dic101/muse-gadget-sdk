/* Polyphonic tone synthesizer for Tilt-a-tron games on P1 (dic101/puck-lab#20, Option A).
 * Runs on a PSRAM-stack task writing 20 ms chunks through muse_audio_write_chained(),
 * yielding immediately whenever Muse voice leaves IDLE or rests the codecs.
 * Zero changes to muse_voice.c. */
#include "tat_audio.h"

#include <math.h>
#include <string.h>

#ifndef TAT_HOST_BUILD
#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/portmacro.h"
#include "freertos/task.h"
#include "muse_audio.h"
#include "muse_mem.h"
#include "muse_settings.h"
#include "muse_state.h"
#include "muse_voice.h"
#endif

#define ATTACK_SAMPLES  ((TAT_AUDIO_RATE * 3) / 1000)   /* 3 ms linear attack */
#define RELEASE_SAMPLES ((TAT_AUDIO_RATE * 5) / 1000)   /* 5 ms linear release */
#define MAX_VOICE_PEAK  9000.0f
#define MIX_CLAMP       28000.0f

void tat_audio_synth_init(tat_audio_synth_t *sy)
{
    if (!sy) return;
    memset(sy, 0, sizeof(*sy));
    sy->noise_state = 0x12345678u;
}

void tat_audio_synth_clear(tat_audio_synth_t *sy)
{
    if (!sy) return;
    uint32_t ns = sy->noise_state ? sy->noise_state : 0x12345678u;
    memset(sy->voices, 0, sizeof(sy->voices));
    sy->noise_state = ns;
}

void tat_audio_synth_add(tat_audio_synth_t *sy, const tat_tone_t *t, int console_vol)
{
    if (!sy || !t || console_vol <= 0 || t->ms == 0) return;
    if (console_vol > 3) console_vol = 3;
    float vol = t->volume;
    if (vol <= 0.0f) return;
    if (vol > 1.0f) vol = 1.0f;

    int slot = -1;
    uint32_t oldest_age = UINT32_MAX;
    for (int i = 0; i < TAT_AUDIO_MAX_VOICES; i++) {
        if (!sy->voices[i].active) {
            slot = i;
            break;
        }
        if (sy->voices[i].age < oldest_age) {
            oldest_age = sy->voices[i].age;
            slot = i;
        }
    }
    if (slot < 0) slot = 0;

    uint32_t total = ((uint32_t)t->ms * TAT_AUDIO_RATE) / 1000u;
    if (total == 0) total = 1;
    uint32_t delay = ((uint32_t)t->delay_ms * TAT_AUDIO_RATE) / 1000u;

    sy->voices[slot] = (tat_audio_voice_t){
        .active = true,
        .wave = t->wave,
        .f0 = t->f0 > 0.0f ? t->f0 : 1.0f,
        .f1 = t->f1 > 0.0f ? t->f1 : 0.0f,
        .delay_samples = delay,
        .total_samples = total,
        .pos_samples = 0,
        .phase = 0.0f,
        .amp = vol * ((float)console_vol / 3.0f) * MAX_VOICE_PEAK,
        .age = ++sy->seq,
    };
}

bool tat_audio_synth_has_active(const tat_audio_synth_t *sy)
{
    if (!sy) return false;
    for (int i = 0; i < TAT_AUDIO_MAX_VOICES; i++) {
        if (sy->voices[i].active) return true;
    }
    return false;
}

static inline float next_noise(uint32_t *st)
{
    uint32_t x = *st ? *st : 0x12345678u;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    *st = x;
    return ((float)(x & 0xFFFFu) / 32767.5f) - 1.0f;
}

size_t tat_audio_synth_render(tat_audio_synth_t *sy, int16_t *out, size_t frames)
{
    if (!sy || !out || frames == 0) return 0;

    for (size_t i = 0; i < frames; i++) {
        float acc = 0.0f;
        for (int v = 0; v < TAT_AUDIO_MAX_VOICES; v++) {
            tat_audio_voice_t *vo = &sy->voices[v];
            if (!vo->active) continue;
            if (vo->delay_samples > 0) {
                vo->delay_samples--;
                continue;
            }
            if (vo->pos_samples >= vo->total_samples) {
                vo->active = false;
                continue;
            }

            float frac = (float)vo->pos_samples / (float)vo->total_samples;
            float f = (vo->f1 > 0.0f) ? (vo->f0 + (vo->f1 - vo->f0) * frac) : vo->f0;

            float s = 0.0f;
            if (vo->wave == TAT_SQUARE) {
                s = (vo->phase < 0.5f) ? 1.0f : -1.0f;
            } else if (vo->wave == TAT_TRIANGLE) {
                s = 4.0f * fabsf(vo->phase - 0.5f) - 1.0f;
            } else {
                s = next_noise(&sy->noise_state);
            }

            float env = 1.0f;
            if (vo->pos_samples < ATTACK_SAMPLES) {
                env = (float)vo->pos_samples / (float)ATTACK_SAMPLES;
            }
            uint32_t rem = vo->total_samples - vo->pos_samples;
            if (rem < RELEASE_SAMPLES) {
                float r = (float)rem / (float)RELEASE_SAMPLES;
                if (r < env) env = r;
            }

            acc += s * env * vo->amp;

            vo->phase += f / (float)TAT_AUDIO_RATE;
            if (vo->phase >= 1.0f) vo->phase -= floorf(vo->phase);
            vo->pos_samples++;
            if (vo->pos_samples >= vo->total_samples) {
                vo->active = false;
            }
        }

        if (acc > MIX_CLAMP) acc = MIX_CLAMP;
        else if (acc < -MIX_CLAMP) acc = -MIX_CLAMP;
        out[i] = (int16_t)acc;
    }

    size_t active = 0;
    for (int v = 0; v < TAT_AUDIO_MAX_VOICES; v++) {
        if (sy->voices[v].active) active++;
    }
    return active;
}

#ifndef TAT_HOST_BUILD

static const char *TAG = "tat_audio";

static EXT_RAM_BSS_ATTR tat_audio_synth_t s_synth;
static EXT_RAM_BSS_ATTR int16_t s_pcm[MUSE_AUDIO_CHUNK];
static portMUX_TYPE s_synth_mux = portMUX_INITIALIZER_UNLOCKED;
static TaskHandle_t s_audio_task;
static bool s_inited;

static void tat_audio_task(void *arg)
{
    (void)arg;
    for (;;) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        bool yielded = false;
        for (;;) {
            if (muse_state_mode(NULL) != MUSE_MODE_IDLE ||
                muse_voice_resting() ||
                !muse_settings_speaker_on()) {
                portENTER_CRITICAL(&s_synth_mux);
                tat_audio_synth_clear(&s_synth);
                portEXIT_CRITICAL(&s_synth_mux);
                yielded = true;
                break;
            }

            bool rendered = false;
            size_t active = 0;
            portENTER_CRITICAL(&s_synth_mux);
            if (tat_audio_synth_has_active(&s_synth)) {
                rendered = true;
                active = tat_audio_synth_render(&s_synth, s_pcm, MUSE_AUDIO_CHUNK);
            }
            portEXIT_CRITICAL(&s_synth_mux);

            if (rendered) {
                (void)muse_audio_write_chained(s_pcm, MUSE_AUDIO_CHUNK);
            }
            if (active == 0) {
                /* Render completed or was stopped: flush one silent tail chunk if still idle. */
                if (!yielded && muse_state_mode(NULL) == MUSE_MODE_IDLE && !muse_voice_resting()) {
                    memset(s_pcm, 0, sizeof(s_pcm));
                    (void)muse_audio_write_chained(s_pcm, MUSE_AUDIO_CHUNK);
                }
                break;
            }
        }
    }
}

void tat_audio_play(const tat_tone_t *t, int console_vol)
{
    if (!t || console_vol <= 0 || t->ms == 0) return;
    if (muse_state_mode(NULL) != MUSE_MODE_IDLE || muse_voice_resting()) return;

    if (!s_inited) {
        tat_audio_synth_init(&s_synth);
        s_inited = true;
    }
    if (!s_audio_task) {
        BaseType_t ok = xTaskCreatePinnedToCoreWithCaps(
            tat_audio_task, "tat_audio", 4096, NULL, 3, &s_audio_task,
            MUSE_AUDIO_CORE, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (ok != pdPASS) {
            ESP_LOGW(TAG, "task create failed");
            return;
        }
    }

    portENTER_CRITICAL(&s_synth_mux);
    tat_audio_synth_add(&s_synth, t, console_vol);
    portEXIT_CRITICAL(&s_synth_mux);
    xTaskNotifyGive(s_audio_task);
}

void tat_audio_stop(void)
{
    if (!s_inited) return;
    portENTER_CRITICAL(&s_synth_mux);
    tat_audio_synth_clear(&s_synth);
    portEXIT_CRITICAL(&s_synth_mux);
}

#else

void tat_audio_play(const tat_tone_t *t, int console_vol)
{
    (void)t;
    (void)console_vol;
}

void tat_audio_stop(void) {}

#endif
