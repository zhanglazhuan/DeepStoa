idf_component_register(
    SRCS "wifi_manager.c" "wifi_store.c" "wifi_service.c" "wifi_diagnostics.c"
    INCLUDE_DIRS "."
    REQUIRES esp_wifi esp_netif esp_event nvs_flash driver events
    PRIV_REQUIRES controller lwip   # FlashDB 的 g_kvdb; optional ICMP diagnostics
)
