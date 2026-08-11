#include "coral_ble.h"
#include "gagent_protocol.h"

#include <stdio.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include "esp_bt.h"
#include "esp_bt_defs.h"
#include "esp_bt_main.h"
#include "esp_gap_ble_api.h"
#include "esp_gatt_common_api.h"
#include "esp_gattc_api.h"
#include "esp_log.h"
#include "esp_timer.h"

static const char *TAG = "coral_ble";

#define PROFILE_APP_ID          0
#define INVALID_CONN_ID         0xffff
#define INVALID_HANDLE          0x0000
#define TX_QUEUE_DEPTH          8

typedef struct {
    size_t len;
    uint32_t connection_generation;
    uint8_t data[CORAL_MAX_TX_PACKET];
} tx_item_t;

/*
 * 仅保护网页/串口读取的状态快照。该锁不涉及等待 I/O，使用双核自旋锁可避免
 * HTTP 与 BLE 回调之间经由 FreeRTOS 信号量队列同步，从而消除队列状态损坏的崩溃面。
 */
static portMUX_TYPE s_status_lock = portMUX_INITIALIZER_UNLOCKED;
static QueueHandle_t s_tx_queue;
static coral_ble_status_t s_status;
static gagent_stream_t s_rx_stream;

static esp_gatt_if_t s_gattc_if = ESP_GATT_IF_NONE;
static uint16_t s_conn_id = INVALID_CONN_ID;
static esp_bd_addr_t s_remote_bda;
static esp_ble_addr_type_t s_remote_addr_type = BLE_ADDR_TYPE_PUBLIC;
static uint16_t s_service_start = INVALID_HANDLE;
static uint16_t s_service_end = INVALID_HANDLE;
static uint16_t s_char_handle = INVALID_HANDLE;
static uint16_t s_cccd_handle = INVALID_HANDLE;
static bool s_service_found;
static bool s_connecting;
static bool s_scanning;
static bool s_open_pending;
static uint32_t s_connection_generation;

static esp_bt_uuid_t s_service_uuid = {
    .len = ESP_UUID_LEN_16,
    .uuid = {.uuid16 = CORAL_SERVICE_UUID16},
};
static esp_bt_uuid_t s_char_uuid = {
    .len = ESP_UUID_LEN_16,
    .uuid = {.uuid16 = CORAL_CHAR_UUID16},
};
static esp_bt_uuid_t s_cccd_uuid = {
    .len = ESP_UUID_LEN_16,
    .uuid = {.uuid16 = ESP_GATT_UUID_CHAR_CLIENT_CONFIG},
};

static esp_ble_scan_params_t s_scan_params = {
    .scan_type = BLE_SCAN_TYPE_ACTIVE,
    .own_addr_type = BLE_ADDR_TYPE_PUBLIC,
    .scan_filter_policy = BLE_SCAN_FILTER_ALLOW_ALL,
    .scan_interval = 0x50,
    .scan_window = 0x30,
    .scan_duplicate = BLE_SCAN_DUPLICATE_ENABLE,
};

static void start_scan(void);
static void open_target(void);
static void set_state(coral_ble_state_t state, const char *error);
static esp_err_t enqueue_packet(const uint8_t *data, size_t len);

#define STATUS_LOCK()   portENTER_CRITICAL(&s_status_lock)
#define STATUS_UNLOCK() portEXIT_CRITICAL(&s_status_lock)

const char *coral_ble_state_name(coral_ble_state_t state)
{
    switch (state) {
        case CORAL_BLE_IDLE: return "idle";
        case CORAL_BLE_SCANNING: return "scanning";
        case CORAL_BLE_CONNECTING: return "connecting";
        case CORAL_BLE_DISCOVERING: return "discovering";
        case CORAL_BLE_SUBSCRIBING: return "subscribing";
        case CORAL_BLE_BINDING: return "binding";
        case CORAL_BLE_LOGGING_IN: return "logging_in";
        case CORAL_BLE_READY: return "ready";
        case CORAL_BLE_ERROR: return "error";
        default: return "unknown";
    }
}

