#pragma once

/*
 * 条码扫描器驱动使用文档
 *
 * 适用模块:
 * - E10Y 二维条码扫描引擎，以及兼容 TTL 串口输出、低电平触发的条码扫描模块。
 *
 * 硬件连接:
 * - 扫描器 VIN 接 3.3V，GND 接系统地。
 * - ESP32 TX 接扫描器 RXD，ESP32 RX 接扫描器 TXD。
 * - 扫描器 nTRIG 接一个 ESP32 GPIO；nTRIG 为低电平有效，保持低电平时开始读码。
 * - 如果硬件上有扫描器电源开关，可把控制 GPIO 填到 power_enable_gpio；没有则保持 GPIO_NUM_NC。
 *
 * 默认串口参数:
 * - E10Y 默认 9600 bps、8 数据位、无校验、1 停止位。
 * - 扫码结果默认以回车结束，本驱动也会把换行、Tab、ETX 当作结束符处理。
 *
 * 基本用法:
 *
 *   bsp::barcode_scanner scanner;
 *   bsp::barcode_scanner_config config;
 *   config.uart_port = UART_NUM_1;      // 必须显式指定，默认 UART_NUM_MAX 表示未配置
 *   config.tx_gpio = GPIO_NUM_17;       // 必须显式指定，ESP32 TX -> 扫描器 RXD
 *   config.rx_gpio = GPIO_NUM_18;       // 必须显式指定，ESP32 RX -> 扫描器 TXD
 *   config.trigger_gpio = GPIO_NUM_14;  // ESP32 GPIO -> 扫描器 nTRIG，按实际接线修改                                      
 *
 *   ESP_ERROR_CHECK(scanner.m_init(config));
 *
 *   char code[64] = {};
 *   std::size_t code_len = 0;
 *   esp_err_t err = scanner.m_scan_once(code, sizeof(code), &code_len, pdMS_TO_TICKS(3000));
 *   if (err == ESP_OK) {
 *       // code 中是不带结束符的条码字符串，code_len 为有效长度。
 *   }
 *
 * 编程指令:
 * - E10Y 的编程指令帧由驱动自动封包和校验 CRC。
 * - m_set_read_mode()、m_query_read_mode()、m_query_version() 等是常用指令封装。
 * - 如果要发送手册中的其他指令，可使用 m_execute_command()，data 只填“数据段”，不要填包头、
 *   设备号、长度和 CRC。
 *
 * 注意事项:
 * - E10Y 是 3.3V 模块，不要直接接 5V IO。
 * - 模块上电后约 0.68 秒完成启动，startup_delay_ticks 默认留了 700ms。
 * - 若使用指令模式，需保证模块当前通讯接口支持编程指令，例如 TTL/RS-232/USB CDC。
 */

#include <cstddef>
#include <cstdint>

#include "driver/gpio.h"
#include "driver/uart.h"
#include "esp_err.h"
#include "freertos/FreeRTOS.h"

namespace bsp
{

struct barcode_scanner_config
{
    // 使用的 UART 控制器。默认 UART_NUM_MAX 表示未配置，初始化时会返回 ESP_ERR_INVALID_ARG。
    uart_port_t uart_port = UART_NUM_MAX;

    // ESP32 TX 接扫描器 RXD。默认 GPIO_NUM_NC 表示未配置，初始化时会返回 ESP_ERR_INVALID_ARG。
    gpio_num_t tx_gpio = GPIO_NUM_NC;

    // ESP32 RX 接扫描器 TXD。默认 GPIO_NUM_NC 表示未配置，初始化时会返回 ESP_ERR_INVALID_ARG。
    gpio_num_t rx_gpio = GPIO_NUM_NC;

    // 扫描器触发脚 nTRIG，低电平有效；不使用硬件触发时保持 GPIO_NUM_NC。
    gpio_num_t trigger_gpio = GPIO_NUM_NC;

    // true 表示把触发脚配置为开漏输出，更适合带内部弱上拉的 nTRIG。
    bool trigger_open_drain = true;

    // 可选的扫描器电源使能脚；没有外部电源开关时保持 GPIO_NUM_NC。
    gpio_num_t power_enable_gpio = GPIO_NUM_NC;

