// Nordic UART Service over NimBLE. Structure follows ESP-IDF's own peripheral
// example (examples/bluetooth/nimble/bleprph) for v6.0.2.

#include "ble_nus.h"

#include <string.h>

#include "esp_check.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "host/ble_hs.h"
#include "host/util/util.h"
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
#include "nimble/nimble_npl_os.h"   // npl_funcs_t, for guard_deleted_timer_check()
#include "services/gap/ble_svc_gap.h"
#include "services/gatt/ble_svc_gatt.h"

static const char *TAG = "ble_nus";

// NimBLE's bond storage (persisted in NVS). The IDF example declares it the same way.
void ble_store_config_init(void);

// ---------------------------------------------------------------------------
// UUIDs. BLE_UUID128_INIT takes the bytes LEAST significant first, i.e. the
// written-out UUID reversed. At startup we log them back as strings to prove
// the byte order (see on_sync).
//   6e400001-b5a3-f393-e0a9-e50e24dcca9e -> 9e ca dc 24 0e e5 a9 e0 93 f3 a3 b5 01 00 40 6e
// ---------------------------------------------------------------------------
static const ble_uuid128_t NUS_SERVICE_UUID = BLE_UUID128_INIT(
    0x9e, 0xca, 0xdc, 0x24, 0x0e, 0xe5, 0xa9, 0xe0, 0x93, 0xf3, 0xa3, 0xb5, 0x01, 0x00, 0x40, 0x6e);
static const ble_uuid128_t NUS_RX_UUID = BLE_UUID128_INIT(       // ...0002: phone writes
    0x9e, 0xca, 0xdc, 0x24, 0x0e, 0xe5, 0xa9, 0xe0, 0x93, 0xf3, 0xa3, 0xb5, 0x02, 0x00, 0x40, 0x6e);
static const ble_uuid128_t NUS_TX_UUID = BLE_UUID128_INIT(       // ...0003: we notify
    0x9e, 0xca, 0xdc, 0x24, 0x0e, 0xe5, 0xa9, 0xe0, 0x93, 0xf3, 0xa3, 0xb5, 0x03, 0x00, 0x40, 0x6e);

// ATT adds a 3-byte header to every notification, so payload = MTU - 3.
#define ATT_HEADER_BYTES       3
#define DEFAULT_MTU            23     // until the phone negotiates a bigger one
#define MAX_RX_CHUNK           512    // the largest single write we accept

// Advertising interval, in 0.625 ms units. 200-300 ms is a middle ground
// between "phone finds us quickly" and battery; the power epic (#5) will tune it.
#define ADV_INTERVAL_MIN       320    // 200 ms
#define ADV_INTERVAL_MAX       480    // 300 ms

// If the phone's notification buffers are full, wait a little and retry.
#define SEND_RETRIES           5
#define SEND_RETRY_DELAY_MS    20

static const ble_nus_callbacks_t *s_callbacks;
static bool s_started;
static bool s_stopping;   // gap events must not advertise again while we tear down
static uint8_t  s_own_address_type;
static uint16_t s_connection = BLE_HS_CONN_HANDLE_NONE;
static uint16_t s_tx_value_handle;    // filled in by NimBLE when the table is registered
static bool     s_tx_subscribed;      // the phone has turned on notifications
static uint16_t s_mtu = DEFAULT_MTU;

// The connection timing, for the `power` report. Written by the NimBLE host
// task, read by the console task, so guarded by a spinlock.
static ble_nus_timing_t s_timing;
static portMUX_TYPE s_timing_lock = portMUX_INITIALIZER_UNLOCKED;

// Units in the Bluetooth spec (and NimBLE's ble_gap_conn_desc).
#define CONN_INTERVAL_UNIT_MS      1.25f   // conn_itvl
#define SUPERVISION_TIMEOUT_UNIT_MS 10     // supervision_timeout

static void start_advertising(void);