static void bytes_to_hex(const uint8_t *data, size_t len, char *out, size_t out_cap)
{
    static const char hex[] = "0123456789ABCDEF";
    if (!out || out_cap == 0) return;
    size_t p = 0;
    for (size_t i = 0; i < len && p + 3 < out_cap; ++i) {
        if (i && p + 1 < out_cap) out[p++] = ' ';
        if (p + 2 >= out_cap) break;
        out[p++] = hex[data[i] >> 4];
        out[p++] = hex[data[i] & 0x0f];
    }
    out[p] = '\0';
}

static void set_state(coral_ble_state_t state, const char *error)
{
    STATUS_LOCK();
    s_status.state = state;
    s_status.connected = (s_conn_id != INVALID_CONN_ID);
    s_status.ready = (state == CORAL_BLE_READY);
    if (error) {
        snprintf(s_status.last_error, sizeof(s_status.last_error), "%s", error);
    } else if (state != CORAL_BLE_ERROR) {
        s_status.last_error[0] = '\0';
    }
    STATUS_UNLOCK();
    ESP_LOGI(TAG, "state => %s%s%s", coral_ble_state_name(state),
             error ? " : " : "", error ? error : "");
}

static void set_peer_addr(const esp_bd_addr_t bda)
{
    STATUS_LOCK();
    snprintf(s_status.peer_addr, sizeof(s_status.peer_addr),
             "%02X:%02X:%02X:%02X:%02X:%02X",
             bda[0], bda[1], bda[2], bda[3], bda[4], bda[5]);
    STATUS_UNLOCK();
}

void coral_ble_get_status(coral_ble_status_t *out)
{
    if (!out) return;
    STATUS_LOCK();
    *out = s_status;
    STATUS_UNLOCK();
}

static void reset_connection_fields(void)
{
    s_conn_id = INVALID_CONN_ID;
    s_service_start = INVALID_HANDLE;
    s_service_end = INVALID_HANDLE;
    s_char_handle = INVALID_HANDLE;
    s_cccd_handle = INVALID_HANDLE;
    s_service_found = false;
    s_connecting = false;
    s_open_pending = false;
    gagent_stream_init(&s_rx_stream);

    STATUS_LOCK();
    /* 旧连接遗留的命令由发送任务按代次丢弃，不在 BLE 回调中重置共享队列。 */
    ++s_connection_generation;
    s_status.connected = false;
    s_status.ready = false;
    s_status.passcode[0] = '\0';
    STATUS_UNLOCK();
}

static bool name_matches(const uint8_t *name, uint8_t len)
{
    const char *target = CORAL_TARGET_NAME;
    size_t target_len = strlen(target);
    return name && len == target_len && memcmp(name, target, target_len) == 0;
}

static void start_scan(void)
{
    if (s_connecting || s_open_pending || s_conn_id != INVALID_CONN_ID || s_scanning ||
        s_gattc_if == ESP_GATT_IF_NONE) {
        return;
    }

    esp_err_t err = esp_ble_gap_start_scanning(30);
    if (err == ESP_OK) {
        s_scanning = true;
        set_state(CORAL_BLE_SCANNING, NULL);
        ESP_LOGI(TAG, "Scanning for %s", CORAL_TARGET_NAME);
    } else {
        ESP_LOGW(TAG, "esp_ble_gap_start_scanning failed: %s", esp_err_to_name(err));
    }
}

/* 必须等待扫描真正停止后再连接，避免残留广播事件重复触发 gattc_open。 */
static void open_target(void)
{
    if (!s_connecting || s_conn_id != INVALID_CONN_ID ||
        s_gattc_if == ESP_GATT_IF_NONE) {
        return;
    }

    esp_err_t err = esp_ble_gattc_open(
        s_gattc_if, s_remote_bda, s_remote_addr_type, true);
    if (err != ESP_OK) {
        s_connecting = false;
        set_state(CORAL_BLE_ERROR, "esp_ble_gattc_open failed");
        start_scan();
    }
}

