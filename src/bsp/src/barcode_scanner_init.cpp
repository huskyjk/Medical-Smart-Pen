#include "barcode_scanner_init.hpp"

#include "bsp_devices.hpp"

#include "driver/gpio.h"	// GPIO 是芯片引脚编号类型
#include "driver/uart.h"	// UART 是串口，用来收发扫码器数据
#include "esp_log.h"

namespace bsp_init::barcode_scanner_init
{
namespace
{

const char* TAG = "barcode_scanner_init";

constexpr uart_port_t kBarcodeScannerUart = UART_NUM_1;			// 使用 ESP32 的 1 号串口连接扫码器
constexpr gpio_num_t kBarcodeScannerTxGpio = GPIO_NUM_17;		// ESP32 TX，接扫码器 RX
constexpr gpio_num_t kBarcodeScannerRxGpio = GPIO_NUM_18;		// ESP32 RX，接扫码器 TX
constexpr gpio_num_t kBarcodeScannerTriggerGpio = GPIO_NUM_14;	// 扫码器 nTRIG 触发脚（硬件实际连接在 GPIO14）

}
 
esp_err_t m_init()
{
    bsp::barcode_scanner_config config;	// 这里把板级接线信息转换成扫码器驱动需要的配置
    config.uart_port = kBarcodeScannerUart;
    config.tx_gpio = kBarcodeScannerTxGpio;
    config.rx_gpio = kBarcodeScannerRxGpio;
    config.trigger_gpio = kBarcodeScannerTriggerGpio;

    const esp_err_t err = bsp_devices::g_barcode_scanner.m_init(config);	// 初始化全局扫码器对象
    if (err != ESP_OK)
    {
        ESP_LOGE(TAG, "扫码器初始化失败: %s", esp_err_to_name(err));
        return err;
    }

    ESP_LOGI(TAG, "扫码器 UART%d 初始化完成: TX=GPIO%d RX=GPIO%d nTRIG=GPIO%d",
             static_cast<int>(kBarcodeScannerUart),
             static_cast<int>(kBarcodeScannerTxGpio),
             static_cast<int>(kBarcodeScannerRxGpio),
             static_cast<int>(kBarcodeScannerTriggerGpio));    
    // === 设置扫码器为电平触发模式 ===
    esp_err_t mode_err = bsp_devices::g_barcode_scanner.m_set_read_mode(
        bsp::barcode_scanner::read_mode::k_level_trigger,
        pdMS_TO_TICKS(2000)
    );
    if (mode_err != ESP_OK) {
        ESP_LOGW(TAG, "设置读码模式失败: %s (继续运行，依赖默认模式)",
                 esp_err_to_name(mode_err));
    }
    
    return ESP_OK;
}

}