    // 电源使能脚是否高电平打开电源。
    bool power_enable_active_high = true;

    // UART 波特率，E10Y 默认 9600。
    int baud_rate = 9600;

    // UART 数据位，E10Y 默认 8 位。
    uart_word_length_t data_bits = UART_DATA_8_BITS;

    // UART 校验位，E10Y 默认无校验。
    uart_parity_t parity = UART_PARITY_DISABLE;

    // UART 停止位，E10Y 默认 1 位。
    uart_stop_bits_t stop_bits = UART_STOP_BITS_1;

    // UART RX 缓冲区大小。
    int rx_buffer_size = 1024;

    // UART TX 缓冲区大小；0 表示发送不使用驱动缓冲。
    int tx_buffer_size = 0;

    // true 表示驱动内部调用 uart_driver_install()。
    bool install_uart_driver = true;

    // 上电后等待扫描器启动的时间；E10Y 典型启动完成约 0.68 秒。
    TickType_t startup_delay_ticks = pdMS_TO_TICKS(700);

    // 拉低 nTRIG 后的保护延时，让模块稳定进入读码状态。
    TickType_t trigger_guard_ticks = pdMS_TO_TICKS(20);
};

class barcode_scanner
{
  public:
    enum class read_mode : uint8_t
    {
        k_sense_trigger = 0x00, // 感应触发模式。
        k_level_trigger = 0x01, // 电平触发模式，E10Y 默认模式，nTRIG 低电平触发。
        k_continuous = 0x02,    // 连续读码模式。
        k_command = 0x03,       // 指令模式，用于通过串口发送编程指令。
    };

    enum class baud_rate_code : uint8_t
    {
        k_1200 = 0x00,   // 1200 bps。
        k_4800 = 0x01,   // 4800 bps。
        k_9600 = 0x02,   // 9600 bps，E10Y 默认值。
        k_14400 = 0x03,  // 14400 bps。
        k_19200 = 0x04,  // 19200 bps。
        k_38400 = 0x05,  // 38400 bps。
        k_57600 = 0x06,  // 57600 bps。
        k_115200 = 0x07, // 115200 bps。
    };

    enum class command_state : uint8_t
    {
        k_set = 0x00,   // 设置指令。
        k_query = 0x10, // 查询指令。
    };

    enum class response_state : uint8_t
    {
        k_set_ok = 0x00,             // 设置成功。
        k_set_failed = 0x01,         // 设置失败。
        k_query_ok = 0x10,           // 查询成功，有对应功能。
        k_query_not_supported = 0x11 // 查询失败，无对应功能。
    };

    // 单条编程指令数据段最大长度，防止栈上帧缓存过大。
    static constexpr std::size_t s_max_command_data_length = 128;

    barcode_scanner() = default;
    ~barcode_scanner();

    barcode_scanner(const barcode_scanner&) = delete;
    barcode_scanner& operator=(const barcode_scanner&) = delete;

    // 初始化 UART、触发 GPIO 和可选电源 GPIO。重复初始化会返回 ESP_ERR_INVALID_STATE。
    esp_err_t m_init(const barcode_scanner_config& config);

    // 释放本驱动安装的 UART 驱动，并把触发脚恢复到非触发状态。
    esp_err_t m_deinit();

    // 控制可选的扫描器外部电源开关；未配置 power_enable_gpio 时返回 ESP_ERR_NOT_SUPPORTED。
    esp_err_t m_set_power(bool enabled);

    // 拉低 nTRIG，开始读码；未配置 trigger_gpio 时返回 ESP_ERR_NOT_SUPPORTED。
    esp_err_t m_trigger_start();

    // 释放 nTRIG，停止触发。
    esp_err_t m_trigger_stop();

    // 清空 UART 接收缓冲，通常在开始一次新扫码或发送指令前调用。
    esp_err_t m_flush();

    // 从 UART 读取一条条码字符串，读到回车/换行/Tab/ETX 或超时后结束。
    esp_err_t m_read_code(char* buffer, std::size_t buffer_size, std::size_t* bytes_read,
                          TickType_t timeout_ticks);

