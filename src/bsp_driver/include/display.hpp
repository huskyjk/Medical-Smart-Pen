#pragma once

/*
 * Display 屏幕驱动使用文档
 *
 * @brief 屏幕驱动使用文档
 *
 * 适用模块:
 * - 1.54" TFT 显示屏 (T154H7-C12-01-V2)
 * - 驱动IC: ST7789P3
 * - 接口: 4-Wire SPI
 *
 * 硬件连接:
 * - VCC 接 3.3V，GND 接系统地
 * - SPI_SCK 接 ESP32 SCK
 * - SPI_MOSI 接 ESP32 MOSI (SDA)
 * - SPI_CS 接 ESP32 GPIO，片选信号，低电平有效
 * - SPI_DC 接 ESP32 GPIO，数据/命令选择，高电平数据，低电平命令
 * - SPI_RESET 接 ESP32 GPIO，复位信号，低电平复位
 * - LED_BL 接 ESP32 GPIO，背光控制，高电平点亮
 *
 * 显示参数:
 * - 分辨率: 240 x 240
 * - 颜色模式: 16-bit RGB565
 * - 支持水平/垂直翻转显示
 *
 * SPI时序参数 (参考ST7789P3数据手册):
 * - 写周期 (TWC): 66ns minimum
 * - 控制脉冲高电平 (TWRH): 15ns minimum
 * - 控制脉冲低电平 (TWRL): 15ns minimum
 * - 片选建立时间 (TCS): 15ns minimum
 *
 * 背光规格 (参考产品规格书):
 * - Forward Voltage (VF): 3.0V (TYP)
 * - Forward Current (IF): 60mA (TYP)
 * - Power dissipation (Pd): 180mW
 * - LED Life Time: 10000 Hrs @ 25°C
 * - 注意: 背光LED建议使用恒流驱动
 *
 * 基本用法:
 *
 *   bsp::display display;
 *   bsp::display_config config;
 *   config.spi_host = SPI2_HOST;           // 使用的 SPI 主机
 *   config.sck_gpio = GPIO_NUM_42;         // SPI SCK 引脚
 *   config.mosi_gpio = GPIO_NUM_41;        // SPI MOSI 引脚
 *   config.cs_gpio = GPIO_NUM_21;          // 片选引脚
 *   config.dc_gpio = GPIO_NUM_40;          // 数据/命令引脚
 *   config.reset_gpio = GPIO_NUM_45;       // 复位引脚
 *   config.backlight_gpio = GPIO_NUM_48;   // 背光引脚（高电平点亮）
 *
 *   ESP_ERROR_CHECK(display.m_init(config));
 *
 *   display.m_clear();                     // 清屏
 *   display.m_draw_pixel(10, 10, 0xFFFF); // 在 (10,10) 绘制白色像素
 *
 * 注意事项:
 * - Display 需要 3.3V 电源和 IO 电平
 * - 背光控制需要外部电路支持（参考原理图）
 * - 背光驱动建议使用恒流模式，电流60mA
 */

#include <cstddef>
#include <cstdint>

#include "driver/gpio.h"
#include "driver/spi_master.h"
#include "esp_err.h"

namespace bsp
{

struct display_config
{
    spi_host_device_t spi_host = SPI_HOST_MAX;    // 使用的 SPI 主机，默认未配置

    gpio_num_t sck_gpio = GPIO_NUM_NC;            // SPI SCK 引脚
    gpio_num_t mosi_gpio = GPIO_NUM_NC;           // SPI MOSI 引脚
    gpio_num_t cs_gpio = GPIO_NUM_NC;             // 片选引脚
    gpio_num_t dc_gpio = GPIO_NUM_NC;             // 数据/命令选择引脚
    gpio_num_t reset_gpio = GPIO_NUM_NC;          // 复位引脚
    gpio_num_t backlight_gpio = GPIO_NUM_NC;      // 背光控制引脚（高电平点亮）

    int spi_clock_speed_hz = 40 * 1000 * 1000;    // SPI 时钟频率，默认 40MHz

    uint16_t width = 240;                         // 屏幕宽度，默认 240
    uint16_t height = 240;                        // 屏幕高度，默认 240
};

class display
{
  public:
    enum class rotation : uint8_t
    {
        k_0_deg = 0,      // 0 度旋转
        k_90_deg = 1,     // 90 度旋转
        k_180_deg = 2,    // 180 度旋转
        k_270_deg = 3,    // 270 度旋转
    };

    enum class color_mode : uint8_t
    {
        k_rgb565 = 0x55,  // RGB565 模式
        k_rgb666 = 0x66,  // RGB666 模式
    };

    display() = default;
    ~display();

    display(const display&) = delete;
    display& operator=(const display&) = delete;

    // 初始化 SPI 总线和屏幕
    esp_err_t m_init(const display_config& config);

    // 释放资源
    esp_err_t m_deinit();

    // 设置显示旋转
    esp_err_t m_set_rotation(rotation rot);

    // 设置颜色模式
    esp_err_t m_set_color_mode(color_mode mode);

    // 清屏，填充指定颜色
    esp_err_t m_clear(uint16_t color = 0x0000);

    // 开启/关闭显示
    esp_err_t m_set_display_enabled(bool enabled);

    // 绘制单个像素
    esp_err_t m_draw_pixel(uint16_t x, uint16_t y, uint16_t color);

    // 绘制一条水平线
    esp_err_t m_draw_hline(uint16_t x, uint16_t y, uint16_t length, uint16_t color);

    // 绘制一条垂直线
    esp_err_t m_draw_vline(uint16_t x, uint16_t y, uint16_t length, uint16_t color);

    // 绘制矩形
    esp_err_t m_draw_rect(uint16_t x, uint16_t y, uint16_t width, uint16_t height, uint16_t color);

