#pragma once

#include <stdbool.h>
#include <stddef.h>
#include "esp_err.h"
#include "app_config.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    CORAL_BLE_IDLE = 0,
    CORAL_BLE_SCANNING,
    CORAL_BLE_CONNECTING,
    CORAL_BLE_DISCOVERING,
    CORAL_BLE_SUBSCRIBING,
    CORAL_BLE_BINDING,
    CORAL_BLE_LOGGING_IN,
    CORAL_BLE_READY,
    CORAL_BLE_ERROR,
} coral_ble_state_t;

typedef struct {
    coral_ble_state_t state;
    bool connected;
    bool ready;
    bool power_known;
    bool power_on;
    int rssi;
    char target_name[48];
    char peer_addr[20];
    char passcode[96];
    char last_tx[CORAL_STATUS_HEX_CHARS];
    char last_rx[CORAL_STATUS_HEX_CHARS];
    char last_error[128];
} coral_ble_status_t;

esp_err_t coral_ble_init(void);
esp_err_t coral_ble_set_power(bool on);
esp_err_t coral_ble_send_raw(const uint8_t *data, size_t len);
void coral_ble_force_reconnect(void);
void coral_ble_get_status(coral_ble_status_t *out);
const char *coral_ble_state_name(coral_ble_state_t state);

#ifdef __cplusplus
}
#endif
