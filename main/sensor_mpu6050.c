/**
 * @file sensor_mpu6050.c
 * @brief MPU-6050 register-level driver.
 */
#include "sensor_mpu6050.h"

#include "driver/i2c_master.h"
#include "esp_check.h"

#define MPU_ADDR          0x68
#define REG_SMPLRT_DIV    0x19
#define REG_CONFIG        0x1A
#define REG_ACCEL_CONFIG  0x1C
#define REG_ACCEL_XOUT_H  0x3B
#define REG_PWR_MGMT_1    0x6B
#define REG_WHO_AM_I      0x75
#define WHO_AM_I_VALUE    0x68
#define LSB_PER_G_4G      8192.0f
#define I2C_TIMEOUT_MS    10

static const char *TAG = "mpu6050";
static i2c_master_bus_handle_t s_bus;
static i2c_master_dev_handle_t s_dev;

static esp_err_t write_reg(uint8_t reg, uint8_t val)
{
    const uint8_t buf[2] = {reg, val};
    return i2c_master_transmit(s_dev, buf, sizeof(buf), I2C_TIMEOUT_MS);
}

esp_err_t mpu6050_probe(void)
{
    uint8_t reg = REG_WHO_AM_I, id = 0;
    ESP_RETURN_ON_ERROR(i2c_master_transmit_receive(s_dev, &reg, 1, &id, 1, I2C_TIMEOUT_MS), TAG,
                        "WHO_AM_I read failed");
    return (id == WHO_AM_I_VALUE) ? ESP_OK : ESP_ERR_NOT_FOUND;
}

esp_err_t mpu6050_init(int sda_gpio, int scl_gpio)
{
    const i2c_master_bus_config_t bus_cfg = {
        .i2c_port = I2C_NUM_0,
        .sda_io_num = sda_gpio,
        .scl_io_num = scl_gpio,
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = true,
    };
    ESP_RETURN_ON_ERROR(i2c_new_master_bus(&bus_cfg, &s_bus), TAG, "bus init");

    const i2c_device_config_t dev_cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = MPU_ADDR,
        .scl_speed_hz = 400000, /* 6-byte burst = ~180 us, fits a 1 ms period */
    };
    ESP_RETURN_ON_ERROR(i2c_master_bus_add_device(s_bus, &dev_cfg, &s_dev), TAG, "add device");

    ESP_RETURN_ON_ERROR(mpu6050_probe(), TAG, "chip not found");
    ESP_RETURN_ON_ERROR(write_reg(REG_PWR_MGMT_1, 0x01), TAG, "wake (PLL with X gyro ref)");
    ESP_RETURN_ON_ERROR(write_reg(REG_CONFIG, 0x00), TAG, "DLPF 260 Hz");
    ESP_RETURN_ON_ERROR(write_reg(REG_SMPLRT_DIV, 0x00), TAG, "1 kHz internal rate");
    ESP_RETURN_ON_ERROR(write_reg(REG_ACCEL_CONFIG, 0x08), TAG, "+/-4 g");
    return ESP_OK;
}

esp_err_t mpu6050_read(accel_g_t *out)
{
    uint8_t reg = REG_ACCEL_XOUT_H, raw[6];
    ESP_RETURN_ON_ERROR(i2c_master_transmit_receive(s_dev, &reg, 1, raw, sizeof(raw), I2C_TIMEOUT_MS),
                        TAG, "burst read");
    out->x = (float)(int16_t)((raw[0] << 8) | raw[1]) / LSB_PER_G_4G;
    out->y = (float)(int16_t)((raw[2] << 8) | raw[3]) / LSB_PER_G_4G;
    out->z = (float)(int16_t)((raw[4] << 8) | raw[5]) / LSB_PER_G_4G;
    return ESP_OK;
}
