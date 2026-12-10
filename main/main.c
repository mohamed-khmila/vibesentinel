/**
 * @file main.c
 * @brief VibeSentinel firmware: task layout and the glue between them.
 *
 *   +-----------------+  window idx   +-------------------+  records  +----------------+
 *   | sampler (prio 6)| ------------> | analytics (prio 5)| --------> | uplink (prio 4)|
 *   | 1 kHz gptimer   |   queue(1)    | features, int8 AE |  sfq +    | JSON -> MQTT   |
 *   | MPU-6050 / demo |               | health, policy    |  mutex    | drain on reconn|
 *   +-----------------+               +-------------------+           +----------------+
 *            ^                                  |
 *            +------ next period (policy) ------+
 *
 * Why three tasks instead of one loop?
 *  - Sampling has a hard deadline (one sample per millisecond); it must never
 *    wait for TLS handshakes or Wi-Fi reconnects. It therefore runs at the
 *    highest application priority and does nothing but read the sensor.
 *  - Analytics is CPU work with a soft deadline: finish before the next
 *    window, i.e. within seconds. It takes well under a millisecond.
 *  - The uplink may block for seconds on the network. Isolating it means a
 *    broker outage degrades to "records are buffered", never to "samples are
 *    lost" or "the watchdog fires".
 *
 * Memory: two 1 KB sample buffers and the 64-record store-and-forward queue
 * are static, so the RAM budget is visible in the map file and there is no
 * heap fragmentation over months of uptime.
 */
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <sys/time.h>

#include "app.h"
#include "commands.h"
#include "driver/gptimer.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_pm.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "net.h"
#include "nvs_flash.h"
#include "ota.h"
#include "sdkconfig.h"
#include "sensor_mpu6050.h"
#include "vs/pipeline.h"
#include "vs/siggen.h"
#include "vs/telemetry.h"

static const char *TAG = "main";

/* In demo mode the policy periods are divided by this factor, so a viewer
 * sees commissioning finish in ~30 s instead of 5 minutes. */
#if CONFIG_VS_DEMO_MODE
#define VS_DEMO 1
#define PERIOD_DIVISOR 10u
#else
#define VS_DEMO 0
#define PERIOD_DIVISOR 1u
#endif

static char s_device_id[16];
static float s_buf[2][VS_WINDOW_LEN];
static QueueHandle_t s_window_q;
static volatile uint32_t s_period_ms = 1000u;
static TaskHandle_t s_sampler_task;
static TaskHandle_t s_uplink_task;
static gptimer_handle_t s_timer;

static vs_pipeline_t s_pipe;
static vs_sfq_t s_sfq;
static SemaphoreHandle_t s_sfq_mutex;
static volatile bool s_recommission;

static portMUX_TYPE s_demo_lock = portMUX_INITIALIZER_UNLOCKED;
static vs_machine_t s_demo_machine = {.shaft_hz = 29.0f, .a1 = 0.035f, .a2 = 0.007f, .noise_sd = 0.015f};

/* ------------------------------------------------------------------------ */
/* Hooks for commands.c                                                      */
/* ------------------------------------------------------------------------ */
void app_set_demo_fault(vs_fault_t fault, float severity)
{
    portENTER_CRITICAL(&s_demo_lock);
    s_demo_machine.fault = fault;
    s_demo_machine.severity = severity;
    portEXIT_CRITICAL(&s_demo_lock);
}

void app_request_recommission(void) { s_recommission = true; }

/* ------------------------------------------------------------------------ */
/* Sampler                                                                   */
/* ------------------------------------------------------------------------ */
static bool IRAM_ATTR on_sample_tick(gptimer_handle_t timer, const gptimer_alarm_event_data_t *ev, void *ctx)
{
    (void)timer;
    (void)ev;
    (void)ctx;
    BaseType_t woken = pdFALSE;
    vTaskNotifyGiveFromISR(s_sampler_task, &woken);
    return woken == pdTRUE;
}

static void timer_init(void)
{
    const gptimer_config_t cfg = {
        .clk_src = GPTIMER_CLK_SRC_DEFAULT,
        .direction = GPTIMER_COUNT_UP,
        .resolution_hz = 1000000, /* 1 us ticks */
    };
    ESP_ERROR_CHECK(gptimer_new_timer(&cfg, &s_timer));
    const gptimer_event_callbacks_t cbs = {.on_alarm = on_sample_tick};
    ESP_ERROR_CHECK(gptimer_register_event_callbacks(s_timer, &cbs, NULL));
    const gptimer_alarm_config_t alarm = {
        .alarm_count = 1000000 / VS_SAMPLE_RATE_HZ,
        .reload_count = 0,
        .flags.auto_reload_on_alarm = true,
    };
    ESP_ERROR_CHECK(gptimer_set_alarm_action(s_timer, &alarm));
}