// Read the timing the phone and we agreed on, keep it for the report, and
// log it. `why` says what changed it ("on connect" or "updated").
//
// The watch never asks for timing itself: Gadgetbridge sets it after every
// connect, through Android's "connection priority" (README, "Request low
// power"). Measured with Aaron's phone (2026-11-14):
//   Balanced (default)   48.75 ms, latency 5: listens every ~290 ms
//   Low power            123.75 ms, latency 7: listens every ~990 ms
static void record_timing(uint16_t connection, const char *why)
{
    struct ble_gap_conn_desc description;
    if (ble_gap_conn_find(connection, &description) != 0) {
        return;
    }
    taskENTER_CRITICAL(&s_timing_lock);
    const bool new_connection = !s_timing.connected;
    s_timing.connected = true;
    s_timing.interval_ms = description.conn_itvl * CONN_INTERVAL_UNIT_MS;
    s_timing.peripheral_latency = description.conn_latency;
    s_timing.supervision_timeout_ms = description.supervision_timeout * SUPERVISION_TIMEOUT_UNIT_MS;
    s_timing.updates = new_connection ? 0 : s_timing.updates + 1;
    const ble_nus_timing_t timing = s_timing;
    taskEXIT_CRITICAL(&s_timing_lock);

    ESP_LOGI(TAG, "Connection timing %s: interval %.2f ms, peripheral latency %u, supervision timeout %u ms",
             why, timing.interval_ms, timing.peripheral_latency, timing.supervision_timeout_ms);
}

// ---------------------------------------------------------------------------
// GATT: the service table
// ---------------------------------------------------------------------------

// The phone wrote to RX: hand the bytes to phone_link.
static int on_rx_access(uint16_t connection, uint16_t attribute, struct ble_gatt_access_ctxt *ctxt, void *arg)
{
    if (ctxt->op != BLE_GATT_ACCESS_OP_WRITE_CHR) {
        return BLE_ATT_ERR_UNLIKELY;
    }
    uint8_t data[MAX_RX_CHUNK];
    uint16_t length = 0;
    if (ble_hs_mbuf_to_flat(ctxt->om, data, sizeof(data), &length) != 0) {
        return BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN;
    }
    if (s_callbacks->on_receive != NULL) {
        s_callbacks->on_receive(data, length);
    }
    return 0;
}

// TX is notify-only; NimBLE still wants an access callback.
static int on_tx_access(uint16_t connection, uint16_t attribute, struct ble_gatt_access_ctxt *ctxt, void *arg)
{
    return BLE_ATT_ERR_READ_NOT_PERMITTED;
}

static const struct ble_gatt_svc_def NUS_SERVICES[] = {
    {
        .type = BLE_GATT_SVC_TYPE_PRIMARY,
        .uuid = &NUS_SERVICE_UUID.u,
        .characteristics = (struct ble_gatt_chr_def[]) {
            {
                .uuid = &NUS_RX_UUID.u,
                .access_cb = on_rx_access,
                .flags = BLE_GATT_CHR_F_WRITE | BLE_GATT_CHR_F_WRITE_NO_RSP,
            },
            {
                .uuid = &NUS_TX_UUID.u,
                .access_cb = on_tx_access,
                .val_handle = &s_tx_value_handle,
                .flags = BLE_GATT_CHR_F_NOTIFY,
            },
            {0},   // end of characteristics
        },
    },
    {0},   // end of services
};

