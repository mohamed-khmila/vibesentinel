/**
 * @file sensor_mpu6050.h
 * @brief Minimal MPU-6050 accelerometer driver on the ESP-IDF I2C master API.
 *
 * Only what the application needs: identify the chip, configure +/-4 g full
 * scale with the digital low-pass filter at 260 Hz (anti-aliasing well below
 * the 500 Hz Nyquist limit of our 1 kHz sampling), and read the three axes.
 */
#pragma once

#include "esp_err.h"

typedef struct {
    float x, y, z; /**< Acceleration in g. */
} accel_g_t;

esp_err_t mpu6050_init(int sda_gpio, int scl_gpio);
/** Read the WHO_AM_I register; used by the OTA self-test. */
esp_err_t mpu6050_probe(void);
esp_err_t mpu6050_read(accel_g_t *out);