/* Acquire one window from the MPU-6050. The timer is enabled only for the
 * ~256 ms of acquisition: gptimer holds a power-management lock while it is
 * enabled, so disabling it lets the chip enter light sleep between windows. */
static int acquire_from_sensor(float *dst)
{
    int missed = 0;
    ESP_ERROR_CHECK(gptimer_enable(s_timer));
    ESP_ERROR_CHECK(gptimer_start(s_timer));
    for (size_t i = 0; i < VS_WINDOW_LEN; ++i) {
        accel_g_t a = {0};
        if (ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(5)) == 0 || mpu6050_read(&a) != ESP_OK) {
            missed++;
            dst[i] = (i > 0) ? dst[i - 1] : 1.0f; /* sample-and-hold */
            continue;
        }
        /* Vector magnitude: insensitive to how the installer mounted the node. */
        dst[i] = sqrtf(a.x * a.x + a.y * a.y + a.z * a.z);
    }
    ESP_ERROR_CHECK(gptimer_stop(s_timer));
    ESP_ERROR_CHECK(gptimer_disable(s_timer));
    return missed;
}

static void sampler_task(void *arg)
{
    (void)arg;
    vs_siggen_t gen;
    vs_siggen_init(&gen, (uint32_t)esp_timer_get_time() ^ 0xA5A5A5A5u);
    TickType_t last_wake = xTaskGetTickCount();
    int idx = 0;

    for (;;) {
        float *dst = s_buf[idx];
        if (VS_DEMO) {
            vs_machine_t m;
            portENTER_CRITICAL(&s_demo_lock);
            m = s_demo_machine;
            portEXIT_CRITICAL(&s_demo_lock);
            vs_siggen_fill(&gen, &m, dst, VS_WINDOW_LEN, (float)VS_SAMPLE_RATE_HZ);
            vTaskDelay(pdMS_TO_TICKS(VS_WINDOW_LEN)); /* same wall time as a real window */
        } else {
            const int missed = acquire_from_sensor(dst);
            if (missed > 0) {
                ESP_LOGW(TAG, "%d/%u samples missed in this window", missed, (unsigned)VS_WINDOW_LEN);
            }
        }
        /* Queue depth 1 + double buffer: while analytics reads s_buf[idx],
         * the next window is written into the other buffer. The minimum
         * period (2 s / divisor) is orders of magnitude longer than the
         * analytics time, so a buffer is never overwritten while in use. */
        if (xQueueSend(s_window_q, &idx, 0) != pdTRUE) {
            ESP_LOGW(TAG, "analytics busy, window dropped");
        }
        idx ^= 1;
        xTaskDelayUntil(&last_wake, pdMS_TO_TICKS(s_period_ms));
    }
}

/* ------------------------------------------------------------------------ */
/* Analytics                                                                 */
/* ------------------------------------------------------------------------ */
static int64_t now_ms(void)
{
    struct timeval tv;
    gettimeofday(&tv, NULL);
    if (tv.tv_sec > 1700000000) { /* SNTP has set the clock */
        return (int64_t)tv.tv_sec * 1000 + tv.tv_usec / 1000;
    }
    return esp_timer_get_time() / 1000; /* uptime until then */
}

static void analytics_task(void *arg)
{
    (void)arg;
    vs_pipeline_init(&s_pipe, NULL, NULL);
    ESP_LOGI(TAG, "model %s, threshold %.4f", s_pipe.model->version, (double)s_pipe.model->threshold);

    for (;;) {
        int idx;
        xQueueReceive(s_window_q, &idx, portMAX_DELAY);
        if (s_recommission) {
            s_recommission = false;
            vs_pipeline_init(&s_pipe, NULL, NULL);
            net_publish("event", "{\"event\":\"recommissioning\"}", 1, false);
        }

        const int64_t t0 = esp_timer_get_time();
        vs_pipeline_out_t out;
        if (vs_pipeline_process(&s_pipe, s_buf[idx], now_ms(), &out) != 0) {
            ESP_LOGE(TAG, "pipeline error");
            continue;
        }
        const int64_t dt_us = esp_timer_get_time() - t0;
        ota_selftest_report(OTA_CHECK_PIPELINE);

        ESP_LOGI(TAG, "seq %lu %-13s score %.3f index %.2f (%lld us)", (unsigned long)out.record.seq,
                 vs_health_state_name(out.record.state), (double)out.record.score,
                 (double)out.record.smoothed, dt_us);

        if (out.state_changed) {
            char ev[96];
            snprintf(ev, sizeof(ev), "{\"event\":\"state\",\"state\":\"%s\",\"seq\":%lu}",
                     vs_health_state_name(out.record.state), (unsigned long)out.record.seq);
            net_publish("event", ev, 1, false);
        }
        if (out.publish) {
            xSemaphoreTake(s_sfq_mutex, portMAX_DELAY);
            vs_sfq_push(&s_sfq, &out.record);
            xSemaphoreGive(s_sfq_mutex);
            xTaskNotifyGive(s_uplink_task);
        }
        s_period_ms = out.next_period_ms / PERIOD_DIVISOR;
    }
}

