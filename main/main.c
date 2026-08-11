#include <stdio.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs_flash.h"
#include "esp_err.h"
#include "esp_log.h"

#include "app_config.h"
#include "app_wifi.h"
#include "coral_ble.h"
#include "web_ui.h"

static const char *TAG = "main";

static int parse_hex(const char *s, uint8_t *out, size_t cap)
{
    size_t n = 0;
    int high = -1;
    while (*s) {
        char c = *s++;
        int v = -1;
        if (c >= '0' && c <= '9') v = c - '0';
        else if (c >= 'a' && c <= 'f') v = c - 'a' + 10;
        else if (c >= 'A' && c <= 'F') v = c - 'A' + 10;
        else continue;

        if (high < 0) high = v;
        else {
            if (n >= cap) return -1;
            out[n++] = (uint8_t)((high << 4) | v);
            high = -1;
        }
    }
    return high < 0 ? (int)n : -1;
}

static void print_status(void)
{
    coral_ble_status_t s;
    coral_ble_get_status(&s);
    printf("state=%s connected=%d ready=%d target=%s addr=%s rssi=%d passcode=%s\n",
           coral_ble_state_name(s.state), s.connected, s.ready,
           s.target_name, s.peer_addr, s.rssi,
           s.passcode[0] ? s.passcode : "-");
    printf("last_tx=%s\nlast_rx=%s\nerror=%s\n",
           s.last_tx[0] ? s.last_tx : "-",
           s.last_rx[0] ? s.last_rx : "-",
           s.last_error[0] ? s.last_error : "-");
}

static void console_task(void *arg)
{
    (void)arg;
    char line[1024];
    printf("\nSerial commands: on | off | status | reconnect | raw <HEX> | help\n");
    printf("coral> ");
    fflush(stdout);
    while (true) {
        if (!fgets(line, sizeof(line), stdin)) {
            /* 串口监视器无输入时 fgets 会立即返回，不能重复打印提示符。 */
            vTaskDelay(pdMS_TO_TICKS(100));
            clearerr(stdin);
            continue;
        }
        line[strcspn(line, "\r\n")] = 0;

        if (strcmp(line, "on") == 0) {
            printf("power on: %s\n", esp_err_to_name(coral_ble_set_power(true)));
        } else if (strcmp(line, "off") == 0) {
            printf("power off: %s\n", esp_err_to_name(coral_ble_set_power(false)));
        } else if (strcmp(line, "status") == 0) {
            print_status();
        } else if (strcmp(line, "reconnect") == 0) {
            coral_ble_force_reconnect();
        } else if (strncmp(line, "raw ", 4) == 0) {
            uint8_t data[CORAL_MAX_TX_PACKET];
            int n = parse_hex(line + 4, data, sizeof(data));
            if (n <= 0) printf("invalid hex\n");
            else printf("raw send: %s\n", esp_err_to_name(coral_ble_send_raw(data, n)));
        } else if (strcmp(line, "help") == 0 || line[0] == 0) {
            printf("on | off | status | reconnect | raw <HEX> | help\n");
        } else {
            printf("unknown command; type help\n");
        }

        /* 仅在一条命令处理完成后显示下一次输入提示。 */
        printf("coral> ");
        fflush(stdout);
    }
}

void app_main(void)
{
    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ret = nvs_flash_init();
    }
    ESP_ERROR_CHECK(ret);

    ESP_LOGI(TAG, "Starting coral-light gateway");
    ESP_LOGI(TAG, "Target=%s service=0x%04X char=0x%04X",
             CORAL_TARGET_NAME, CORAL_SERVICE_UUID16, CORAL_CHAR_UUID16);

    ESP_ERROR_CHECK(app_wifi_start_softap());
    ESP_ERROR_CHECK(coral_ble_init());
    ESP_ERROR_CHECK(web_ui_start());

    xTaskCreate(console_task, "serial_console", 4096, NULL, 4, NULL);

    ESP_LOGI(TAG, "Connect to open Wi-Fi '%s' and browse http://192.168.4.1/",
             CORAL_AP_SSID);
}
