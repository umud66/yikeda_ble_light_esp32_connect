#pragma once

/* Wi-Fi SoftAP: intentionally open / no password, per project requirement. */
#define CORAL_AP_SSID               "CoralLight-ESP32"
#define CORAL_AP_CHANNEL            6
#define CORAL_AP_MAX_CONNECTIONS    4

/* Target discovered from the supplied Android logs / wxapkg. */
#define CORAL_TARGET_NAME           "XPG-GAgent-YOUR_DEVICE_ID"
#define CORAL_SERVICE_UUID16        0xABF0
#define CORAL_CHAR_UUID16           0xABF7

/* The original mini-program BLE writer slices data into 20-byte chunks. */
#define CORAL_BLE_CHUNK_SIZE        20
#define CORAL_BLE_CHUNK_DELAY_MS    10

/* Packet / debug limits. */
#define CORAL_MAX_TX_PACKET         768
#define CORAL_STATUS_HEX_CHARS      1024