// ---------------------------------------------------------------------------
// GAP: connections and advertising
// ---------------------------------------------------------------------------
static int on_gap_event(struct ble_gap_event *event, void *arg)
{
    switch (event->type) {
    case BLE_GAP_EVENT_CONNECT:
        if (event->connect.status == 0) {
            s_connection = event->connect.conn_handle;
            s_mtu = DEFAULT_MTU;
            s_tx_subscribed = false;
            ESP_LOGI(TAG, "Phone connected (handle %u)", s_connection);
            record_timing(s_connection, "on connect");
            if (s_callbacks->on_connect != NULL) {
                s_callbacks->on_connect();
            }
        } else {
            ESP_LOGW(TAG, "Connection attempt failed (status %d); advertising again", event->connect.status);
            start_advertising();
        }
        return 0;

    case BLE_GAP_EVENT_DISCONNECT:
        ESP_LOGI(TAG, "Phone disconnected (reason 0x%03x)", event->disconnect.reason);
        s_connection = BLE_HS_CONN_HANDLE_NONE;
        s_tx_subscribed = false;
        taskENTER_CRITICAL(&s_timing_lock);
        s_timing.connected = false;
        taskEXIT_CRITICAL(&s_timing_lock);
        if (s_callbacks->on_disconnect != NULL) {
            s_callbacks->on_disconnect();
        }
        if (!s_stopping) {
            start_advertising();
        }
        return 0;

    case BLE_GAP_EVENT_ADV_COMPLETE:
        if (!s_stopping) {
            start_advertising();
        }
        return 0;

    case BLE_GAP_EVENT_SUBSCRIBE:
        if (event->subscribe.attr_handle == s_tx_value_handle) {
            s_tx_subscribed = event->subscribe.cur_notify;
            ESP_LOGI(TAG, "Phone %s notifications", s_tx_subscribed ? "enabled" : "disabled");
            if (s_tx_subscribed && s_callbacks->on_ready != NULL) {
                s_callbacks->on_ready();
            }
        }
        return 0;

    case BLE_GAP_EVENT_CONN_UPDATE:
        // The connection timing changed (Gadgetbridge asks Android for a
        // "connection priority" after connecting, which does this).
        if (event->conn_update.status == 0) {
            record_timing(event->conn_update.conn_handle, "updated");
        } else {
            ESP_LOGW(TAG, "Connection timing update failed (status %d)", event->conn_update.status);
        }
        return 0;

    case BLE_GAP_EVENT_MTU:
        s_mtu = event->mtu.value;
        ESP_LOGI(TAG, "MTU is now %u", s_mtu);
        return 0;

    case BLE_GAP_EVENT_ENC_CHANGE:
        if (event->enc_change.status == 0) {
            ESP_LOGI(TAG, "Encryption on (bonded/paired)");
        } else {
            // NimBLE status: 0x2xx = HCI error from the controller, 0x5xx = our
            // security manager, 0x4xx = the phone's; 13 (BLE_HS_ETIMEOUT) = the
            // 30 s pairing timeout ran out.
            ESP_LOGW(TAG, "Encryption failed (status %d = 0x%03X)",
                     event->enc_change.status, event->enc_change.status);
        }
        return 0;

    case BLE_GAP_EVENT_REPEAT_PAIRING: {
        // The phone forgot us but we still remember it (e.g. it was re-paired).
        // Same choice as the IDF example: drop the old bond and pair again.
        struct ble_gap_conn_desc description;
        if (ble_gap_conn_find(event->repeat_pairing.conn_handle, &description) == 0) {
            ble_store_util_delete_peer(&description.peer_id_addr);
        }
        return BLE_GAP_REPEAT_PAIRING_RETRY;
    }

    default:
        return 0;
    }
}

// Advertisements hold only 31 bytes: flags (3) + our 128-bit service UUID (18)
// go in the advertisement itself (Gadgetbridge's scan filter looks for the
// UUID), and the name goes in the scan response.
static void start_advertising(void)
{
    struct ble_hs_adv_fields advert;
    memset(&advert, 0, sizeof(advert));
    advert.flags = BLE_HS_ADV_F_DISC_GEN | BLE_HS_ADV_F_BREDR_UNSUP;
    advert.uuids128 = &NUS_SERVICE_UUID;
    advert.num_uuids128 = 1;
    advert.uuids128_is_complete = 1;
    int rc = ble_gap_adv_set_fields(&advert);
    if (rc != 0) {
        ESP_LOGE(TAG, "Setting advertisement data failed (rc %d)", rc);
        return;
    }

    struct ble_hs_adv_fields scan_response;
    memset(&scan_response, 0, sizeof(scan_response));
    const char *name = ble_svc_gap_device_name();
    scan_response.name = (const uint8_t *)name;
    scan_response.name_len = strlen(name);
    scan_response.name_is_complete = 1;
    rc = ble_gap_adv_rsp_set_fields(&scan_response);
    if (rc != 0) {
        ESP_LOGE(TAG, "Setting scan response failed (rc %d)", rc);
        return;
    }

    struct ble_gap_adv_params params;
    memset(&params, 0, sizeof(params));
    params.conn_mode = BLE_GAP_CONN_MODE_UND;   // anyone may connect
    params.disc_mode = BLE_GAP_DISC_MODE_GEN;   // and discover us
    params.itvl_min = ADV_INTERVAL_MIN;
    params.itvl_max = ADV_INTERVAL_MAX;
    rc = ble_gap_adv_start(s_own_address_type, NULL, BLE_HS_FOREVER, &params, on_gap_event, NULL);
    if (rc != 0) {
        ESP_LOGE(TAG, "Starting advertising failed (rc %d)", rc);
    }
}