static esp_err_t enqueue_packet(const uint8_t *data, size_t len)
{
    if (!data || len == 0 || len > CORAL_MAX_TX_PACKET) {
        return ESP_ERR_INVALID_ARG;
    }
    tx_item_t item = {.len = len};
    memcpy(item.data, data, len);

    STATUS_LOCK();
    item.connection_generation = s_connection_generation;
    bytes_to_hex(data, len, s_status.last_tx, sizeof(s_status.last_tx));
    STATUS_UNLOCK();

    ESP_LOGI(TAG, "TX packet (%u bytes):", (unsigned)len);
    ESP_LOG_BUFFER_HEX_LEVEL(TAG, data, len, ESP_LOG_INFO);

    if (xQueueSend(s_tx_queue, &item, pdMS_TO_TICKS(250)) != pdTRUE) {
        set_state(CORAL_BLE_ERROR, "TX queue full");
        return ESP_ERR_TIMEOUT;
    }
    return ESP_OK;
}

static void tx_task(void *arg)
{
    (void)arg;
    tx_item_t item;
    while (true) {
        if (xQueueReceive(s_tx_queue, &item, portMAX_DELAY) != pdTRUE) {
            continue;
        }

        size_t offset = 0;
        while (offset < item.len) {
            esp_gatt_if_t gattc_if;
            uint16_t conn_id;
            uint16_t char_handle;
            uint32_t connection_generation;

            STATUS_LOCK();
            gattc_if = s_gattc_if;
            conn_id = s_conn_id;
            char_handle = s_char_handle;
            connection_generation = s_connection_generation;
            STATUS_UNLOCK();

            if (gattc_if == ESP_GATT_IF_NONE || conn_id == INVALID_CONN_ID ||
                char_handle == INVALID_HANDLE ||
                item.connection_generation != connection_generation) {
                ESP_LOGW(TAG, "TX aborted: BLE channel not ready");
                break;
            }

            size_t chunk = item.len - offset;
            if (chunk > CORAL_BLE_CHUNK_SIZE) chunk = CORAL_BLE_CHUNK_SIZE;

            esp_err_t err = esp_ble_gattc_write_char(
                gattc_if,
                conn_id,
                char_handle,
                (uint16_t)chunk,
                item.data + offset,
                ESP_GATT_WRITE_TYPE_NO_RSP,
                ESP_GATT_AUTH_REQ_NONE);

            if (err != ESP_OK) {
                ESP_LOGE(TAG, "BLE write failed at offset %u: %s",
                         (unsigned)offset, esp_err_to_name(err));
                break;
            }
            offset += chunk;
            vTaskDelay(pdMS_TO_TICKS(CORAL_BLE_CHUNK_DELAY_MS));
        }
    }
}

static void send_bind(void)
{
    uint8_t packet[32];
    size_t n = gagent_build_bind(packet, sizeof(packet));
    set_state(CORAL_BLE_BINDING, NULL);
    if (!n || enqueue_packet(packet, n) != ESP_OK) {
        set_state(CORAL_BLE_ERROR, "failed to queue bind");
    }
}

static void send_login(const char *passcode)
{
    uint8_t packet[CORAL_MAX_TX_PACKET];
    size_t n = gagent_build_login(passcode, packet, sizeof(packet));
    if (!n) {
        set_state(CORAL_BLE_ERROR, "failed to build login packet");
        return;
    }
    set_state(CORAL_BLE_LOGGING_IN, NULL);
    if (enqueue_packet(packet, n) != ESP_OK) {
        set_state(CORAL_BLE_ERROR, "failed to queue login");
    }
}

