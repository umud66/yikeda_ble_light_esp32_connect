idf_component_register(
    SRCS
        "main.c"
        "app_wifi.c"
        "web_ui.c"
        "coral_ble.c"
        "gagent_protocol.c"
    INCLUDE_DIRS "."
    REQUIRES
        bt
        esp_wifi
        esp_http_server
        esp_netif
        nvs_flash
)