    // 完成一次“清缓冲 -> 拉低触发 -> 读码 -> 释放触发”的扫码流程。
    // 若未配置 trigger_gpio，则会先切到指令模式，再使用开始/停止识读指令。
    esp_err_t m_scan_once(char* buffer, std::size_t buffer_size, std::size_t* bytes_read,
                          TickType_t timeout_ticks);

    // 发送 E10Y 编程指令并读取响应。data 只传手册里的数据段，不需要手动添加包头和 CRC。
    esp_err_t m_execute_command(command_state state, const uint8_t* data,
                                std::size_t data_length, response_state* response,
                                uint8_t* response_data, std::size_t response_capacity,
                                std::size_t* response_length, TickType_t timeout_ticks);

    // 设置识读模式，例如电平触发、连续模式、指令模式。
    esp_err_t m_set_read_mode(read_mode mode, TickType_t timeout_ticks);

    // 查询当前识读模式。
    esp_err_t m_query_read_mode(read_mode* mode, TickType_t timeout_ticks);

    // 进入指令模式，等价于 m_set_read_mode(read_mode::k_command, timeout)。
    esp_err_t m_enter_command_mode(TickType_t timeout_ticks);

    // 指令模式下开始/停止一次识读；使用前需先进入 read_mode::k_command。
    esp_err_t m_command_scan_start(TickType_t timeout_ticks);
    esp_err_t m_command_scan_stop(TickType_t timeout_ticks);

    // 查询扫描器固件版本，返回 ASCII 字符串。
    esp_err_t m_query_version(char* buffer, std::size_t buffer_size, TickType_t timeout_ticks);

    // 设置扫描器自身波特率；update_host_uart 为 true 时同步修改 ESP32 UART 波特率。
    esp_err_t m_set_scanner_baud_rate(baud_rate_code code, bool update_host_uart,
                                      TickType_t timeout_ticks);

    // 启用/禁用扫描器自身蜂鸣器（PIN 9: Buz）
    esp_err_t m_set_buzzer_enabled(bool enabled, TickType_t timeout_ticks);

    // 计算 E10Y 编程指令使用的 CRC16/IBM，初值为 0，结果按高字节在前发送。
    static uint16_t s_crc16(const uint8_t* data, std::size_t length);

    // 把手册中的波特率编码转换成实际 baud rate 数值。
    static int s_baud_rate_from_code(baud_rate_code code);

  private:
    // E10Y 非 RS-485 串口模式下设备号固定为 0x00，仅驱动封包/解包时使用。
    static constexpr uint8_t s_default_device_id = 0x00;

    // E10Y 编程指令响应帧头部解析结果。
    struct response_header
    {
        uint8_t device_id = 0;
        uint8_t state = 0;
        uint32_t data_length = 0;
    };

    // 以下函数为驱动内部硬件配置、帧封包、帧解析和超时读串口的实现细节。
    esp_err_t m_configure_uart();
    esp_err_t m_configure_trigger_gpio();
    esp_err_t m_configure_power_gpio();
    void m_wait_startup_delay() const;
    esp_err_t m_set_command_scan_enabled(bool enabled, TickType_t timeout_ticks);
    esp_err_t m_write_command_frame(command_state state, const uint8_t* data,
                                    std::size_t data_length, TickType_t timeout_ticks);
    esp_err_t m_read_response_frame(response_state* response, uint8_t* response_data,
                                    std::size_t response_capacity, std::size_t* response_length,
                                    TickType_t timeout_ticks);
    esp_err_t m_read_exact(uint8_t* data, std::size_t length, TickType_t start_tick,
                           TickType_t timeout_ticks);
    esp_err_t m_read_byte(uint8_t* byte, TickType_t start_tick, TickType_t timeout_ticks);
    TickType_t m_remaining_ticks(TickType_t start_tick, TickType_t timeout_ticks) const;

    static uint16_t s_crc16_update(uint16_t crc, uint8_t byte);
    static bool s_is_line_ending(uint8_t byte);

    barcode_scanner_config m_config;
    bool m_initialized = false;
    bool m_owns_uart_driver = false;
};

} // namespace bsp