    // 填充矩形
    esp_err_t m_fill_rect(uint16_t x, uint16_t y, uint16_t width, uint16_t height, uint16_t color);

    // 绘制字符（8x16 点阵）
    esp_err_t m_draw_char(uint16_t x, uint16_t y, char c, uint16_t color, uint16_t bg_color);

    // 绘制字符串
    esp_err_t m_draw_string(uint16_t x, uint16_t y, const char* str, uint16_t color, uint16_t bg_color);

    // 获取屏幕宽度
    uint16_t m_get_width() const { return m_display_width; }

    // 获取屏幕高度
    uint16_t m_get_height() const { return m_display_height; }

    // 屏幕命令定义
    enum class command : uint8_t
    {
        k_nop = 0x00,           // 空操作
        k_swreset = 0x01,       // 软件复位
        k_rddid = 0x04,         // 读取显示 ID
        k_rddst = 0x09,         // 读取显示状态
        k_rddpm = 0x0A,         // 读取电源模式
        k_rddmadc = 0x0B,       // 读取 MADCTL 寄存器
        k_rddcm = 0x0C,         // 读取显示模式
        k_rddim = 0x0D,         // 读取显示图像模式
        k_rddsdr = 0x0E,        // 读取显示信号模式
        k_sleep_in = 0x10,      // 进入睡眠模式
        k_sleep_out = 0x11,     // 退出睡眠模式
        k_ptron = 0x12,         // 部分显示模式开启
        k_ptroff = 0x13,        // 部分显示模式关闭
        k_noron = 0x14,         // 正常显示模式开启
        k_invon = 0x20,         // 反显模式开启
        k_invoff = 0x21,        // 反显模式关闭
        k_gamset = 0x26,        // 伽马曲线选择
        k_dispoff = 0x28,       // 显示关闭
        k_display_off = 0x28,   // 显示关闭
        k_display_on = 0x29,    // 显示开启
        k_colset = 0x2A,        // 列地址设置
        k_rowset = 0x2B,        // 行地址设置
        k_ramwr = 0x2C,         // 内存写入
        k_ramrd = 0x2E,         // 内存读取
        k_ptlar = 0x30,         // 部分区域扫描方向
        k_scanline = 0x32,      // 扫描线设置
        k_teon = 0x35,          // TE 信号输出开启
        k_teoff = 0x36,         // TE 信号输出关闭
        k_madctl = 0x36,        // 内存访问控制
        k_idmo = 0x38,          // 空闲模式开启
        k_idmoff = 0x39,        // 空闲模式关闭
        k_colmod = 0x3A,        // 颜色模式设置
        k_wrmemc = 0x3C,        // 写内存继续
        k_rdmemc = 0x3E,        // 读内存继续
        k_setsca = 0x40,        // 设置扫描起始行
        k_setssl = 0x41,        // 设置扫描结束行
        k_setste = 0x42,        // 设置扫描方向
        k_slpocta = 0x44,       // 睡眠进入等待时间
        k_slpoctb = 0x45,       // 睡眠退出等待时间
        k_tescan = 0x46,        // TE 扫描设置
        k_tescand = 0x47,       // TE 扫描设置
        k_wrldvsai = 0x50,      // 写显示亮度
        k_wrldvsbi = 0x51,      // 写显示亮度
        k_wrldvsci = 0x52,      // 写显示亮度
        k_wrldvsdi = 0x53,      // 写显示亮度
        k_rdldvsai = 0x54,      // 读显示亮度
        k_rdldvsbi = 0x55,      // 读显示亮度
        k_wrctrl = 0x56,        // 写控制值
        k_rdctrl = 0x57,        // 读控制值
        k_wrcabc = 0x58,        // 写 CABC 控制
        k_rdcabc = 0x59,        // 读 CABC 控制
        k_wrdisbv = 0x5A,       // 写显示亮度值
        k_rddisbv = 0x5B,       // 读显示亮度值
        k_setgm = 0x60,         // 设置伽马曲线
        k_gmctrp1 = 0xE0,       // 正极性伽马校正
        k_gmctrn1 = 0xE1,       // 负极性伽马校正
        k_extcomin = 0xF0,      // 扩展命令设置
        k_extcomout = 0xF1,     // 扩展命令结束
    };

    // 发送命令
    esp_err_t m_send_command(command cmd);

    // 发送命令和参数
    esp_err_t m_send_command(command cmd, const uint8_t* data, std::size_t length);

    // 发送数据
    esp_err_t m_send_data(const uint8_t* data, std::size_t length);

    // 设置显示窗口
    esp_err_t m_set_window(uint16_t x_start, uint16_t y_start, uint16_t x_end, uint16_t y_end);

    // 写入像素数据
    esp_err_t m_write_pixels(const uint16_t* pixels, std::size_t count, bool repeat_single_color = false);
    // 初始化 GPIO  
    esp_err_t m_configure_gpios();

    // 初始化 SPI
    esp_err_t m_configure_spi();

    // 执行硬件复位
    esp_err_t m_hardware_reset();

    // 软件复位
    esp_err_t m_software_reset();

    // 发送初始化序列
    esp_err_t m_send_init_sequence();

    // 检查 GPIO 是否已配置
    static bool s_gpio_is_configured(gpio_num_t gpio) { return gpio != GPIO_NUM_NC; }

    // 检查 SPI 主机是否有效
    static bool s_spi_host_is_valid(spi_host_device_t host) { return host < SPI_HOST_MAX; }

    display_config m_config;
    spi_device_handle_t m_spi_handle = nullptr;
    bool m_initialized = false;
    bool m_display_on = false;
    
    uint16_t m_display_width = 240;
    uint16_t m_display_height = 240;
};

} // namespace bsp