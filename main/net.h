/**
 * @file net.h
 * @brief Wi-Fi station + MQTT session with last-will "offline" status.
 *
 * Topics (prefix and device id are runtime values):
 *   <prefix>/<dev>/status     "online" / "offline" (retained, LWT)
 *   <prefix>/<dev>/telemetry  JSON records (QoS 1)
 *   <prefix>/<dev>/event      state changes and OTA progress (QoS 1)
 *   <prefix>/<dev>/cmd        commands to the node (subscribed, QoS 1)
 */
#pragma once

#include <stdbool.h>

#include "esp_err.h"
#include "freertos/FreeRTOS.h"

typedef void (*net_command_cb_t)(const char *data, int len);

esp_err_t net_start(const char *device_id, net_command_cb_t on_command);
bool net_is_connected(void);
bool net_wait_connected(TickType_t timeout);
/** Publish to <prefix>/<dev>/<suffix>. Returns the MQTT msg id, or -1. */
int net_publish(const char *suffix, const char *payload, int qos, bool retain);
