/**
 * @file commands.c
 * @brief Command dispatcher. Runs in the MQTT task context, so every action
 *        is either instantaneous or handed to its own task (OTA).
 */
#include "commands.h"

#include <string.h>

#include "app.h"
#include "cJSON.h"
#include "esp_log.h"
#include "ota.h"

static const char *TAG = "cmd";

static vs_fault_t parse_fault(const char *s)
{
    if (strcmp(s, "imbalance") == 0) return VS_FAULT_IMBALANCE;
    if (strcmp(s, "bearing") == 0) return VS_FAULT_BEARING_OUTER;
    if (strcmp(s, "looseness") == 0) return VS_FAULT_LOOSENESS;
    return VS_FAULT_NONE;
}

void commands_handle(const char *data, int len)
{
    cJSON *root = cJSON_ParseWithLength(data, (size_t)len);
    if (root == NULL) {
        ESP_LOGW(TAG, "ignoring non-JSON command");
        return;
    }
    const cJSON *ota = cJSON_GetObjectItemCaseSensitive(root, "ota");
    const cJSON *rec = cJSON_GetObjectItemCaseSensitive(root, "recommission");
    const cJSON *fault = cJSON_GetObjectItemCaseSensitive(root, "demo_fault");
    const cJSON *sev = cJSON_GetObjectItemCaseSensitive(root, "severity");

    if (cJSON_IsString(ota)) {
        ESP_LOGI(TAG, "OTA requested");
        ota_start_async(ota->valuestring);
    }
    if (cJSON_IsTrue(rec)) {
        ESP_LOGI(TAG, "recommissioning requested");
        app_request_recommission();
    }
    if (cJSON_IsString(fault)) {
        const float s = cJSON_IsNumber(sev) ? (float)sev->valuedouble : 0.5f;
        ESP_LOGI(TAG, "demo fault %s severity %.2f", fault->valuestring, (double)s);
        app_set_demo_fault(parse_fault(fault->valuestring), s);
    }
    cJSON_Delete(root);
}