static void on_gagent_frame(const uint8_t *frame, size_t len, void *ctx)
{
    (void)ctx;
    gagent_frame_view_t view;

    STATUS_LOCK();
    bytes_to_hex(frame, len, s_status.last_rx, sizeof(s_status.last_rx));
    STATUS_UNLOCK();

    ESP_LOGI(TAG, "RX complete GAgent frame (%u bytes):", (unsigned)len);
    ESP_LOG_BUFFER_HEX_LEVEL(TAG, frame, len, ESP_LOG_INFO);

    if (!gagent_parse_frame(frame, len, &view)) {
        ESP_LOGW(TAG, "Could not parse GAgent frame");
        return;
    }
    ESP_LOGI(TAG, "GAgent CMD=0x%04X flag=0x%02X content=%u",
             view.cmd, view.flag, (unsigned)view.content_len);

    if (view.cmd == 0x0007) {
        char passcode[96];
        if (!gagent_extract_passcode(&view, passcode, sizeof(passcode))) {
            set_state(CORAL_BLE_ERROR, "bind response passcode parse failed");
            return;
        }
        STATUS_LOCK();
        snprintf(s_status.passcode, sizeof(s_status.passcode), "%s", passcode);
        STATUS_UNLOCK();
        ESP_LOGI(TAG, "Bind OK, passcode='%s'", passcode);
        send_login(passcode);
        return;
    }

    if (view.cmd == 0x0009) {
        if (gagent_login_ok(&view)) {
            set_state(CORAL_BLE_READY, NULL);
            ESP_LOGI(TAG, "GAgent login succeeded; lamp control is ready");
        } else {
            set_state(CORAL_BLE_ERROR, "GAgent login rejected");
        }
        return;
    }

    /* 0x0094 is the Dev->App response/status channel for datapoint traffic. */
    if (view.cmd == 0x0094) {
        ESP_LOGI(TAG, "Datapoint response/status received");
    }
}

static void gap_event_handler(esp_gap_ble_cb_event_t event,
                              esp_ble_gap_cb_param_t *param)
{
    switch (event) {
        case ESP_GAP_BLE_SCAN_PARAM_SET_COMPLETE_EVT:
            start_scan();
            break;

        case ESP_GAP_BLE_SCAN_START_COMPLETE_EVT:
            if (param->scan_start_cmpl.status != ESP_BT_STATUS_SUCCESS) {
                s_scanning = false;
                set_state(CORAL_BLE_ERROR, "BLE scan start failed");
            }
            break;

        case ESP_GAP_BLE_SCAN_RESULT_EVT: {
            esp_ble_gap_cb_param_t *p = param;

            /* ESP-IDF 将扫描超时作为扫描结果事件上报，而非独立的 GAP 事件。 */
            if (p->scan_rst.search_evt == ESP_GAP_SEARCH_INQ_CMPL_EVT) {
                s_scanning = false;
                if (s_conn_id == INVALID_CONN_ID && !s_connecting) {
                    start_scan();
                }
                break;
            }

            if (p->scan_rst.search_evt != ESP_GAP_SEARCH_INQ_RES_EVT) break;

            /* 扫描停止过程仍可能上报广播，连接流程只能启动一次。 */
            if (s_connecting || s_open_pending || s_conn_id != INVALID_CONN_ID) break;

            uint8_t name_len = 0;
            uint8_t *name = esp_ble_resolve_adv_data(
                p->scan_rst.ble_adv, ESP_BLE_AD_TYPE_NAME_CMPL, &name_len);
            if (!name) {
                name = esp_ble_resolve_adv_data(
                    p->scan_rst.ble_adv, ESP_BLE_AD_TYPE_NAME_SHORT, &name_len);
            }

            if (!name_matches(name, name_len)) break;

            ESP_LOGI(TAG, "Found target %.*s RSSI=%d", name_len, (char *)name,
                     p->scan_rst.rssi);
            ESP_LOG_BUFFER_HEX_LEVEL(TAG, p->scan_rst.bda, sizeof(esp_bd_addr_t), ESP_LOG_INFO);

            STATUS_LOCK();
            s_status.rssi = p->scan_rst.rssi;
            STATUS_UNLOCK();

            memcpy(s_remote_bda, p->scan_rst.bda, sizeof(esp_bd_addr_t));
            s_remote_addr_type = p->scan_rst.ble_addr_type;
            set_peer_addr(s_remote_bda);

            s_connecting = true;
            s_open_pending = true;
            s_scanning = false;
            set_state(CORAL_BLE_CONNECTING, NULL);
            esp_err_t err = esp_ble_gap_stop_scanning();
            if (err != ESP_OK) {
                s_connecting = false;
                s_open_pending = false;
                set_state(CORAL_BLE_ERROR, "esp_ble_gap_stop_scanning failed");
                start_scan();
            }
            break;
        }

        case ESP_GAP_BLE_SCAN_STOP_COMPLETE_EVT:
            s_scanning = false;
            if (!s_open_pending) break;

            s_open_pending = false;
            if (param->scan_stop_cmpl.status != ESP_BT_STATUS_SUCCESS) {
                s_connecting = false;
                set_state(CORAL_BLE_ERROR, "BLE scan stop failed");
                start_scan();
                break;
            }
            open_target();
            break;

        default:
            break;
    }
}

