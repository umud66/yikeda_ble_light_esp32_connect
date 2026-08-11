#include "app_wifi.h"
#include "app_config.h"

#include <stdio.h>
#include <string.h>

#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_wifi.h"

static const char *TAG = "softap";

static void wifi_event_handler(void *arg,
                               esp_event_base_t event_base,
                               int32_t event_id,
                               void *event_data)
{
    (void)arg;
    (void)event_base;
    if (event_id == WIFI_EVENT_AP_STACONNECTED) {
        wifi_event_ap_staconnected_t *e = event_data;
        ESP_LOGI(TAG, "Station joined, aid=%d", e->aid);
    } else if (event_id == WIFI_EVENT_AP_STADISCONNECTED) {
        wifi_event_ap_stadisconnected_t *e = event_data;
        ESP_LOGI(TAG, "Station left, aid=%d", e->aid);
    }
}

esp_err_t app_wifi_start_softap(void)
{
    ESP_ERROR_CHECK(esp_netif_init());
    esp_err_t loop_err = esp_event_loop_create_default();
    if (loop_err != ESP_OK && loop_err != ESP_ERR_INVALID_STATE) {
        return loop_err;
    }

    esp_netif_t *ap = esp_netif_create_default_wifi_ap();
    if (!ap) return ESP_FAIL;

    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&cfg));
    ESP_ERROR_CHECK(esp_event_handler_register(
        WIFI_EVENT, ESP_EVENT_ANY_ID, &wifi_event_handler, NULL));

    wifi_config_t wifi_config = {0};
    snprintf((char *)wifi_config.ap.ssid, sizeof(wifi_config.ap.ssid), "%s", CORAL_AP_SSID);
    wifi_config.ap.ssid_len = strlen(CORAL_AP_SSID);
    wifi_config.ap.channel = CORAL_AP_CHANNEL;
    wifi_config.ap.max_connection = CORAL_AP_MAX_CONNECTIONS;
    wifi_config.ap.authmode = WIFI_AUTH_OPEN;
    wifi_config.ap.pmf_cfg.required = false;

    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_AP));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_AP, &wifi_config));
    ESP_ERROR_CHECK(esp_wifi_start());

    esp_netif_ip_info_t ip;
    if (esp_netif_get_ip_info(ap, &ip) == ESP_OK) {
        ESP_LOGI(TAG, "Open AP '%s' ready; web UI: http://" IPSTR "/",
                 CORAL_AP_SSID, IP2STR(&ip.ip));
    } else {
        ESP_LOGI(TAG, "Open AP '%s' ready; default web UI: http://192.168.4.1/",
                 CORAL_AP_SSID);
    }
    return ESP_OK;
}
