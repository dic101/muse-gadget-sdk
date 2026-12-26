/* Polyphonic tone synthesizer for Tilt-a-tron games on P1 (dic101/puck-lab#20, Option A).
 * Pure C synth core builds on both ESP32 (ES8311 via muse_audio_write_chained)
 * and macOS host tests (TAT_HOST_BUILD). */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "tat/tat_api.h"

#ifdef __cplusplus
extern "C" {
#endif

#define TAT_AUDIO_RATE       16000
#define TAT_AUDIO_MAX_VOICES 6

typedef struct {
    bool active;
    uint8_t wave;
    float f0;
    float f1;
    uint32_t delay_samples;
    uint32_t total_samples;
    uint32_t pos_samples;
    float phase;
    float amp;
    uint32_t age;
} tat_audio_voice_t;

typedef struct {
    tat_audio_voice_t voices[TAT_AUDIO_MAX_VOICES];
    uint32_t seq;
    uint32_t noise_state;
} tat_audio_synth_t;

/* Pure synth core (host + target). */
void tat_audio_synth_init(tat_audio_synth_t *sy);
void tat_audio_synth_clear(tat_audio_synth_t *sy);
void tat_audio_synth_add(tat_audio_synth_t *sy, const tat_tone_t *t, int console_vol);
bool tat_audio_synth_has_active(const tat_audio_synth_t *sy);
/* Renders `frames` mono 16 kHz samples into `out`. Returns active voice count remaining. */
size_t tat_audio_synth_render(tat_audio_synth_t *sy, int16_t *out, size_t frames);

/* ESP32 ES8311 playback runner (no-ops on host build). */
void tat_audio_play(const tat_tone_t *t, int console_vol);
void tat_audio_stop(void);

#ifdef __cplusplus
}
#endif
