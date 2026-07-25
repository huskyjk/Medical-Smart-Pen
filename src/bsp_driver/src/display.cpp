/**
 * @file display.cpp
 * @brief ST7789 显示屏驱动实现
 * 
 * 本文件实现了基于 SPI 通信的 ST7789 TFT 显示屏驱动，支持屏幕初始化、绘图
 * 等功能。包含硬件控制、SPI 通信、图形绘制等模块。
 */

#include "freertos/FreeRTOS.h"
#include "display.hpp"
#include <cstring>
#include <vector>
#include "freertos/task.h"
#include "esp_log.h"

namespace
{
const char* TAG = "display";  ///< ESP_LOG 日志标签

/**
 * @brief 检查GPIO是否已配置（非GPIO_NUM_NC）
 * @param gpio GPIO引脚号
 * @return true表示已配置，false表示未配置
 */
inline bool s_gpio_is_configured(gpio_num_t gpio)
{
    return gpio != GPIO_NUM_NC;
}

/**
 * @brief 检查SPI主机是否有效
 * @param host SPI主机号
 * @return true表示有效，false表示无效
 */
inline bool s_spi_host_is_valid(spi_host_device_t host)
{
    return host == SPI2_HOST || host == SPI3_HOST;
}
}
namespace bsp
{
namespace
{

constexpr uint16_t k_row_offset = 0x28;     // 行偏移，屏幕内部起始行地址
constexpr uint16_t k_column_offset = 0x00;   // 列偏移，屏幕内部起始列地址

// ST7789P3 屏幕初始化序列 (参考项目 16_SPILCD)
// 格式: [命令][参数数量][参数...]
// 参数数量为 0x80 时表示延迟(单位:ms)，后跟延迟时间
constexpr uint8_t s_screen_init_sequence[] = {
    0x11, 0x80, 0x78,           // SLPOUT: Sleep out, delay 120ms
    0xB2, 0x05, 0x0C, 0x0C, 0x00, 0x33, 0x33,  // PORCH: Porch control
    0x35, 0x01, 0x00,           // TEON: Tearing effect line on
    0x36, 0x02, 0x70, 0xA0,     // MADCTL: Memory access control
    0x3A, 0x01, 0x05,           // COLMOD: Interface pixel format, RGB565 (16-bit)
    0xB7, 0x01, 0x35,           // GCTRL: Gate control
    0xBB, 0x01, 0x2D,           // VCOMS: VCOM setting
    0xC0, 0x01, 0x2C,           // LCMCTRL: LCM control
    0xC2, 0x01, 0x01,           // VDVVRHEN: VDV and VRH command enable
    0xC3, 0x01, 0x15,           // VRHS: VRH set
    0xC4, 0x01, 0x20,           // VDVS: VDV set
    0xC6, 0x01, 0x0F,           // FRCTRL1: Frame rate control in normal mode
    0xD0, 0x02, 0xA4, 0xA1,     // PWCTRL1: Power control 1
    0xD6, 0x01, 0xA1,           // MADCTL2: Memory access control 2
    0xE0, 0x0E, 0x70, 0x05, 0x0A, 0x0B, 0x0A, 0x27, 0x2F, 0x44, 0x47, 0x37, 0x14, 0x14, 0x29, 0x2F,  // PVGAMCTRL: Positive gamma correction (14 params)
    0xE1, 0x0E, 0x70, 0x07, 0x0C, 0x08, 0x08, 0x04, 0x2F, 0x33, 0x46, 0x18, 0x15, 0x15, 0x2B, 0x2D,  // NVGAMCTRL: Negative gamma correction (14 params)
    0x21, 0x00,                 // INVON: Display Inversion On
    0x29, 0x00,                 // DISON: Display on
};

// 8x16 点阵字体 (ASCII 32-127)
constexpr uint8_t s_font_8x16[96][16] = {
    {0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00},
    {0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00},
    {0x00,0x00,0x00,0x2f,0x00,0x00,0x00,0x2f,0x00,0x00,0x00,0x2f,0x00,0x00,0x00,0x00},
    {0x00,0x00,0x36,0x36,0x00,0x00,0x36,0x36,0x00,0x00,0x36,0x36,0x00,0x00,0x00,0x00},
    {0x24,0x66,0xFF,0x66,0x24,0x24,0x66,0xFF,0x66,0x24,0x24,0x66,0xFF,0x66,0x24,0x00},
    {0x00,0x00,0x66,0xFF,0xFF,0x3C,0x18,0xFF,0xFF,0x66,0x00,0x00,0x00,0x00,0x00,0x00},
    {0x00,0x18,0x3C,0x3C,0x18,0x00,0x00,0x00,0x18,0x3C,0x3C,0x18,0x00,0x00,0x00,0x00},
    {0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00},
    {0x00,0x18,0x3C,0x7E,0x7E,0x7E,0x7E,0x7E,0x7E,0x7E,0x3C,0x18,0x00,0x00,0x00,0x00},
    {0x00,0x0C,0x18,0x18,0x18,0x18,0x18,0x18,0x18,0x18,0x18,0x0C,0x00,0x00,0x00,0x00},
    {0x00,0x3C,0x66,0x66,0x66,0x3C,0x18,0x3C,0x66,0x66,0x66,0x3C,0x00,0x00,0x00,0x00},
    {0x00,0x3C,0x66,0x66,0x66,0x3C,0x66,0x66,0x66,0x66,0x66,0x3C,0x00,0x00,0x00,0x00},
    {0x00,0x18,0x3C,0x7E,0x7E,0x18,0x18,0x18,0x18,0x18,0x7E,0x00,0x00,0x00,0x00,0x00},  // '+'
    {0x00,0xFF,0xFF,0x66,0x66,0x3C,0x66,0x66,0x66,0x66,0xFF,0xFF,0x00,0x00,0x00,0x00},
    {0x00,0x3C,0x66,0x66,0x66,0x3C,0x66,0x66,0x66,0xFF,0xFF,0xFF,0x00,0x00,0x00,0x00},
    {0x00,0x18,0x18,0x18,0x18,0x18,0x18,0x18,0x18,0x18,0x18,0x00,0x00,0x00,0x00,0x00},
    {0x00,0x3C,0x66,0x66,0x66,0x3C,0x66,0x66,0x66,0x66,0x66,0x3C,0x00,0x00,0x00,0x00},
    {0x00,0x7E,0x7E,0x7E,0x7E,0x7E,0x7E,0x7E,0x7E,0x7E,0x7E,0x00,0x00,0x00,0x00,0x00},  // '_'
    {0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00},
    {0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00},
    {0x00,0x00,0x18,0x3C,0x7E,0x7E,0x7E,0x7E,0x7E,0x7E,0x3C,0x18,0x00,0x00,0x00,0x00},
    {0x00,0x00,0x18,0x18,0x18,0x18,0x18,0x18,0x18,0x18,0x18,0x18,0x00,0x00,0x00,0x00},
    {0x00,0x00,0x7E,0x7E,0x3C,0x3C,0x18,0x18,0x3C,0x3C,0x7E,0x7E,0x00,0x00,0x00,0x00},
    {0x00,0x00,0x7E,0x7E,0x66,0x66,0x66,0x66,0x66,0x66,0x66,0x66,0x00,0x00,0x00,0x00},
    {0x00,0x00,0x18,0x3C,0x7E,0x7E,0xFF,0xFF,0x3C,0x3C,0x18,0x18,0x00,0x00,0x00,0x00},
    {0x00,0x00,0xFF,0xFF,0x66,0x66,0x3C,0x3C,0x66,0x66,0xFF,0xFF,0x00,0x00,0x00,0x00},
    {0x00,0x00,0x3C,0x66,0x66,0x66,0x3C,0x18,0x18,0x18,0x18,0x18,0x00,0x00,0x00,0x00},
    {0x00,0x00,0x7E,0x7E,0x66,0x66,0x66,0x66,0x66,0x66,0x7E,0x7E,0x00,0x00,0x00,0x00},
    {0x00,0x00,0x18,0x18,0x18,0x18,0x18,0x18,0x18,0x18,0x18,0x18,0x00,0x00,0x00,0x00},
    {0x00,0x00,0x3C,0x3C,0x00,0x00,0x3C,0x3C,0x00,0x00,0x3C,0x3C,0x00,0x00,0x00,0x00},
    {0x00,0x00,0x18,0x18,0x00,0x00,0x18,0x18,0x00,0x00,0x18,0x18,0x00,0x00,0x00,0x00},
    {0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00},
    {0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00},
    {0x00,0x00,0x3C,0x66,0x66,0x66,0x7E,0x66,0x66,0x66,0x66,0x3C,0x00,0x00,0x00,0x00},
    {0x00,0x00,0x18,0x3C,0x18,0x18,0x18,0x18,0x18,0x18,0x18,0x7E,0x00,0x00,0x00,0x00},
    {0x00,0x00,0x7E,0x66,0x66,0x3C,0x18,0x3C,0x66,0x66,0x66,0x7E,0x00,0x00,0x00,0x00},
    {0x00,0x00,0x7E,0x66,0x66,0x3C,0x18,0x3C,0x66,0x66,0x66,0x7E,0x00,0x00,0x00,0x00},
    {0x00,0x00,0x18,0x3C,0x7E,0x7E,0xFF,0xFF,0x18,0x18,0x18,0x18,0x00,0x00,0x00,0x00},
    {0x00,0x00,0xFF,0xFF,0x66,0x66,0x66,0x66,0x66,0x66,0x66,0x7E,0x00,0x00,0x00,0x00},
    {0x00,0x00,0x3C,0x18,0x18,0x18,0x18,0x18,0x18,0x66,0x66,0x3C,0x00,0x00,0x00,0x00},
    {0x00,0x00,0x66,0x66,0x66,0x66,0x66,0x66,0x66,0x66,0x66,0x7E,0x00,0x00,0x00,0x00},
    {0x00,0x00,0x3C,0x66,0x66,0x66,0x3C,0x66,0x66,0x66,0x66,0x3C,0x00,0x00,0x00,0x00},
    {0x00,0x00,0x18,0x18,0x18,0x18,0x18,0x18,0x18,0x18,0x18,0x3C,0x00,0x00,0x00,0x00},
    {0x00,0x00,0x66,0x66,0x66,0x66,0x66,0x66,0x66,0x66,0x66,0x3C,0x00,0x00,0x00,0x00},
    {0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00},
    {0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00},
    {0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00},
    {0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00},
    {0x00,0x00,0x18,0x18,0x3C,0x3C,0x7E,0x7E,0x7E,0x7E,0x3C,0x3C,0x00,0x00,0x00,0x00},
    {0x00,0x00,0x66,0x66,0x66,0x66,0xFF,0xFF,0xFF,0xFF,0x66,0x66,0x00,0x00,0x00,0x00},
    {0x00,0x00,0xFF,0xFF,0x66,0x66,0x3C,0x3C,0x66,0x66,0xFF,0xFF,0x00,0x00,0x00,0x00},
    {0x00,0x00,0x18,0x18,0x3C,0x3C,0x66,0x66,0x66,0x66,0x66,0x66,0x00,0x00,0x00,0x00},
    {0x00,0x00,0x7E,0x7E,0x66,0x66,0x66,0x66,0x66,0x66,0x66,0x66,0x00,0x00,0x00,0x00},
    {0x00,0x00,0xFF,0xFF,0x66,0x66,0x66,0x66,0x66,0x66,0x66,0x66,0x00,0x00,0x00,0x00},
    {0x00,0x00,0xFF,0xFF,0x66,0x66,0x66,0x66,0x66,0x66,0xFF,0xFF,0x00,0x00,0x00,0x00},
    {0x00,0x00,0xFF,0xFF,0x66,0x66,0x3C,0x3C,0x18,0x18,0x18,0x18,0x00,0x00,0x00,0x00},
    {0x00,0x00,0x66,0x66,0x66,0x66,0x66,0x66,0x66,0x66,0xFF,0xFF,0x00,0x00,0x00,0x00},
    {0x00,0x00,0x66,0x66,0x66,0x66,0x66,0x66,0x66,0x66,0xFF,0xFF,0x00,0x00,0x00,0x00},
    {0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00},
    {0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00},
    {0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00},
    {0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00},
    {0x00,0x00,0x00,0x18,0x18,0x00,0x00,0x18,0x18,0x00,0x00,0x18,0x18,0x00,0x00,0x00},
    {0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00},
    {0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00},
    {0x00,0x00,0x3C,0x66,0x66,0x66,0x66,0x66,0x66,0x66,0x66,0x3C,0x00,0x00,0x00,0x00},
    {0x00,0x00,0x18,0x3C,0x7E,0x7E,0x7E,0x7E,0x7E,0x7E,0x3C,0x18,0x00,0x00,0x00,0x00},
    {0x00,0x00,0xFF,0xFF,0x66,0x66,0x66,0x66,0x66,0x66,0x66,0x66,0x00,0x00,0x00,0x00},
    {0x00,0x00,0xFF,0xFF,0x66,0x66,0x66,0x66,0x66,0x66,0xFF,0xFF,0x00,0x00,0x00,0x00},
    {0x00,0x00,0x18,0x3C,0x7E,0x66,0x66,0x66,0x66,0x66,0x66,0x66,0x00,0x00,0x00,0x00},
    {0x00,0x00,0xFF,0xFF,0x66,0x66,0x66,0x66,0x66,0x66,0xFF,0xFF,0x00,0x00,0x00,0x00},
    {0x00,0x00,0xFF,0xFF,0x66,0x66,0x66,0x66,0x66,0x66,0x66,0x66,0x00,0x00,0x00,0x00},
    {0x00,0x00,0x18,0x18,0x18,0x18,0x18,0x18,0x18,0x18,0x18,0x3C,0x00,0x00,0x00,0x00},
    {0x00,0x00,0x66,0x66,0x66,0x66,0x66,0x66,0x66,0x66,0x66,0x7E,0x00,0x00,0x00,0x00},
    {0x00,0x00,0x66,0x66,0x66,0x66,0x66,0x66,0x66,0x66,0x66,0x7E,0x00,0x00,0x00,0x00},
    {0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00},
    {0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00},
    {0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00},
    {0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00},
    {0x00,0x00,0x18,0x3C,0x3C,0x18,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00},
    {0x00,0x00,0x18,0x18,0x18,0x18,0x18,0x18,0x18,0x18,0x18,0x18,0x00,0x00,0x00,0x00},
    {0x00,0x00,0x18,0x3C,0x18,0x00,0x00,0x18,0x3C,0x18,0x00,0x00,0x18,0x3C,0x18,0x00},
    {0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00},
    {0x00,0x00,0x18,0x3C,0x3C,0x18,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00},
};

} // namespace

/**
 * @brief 析构函数，释放资源
 */
display::~display()
{
    m_deinit();
}

/**
 * @brief 初始化显示屏
 * @param config 显示屏配置参数
 * @return ESP_OK 成功，其他值失败
 */
esp_err_t display::m_init(const display_config& config)
{
    if (m_initialized)
    {
        ESP_LOGE(TAG, "屏幕已经初始化过");
        return ESP_ERR_INVALID_STATE;
    }

    m_config = config;

    esp_err_t err = m_configure_gpios();
    if (err != ESP_OK)
    {
        ESP_LOGE(TAG, "GPIO配置失败: %s", esp_err_to_name(err));
        return err;
    }

    err = m_configure_spi();
    if (err != ESP_OK)
    {
        ESP_LOGE(TAG, "SPI配置失败: %s", esp_err_to_name(err));
        return err;
    }

    err = m_hardware_reset();
    if (err != ESP_OK)
    {
        ESP_LOGE(TAG, "硬件复位失败: %s", esp_err_to_name(err));
        m_deinit();
        return err;
    }

    err = m_send_init_sequence();
    if (err != ESP_OK)
    {
        ESP_LOGE(TAG, "初始化序列失败: %s", esp_err_to_name(err));
        m_deinit();
        return err;
    }

    m_display_width = config.width;
    m_display_height = config.height;
    m_initialized = true;
    m_display_on = true;

    ESP_LOGI(TAG, "屏幕初始化完成");
    return ESP_OK;
}

/**
 * @brief 反初始化，释放资源
 * @return ESP_OK 成功，其他值失败
 */
esp_err_t display::m_deinit()
{
    esp_err_t result = ESP_OK;

    if (m_spi_handle != nullptr)
    {
        const esp_err_t err = spi_bus_remove_device(m_spi_handle);
        if (result == ESP_OK)
        {
            result = err;
        }
        m_spi_handle = nullptr;
        
        const esp_err_t bus_err = spi_bus_free(m_config.spi_host);
        if (result == ESP_OK)
        {
            result = bus_err;
        }
    }

    m_initialized = false;
    return result;
}

/**
 * @brief 配置GPIO引脚
 * @return ESP_OK 成功，其他值失败
 */
esp_err_t display::m_configure_gpios()
{
    if (!s_gpio_is_configured(m_config.cs_gpio) || 
        !s_gpio_is_configured(m_config.dc_gpio))
    {
        return ESP_ERR_INVALID_ARG;
    }

    gpio_config_t io_config = {};
    io_config.intr_type = GPIO_INTR_DISABLE;
    io_config.pull_up_en = GPIO_PULLUP_DISABLE;
    io_config.pull_down_en = GPIO_PULLDOWN_DISABLE;
    io_config.mode = GPIO_MODE_OUTPUT;

    uint64_t pin_mask = 0;
    pin_mask |= 1ULL << static_cast<uint32_t>(m_config.cs_gpio);
    pin_mask |= 1ULL << static_cast<uint32_t>(m_config.dc_gpio);
    
    if (s_gpio_is_configured(m_config.reset_gpio))
    {
        pin_mask |= 1ULL << static_cast<uint32_t>(m_config.reset_gpio);
    }

    if (s_gpio_is_configured(m_config.backlight_gpio))
    {
        pin_mask |= 1ULL << static_cast<uint32_t>(m_config.backlight_gpio);
    }

    io_config.pin_bit_mask = pin_mask;

    esp_err_t err = gpio_config(&io_config);
    if (err != ESP_OK)
    {
        return err;
    }

    gpio_set_level(m_config.cs_gpio, 1);
    gpio_set_level(m_config.dc_gpio, 0);
    
    if (s_gpio_is_configured(m_config.reset_gpio))
    {
        gpio_set_level(m_config.reset_gpio, 1);
    }

    if (s_gpio_is_configured(m_config.backlight_gpio))
    {
        gpio_set_level(m_config.backlight_gpio, 1);
    }

    return ESP_OK;
}

/**
 * @brief 配置SPI总线和设备
 * @return ESP_OK 成功，其他值失败
 */
esp_err_t display::m_configure_spi()
{
    if (!s_spi_host_is_valid(m_config.spi_host) || 
        !s_gpio_is_configured(m_config.sck_gpio) || 
        !s_gpio_is_configured(m_config.mosi_gpio))
    {
        return ESP_ERR_INVALID_ARG;
    }

    spi_bus_config_t bus_config = {};
    bus_config.sclk_io_num = m_config.sck_gpio;
    bus_config.mosi_io_num = m_config.mosi_gpio;
    bus_config.miso_io_num = -1;
    bus_config.quadwp_io_num = -1;
    bus_config.quadhd_io_num = -1;
    bus_config.max_transfer_sz = 4096;

    esp_err_t err = spi_bus_initialize(m_config.spi_host, &bus_config, SPI_DMA_CH_AUTO);
    if (err != ESP_OK)
    {
        return err;
    }

    spi_device_interface_config_t dev_config = {};
    dev_config.address_bits = 0;
    dev_config.command_bits = 0;
    dev_config.dummy_bits = 0;
    dev_config.mode = 0;  // SPI mode 0 (ST7789推荐)
    dev_config.duty_cycle_pos = 128;
    dev_config.cs_ena_pretrans = 0;
    dev_config.cs_ena_posttrans = 0;
    dev_config.clock_speed_hz = m_config.spi_clock_speed_hz;
    dev_config.input_delay_ns = 0;
    dev_config.spics_io_num = m_config.cs_gpio;  // 硬件自动控制CS（与参考驱动一致）
    dev_config.flags = SPI_DEVICE_NO_DUMMY | SPI_DEVICE_HALFDUPLEX;
    dev_config.queue_size = 7;

    err = spi_bus_add_device(m_config.spi_host, &dev_config, &m_spi_handle);
    if (err != ESP_OK)
    {
        spi_bus_free(m_config.spi_host);
        return err;
    }

    return ESP_OK;
}

/**
 * @brief 硬件复位显示屏
 * @return ESP_OK 成功，其他值失败
 */
esp_err_t display::m_hardware_reset()
{
    if (!s_gpio_is_configured(m_config.reset_gpio))
    {
        return m_software_reset();
    }

    gpio_set_level(m_config.reset_gpio, 0);
    vTaskDelay(pdMS_TO_TICKS(1000));
    gpio_set_level(m_config.reset_gpio, 1);
    vTaskDelay(pdMS_TO_TICKS(1000));

    return ESP_OK;
}

/**
 * @brief 软件复位显示屏
 * @return ESP_OK 成功，其他值失败
 */
esp_err_t display::m_software_reset()
{
    return m_send_command(command::k_swreset);
}

/**
 * @brief 发送初始化序列到显示屏
 * @return ESP_OK 成功，其他值失败
 */
esp_err_t display::m_send_init_sequence()
{
    const uint8_t* data = s_screen_init_sequence;
    int step = 0;
    
    while (data < s_screen_init_sequence + sizeof(s_screen_init_sequence))
    {
        const uint8_t cmd = *data++;
        const uint8_t param_count = *data++;
        step++;
        
        if (param_count == 0x80)
        {
            const uint8_t delay_ms = *data++;
            esp_err_t err = m_send_command(static_cast<command>(cmd));
            if (err != ESP_OK)
            {
                ESP_LOGE(TAG, "[%d] 命令 0x%02X 发送失败: %s", step, cmd, esp_err_to_name(err));
                return err;
            }
            vTaskDelay(pdMS_TO_TICKS(delay_ms));
        }
        else
        {
            esp_err_t err = m_send_command(static_cast<command>(cmd), data, param_count);
            if (err != ESP_OK)
            {
                ESP_LOGE(TAG, "[%d] 命令 0x%02X 发送失败: %s", step, cmd, esp_err_to_name(err));
                return err;
            }
            data += param_count;
        }
    }

    return ESP_OK;
}

/**
 * @brief 发送命令到显示屏
 * @param cmd 命令码
 * @return ESP_OK 成功，其他值失败
 */
esp_err_t display::m_send_command(command cmd)
{
    if (m_spi_handle == nullptr)
    {
        return ESP_ERR_INVALID_STATE;
    }

    gpio_set_level(m_config.dc_gpio, 0);

    spi_transaction_t t = {};
    t.length = 8;
    t.tx_buffer = &cmd;
    t.user = nullptr;

    return spi_device_polling_transmit(m_spi_handle, &t);
}

/**
 * @brief 发送命令和数据到显示屏
 * @param cmd 命令码
 * @param data 数据指针
 * @param length 数据长度
 * @return ESP_OK 成功，其他值失败
 */
esp_err_t display::m_send_command(command cmd, const uint8_t* data, std::size_t length)
{
    esp_err_t err = m_send_command(cmd);
    if (err != ESP_OK)
    {
        return err;
    }

    if (length > 0)
    {
        return m_send_data(data, length);
    }

    return ESP_OK;
}

/**
 * @brief 发送数据到显示屏
 * @param data 数据指针
 * @param length 数据长度
 * @return ESP_OK 成功，其他值失败
 */
esp_err_t display::m_send_data(const uint8_t* data, std::size_t length)
{
    if (m_spi_handle == nullptr)
    {
        return ESP_ERR_INVALID_STATE;
    }
    if (data == nullptr || length == 0)
    {
        return ESP_ERR_INVALID_ARG;
    }

    gpio_set_level(m_config.dc_gpio, 1);

    spi_transaction_t t = {};
    t.length = length * 8;
    t.tx_buffer = data;
    t.user = nullptr;

    return spi_device_polling_transmit(m_spi_handle, &t);
}

/**
 * @brief 设置显示窗口
 * @param x_start X起始坐标（用户坐标，0-based）
 * @param y_start Y起始坐标（用户坐标，0-based）
 * @param x_end X结束坐标（用户坐标，0-based）
 * @param y_end Y结束坐标（用户坐标，0-based）
 * @return ESP_OK 成功，其他值失败
 */
esp_err_t display::m_set_window(uint16_t x_start, uint16_t y_start, uint16_t x_end, uint16_t y_end)
{
    uint8_t col_data[4] = {
        static_cast<uint8_t>((x_start >> 8) & 0xFF),
        static_cast<uint8_t>(x_start & 0xFF),
        static_cast<uint8_t>((x_end >> 8) & 0xFF),
        static_cast<uint8_t>(x_end & 0xFF),
    };
    
    esp_err_t err = m_send_command(command::k_colset, col_data, sizeof(col_data));
    if (err != ESP_OK)
    {
        return err;
    }

    uint8_t row_data[4] = {
        static_cast<uint8_t>((y_start >> 8) & 0xFF),
        static_cast<uint8_t>(y_start & 0xFF),
        static_cast<uint8_t>((y_end >> 8) & 0xFF),
        static_cast<uint8_t>(y_end & 0xFF),
    };

    return m_send_command(command::k_rowset, row_data, sizeof(row_data));
}

/**
 * @brief 写入像素数据到显示屏
 * @param pixels 像素数据指针
 * @param count 像素数量
 * @param repeat_single_color 是否重复单一颜色
 * @return ESP_OK 成功，其他值失败
 */
esp_err_t display::m_write_pixels(const uint16_t* pixels, std::size_t count, bool repeat_single_color)
{
    if (m_spi_handle == nullptr)
    {
        return ESP_ERR_INVALID_STATE;
    }
    if (pixels == nullptr || count == 0)
    {
        return ESP_ERR_INVALID_ARG;
    }

    esp_err_t err = m_send_command(command::k_ramwr);
    if (err != ESP_OK)
    {
        return err;
    }

    gpio_set_level(m_config.dc_gpio, 1);

    if (repeat_single_color)
    {
        uint8_t color_bytes[2] = {
            static_cast<uint8_t>((*pixels >> 8) & 0xFF),
            static_cast<uint8_t>(*pixels & 0xFF),
        };

        std::size_t remaining = count;
        while (remaining > 0)
        {
            std::size_t chunk = remaining;
            if (chunk > 1024)
            {
                chunk = 1024;
            }

            std::vector<uint8_t> buffer(chunk * 2);
            for (std::size_t i = 0; i < chunk; ++i)
            {
                buffer[i * 2] = color_bytes[0];
                buffer[i * 2 + 1] = color_bytes[1];
            }

            spi_transaction_t t = {};
            t.length = chunk * 16;
            t.tx_buffer = buffer.data();
            t.user = nullptr;
            t.flags = 0;

            err = spi_device_polling_transmit(m_spi_handle, &t);
            if (err != ESP_OK)
            {
                return err;
            }

            remaining -= chunk;
        }
    }
    else
    {
        const uint8_t* data = reinterpret_cast<const uint8_t*>(pixels);
        std::size_t remaining = count * 2;
        
        while (remaining > 0)
        {
            std::size_t chunk = remaining;
            if (chunk > 4096)
            {
                chunk = 4096;
            }

            spi_transaction_t t = {};
            t.length = chunk * 8;
            t.tx_buffer = data;
            t.user = nullptr;
            t.flags = 0;

            err = spi_device_polling_transmit(m_spi_handle, &t);
            if (err != ESP_OK)
            {
                return err;
            }

            data += chunk;
            remaining -= chunk;
        }
    }

    return ESP_OK;
}

/**
 * @brief 设置屏幕旋转角度
 * @param rot 旋转角度
 * @return ESP_OK 成功，其他值失败
 */
esp_err_t display::m_set_rotation(rotation rot)
{
    uint8_t madctl = 0x00;
    
    switch (rot)
    {
    case rotation::k_0_deg:
        madctl = 0x00;
        break;
    case rotation::k_90_deg:
        madctl = 0x60;
        break;
    case rotation::k_180_deg:
        madctl = 0xC0;
        break;
    case rotation::k_270_deg:
        madctl = 0xA0;
        break;
    }

    return m_send_command(command::k_madctl, &madctl, 1);
}

/**
 * @brief 设置颜色模式
 * @param mode 颜色模式
 * @return ESP_OK 成功，其他值失败
 */
esp_err_t display::m_set_color_mode(color_mode mode)
{
    return m_send_command(command::k_colmod, reinterpret_cast<const uint8_t*>(&mode), 1);
}

/**
 * @brief 清屏，用指定颜色填充整个屏幕
 * @param color 填充颜色 (RGB565格式)
 * @return ESP_OK 成功，其他值失败
 */
esp_err_t display::m_clear(uint16_t color)
{
    if (!m_initialized)
    {
        return ESP_ERR_INVALID_STATE;
    }

    esp_err_t err = m_set_window(0, 0, m_display_width - 1, m_display_height - 1);
    if (err != ESP_OK)
    {
        return err;
    }

    err = m_send_command(command::k_ramwr);
    if (err != ESP_OK)
    {
        return err;
    }

    gpio_set_level(m_config.dc_gpio, 1);

    uint8_t color_bytes[2] = {
        static_cast<uint8_t>((color >> 8) & 0xFF),
        static_cast<uint8_t>(color & 0xFF),
    };

    const std::size_t total_pixels = static_cast<std::size_t>(m_display_width) * m_display_height;
    std::size_t remaining = total_pixels;

    while (remaining > 0)
    {
        std::size_t chunk = remaining;
        if (chunk > 1024)
        {
            chunk = 1024;
        }

        std::vector<uint8_t> buffer(chunk * 2);
        for (std::size_t i = 0; i < chunk; ++i)
        {
            buffer[i * 2] = color_bytes[0];
            buffer[i * 2 + 1] = color_bytes[1];
        }

        spi_transaction_t t = {};
        t.length = chunk * 16;
        t.tx_buffer = buffer.data();
        t.user = nullptr;
        t.flags = 0;

        err = spi_device_polling_transmit(m_spi_handle, &t);
        if (err != ESP_OK)
        {
            return err;
        }

        remaining -= chunk;
    }

    return ESP_OK;
}

/**
 * @brief 设置显示使能状态
 * @param enabled true为开启显示，false为关闭显示
 * @return ESP_OK 成功，其他值失败
 */
esp_err_t display::m_set_display_enabled(bool enabled)
{
    if (!m_initialized)
    {
        return ESP_ERR_INVALID_STATE;
    }

    esp_err_t err;
    if (enabled)
    {
        err = m_send_command(command::k_display_on);
    }
    else
    {
        err = m_send_command(command::k_display_off);
    }
    
    if (err == ESP_OK)
    {
        m_display_on = enabled;
    }
    
    return err;
}

/**
 * @brief 绘制单个像素
 * @param x X坐标
 * @param y Y坐标
 * @param color 颜色 (RGB565格式)
 * @return ESP_OK 成功，其他值失败
 */
esp_err_t display::m_draw_pixel(uint16_t x, uint16_t y, uint16_t color)
{
    if (!m_initialized)
    {
        return ESP_ERR_INVALID_STATE;
    }

    if (x >= m_display_width || y >= m_display_height)
    {
        return ESP_ERR_INVALID_ARG;
    }

    esp_err_t err = m_set_window(x, y, x, y);
    if (err != ESP_OK)
    {
        return err;
    }

    return m_write_pixels(&color, 1, true);
}

/**
 * @brief 绘制水平线
 * @param x X起始坐标
 * @param y Y坐标
 * @param length 线长度
 * @param color 颜色 (RGB565格式)
 * @return ESP_OK 成功，其他值失败
 */
esp_err_t display::m_draw_hline(uint16_t x, uint16_t y, uint16_t length, uint16_t color)
{
    if (!m_initialized)
    {
        return ESP_ERR_INVALID_STATE;
    }

    if (x >= m_display_width || y >= m_display_height || length == 0)
    {
        return ESP_ERR_INVALID_ARG;
    }

    if (x + length > m_display_width)
    {
        length = m_display_width - x;
    }

    esp_err_t err = m_set_window(x, y, x + length - 1, y);
    if (err != ESP_OK)
    {
        return err;
    }

    return m_write_pixels(&color, length, true);
}

/**
 * @brief 绘制垂直线
 * @param x X坐标
 * @param y Y起始坐标
 * @param length 线长度
 * @param color 颜色 (RGB565格式)
 * @return ESP_OK 成功，其他值失败
 */
esp_err_t display::m_draw_vline(uint16_t x, uint16_t y, uint16_t length, uint16_t color)
{
    if (!m_initialized)
    {
        return ESP_ERR_INVALID_STATE;
    }

    if (x >= m_display_width || y >= m_display_height || length == 0)
    {
        return ESP_ERR_INVALID_ARG;
    }

    if (y + length > m_display_height)
    {
        length = m_display_height - y;
    }

    esp_err_t err = m_set_window(x, y, x, y + length - 1);
    if (err != ESP_OK)
    {
        return err;
    }

    return m_write_pixels(&color, length, true);
}

/**
 * @brief 绘制矩形边框
 * @param x X起始坐标
 * @param y Y起始坐标
 * @param width 宽度
 * @param height 高度
 * @param color 颜色 (RGB565格式)
 * @return ESP_OK 成功，其他值失败
 */
esp_err_t display::m_draw_rect(uint16_t x, uint16_t y, uint16_t width, uint16_t height, uint16_t color)
{
    if (!m_initialized)
    {
        return ESP_ERR_INVALID_STATE;
    }

    if (x >= m_display_width || y >= m_display_height || width == 0 || height == 0)
    {
        return ESP_ERR_INVALID_ARG;
    }

    if (x + width > m_display_width)
    {
        width = m_display_width - x;
    }

    if (y + height > m_display_height)
    {
        height = m_display_height - y;
    }

    esp_err_t err = m_draw_hline(x, y, width, color);
    if (err != ESP_OK)
    {
        return err;
    }

    err = m_draw_hline(x, y + height - 1, width, color);
    if (err != ESP_OK)
    {
        return err;
    }

    err = m_draw_vline(x, y, height, color);
    if (err != ESP_OK)
    {
        return err;
    }

    return m_draw_vline(x + width - 1, y, height, color);
}

/**
 * @brief 绘制填充矩形
 * @param x X起始坐标
 * @param y Y起始坐标
 * @param width 宽度
 * @param height 高度
 * @param color 颜色 (RGB565格式)
 * @return ESP_OK 成功，其他值失败
 */
esp_err_t display::m_fill_rect(uint16_t x, uint16_t y, uint16_t width, uint16_t height, uint16_t color)
{
    if (!m_initialized)
    {
        return ESP_ERR_INVALID_STATE;
    }

    if (x >= m_display_width || y >= m_display_height || width == 0 || height == 0)
    {
        return ESP_ERR_INVALID_ARG;
    }

    if (x + width > m_display_width)
    {
        width = m_display_width - x;
    }

    if (y + height > m_display_height)
    {
        height = m_display_height - y;
    }

    esp_err_t err = m_set_window(x, y, x + width - 1, y + height - 1);
    if (err != ESP_OK)
    {
        return err;
    }

    const std::size_t count = static_cast<std::size_t>(width) * height;
    return m_write_pixels(&color, count, true);
}

/**
 * @brief 绘制单个字符
 * @param x X坐标
 * @param y Y坐标
 * @param c 字符
 * @param color 前景色 (RGB565格式)
 * @param bg_color 背景色 (RGB565格式)
 * @return ESP_OK 成功，其他值失败
 */
esp_err_t display::m_draw_char(uint16_t x, uint16_t y, char c, uint16_t color, uint16_t bg_color)
{
    if (!m_initialized)
    {
        return ESP_ERR_INVALID_STATE;
    }

    if (x >= m_display_width || y >= m_display_height)
    {
        return ESP_ERR_INVALID_ARG;
    }

    if (c < 32 || c > 127)
    {
        c = 32;
    }

    const uint8_t* font_data = s_font_8x16[c - 32];

    for (uint8_t row = 0; row < 16; row++)
    {
        uint8_t font_byte = font_data[row];
        for (uint8_t col = 0; col < 8; col++)
        {
            if (font_byte & (0x80 >> col))
            {
                m_draw_pixel(x + col, y + row, color);
            }
            else
            {
                m_draw_pixel(x + col, y + row, bg_color);
            }
        }
    }

    return ESP_OK;
}

/**
 * @brief 绘制字符串
 * @param x X起始坐标
 * @param y Y起始坐标
 * @param str 字符串指针
 * @param color 前景色 (RGB565格式)
 * @param bg_color 背景色 (RGB565格式)
 * @return ESP_OK 成功，其他值失败
 */
esp_err_t display::m_draw_string(uint16_t x, uint16_t y, const char* str, uint16_t color, uint16_t bg_color)
{
    if (!m_initialized)
    {
        return ESP_ERR_INVALID_STATE;
    }

    if (str == nullptr)
    {
        return ESP_ERR_INVALID_ARG;
    }

    uint16_t pos_x = x;
    uint16_t pos_y = y;

    while (*str != '\0')
    {
        if (*str == '\n')
        {
            pos_x = x;
            pos_y += 16;
            if (pos_y >= m_display_height)
            {
                break;
            }
        }
        else
        {
            esp_err_t err = m_draw_char(pos_x, pos_y, *str, color, bg_color);
            if (err != ESP_OK)
            {
                return err;
            }
            pos_x += 8;
            if (pos_x >= m_display_width)
            {
                pos_x = x;
                pos_y += 16;
                if (pos_y >= m_display_height)
                {
                    break;
                }
            }
        }
        str++;
    }

    return ESP_OK;
}

} // namespace bsp
