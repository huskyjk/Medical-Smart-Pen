#include "display_init.hpp"

#include "display.hpp"
#include "bsp_devices.hpp"

#include "driver/spi_master.h"
#include "esp_err.h"
#include "esp_log.h"

namespace display_init
{
namespace
{

const char* TAG = "display_init";

}

esp_err_t m_init()
{
    ESP_LOGI(TAG, "初始化屏幕...");

    bsp::display_config config;
    config.spi_host = SPI2_HOST;           // 使用 SPI2 主机 
   
    config.dc_gpio = GPIO_NUM_40;          // 数据/命令引脚 (GPIO40 -> SPI_DC)  
    config.cs_gpio = GPIO_NUM_21;          // 片选引脚 (GPIO21 -> SPI_CS)
    config.sck_gpio = GPIO_NUM_42;         // SPI SCK 引脚 (GPIO42 -> SPI_SCK) 
    config.mosi_gpio = GPIO_NUM_41;        // SPI MOSI 引脚 (GPIO41 -> SPI_MOSI)
    config.reset_gpio = GPIO_NUM_45;       // 复位引脚 (GPIO45 -> SPI_RESET)
    config.backlight_gpio = GPIO_NUM_NC;   // 背光由硬件电路控制（LEDA/LEDK + MOSFET），无需 GPIO
    config.spi_clock_speed_hz = 40 * 1000 * 1000;  // 40MHz SPI 时钟
    config.width = 240;                  // 屏幕宽度
    config.height = 240;                 // 屏幕高度

    esp_err_t err = bsp_devices::g_screen_display.m_init(config);
    if (err != ESP_OK)
    {
        ESP_LOGE(TAG, "屏幕初始化失败: %s", esp_err_to_name(err));
        return err;
    }

    // 填充白色屏幕进行测试
    ESP_LOGI(TAG, "测试屏幕显示...");
    err = bsp_devices::g_screen_display.m_clear(0xFFFF);
    if (err != ESP_OK)
    {
        ESP_LOGE(TAG, "清屏失败: %s", esp_err_to_name(err));
    }

    ESP_LOGI(TAG, "屏幕初始化完成");
    return ESP_OK;
}

} // namespace display_init