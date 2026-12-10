/**
 * @file ota.c
 * @brief OTA download task and post-update self-test / rollback logic.
 */
#include "ota.h"

#include <stdio.h>
#include <string.h>

#include "esp_crt_bundle.h"
#include "esp_http_client.h"
#include "esp_https_ota.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "net.h"
#include "sdkconfig.h"

static const char *TAG = "ota";
static volatile bool s_pending_verify;
static volatile unsigned s_checks;
static esp_timer_handle_t s_deadline;
static volatile bool s_busy;
static char s_url[256];

static void deadline_cb(void *arg)
{
    (void)arg;
    ESP_LOGE(TAG, "self-test timed out (checks=0x%x): rolling back", s_checks);
    esp_ota_mark_app_invalid_rollback_and_reboot();
}

void ota_selftest_begin(void)
{
    const esp_partition_t *running = esp_ota_get_running_partition();
    esp_ota_img_states_t state;
    if (esp_ota_get_state_partition(running, &state) != ESP_OK || state != ESP_OTA_IMG_PENDING_VERIFY) {
        return;
    }
    s_pending_verify = true;
    ESP_LOGW(TAG, "new image in %s is PENDING_VERIFY; %d s to pass self-test", running->label,
             CONFIG_VS_OTA_SELFTEST_TIMEOUT_S);
    const esp_timer_create_args_t args = {.callback = deadline_cb, .name = "ota_deadline"};
    ESP_ERROR_CHECK(esp_timer_create(&args, &s_deadline));
    ESP_ERROR_CHECK(esp_timer_start_once(s_deadline, (uint64_t)CONFIG_VS_OTA_SELFTEST_TIMEOUT_S * 1000000ULL));
}

void ota_selftest_report(unsigned check_bit)
{
    if (!s_pending_verify) {
        return;
    }
    s_checks |= check_bit;
    if ((s_checks & OTA_CHECK_ALL) == OTA_CHECK_ALL) {
        s_pending_verify = false;
        esp_timer_stop(s_deadline);
        esp_ota_mark_app_valid_cancel_rollback();
        ESP_LOGI(TAG, "self-test passed: image confirmed");
        net_publish("event", "{\"event\":\"ota_confirmed\"}", 1, false);
    }
}

static void ota_task(void *arg)
{
    (void)arg;
    char msg[160];
    snprintf(msg, sizeof(msg), "{\"event\":\"ota_start\",\"url\":\"%.100s\"}", s_url);
    net_publish("event", msg, 1, false);

    esp_http_client_config_t http = {
        .url = s_url,
        .crt_bundle_attach = esp_crt_bundle_attach,
        .timeout_ms = 15000,
        .keep_alive_enable = true,
    };
    const esp_https_ota_config_t cfg = {.http_config = &http};
    const esp_err_t err = esp_https_ota(&cfg);
    if (err == ESP_OK) {
        net_publish("event", "{\"event\":\"ota_rebooting\"}", 1, false);
        vTaskDelay(pdMS_TO_TICKS(500)); /* let the MQTT message leave */
        esp_restart();
    }
    snprintf(msg, sizeof(msg), "{\"event\":\"ota_failed\",\"err\":\"%s\"}", esp_err_to_name(err));
    ESP_LOGE(TAG, "%s", msg);
    net_publish("event", msg, 1, false);
    s_busy = false;
    vTaskDelete(NULL);
}

void ota_start_async(const char *url)
{
    if (s_busy || url == NULL || strncmp(url, "https://", 8) != 0) {
        ESP_LOGW(TAG, "OTA rejected (busy or not https)");
        return;
    }
    s_busy = true;
    strlcpy(s_url, url, sizeof(s_url));
    if (xTaskCreate(ota_task, "ota", 8192, NULL, 4, NULL) != pdPASS) {
        s_busy = false;
    }
}
