idf_component_register(
    SRCS "src/medicine_lookup_task.cpp" "src/display_task.cpp" "src/tts_broadcast_task.cpp" "src/medicine_cache.cpp"
    INCLUDE_DIRS "include"
    PRIV_REQUIRES
        bsp
        bsp_driver
        esp-tls
        esp_http_client
        esp_netif
        spiffs
        espressif__cjson
        freertos
        log
)
