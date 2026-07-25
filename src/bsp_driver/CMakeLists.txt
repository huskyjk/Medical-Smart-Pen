idf_component_register(
    SRCS "src/barcode_scanner.cpp" "src/display.cpp" "src/audio_driver.cpp"
    INCLUDE_DIRS "include"
    REQUIRES freertos esp_driver_gpio esp_driver_spi esp_driver_uart esp_driver_i2s
)