static void find_abf7_and_subscribe(void)
{
    esp_gattc_char_elem_t chr = {0};
    uint16_t count = 1;
    esp_gatt_status_t st = esp_ble_gattc_get_char_by_uuid(
        s_gattc_if, s_conn_id, s_service_start, s_service_end,
        s_char_uuid, &chr, &count);

    if (st != ESP_GATT_OK || count == 0) {
        set_state(CORAL_BLE_ERROR, "ABF7 characteristic not found");
        return;
    }

    s_char_handle = chr.char_handle;
    ESP_LOGI(TAG, "ABF7 handle=0x%04X properties=0x%02X",
             s_char_handle, chr.properties);

    set_state(CORAL_BLE_SUBSCRIBING, NULL);
    esp_err_t err = esp_ble_gattc_register_for_notify(
        s_gattc_if, s_remote_bda, s_char_handle);
    if (err != ESP_OK) {
        set_state(CORAL_BLE_ERROR, "register notify failed");
    }
}

static void gattc_event_handler(esp_gattc_cb_event_t event,
                                esp_gatt_if_t gattc_if,
                                esp_ble_gattc_cb_param_t *param)
{
    switch (event) {
        case ESP_GATTC_REG_EVT:
            if (param->reg.status != ESP_GATT_OK) {
                set_state(CORAL_BLE_ERROR, "GATTC registration failed");
                return;
            }
            s_gattc_if = gattc_if;
            ESP_LOGI(TAG, "GATTC registered, if=%d", gattc_if);
            esp_ble_gap_set_scan_params(&s_scan_params);
            break;

        case ESP_GATTC_OPEN_EVT:
            s_connecting = false;
            if (param->open.status != ESP_GATT_OK) {
                reset_connection_fields();
                set_state(CORAL_BLE_ERROR, "BLE open failed; rescanning");
                start_scan();
                return;
            }
            s_conn_id = param->open.conn_id;
            memcpy(s_remote_bda, param->open.remote_bda, sizeof(esp_bd_addr_t));
            set_peer_addr(s_remote_bda);
            STATUS_LOCK();
            s_status.connected = true;
            STATUS_UNLOCK();
            set_state(CORAL_BLE_DISCOVERING, NULL);
            ESP_LOGI(TAG, "Connected, conn_id=%u mtu=%u",
                     s_conn_id, param->open.mtu);
            if (esp_ble_gattc_send_mtu_req(gattc_if, s_conn_id) != ESP_OK) {
                esp_ble_gattc_search_service(gattc_if, s_conn_id, &s_service_uuid);
            }
            break;

        case ESP_GATTC_CFG_MTU_EVT:
            ESP_LOGI(TAG, "MTU=%u status=%d", param->cfg_mtu.mtu,
                     param->cfg_mtu.status);
            esp_ble_gattc_search_service(gattc_if, s_conn_id, &s_service_uuid);
            break;

        case ESP_GATTC_SEARCH_RES_EVT:
            if (param->search_res.srvc_id.uuid.len == ESP_UUID_LEN_16 &&
                param->search_res.srvc_id.uuid.uuid.uuid16 == CORAL_SERVICE_UUID16) {
                s_service_found = true;
                s_service_start = param->search_res.start_handle;
                s_service_end = param->search_res.end_handle;
                ESP_LOGI(TAG, "ABF0 service handles 0x%04X..0x%04X",
                         s_service_start, s_service_end);
            }
            break;

        case ESP_GATTC_SEARCH_CMPL_EVT:
            if (!s_service_found) {
                set_state(CORAL_BLE_ERROR, "ABF0 service not found");
                return;
            }
            find_abf7_and_subscribe();
            break;

        case ESP_GATTC_REG_FOR_NOTIFY_EVT: {
            if (param->reg_for_notify.status != ESP_GATT_OK) {
                set_state(CORAL_BLE_ERROR, "notify registration failed");
                return;
            }

            esp_gattc_descr_elem_t dsc = {0};
            uint16_t count = 1;
            esp_gatt_status_t st = esp_ble_gattc_get_descr_by_char_handle(
                gattc_if, s_conn_id, s_char_handle, s_cccd_uuid, &dsc, &count);
            if (st == ESP_GATT_OK && count > 0) {
                s_cccd_handle = dsc.handle;
            } else {
                /* Supplied device log shows ABF7=0x0010 and CCCD=0x0011.
                 * Using char+1 is a pragmatic fallback if cache lookup fails. */
                s_cccd_handle = s_char_handle + 1;
                ESP_LOGW(TAG, "CCCD lookup failed; fallback handle=0x%04X",
                         s_cccd_handle);
            }

            uint16_t notify_en = 1;
            esp_err_t err = esp_ble_gattc_write_char_descr(
                gattc_if, s_conn_id, s_cccd_handle,
                sizeof(notify_en), (uint8_t *)&notify_en,
                ESP_GATT_WRITE_TYPE_RSP, ESP_GATT_AUTH_REQ_NONE);
            if (err != ESP_OK) {
                set_state(CORAL_BLE_ERROR, "CCCD write failed");
            }
            break;
        }

        case ESP_GATTC_WRITE_DESCR_EVT:
            if (param->write.status == ESP_GATT_OK &&
                param->write.handle == s_cccd_handle) {
                ESP_LOGI(TAG, "Notifications enabled on ABF7");
                send_bind();
            } else if (param->write.handle == s_cccd_handle) {
                set_state(CORAL_BLE_ERROR, "CCCD write response error");
            }
            break;

        case ESP_GATTC_NOTIFY_EVT:
            ESP_LOGI(TAG, "Notify chunk (%u bytes)", param->notify.value_len);
            ESP_LOG_BUFFER_HEX_LEVEL(TAG, param->notify.value,
                                     param->notify.value_len, ESP_LOG_INFO);
            gagent_stream_feed(&s_rx_stream,
                               param->notify.value,
                               param->notify.value_len,
                               on_gagent_frame,
                               NULL);
            break;

        case ESP_GATTC_DISCONNECT_EVT:
            ESP_LOGW(TAG, "Disconnected reason=0x%02X", param->disconnect.reason);
            reset_connection_fields();
            set_state(CORAL_BLE_IDLE, NULL);
            start_scan();
            break;

        case ESP_GATTC_CLOSE_EVT:
            ESP_LOGW(TAG, "GATT close status=%d reason=0x%02X",
                     param->close.status, param->close.reason);
            if (s_conn_id != INVALID_CONN_ID) {
                reset_connection_fields();
                set_state(CORAL_BLE_IDLE, NULL);
                start_scan();
            }
            break;

        case ESP_GATTC_WRITE_CHAR_EVT:
            if (param->write.status != ESP_GATT_OK) {
                ESP_LOGW(TAG, "Characteristic write status=%d", param->write.status);
            }
            break;

        default:
            break;
    }
}