// NimBLE's host and controller are in sync: we can start advertising.
static void on_sync(void)
{
    ble_hs_util_ensure_addr(0);
    ble_hs_id_infer_auto(0, &s_own_address_type);

    uint8_t address[6] = {0};
    ble_hs_id_copy_addr(s_own_address_type, address, NULL);
    char service_uuid[BLE_UUID_STR_LEN];
    ble_uuid_to_str(&NUS_SERVICE_UUID.u, service_uuid);
    ESP_LOGI(TAG, "Advertising as \"%s\" (%02x:%02x:%02x:%02x:%02x:%02x), service %s",
             ble_svc_gap_device_name(), address[5], address[4], address[3], address[2], address[1],
             address[0], service_uuid);
    start_advertising();
}

static void on_reset(int reason)
{
    ESP_LOGW(TAG, "BLE host reset (reason %d)", reason);
}

// Workaround for a NimBLE race that crashed the watch on 2026-12-07/08 (core
// dump: nimble_host, LoadProhibited at address 0 in
// npl_freertos_callout_is_active, while radio_task sat in nimble_port_stop).
// ble_hs_stop() marks the host off; a host-timer event already in the queue
// then runs ble_hs_timer_exp(), whose first ble_hs_timer_sched() sees the host
// off and DELETES the timer (ble_hs_timer_reset), and whose next one asks
// "is it active?" of the deleted timer: co->co is NULL. NimBLE's own stop and
// deinit already return early for a deleted timer; only this check doesn't.
// We stop the radio after every check-in, so it was a matter of time.
// The calls go through npl_funcs, a heap copy nimble_port_init() makes at every
// start, so swap in a version that answers "not active" for a deleted timer.
static bool callout_is_active_unless_deleted(struct ble_npl_callout *co)
{
    if (co == NULL || co->co == NULL) {
        return false;
    }
    return npl_freertos_callout_is_active(co);
}

static void guard_deleted_timer_check(void)
{
    struct npl_funcs_t *funcs = npl_freertos_funcs_get();
    if (funcs != NULL) {
        funcs->p_ble_npl_callout_is_active = callout_is_active_unless_deleted;
    } else {
        ESP_LOGW(TAG, "NimBLE function table missing: deleted-timer guard not installed");
    }
}

static void host_task(void *unused)
{
    nimble_port_run();   // returns only if NimBLE is stopped
    nimble_port_freertos_deinit();
}

// ---------------------------------------------------------------------------
// Public API
// ---------------------------------------------------------------------------
esp_err_t ble_nus_start(const char *device_name, const ble_nus_callbacks_t *callbacks)
{
    ESP_RETURN_ON_FALSE(device_name != NULL && callbacks != NULL, ESP_ERR_INVALID_ARG, TAG, "NULL argument");
    if (s_started) {
        return ESP_OK;
    }
    s_callbacks = callbacks;
    s_stopping = false;

    ESP_RETURN_ON_ERROR(nimble_port_init(), TAG, "NimBLE init");
    guard_deleted_timer_check();   // before the host task runs any timer

    ble_hs_cfg.sync_cb = on_sync;
    ble_hs_cfg.reset_cb = on_reset;
    ble_hs_cfg.store_status_cb = ble_store_util_status_rr;

    // Pairing: "Just Works" (the watch has no keypad to type a PIN), with
    // bonding so the phone reconnects without asking again, and LE Secure
    // Connections. Gadgetbridge lets you choose whether to bond.
    ble_hs_cfg.sm_io_cap = BLE_HS_IO_NO_INPUT_OUTPUT;
    ble_hs_cfg.sm_bonding = 1;
    ble_hs_cfg.sm_sc = 1;
    ble_hs_cfg.sm_our_key_dist |= BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID;
    ble_hs_cfg.sm_their_key_dist |= BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID;

    ble_svc_gap_init();
    ble_svc_gatt_init();
    ESP_RETURN_ON_FALSE(ble_gatts_count_cfg(NUS_SERVICES) == 0, ESP_FAIL, TAG, "GATT count");
    ESP_RETURN_ON_FALSE(ble_gatts_add_svcs(NUS_SERVICES) == 0, ESP_FAIL, TAG, "GATT add");
    ESP_RETURN_ON_FALSE(ble_svc_gap_device_name_set(device_name) == 0, ESP_FAIL, TAG, "device name");

    ble_store_config_init();
    nimble_port_freertos_init(host_task);
    s_started = true;
    return ESP_OK;
}

