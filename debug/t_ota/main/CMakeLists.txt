idf_component_register(
    SRCS "t_ota.c" "ota_transport.c"
    INCLUDE_DIRS "."
    REQUIRES esp_wifi esp_netif esp_event nvs_flash esp_http_client
             app_update esp_timer mbedtls json
)
if(NOT CMAKE_BUILD_EARLY_EXPANSION AND T_OTA_FAIL_SELFTEST)
    target_compile_definitions(${COMPONENT_LIB} PRIVATE T_OTA_FAIL_SELFTEST=1)
endif()