static void gattc_dispatch_cb(esp_gattc_cb_event_t event,
                              esp_gatt_if_t gattc_if,
                              esp_ble_gattc_cb_param_t *param)
{
    if (event == ESP_GATTC_REG_EVT || s_gattc_if == ESP_GATT_IF_NONE ||
        gattc_if == ESP_GATT_IF_NONE || gattc_if == s_gattc_if) {
        gattc_event_handler(event, gattc_if, param);
    }
}

esp_err_t coral_ble_set_power(bool on)
{
    coral_ble_status_t st;
    coral_ble_get_status(&st);
    if (!st.ready) {
        return ESP_ERR_INVALID_STATE;
    }

    uint8_t packet[32];
    size_t n = gagent_build_power(on, packet, sizeof(packet));
    if (!n) return ESP_FAIL;

    esp_err_t err = enqueue_packet(packet, n);
    if (err == ESP_OK) {
        STATUS_LOCK();
        s_status.power_known = true;
        s_status.power_on = on;
        STATUS_UNLOCK();
    }
    return err;
}

esp_err_t coral_ble_send_raw(const uint8_t *data, size_t len)
{
    coral_ble_status_t st;
    coral_ble_get_status(&st);
    if (!st.connected || s_char_handle == INVALID_HANDLE) {
        return ESP_ERR_INVALID_STATE;
    }
    return enqueue_packet(data, len);
}