esp_err_t ble_nus_stop(void)
{
    if (!s_started) {
        return ESP_OK;
    }
    // The host task is the one inside nimble_port_run(). Stopping from there
    // waits for itself. Callers are the radio task.
    s_stopping = true;
    ble_gap_adv_stop();
    if (s_connection != BLE_HS_CONN_HANDLE_NONE) {
        ble_gap_terminate(s_connection, BLE_ERR_REM_USER_CONN_TERM);
    }
    const int stopped = nimble_port_stop();
    if (stopped != 0) {
        // Leave s_started set. Clearing it made the next start call
        // nimble_port_init on a controller that was still up, and every
        // later check-in failed the same way.
        ESP_LOGW(TAG, "NimBLE stop returned %d; leaving the controller up", stopped);
        return ESP_FAIL;
    }
    const esp_err_t deinited = nimble_port_deinit();
    if (deinited != ESP_OK) {
        ESP_LOGW(TAG, "NimBLE deinit failed: %s", esp_err_to_name(deinited));
        return ESP_FAIL;
    }
    s_connection = BLE_HS_CONN_HANDLE_NONE;
    s_tx_subscribed = false;
    taskENTER_CRITICAL(&s_timing_lock);
    s_timing.connected = false;
    taskEXIT_CRITICAL(&s_timing_lock);
    s_started = false;
    s_stopping = false;
    return ESP_OK;
}

bool ble_nus_tx_subscribed(void)
{
    return s_started && s_tx_subscribed;
}

bool ble_nus_is_connected(void)
{
    return s_started && s_connection != BLE_HS_CONN_HANDLE_NONE;
}

void ble_nus_get_timing(ble_nus_timing_t *timing)
{
    taskENTER_CRITICAL(&s_timing_lock);
    *timing = s_timing;
    taskEXIT_CRITICAL(&s_timing_lock);
}

esp_err_t ble_nus_send(const char *text, size_t length)
{
    if (s_connection == BLE_HS_CONN_HANDLE_NONE || !s_tx_subscribed) {
        return ESP_ERR_INVALID_STATE;
    }

    const size_t chunk_size = s_mtu - ATT_HEADER_BYTES;
    for (size_t offset = 0; offset < length; offset += chunk_size) {
        const size_t chunk = (length - offset < chunk_size) ? length - offset : chunk_size;

        int rc = BLE_HS_ENOMEM;
        for (int attempt = 0; attempt < SEND_RETRIES && rc == BLE_HS_ENOMEM; attempt++) {
            struct os_mbuf *buffer = ble_hs_mbuf_from_flat(text + offset, chunk);
            if (buffer == NULL) {
                vTaskDelay(pdMS_TO_TICKS(SEND_RETRY_DELAY_MS));   // out of buffers: wait, retry
                continue;
            }
            rc = ble_gatts_notify_custom(s_connection, s_tx_value_handle, buffer);  // takes the buffer
            if (rc == BLE_HS_ENOMEM) {
                vTaskDelay(pdMS_TO_TICKS(SEND_RETRY_DELAY_MS));
            }
        }
        if (rc != 0) {
            ESP_LOGW(TAG, "Send failed (rc %d)", rc);
            return ESP_FAIL;
        }
    }
    return ESP_OK;
}
