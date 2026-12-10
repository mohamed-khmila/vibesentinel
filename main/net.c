/**
 * @file net.c
 * @brief Connectivity layer. Reconnection is handled by esp-wifi (we call
 *        esp_wifi_connect on every disconnect) and by esp-mqtt (automatic
 *        reconnect); the application only observes the CONNECTED bit.
 */
#include "net.h"

#include <stdio.h>
#include <string.h>

#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_netif_sntp.h"
#include "esp_wifi.h"
#include "freertos/event_groups.h"
#include "mqtt_client.h"
#include "sdkconfig.h"

#define BIT_WIFI_UP  BIT0
#define BIT_MQTT_UP  BIT1

static const char *TAG = "net";
static EventGroupHandle_t s_events;
static esp_mqtt_client_handle_t s_mqtt;
static net_command_cb_t s_on_command;
static char s_base[64];      /* "<prefix>/<dev>" */
static char s_status_topic[80];
static char s_cmd_topic[80];

static void wifi_handler(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    (void)data;
    if (base == WIFI_EVENT && (id == WIFI_EVENT_STA_START || id == WIFI_EVENT_STA_DISCONNECTED)) {
        xEventGroupClearBits(s_events, BIT_WIFI_UP);
        esp_wifi_connect();
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        ESP_LOGI(TAG, "got IP");
        xEventGroupSetBits(s_events, BIT_WIFI_UP);
    }
}

static void mqtt_handler(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    (void)base;
    esp_mqtt_event_handle_t ev = data;
    switch ((esp_mqtt_event_id_t)id) {
    case MQTT_EVENT_CONNECTED:
        ESP_LOGI(TAG, "MQTT connected");
        esp_mqtt_client_publish(s_mqtt, s_status_topic, "online", 0, 1, 1);
        esp_mqtt_client_subscribe(s_mqtt, s_cmd_topic, 1);
        xEventGroupSetBits(s_events, BIT_MQTT_UP);
        break;
    case MQTT_EVENT_DISCONNECTED:
        ESP_LOGW(TAG, "MQTT disconnected; records will be buffered");
        xEventGroupClearBits(s_events, BIT_MQTT_UP);
        break;
    case MQTT_EVENT_DATA:
        /* Commands are small JSON objects; ignore fragmented payloads. */
        if (s_on_command && ev->current_data_offset == 0 && ev->data_len == ev->total_data_len) {
            s_on_command(ev->data, ev->data_len);
        }
        break;
    default:
        break;
    }
}

esp_err_t net_start(const char *device_id, net_command_cb_t on_command)
{
    s_on_command = on_command;
    s_events = xEventGroupCreate();
    snprintf(s_base, sizeof(s_base), "%s/%s", CONFIG_VS_TOPIC_PREFIX, device_id);
    snprintf(s_status_topic, sizeof(s_status_topic), "%s/status", s_base);
    snprintf(s_cmd_topic, sizeof(s_cmd_topic), "%s/cmd", s_base);

    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    esp_netif_create_default_wifi_sta();
    const wifi_init_config_t init = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&init));
    ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, wifi_handler, NULL));
    ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, wifi_handler, NULL));

    wifi_config_t wc = {0};
    strlcpy((char *)wc.sta.ssid, CONFIG_VS_WIFI_SSID, sizeof(wc.sta.ssid));
    strlcpy((char *)wc.sta.password, CONFIG_VS_WIFI_PASSWORD, sizeof(wc.sta.password));
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &wc));
    /* Modem sleep: the radio sleeps between DTIM beacons while associated. */
    ESP_ERROR_CHECK(esp_wifi_set_ps(WIFI_PS_MIN_MODEM));
    ESP_ERROR_CHECK(esp_wifi_start());

    /* Wall-clock time for telemetry timestamps; until it syncs, records carry
     * uptime (the backend can tell the two apart by magnitude). */
    const esp_sntp_config_t sntp = ESP_NETIF_SNTP_DEFAULT_CONFIG("pool.ntp.org");
    ESP_ERROR_CHECK(esp_netif_sntp_init(&sntp));

    const esp_mqtt_client_config_t mc = {
        .broker.address.uri = CONFIG_VS_MQTT_BROKER_URI,
        .session.last_will = {
            .topic = s_status_topic,
            .msg = "offline",
            .qos = 1,
            .retain = 1,
        },
        .session.keepalive = 60,
    };
    s_mqtt = esp_mqtt_client_init(&mc);
    if (s_mqtt == NULL) {
        return ESP_FAIL;
    }
    ESP_ERROR_CHECK(esp_mqtt_client_register_event(s_mqtt, ESP_EVENT_ANY_ID, mqtt_handler, NULL));
    return esp_mqtt_client_start(s_mqtt);
}

bool net_is_connected(void)
{
    return s_events && (xEventGroupGetBits(s_events) & BIT_MQTT_UP);
}

bool net_wait_connected(TickType_t timeout)
{
    return s_events && (xEventGroupWaitBits(s_events, BIT_MQTT_UP, pdFALSE, pdTRUE, timeout) & BIT_MQTT_UP);
}

int net_publish(const char *suffix, const char *payload, int qos, bool retain)
{
    if (!net_is_connected()) {
        return -1;
    }
    char topic[96];
    snprintf(topic, sizeof(topic), "%s/%s", s_base, suffix);
    return esp_mqtt_client_publish(s_mqtt, topic, payload, 0, qos, retain ? 1 : 0);
}