void coral_ble_force_reconnect(void)
{
    ESP_LOGI(TAG, "Manual reconnect requested");
    if (s_conn_id != INVALID_CONN_ID && s_gattc_if != ESP_GATT_IF_NONE) {
        esp_ble_gattc_close(s_gattc_if, s_conn_id);
        return;
    }
    s_connecting = false;
    s_scanning = false;
    start_scan();
}

esp_err_t coral_ble_init(void)
{
    s_tx_queue = xQueueCreate(TX_QUEUE_DEPTH, sizeof(tx_item_t));
    if (!s_tx_queue) {
        return ESP_ERR_NO_MEM;
    }

    memset(&s_status, 0, sizeof(s_status));
    s_status.state = CORAL_BLE_IDLE;
    s_status.rssi = -127;
    snprintf(s_status.target_name, sizeof(s_status.target_name), "%s", CORAL_TARGET_NAME);
    gagent_stream_init(&s_rx_stream);

    xTaskCreate(tx_task, "coral_ble_tx", 4096, NULL, 8, NULL);

    esp_err_t err = esp_bt_controller_mem_release(ESP_BT_MODE_CLASSIC_BT);
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE && err != ESP_ERR_NOT_SUPPORTED) {
        ESP_LOGW(TAG, "Classic BT memory release: %s", esp_err_to_name(err));
    }

    esp_bt_controller_config_t bt_cfg = BT_CONTROLLER_INIT_CONFIG_DEFAULT();
    err = esp_bt_controller_init(&bt_cfg);
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) return err;

    err = esp_bt_controller_enable(ESP_BT_MODE_BLE);
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) return err;

    err = esp_bluedroid_init();
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) return err;

    err = esp_bluedroid_enable();
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) return err;

    ESP_ERROR_CHECK(esp_ble_gap_register_callback(gap_event_handler));
    ESP_ERROR_CHECK(esp_ble_gattc_register_callback(gattc_dispatch_cb));
    ESP_ERROR_CHECK(esp_ble_gattc_app_register(PROFILE_APP_ID));

    /* Not required for 20-byte GAgent chunks, but harmless and useful later. */
    esp_ble_gatt_set_local_mtu(200);

    ESP_LOGI(TAG, "BLE client initialized; target=%s ABF0/ABF7", CORAL_TARGET_NAME);
    return ESP_OK;
}