/* ------------------------------------------------------------------------ */
/* Uplink                                                                    */
/* ------------------------------------------------------------------------ */
static void uplink_task(void *arg)
{
    (void)arg;
    static char json[512];
    bool reported = false;

    for (;;) {
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(5000));
        if (!net_is_connected()) {
            continue;
        }
        if (!reported) {
            ota_selftest_report(OTA_CHECK_MQTT);
            reported = true;
        }
        for (;;) {
            vs_record_t rec;
            xSemaphoreTake(s_sfq_mutex, portMAX_DELAY);
            const vs_record_t *head = vs_sfq_peek(&s_sfq);
            if (head != NULL) {
                rec = *head;
            }
            xSemaphoreGive(s_sfq_mutex);
            if (head == NULL) {
                break;
            }
            if (vs_record_to_json(&rec, s_device_id, json, sizeof(json)) < 0 ||
                net_publish("telemetry", json, 1, false) < 0) {
                break; /* keep the record; retry on next notification */
            }
            /* QoS 1: esp-mqtt keeps the message in its outbox and retransmits
             * until PUBACK, so the record can leave our queue now. */
            xSemaphoreTake(s_sfq_mutex, portMAX_DELAY);
            vs_sfq_pop(&s_sfq);
            xSemaphoreGive(s_sfq_mutex);
        }
    }
}

/* ------------------------------------------------------------------------ */
void app_main(void)
{
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        err = nvs_flash_init();
    }
    ESP_ERROR_CHECK(err);
    ota_selftest_begin();

    uint8_t mac[6];
    ESP_ERROR_CHECK(esp_read_mac(mac, ESP_MAC_WIFI_STA));
    snprintf(s_device_id, sizeof(s_device_id), "vs-%02x%02x%02x", mac[3], mac[4], mac[5]);
    ESP_LOGI(TAG, "VibeSentinel %s starting (%s mode)", s_device_id, VS_DEMO ? "demo" : "sensor");

#if CONFIG_PM_ENABLE
    const esp_pm_config_t pm = {.max_freq_mhz = 240, .min_freq_mhz = 80, .light_sleep_enable = true};
    ESP_ERROR_CHECK(esp_pm_configure(&pm));
#endif

    if (VS_DEMO) {
        ota_selftest_report(OTA_CHECK_SENSOR);
    } else if (mpu6050_init(CONFIG_VS_I2C_SDA_GPIO, CONFIG_VS_I2C_SCL_GPIO) == ESP_OK) {
        ota_selftest_report(OTA_CHECK_SENSOR);
        timer_init();
    } else {
        /* No sensor: keep running so the node can still be reached for an
         * OTA fix, but the self-test (if any) will roll this image back. */
        ESP_LOGE(TAG, "MPU-6050 not found on SDA=%d SCL=%d", CONFIG_VS_I2C_SDA_GPIO, CONFIG_VS_I2C_SCL_GPIO);
    }

    vs_sfq_init(&s_sfq);
    s_sfq_mutex = xSemaphoreCreateMutex();
    s_window_q = xQueueCreate(1, sizeof(int));
    configASSERT(s_sfq_mutex && s_window_q);

    ESP_ERROR_CHECK(net_start(s_device_id, commands_handle));

    xTaskCreatePinnedToCore(uplink_task, "uplink", 6144, NULL, 4, &s_uplink_task, 0);
    xTaskCreatePinnedToCore(analytics_task, "analytics", 6144, NULL, 5, NULL, 1);
    if (VS_DEMO || s_timer != NULL) {
        xTaskCreatePinnedToCore(sampler_task, "sampler", 4096, NULL, 6, &s_sampler_task, 1);
    }
}
