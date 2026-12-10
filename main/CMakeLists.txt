idf_component_register(
    SRCS "main.c" "sensor_mpu6050.c" "net.c" "ota.c" "commands.c"
    INCLUDE_DIRS "."
    REQUIRES vs_core esp_driver_i2c esp_driver_gptimer esp_wifi esp_netif esp_event
             nvs_flash mqtt esp_https_ota app_update esp_http_client mbedtls json esp_timer
             esp_pm
)
target_compile_options(${COMPONENT_LIB} PRIVATE -Wall -Wextra -Werror)
