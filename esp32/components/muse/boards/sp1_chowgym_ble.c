/* ChowGym-Trampoline NimBLE GATT companion service. See sp1_chowgym_ble.h.
 * Frozen protocol: dic101/puck-lab trampoline-mvp2-ble.ino + DECISION-4.md,
 * dic101/ChowGym TrampolineClient.swift. */
#include "sp1_chowgym_ble.h"
#include "sp1_chowgym_proto.h"
#include "sp1_trampoline.h"

#include <stdatomic.h>
#include <string.h>

#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/portmacro.h"
#include "host/ble_gap.h"
#include "host/ble_gatt.h"
#include "host/ble_hs.h"
#include "host/ble_hs_mbuf.h"
#include "host/ble_uuid.h"
#include "muse_state.h"

static const char *TAG = "sp1-cg-ble";

#define DISCONNECT_GRACE_MS 10000u
#define NOTIFY_PERIOD_MS    1000u
#define CTRL_QUEUE_LEN      8u

/* 128-bit UUIDs matching sp1_chowgym_proto.c (LE byte order). */
static const ble_uuid128_t SVC_UUID = BLE_UUID128_INIT(
    0x4b, 0x91, 0x31, 0xc3, 0xc9, 0xc5, 0xcc, 0x8f,
    0x9e, 0x45, 0xb5, 0x1f, 0x01, 0xc2, 0xaf, 0x4f);
static const ble_uuid128_t JUMP_UUID = BLE_UUID128_INIT(
    0xa8, 0x26, 0x1b, 0x36, 0x07, 0xea, 0xf5, 0xb7,
    0x88, 0x46, 0xe1, 0x36, 0x3e, 0x48, 0xb5, 0xbe);
static const ble_uuid128_t CTRL_UUID = BLE_UUID128_INIT(
    0xa8, 0x26, 0x1b, 0x36, 0x07, 0xea, 0xf5, 0xb7,
    0x88, 0x46, 0xe1, 0x36, 0x3f, 0x48, 0xb5, 0xbe);
static const ble_uuid128_t RAW_UUID = BLE_UUID128_INIT(
    0xa8, 0x26, 0x1b, 0x36, 0x07, 0xea, 0xf5, 0xb7,
    0x88, 0x46, 0xe1, 0x36, 0x40, 0x48, 0xb5, 0xbe);
static const ble_uuid128_t STATS_UUID = BLE_UUID128_INIT(
    0xa8, 0x26, 0x1b, 0x36, 0x07, 0xea, 0xf5, 0xb7,
    0x88, 0x46, 0xe1, 0x36, 0x41, 0x48, 0xb5, 0xbe);

static uint16_t s_jump_handle;
static uint16_t s_ctrl_handle;
static uint16_t s_raw_handle;
static uint16_t s_stats_handle;

static volatile uint16_t s_conn_handle = BLE_HS_CONN_HANDLE_NONE;
static volatile bool s_jump_sub;
static volatile bool s_stats_sub;
static volatile bool s_raw_sub;
static volatile bool s_chowgym_touched;

static volatile bool s_disconnect_pending;
static volatile uint32_t s_disconnect_at_ms;

static bool s_raw_enabled;
static uint32_t s_raw_end_ms;  /* 0 = until disabled */
static uint32_t s_last_notify_ms;
static atomic_bool s_state_dirty = ATOMIC_VAR_INIT(false);

static void (*s_refresh_adv)(void);
static void (*s_adv_fast)(const char *why);

/* Lock-free/spinlock SPSC ring from NimBLE host task -> trampoline_task. */
typedef struct {
    uint8_t len;
    uint8_t data[SP1_CHOWGYM_CTRL_MAX_WRITE];
} ctrl_cmd_t;

static portMUX_TYPE s_q_lock = portMUX_INITIALIZER_UNLOCKED;
static ctrl_cmd_t s_ctrl_q[CTRL_QUEUE_LEN];
static uint8_t s_q_head;
static uint8_t s_q_tail;

