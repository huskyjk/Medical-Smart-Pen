idf_component_register(
    SRCS
        "src/barcode_scanner_init.cpp"
        "src/bsp_devices.cpp"
        "src/bsp_init.cpp"
        "src/button_init.cpp"
        "src/display_init.cpp"
        "src/wifi_init.cpp"
    INCLUDE_DIRS "include"
    REQUIRES bsp_driver
    PRIV_REQUIRES
        esp_event
        esp_netif
        esp_wifi
        esp_driver_gpio
        esp_driver_spi
        esp_driver_uart
        freertos
        log
        network_provisioning
        nvs_flash
)
