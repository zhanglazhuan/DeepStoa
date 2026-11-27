idf_component_register(
    SRCS "ota.c" "ota_transport.c"
    INCLUDE_DIRS "."
    REQUIRES lvgl esp_common
    PRIV_REQUIRES esp_http_client esp-tls json nvs_flash app_update wifi flash
                  esp_timer mbedtls heap battery
)