static uint32_t ble_now_ms(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

static bool enqueue_ctrl(const uint8_t *data, uint16_t len)
{
    if (len == 0 || len > SP1_CHOWGYM_CTRL_MAX_WRITE) {
        ESP_LOGW(TAG, "BLE: ignored control write (bad length %u)", (unsigned)len);
        return false;
    }
    bool ok = false;
    portENTER_CRITICAL(&s_q_lock);
    uint8_t next = (uint8_t)((s_q_head + 1u) % CTRL_QUEUE_LEN);
    if (next != s_q_tail) {
        s_ctrl_q[s_q_head].len = (uint8_t)len;
        memcpy(s_ctrl_q[s_q_head].data, data, len);
        s_q_head = next;
        ok = true;
    }
    portEXIT_CRITICAL(&s_q_lock);
    if (!ok) {
        ESP_LOGW(TAG, "BLE: ignored control write (queue full)");
    }
    return ok;
}

static bool dequeue_ctrl(ctrl_cmd_t *out)
{
    bool ok = false;
    portENTER_CRITICAL(&s_q_lock);
    if (s_q_tail != s_q_head) {
        *out = s_ctrl_q[s_q_tail];
        s_q_tail = (uint8_t)((s_q_tail + 1u) % CTRL_QUEUE_LEN);
        ok = true;
    }
    portEXIT_CRITICAL(&s_q_lock);
    return ok;
}

/* ---- GATT access callback (no enc/auth: ChowGym connects unbonded) ---- */

static int jump_access(uint16_t conn, uint16_t attr,
                       struct ble_gatt_access_ctxt *ctxt, void *arg)
{
    (void)conn; (void)attr; (void)arg;
    if (ctxt->op != BLE_GATT_ACCESS_OP_READ_CHR) return BLE_ATT_ERR_UNLIKELY;
    sp1_ble_snapshot_t snap;
    sp1_trampoline_ble_snapshot(&snap);
    uint8_t payload[SP1_CHOWGYM_JUMP_LEN];
    sp1_chowgym_pack_jump(payload, snap.count, snap.elapsed_s, (uint8_t)snap.wire_state);
    return os_mbuf_append(ctxt->om, payload, sizeof(payload)) == 0
        ? 0 : BLE_ATT_ERR_INSUFFICIENT_RES;
}

static int ctrl_access(uint16_t conn, uint16_t attr,
                       struct ble_gatt_access_ctxt *ctxt, void *arg)
{
    (void)conn; (void)attr; (void)arg;
    if (ctxt->op == BLE_GATT_ACCESS_OP_READ_CHR) {
        sp1_ble_snapshot_t snap;
        sp1_trampoline_ble_snapshot(&snap);
        uint8_t payload[SP1_CHOWGYM_CTRL_LEN];
        sp1_chowgym_pack_ctrl(payload, snap.arm_mg, snap.trig_mg, snap.lockout_ms);
        return os_mbuf_append(ctxt->om, payload, sizeof(payload)) == 0
            ? 0 : BLE_ATT_ERR_INSUFFICIENT_RES;
    }
    if (ctxt->op == BLE_GATT_ACCESS_OP_WRITE_CHR) {
        uint16_t total = OS_MBUF_PKTLEN(ctxt->om);
        if (total == 0 || total > SP1_CHOWGYM_CTRL_MAX_WRITE) {
            ESP_LOGW(TAG, "BLE: ignored control write (bad length %u)", (unsigned)total);
            return 0;
        }
        uint8_t buf[SP1_CHOWGYM_CTRL_MAX_WRITE];
        uint16_t out_len = 0;
        int rc = ble_hs_mbuf_to_flat(ctxt->om, buf, total, &out_len);
        if (rc != 0) return BLE_ATT_ERR_UNLIKELY;
        s_chowgym_touched = true;
        (void)enqueue_ctrl(buf, out_len);
        return 0;
    }
    return BLE_ATT_ERR_UNLIKELY;
}

static int raw_access(uint16_t conn, uint16_t attr,
                      struct ble_gatt_access_ctxt *ctxt, void *arg)
{
    (void)conn; (void)attr; (void)ctxt; (void)arg;
    return BLE_ATT_ERR_UNLIKELY;
}

static int stats_access(uint16_t conn, uint16_t attr,
                        struct ble_gatt_access_ctxt *ctxt, void *arg)
{
    (void)conn; (void)attr; (void)arg;
    if (ctxt->op != BLE_GATT_ACCESS_OP_READ_CHR) return BLE_ATT_ERR_UNLIKELY;
    sp1_ble_snapshot_t snap;
    sp1_trampoline_ble_snapshot(&snap);
    uint8_t payload[SP1_CHOWGYM_STATS_LEN];
    sp1_chowgym_pack_stats(payload, snap.last_airtime_ms, snap.last_peak_g_mg,
                           snap.max_height_mm, snap.max_peak_g_mg);
    return os_mbuf_append(ctxt->om, payload, sizeof(payload)) == 0
        ? 0 : BLE_ATT_ERR_INSUFFICIENT_RES;
}

static const struct ble_gatt_chr_def s_chrs[] = {
    {
        .uuid = &JUMP_UUID.u,
        .access_cb = jump_access,
        .flags = BLE_GATT_CHR_F_READ | BLE_GATT_CHR_F_NOTIFY,
        .val_handle = &s_jump_handle,
    },
    {
        .uuid = &CTRL_UUID.u,
        .access_cb = ctrl_access,
        .flags = BLE_GATT_CHR_F_READ | BLE_GATT_CHR_F_WRITE,
        .val_handle = &s_ctrl_handle,
    },
    {
        .uuid = &RAW_UUID.u,
        .access_cb = raw_access,
        .flags = BLE_GATT_CHR_F_NOTIFY,
        .val_handle = &s_raw_handle,
    },
    {
        .uuid = &STATS_UUID.u,
        .access_cb = stats_access,
        .flags = BLE_GATT_CHR_F_READ | BLE_GATT_CHR_F_NOTIFY,
        .val_handle = &s_stats_handle,
    },
    { 0 },
};

static const struct ble_gatt_svc_def s_svcs[] = {
    {
        .type = BLE_GATT_SVC_TYPE_PRIMARY,
        .uuid = &SVC_UUID.u,
        .characteristics = s_chrs,
    },
    { 0 },
};

/* ---- Control command application (trampoline_task context) ---- */

static void apply_ctrl(const ctrl_cmd_t *raw, uint32_t now_ms)
{
    sp1_ble_snapshot_t snap;
    sp1_trampoline_ble_snapshot(&snap);
    sp1_chowgym_cmd_t cmd;
    const char *why = NULL;
    if (!sp1_chowgym_parse_ctrl(raw->data, raw->len, (uint8_t)snap.wire_state,
                                &cmd, &why)) {
        uint8_t op = raw->len > 0 ? raw->data[0] : 0;
        ESP_LOGW(TAG, "BLE: ignored control op 0x%02X in state %u (%s)",
                 op, (unsigned)snap.wire_state, why ? why : "invalid");
        return;
    }

    muse_state_set_asleep(false);

    switch (cmd.op) {
    case SP1_CHOWGYM_OP_START:
        if (!sp1_trampoline_ble_start()) {
            ESP_LOGW(TAG, "BLE: ignored control op 0x01 in state %u (start rejected)",
                     (unsigned)snap.wire_state);
        }
        break;

    case SP1_CHOWGYM_OP_STOP:
        (void)sp1_trampoline_ble_stop();
        break;

    case SP1_CHOWGYM_OP_PAUSE:
        (void)sp1_trampoline_ble_pause("app PAUSE");
        break;

    case SP1_CHOWGYM_OP_RESUME:
        (void)sp1_trampoline_ble_resume();
        break;

    case SP1_CHOWGYM_OP_RESET:
        sp1_trampoline_ble_reset();
        break;

    case SP1_CHOWGYM_OP_SET_THRESHOLD:
        sp1_trampoline_ble_set_thresholds(cmd.arm_mg, cmd.trig_mg);
        ESP_LOGI(TAG, "BLE: thresholds arm %u mg, trig %u mg (volatile)",
                 (unsigned)cmd.arm_mg, (unsigned)cmd.trig_mg);
        break;

    case SP1_CHOWGYM_OP_SET_LOCKOUT:
        sp1_trampoline_ble_set_lockout(cmd.lockout_ms);
        ESP_LOGI(TAG, "BLE: lockout %u ms (volatile)", (unsigned)cmd.lockout_ms);
        break;

    case SP1_CHOWGYM_OP_RAW_STREAM:
        if (cmd.raw_enable == 0) {
            s_raw_enabled = false;
            s_raw_end_ms = 0;
            ESP_LOGI(TAG, "BLE: raw stream off");
        } else {
            if (cmd.clamped) {
                ESP_LOGI(TAG, "BLE: raw duration clamped to %u s",
                         (unsigned)SP1_CHOWGYM_RAW_MAX_S);
            }
            s_raw_enabled = true;
            s_raw_end_ms = cmd.raw_seconds == 0
                ? 0u : (now_ms + (uint32_t)cmd.raw_seconds * 1000u);
            if (cmd.raw_seconds == 0) {
                ESP_LOGI(TAG, "BLE: raw stream on until disabled");
            } else {
                ESP_LOGI(TAG, "BLE: raw stream on for %u s", (unsigned)cmd.raw_seconds);
            }
        }
        break;
    }

    atomic_store(&s_state_dirty, true);
}

static void notify_bytes(uint16_t conn, uint16_t handle,
                         const uint8_t *buf, size_t len)
{
    struct os_mbuf *om = ble_hs_mbuf_from_flat(buf, (uint16_t)len);
    if (!om) return;
    int rc = ble_gatts_notify_custom(conn, handle, om);
    if (rc != 0) {
        ESP_LOGD(TAG, "notify handle=%u rc=%d", (unsigned)handle, rc);
    }
}

void sp1_chowgym_ble_on_sample(uint32_t now_ms, bool have_sample,
                               int16_t ax_mg, int16_t ay_mg, int16_t az_mg)
{
    ctrl_cmd_t cmd;
    while (dequeue_ctrl(&cmd)) {
        apply_ctrl(&cmd, now_ms);
    }

    /* Disconnect grace: 10 s after ChowGym client drops while counting -> PAUSED. */
    if (s_disconnect_pending) {
        if (s_conn_handle != BLE_HS_CONN_HANDLE_NONE ||
            sp1_trampoline_state() != SP1_COUNTING) {
            s_disconnect_pending = false;
        } else if ((int32_t)(now_ms - s_disconnect_at_ms) >= (int32_t)DISCONNECT_GRACE_MS) {
            s_disconnect_pending = false;
            (void)sp1_trampoline_ble_pause("central gone 10 s");
            atomic_store(&s_state_dirty, true);
        }
    }

    /* Raw stream auto-off on duration expiry (0 = until disabled). */
    if (s_raw_enabled && s_raw_end_ms != 0 &&
        (int32_t)(now_ms - s_raw_end_ms) >= 0) {
        s_raw_enabled = false;
        s_raw_end_ms = 0;
        ESP_LOGI(TAG, "BLE: raw stream off (duration elapsed)");
    }

    uint16_t conn = s_conn_handle;
    if (conn == BLE_HS_CONN_HANDLE_NONE) {
        if (s_raw_enabled) {
            s_raw_enabled = false;
            s_raw_end_ms = 0;
        }
        return;
    }

    /* 100 Hz Raw diagnostic stream when enabled + subscribed. */
    if (s_raw_enabled && s_raw_sub && have_sample) {
        uint8_t raw[SP1_CHOWGYM_RAW_LEN];
        sp1_chowgym_pack_raw(raw, now_ms, ax_mg, ay_mg, az_mg);
        notify_bytes(conn, s_raw_handle, raw, sizeof(raw));
    }

    bool dirty = atomic_exchange(&s_state_dirty, false);
    if (dirty || (now_ms - s_last_notify_ms >= NOTIFY_PERIOD_MS)) {
        s_last_notify_ms = now_ms;
        if (s_jump_sub || s_stats_sub) {
            sp1_ble_snapshot_t snap;
            sp1_trampoline_ble_snapshot(&snap);
            if (s_jump_sub) {
                uint8_t jump[SP1_CHOWGYM_JUMP_LEN];
                sp1_chowgym_pack_jump(jump, snap.count, snap.elapsed_s,
                                      (uint8_t)snap.wire_state);
                notify_bytes(conn, s_jump_handle, jump, sizeof(jump));
            }
            if (s_stats_sub) {
                uint8_t stats[SP1_CHOWGYM_STATS_LEN];
                sp1_chowgym_pack_stats(stats, snap.last_airtime_ms,
                                       snap.last_peak_g_mg, snap.max_height_mm,
                                       snap.max_peak_g_mg);
                notify_bytes(conn, s_stats_handle, stats, sizeof(stats));
            }
        }
    }
}

void sp1_chowgym_ble_notify_state_change(void)
{
    atomic_store(&s_state_dirty, true);
}

void sp1_chowgym_ble_on_ui_change(bool active)
{
    static bool s_prev_active;
    if (active == s_prev_active) return;
    s_prev_active = active;
    if (active && s_adv_fast) s_adv_fast("chowgym");
    if (s_refresh_adv) s_refresh_adv();
}

/* ---- Companion hooks for ble_server ---- */

const struct ble_gatt_svc_def *sp1_chowgym_ble_services(void)
{
    return s_svcs;
}

const uint8_t *sp1_chowgym_ble_adv_uuid128(void)
{
    return SP1_CHOWGYM_SVC_UUID128;
}

const char *sp1_chowgym_ble_adv_name(void)
{
    return SP1_CHOWGYM_ADV_NAME;
}

bool sp1_chowgym_ble_wants_advertising(void)
{
    return true;
}

bool sp1_chowgym_ble_priority_advertising(void)
{
    return sp1_trampoline_ble_priority();
}

void sp1_chowgym_ble_set_adv_hooks(void (*refresh_adv)(void),
                                   void (*adv_fast)(const char *why))
{
    s_refresh_adv = refresh_adv;
    s_adv_fast = adv_fast;
}

int sp1_chowgym_ble_gap_event(struct ble_gap_event *event)
{
    if (!event) return 0;
    switch (event->type) {
    case BLE_GAP_EVENT_CONNECT:
        if (event->connect.status == 0) {
            s_conn_handle = event->connect.conn_handle;
            s_jump_sub = false;
            s_stats_sub = false;
            s_raw_sub = false;
            s_chowgym_touched = false;
            s_disconnect_pending = false;
        }
        break;
    case BLE_GAP_EVENT_DISCONNECT:
        if (s_conn_handle == event->disconnect.conn.conn_handle) {
            bool touched = s_chowgym_touched;
            s_conn_handle = BLE_HS_CONN_HANDLE_NONE;
            s_jump_sub = false;
            s_stats_sub = false;
            s_raw_sub = false;
            s_chowgym_touched = false;
            if (touched && sp1_trampoline_state() == SP1_COUNTING) {
                s_disconnect_pending = true;
                s_disconnect_at_ms = ble_now_ms();
                ESP_LOGI(TAG, "BLE: disconnected while counting — 10 s grace");
            }
        }
        break;
    case BLE_GAP_EVENT_SUBSCRIBE:
        if (event->subscribe.attr_handle == s_jump_handle) {
            s_jump_sub = event->subscribe.cur_notify != 0;
            s_chowgym_touched = true;
            if (s_jump_sub) atomic_store(&s_state_dirty, true);
            ESP_LOGI(TAG, "Jump Data notify=%d", s_jump_sub ? 1 : 0);
        } else if (event->subscribe.attr_handle == s_stats_handle) {
            s_stats_sub = event->subscribe.cur_notify != 0;
            s_chowgym_touched = true;
            if (s_stats_sub) atomic_store(&s_state_dirty, true);
            ESP_LOGI(TAG, "Stats notify=%d", s_stats_sub ? 1 : 0);
        } else if (event->subscribe.attr_handle == s_raw_handle) {
            s_raw_sub = event->subscribe.cur_notify != 0;
            s_chowgym_touched = true;
            ESP_LOGI(TAG, "Raw notify=%d", s_raw_sub ? 1 : 0);
        }
        break;
    default:
        break;
    }
    return 0;
}
