/* SP1 HA surface phase 1 (Matty-mediated, no HA protocol/token on
 * device):
 *  - display.card: alert overlay, queue cap 4, same-id replaces,
 *    tap/swipe-down dismiss, TTL auto-expire, optional chirp.
 *  - display.status: persistent status content (title + lines),
 *    shown on Settings > SP1 > HA status, updated in place,
 *    persisted in NVS ("sp1"/"disp_status").
 *  - display.clear: cards (one by id, or all), optionally status.
 * All functions callable from any task. */
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

#define SP1_CARD_MAX 4
#define SP1_CARD_TITLE_MAX 64
#define SP1_CARD_BODY_MAX 192
#define SP1_CARD_ID_MAX 32
#define SP1_STATUS_TITLE_MAX 64
#define SP1_STATUS_LINES_MAX 8
#define SP1_STATUS_LINE_MAX 64

typedef enum {
    SP1_SEV_INFO = 0,
    SP1_SEV_OK,
    SP1_SEV_WARN,
    SP1_SEV_ALERT,
} sp1_severity_t;

typedef struct {
    char id[SP1_CARD_ID_MAX];
    char title[SP1_CARD_TITLE_MAX];
    char body[SP1_CARD_BODY_MAX];
    char icon[16]; /* bell|info|warn|ok|home|"" */
    sp1_severity_t severity;
    uint32_t ttl_s; /* 0 = until dismissed */
    bool chime;
} sp1_card_t;

typedef struct {
    char title[SP1_STATUS_TITLE_MAX];
    char lines[SP1_STATUS_LINES_MAX][SP1_STATUS_LINE_MAX];
    int n_lines;
    uint32_t updated_uptime_s; /* 0 = never / restored from NVS */
    bool set;
} sp1_display_status_t;

esp_err_t sp1_display_start(void);

/* Queue/show a card (newest on top; same non-empty id replaces).
 * Returns queue depth. */
int sp1_display_card_push(const sp1_card_t *card);
/* Dismiss top card (tap). Returns remaining depth. */
int sp1_display_card_dismiss(void);
/* Clear one card by id, or all when id NULL/empty. Returns depth. */
int sp1_display_card_clear(const char *id);
int sp1_display_card_depth(void);
bool sp1_display_card_visible(void);

void sp1_display_status_set(const char *title, const char *const *lines,
                            int n_lines);
void sp1_display_status_clear(void);
void sp1_display_status_get(sp1_display_status_t *out);
