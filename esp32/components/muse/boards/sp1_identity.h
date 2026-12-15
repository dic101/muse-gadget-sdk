/* SP1 athlete identity + Mini sync (ChowGym #104, epic #100 slice 4).
 *
 * The P1 used to send a trampoline session only to Matty. This module gives
 * the puck the same athlete identity the Mini registry holds (ChowGym #101):
 * a cached athlete list read from the Mini, a PIN check for athletes that
 * have one, a guest profile, and an NVS-backed offline queue that posts each
 * finished trampoline session once (idempotent by its own session UUID).
 *
 * The Mini is reached over the saved Wi-Fi at MiniBaseURL (default the prod
 * display service :3335):
 *   GET  /api/athletes
 *   POST /api/athletes/:id/verify   {pin}
 *   POST /api/athletes              {id, displayName, guest:true}
 *   POST /api/sessions              {sessionUUID, athleteID, ...}
 *
 * All NVS work runs on internal-stack callers (start, UI and count tasks);
 * the worker task is internal-stack too, so NVS + HTTP stay safe on the S3.
 * The PSRAM-sized caches use EXT_RAM_BSS_ATTR to keep internal RAM free.
 */
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

#define SP1_IDENTITY_MAX_ATHLETES 16
#define SP1_IDENTITY_MAX_PENDING 8

#define SP1_IDENTITY_MINI_URL_DEFAULT "http://10.0.0.61:3335"

/* Trampoline climb (the phone's course, Atlanta Skyline): one jump = one
 * floor, 399 jumps completes it. A finished P1 session sets the athlete's
 * PB on the Mini (Mini derives PB from courseID + finished + time). */
#define SP1_COURSE_ID "atlanta-skyline"
#define SP1_COURSE_NAME "Atlanta Skyline"
#define SP1_COURSE_JUMPS 399u

typedef struct {
    char id[40];
    char name[40];
    bool has_pin;
} sp1_athlete_t;

typedef struct {
    char session_uuid[37];
    char athlete_id[40];
    char athlete_name[40];
    bool is_guest;
    uint32_t duration_ms;
    uint32_t count;
    int32_t peak_mg;
    int64_t started_s;      /* epoch seconds, 0 if the clock was not set */
    int64_t ended_s;
} sp1_pending_session_t;

typedef enum {
    SP1_VERIFY_IDLE = 0,
    SP1_VERIFY_WORKING,
    SP1_VERIFY_OK,
    SP1_VERIFY_WRONG_PIN,
    SP1_VERIFY_OFFLINE,
} sp1_verify_state_t;

/* Init NVS-backed cache and start the network/flush worker. Call once from
 * board init (internal stack). Safe to re-run. */
esp_err_t sp1_identity_start(void);

/* UI refresh hook, called from the worker task when the athlete list or a
 * verify result changes. It must be safe to call from any task. */
void sp1_identity_set_ui_notify(void (*fn)(void));

/* Snapshot of the cached Mini athletes. Returns how many were copied. */
int sp1_identity_athletes(sp1_athlete_t *out, int max);
int sp1_identity_athlete_count(void);

/* Ask the worker to pull /api/athletes now (also runs automatically when
 * Wi-Fi comes up or when the picker opens). */
bool sp1_identity_request_refresh(void);
bool sp1_identity_fetch_ok(void);

/* Stable local guest profile ID (created once and kept in NVS). */
const char *sp1_identity_guest_id(void);

/* Last selected athlete for the voice/trampoline.start path. False if never
 * selected (callers then use the guest profile). */
bool sp1_identity_last_selection(char *id, int id_cap, char *name, int name_cap,
                                 bool *is_guest);
/* Persist the picked athlete as the default (called from the LVGL task). */
void sp1_identity_remember_selection(const char *id, const char *name, bool is_guest);

/* Async 4-digit PIN check against POST /api/athletes/:id/verify.
 * Request copies the id + pin, returns false if the worker queue is full. */
bool sp1_identity_request_verify(const char *athlete_id, const char *pin);
/* Poll and consume a terminal result (OK / WRONG_PIN / OFFLINE); WORKING is
 * returned without consuming it. */
sp1_verify_state_t sp1_identity_poll_verify(void);
void sp1_identity_reset_verify(void);
bool sp1_identity_verify_busy(void);

/* Queue one finished, kept trampoline session and wake the worker to post it.
 * The UUID is generated here; idempotent re-send is the Mini's guarantee.
 * Called from the count task after a session ends. */
void sp1_identity_enqueue_session(const char *athlete_id, const char *athlete_name,
                                  bool is_guest, uint32_t duration_ms,
                                  uint32_t count, int32_t peak_mg,
                                  int64_t started_s, int64_t ended_s);

/* Pending offline queue size and base URL, for status/debug. */
int sp1_identity_pending_count(void);
const char *sp1_identity_base_url(void);
