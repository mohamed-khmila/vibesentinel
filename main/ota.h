/**
 * @file ota.h
 * @brief HTTPS OTA with A/B partitions and automatic rollback.
 *
 * Life of an update:
 *   1. A {"ota":"https://.../vibesentinel.bin"} command arrives over MQTT.
 *   2. The image is streamed into the inactive OTA slot and its SHA-256 is
 *      checked by esp_https_ota; the boot partition is switched; reboot.
 *   3. The new image boots in state PENDING_VERIFY. It must pass a
 *      self-test (sensor answers, MQTT connects, pipeline processes a window)
 *      within CONFIG_VS_OTA_SELFTEST_TIMEOUT_S seconds.
 *   4. Pass: the image is marked valid. Fail or hang: the device marks it
 *      invalid and reboots, and the bootloader returns to the previous
 *      image. A watchdog reset during the test has the same effect, because
 *      an image left in PENDING_VERIFY is rolled back on the next boot.
 */
#pragma once

#include <stdbool.h>

/** Call early in app_main. Starts the self-test timer if the image is new. */
void ota_selftest_begin(void);
/** Report one self-test condition; the image is confirmed once all are met. */
void ota_selftest_report(unsigned check_bit);
/** Start an update in a dedicated task. Ignored if one is already running. */
void ota_start_async(const char *url);

#define OTA_CHECK_SENSOR   (1u << 0)
#define OTA_CHECK_MQTT     (1u << 1)
#define OTA_CHECK_PIPELINE (1u << 2)
#define OTA_CHECK_ALL      (OTA_CHECK_SENSOR | OTA_CHECK_MQTT | OTA_CHECK_PIPELINE)
