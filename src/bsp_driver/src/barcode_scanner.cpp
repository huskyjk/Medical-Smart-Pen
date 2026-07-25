/**
 * @file barcode_scanner.cpp
 * @brief 条码扫描器驱动实现
 * 
 * 本文件实现了基于 UART 通信的条码扫描器驱动，支持 GPIO 触发和命令模式两种扫描方式。
 * 支持的功能包括：扫描控制、蜂鸣器控制、波特率配置、版本查询等。
 */

#include "barcode_scanner.hpp"

#include <cstring>
#include <limits>

#include "freertos/task.h"

namespace bsp
{
namespace
{

// 命令帧头部标识
constexpr uint8_t s_command_header_0 = 0x57;
constexpr uint8_t s_command_header_1 = 0x01;
// 响应帧头部标识
constexpr uint8_t s_response_header_0 = 0x31;
constexpr uint8_t s_response_header_1 = 0x01;
// 帧开销长度：头部(2) + 设备ID(1) + 状态(1) + 长度(4) + CRC(2)
constexpr std::size_t s_frame_overhead_length = 2 + 1 + 1 + 4 + 2;
// 最大响应数据长度
constexpr uint32_t s_max_response_data_length = 256;

// 命令定义
constexpr uint8_t s_read_mode_command[] = {0x0A, 0x01, 0x00};      // 读取模式命令
constexpr uint8_t s_command_scan_command[] = {0x0A, 0x02, 0x00};   // 命令扫描命令
constexpr uint8_t s_version_command[] = {0x03, 0x01, 0x00};        // 版本查询命令
constexpr uint8_t s_baud_rate_command[] = {0x0D, 0x01, 0x00};      // 波特率命令

/**
 * @brief 检查 GPIO 是否配置有效
 */
bool s_gpio_is_configured(gpio_num_t gpio)
{
    return gpio != GPIO_NUM_NC;
}

/**
 * @brief 检查 UART 端口是否有效
 */
bool s_uart_is_configured(uart_port_t uart_port)
{
    return uart_port >= UART_NUM_0 && uart_port < UART_NUM_MAX;
}

/**
 * @brief 将 32 位无符号整数转换为大端序字节数组
 */
void s_append_u32_be(uint8_t* out, uint32_t value)
{
    out[0] = static_cast<uint8_t>((value >> 24) & 0xFF);
    out[1] = static_cast<uint8_t>((value >> 16) & 0xFF);
    out[2] = static_cast<uint8_t>((value >> 8) & 0xFF);
    out[3] = static_cast<uint8_t>(value & 0xFF);
}

/**
 * @brief 从大端序字节数组读取 32 位无符号整数
 */
uint32_t s_read_u32_be(const uint8_t* data)
{
    return (static_cast<uint32_t>(data[0]) << 24) | (static_cast<uint32_t>(data[1]) << 16) |
           (static_cast<uint32_t>(data[2]) << 8) | static_cast<uint32_t>(data[3]);
}

} // namespace

/**
 * @brief 析构函数，释放资源
 */
barcode_scanner::~barcode_scanner()
{
    m_deinit();
}

/**
 * @brief 初始化条码扫描器
 * @param config 扫描器配置参数
 * @return ESP_OK 成功，其他值失败
 */
esp_err_t barcode_scanner::m_init(const barcode_scanner_config& config)
{
    if (m_initialized)
    {
        return ESP_ERR_INVALID_STATE;
    }

    m_config = config;

    esp_err_t err = m_configure_uart();
    if (err != ESP_OK)
    {
        return err;
    }

    err = m_configure_trigger_gpio();
    if (err != ESP_OK)
    {
        m_deinit();
        return err;
    }

    err = m_configure_power_gpio();
    if (err != ESP_OK)
    {
        m_deinit();
        return err;
    }

    m_initialized = true;
    m_wait_startup_delay();
    return ESP_OK;
}

/**
 * @brief 反初始化，释放资源
 * @return ESP_OK 成功，其他值失败
 */
esp_err_t barcode_scanner::m_deinit()
{
    esp_err_t result = ESP_OK;

    if (s_gpio_is_configured(m_config.trigger_gpio))
    {
        const esp_err_t err = gpio_set_level(m_config.trigger_gpio, 1);
        if (result == ESP_OK)
        {
            result = err;
        }
    }

    if (m_owns_uart_driver)
    {
        const esp_err_t err = uart_driver_delete(m_config.uart_port);
        if (result == ESP_OK)
        {
            result = err;
        }
        m_owns_uart_driver = false;
    }

    m_initialized = false;
    return result;
}

/**
 * @brief 配置 UART 端口
 * @return ESP_OK 成功，其他值失败
 */
esp_err_t barcode_scanner::m_configure_uart()
{
    if (!s_uart_is_configured(m_config.uart_port) || !s_gpio_is_configured(m_config.tx_gpio) ||
        !s_gpio_is_configured(m_config.rx_gpio))
    {
        return ESP_ERR_INVALID_ARG;
    }
    if (m_config.baud_rate <= 0 || m_config.rx_buffer_size <= 0 || m_config.tx_buffer_size < 0)
    {
        return ESP_ERR_INVALID_ARG;
    }

    uart_config_t uart_config = {};
    uart_config.baud_rate = m_config.baud_rate;
    uart_config.data_bits = m_config.data_bits;
    uart_config.parity = m_config.parity;
    uart_config.stop_bits = m_config.stop_bits;
    uart_config.flow_ctrl = UART_HW_FLOWCTRL_DISABLE;
    uart_config.rx_flow_ctrl_thresh = 0;
    uart_config.source_clk = UART_SCLK_DEFAULT;

    esp_err_t err = uart_param_config(m_config.uart_port, &uart_config);
    if (err != ESP_OK)
    {
        return err;
    }

    err = uart_set_pin(m_config.uart_port, static_cast<int>(m_config.tx_gpio),
                       static_cast<int>(m_config.rx_gpio), UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE);
    if (err != ESP_OK)
    {
        return err;
    }

    if (m_config.install_uart_driver)
    {
        err = uart_driver_install(m_config.uart_port, m_config.rx_buffer_size, m_config.tx_buffer_size, 0,
                                  nullptr, 0);
        if (err != ESP_OK)
        {
            return err;
        }
        m_owns_uart_driver = true;
    }

    return ESP_OK;
}

/**
 * @brief 配置触发 GPIO
 * @return ESP_OK 成功，其他值失败
 */
esp_err_t barcode_scanner::m_configure_trigger_gpio()
{
    if (!s_gpio_is_configured(m_config.trigger_gpio))
    {
        return ESP_OK;
    }

    gpio_config_t io_config = {};
    io_config.pin_bit_mask = 1ULL << static_cast<uint32_t>(m_config.trigger_gpio);
    io_config.mode = m_config.trigger_open_drain ? GPIO_MODE_OUTPUT_OD : GPIO_MODE_OUTPUT;
    io_config.pull_up_en = GPIO_PULLUP_ENABLE;
    io_config.pull_down_en = GPIO_PULLDOWN_DISABLE;
    io_config.intr_type = GPIO_INTR_DISABLE;

    const esp_err_t err = gpio_config(&io_config);
    if (err != ESP_OK)
    {
        return err;
    }

    return gpio_set_level(m_config.trigger_gpio, 1);
}

/**
 * @brief 配置电源使能 GPIO
 * @return ESP_OK 成功，其他值失败
 */
esp_err_t barcode_scanner::m_configure_power_gpio()
{
    if (!s_gpio_is_configured(m_config.power_enable_gpio))
    {
        return ESP_OK;
    }

    gpio_config_t io_config = {};
    io_config.pin_bit_mask = 1ULL << static_cast<uint32_t>(m_config.power_enable_gpio);
    io_config.mode = GPIO_MODE_OUTPUT;
    io_config.pull_up_en = GPIO_PULLUP_DISABLE;
    io_config.pull_down_en = GPIO_PULLDOWN_DISABLE;
    io_config.intr_type = GPIO_INTR_DISABLE;

    esp_err_t err = gpio_config(&io_config);
    if (err != ESP_OK)
    {
        return err;
    }

    const bool power_level = m_config.power_enable_active_high;
    err = gpio_set_level(m_config.power_enable_gpio, power_level ? 1 : 0);
    if (err != ESP_OK)
    {
        return err;
    }

    return ESP_OK;
}

/**
 * @brief 等待扫描器启动延迟
 */
void barcode_scanner::m_wait_startup_delay() const
{
    if (m_config.startup_delay_ticks > 0)
    {
        vTaskDelay(m_config.startup_delay_ticks);
    }
}

/**
 * @brief 设置扫描器电源状态
 * @param enabled true 开启电源，false 关闭电源
 * @return ESP_OK 成功，其他值失败
 */
esp_err_t barcode_scanner::m_set_power(bool enabled)
{
    if (!m_initialized)
    {
        return ESP_ERR_INVALID_STATE;
    }
    if (!s_gpio_is_configured(m_config.power_enable_gpio))
    {
        return ESP_ERR_NOT_SUPPORTED;
    }

    const bool level = enabled ? m_config.power_enable_active_high : !m_config.power_enable_active_high;
    return gpio_set_level(m_config.power_enable_gpio, level ? 1 : 0);
}

/**
 * @brief 开始触发扫描
 * @return ESP_OK 成功，其他值失败
 */
esp_err_t barcode_scanner::m_trigger_start()
{
    if (!m_initialized)
    {
        return ESP_ERR_INVALID_STATE;
    }
    if (!s_gpio_is_configured(m_config.trigger_gpio))
    {
        return ESP_ERR_NOT_SUPPORTED;
    }

    return gpio_set_level(m_config.trigger_gpio, 0);
}

/**
 * @brief 停止触发扫描
 * @return ESP_OK 成功，其他值失败
 */
esp_err_t barcode_scanner::m_trigger_stop()
{
    if (!m_initialized)
    {
        return ESP_ERR_INVALID_STATE;
    }
    if (!s_gpio_is_configured(m_config.trigger_gpio))
    {
        return ESP_ERR_NOT_SUPPORTED;
    }

    return gpio_set_level(m_config.trigger_gpio, 1);
}

/**
 * @brief 刷新接收缓冲区
 * @return ESP_OK 成功，其他值失败
 */
esp_err_t barcode_scanner::m_flush()
{
    if (!m_initialized)
    {
        return ESP_ERR_INVALID_STATE;
    }

    return uart_flush_input(m_config.uart_port);
}

/**
 * @brief 从串口读取条码数据
 * @param buffer 输出缓冲区
 * @param buffer_size 缓冲区大小
 * @param bytes_read 实际读取的字节数（输出参数）
 * @param timeout_ticks 超时时间（tick）
 * @return ESP_OK 成功，ESP_ERR_TIMEOUT 超时，其他值失败
 */
esp_err_t barcode_scanner::m_read_code(char* buffer, std::size_t buffer_size, std::size_t* bytes_read,
                                    TickType_t timeout_ticks)
{
    if (!m_initialized)
    {
        return ESP_ERR_INVALID_STATE;
    }
    if (buffer == nullptr || buffer_size == 0)
    {
        return ESP_ERR_INVALID_ARG;
    }

    std::size_t write_index = 0;
    const TickType_t start_tick = xTaskGetTickCount();

    while (true)
    {
        uint8_t byte = 0;
        // 优化：如果已经读取到数据，使用较小的字节间超时（1000ms），否则使用总超时  
        const TickType_t wait_ticks = (write_index > 0) ? pdMS_TO_TICKS(1000) : m_remaining_ticks(start_tick, timeout_ticks);
        const int read = uart_read_bytes(m_config.uart_port, &byte, 1, wait_ticks);
        
        if (read == 0)
        {
            buffer[write_index] = '\0';
            if (bytes_read != nullptr)
            {
                *bytes_read = write_index;
            }
            return write_index > 0 ? ESP_OK : ESP_ERR_TIMEOUT;
        }
        if (read < 0)
        {
            buffer[write_index] = '\0';
            if (bytes_read != nullptr)
            {
                *bytes_read = write_index;
            }
            return ESP_FAIL;
        }

        if (s_is_line_ending(byte))
        {
            buffer[write_index] = '\0';
            if (bytes_read != nullptr)
            {
                *bytes_read = write_index;
            }
            return write_index > 0 ? ESP_OK : ESP_ERR_TIMEOUT;
        }

        if (write_index + 1 >= buffer_size)
        {
            buffer[write_index] = '\0';
            if (bytes_read != nullptr)
            {
                *bytes_read = write_index;
            }
            return ESP_ERR_NO_MEM;
        }

        buffer[write_index++] = static_cast<char>(byte);
    }
}

/**
 * @brief 执行单次扫描
 * @param buffer 输出缓冲区
 * @param buffer_size 缓冲区大小
 * @param bytes_read 实际读取的字节数（输出参数）
 * @param timeout_ticks 超时时间（tick）
 * @return ESP_OK 成功，其他值失败
 */
esp_err_t barcode_scanner::m_scan_once(char* buffer, std::size_t buffer_size, std::size_t* bytes_read,
                                      TickType_t timeout_ticks)
{
    if (!m_initialized)
    {
        return ESP_ERR_INVALID_STATE;
    }
    if (bytes_read != nullptr)
    {
        *bytes_read = 0;
    }

    esp_err_t err = m_flush();
    if (err != ESP_OK)
    {
        return err;
    }

    const bool has_trigger_gpio = s_gpio_is_configured(m_config.trigger_gpio);
    if (has_trigger_gpio)
    {
        err = m_trigger_start();
        if (err != ESP_OK)
        {
            return err;
        }

        if (m_config.trigger_guard_ticks > 0)
        {
            vTaskDelay(m_config.trigger_guard_ticks);
        }
    }
    else
    {
        err = m_enter_command_mode(timeout_ticks);
        if (err != ESP_OK)
        {
            return err;
        }

        err = m_command_scan_start(timeout_ticks);
        if (err != ESP_OK)
        {
            return err;
        }
    }

    err = m_read_code(buffer, buffer_size, bytes_read, timeout_ticks);

    if (has_trigger_gpio)
    {
        const esp_err_t stop_err = m_trigger_stop();
        if (err == ESP_OK)
        {
            err = stop_err;
        }
    }
    else
    {
        const esp_err_t stop_err = m_command_scan_stop(timeout_ticks);
        if (err == ESP_OK)
        {
            err = stop_err;
        }
    }

    return err;
}

/**
 * @brief 执行命令并等待响应
 * @param state 命令状态（查询/设置）
 * @param data 命令数据
 * @param data_length 数据长度
 * @param response 响应状态（输出参数）
 * @param response_data 响应数据缓冲区
 * @param response_capacity 响应缓冲区容量
 * @param response_length 实际响应长度（输出参数）
 * @param timeout_ticks 超时时间（tick）
 * @return ESP_OK 成功，其他值失败
 */
esp_err_t barcode_scanner::m_execute_command(barcode_scanner::command_state state,
                                             const uint8_t* data, std::size_t data_length,
                                             barcode_scanner::response_state* response,
                                             uint8_t* response_data, std::size_t response_capacity,
                                             std::size_t* response_length,
                                             TickType_t timeout_ticks)
{
    if (!m_initialized)
    {
        return ESP_ERR_INVALID_STATE;
    }
    if ((data == nullptr && data_length > 0) || data_length > s_max_command_data_length)
    {
        return ESP_ERR_INVALID_ARG;
    }

    if (response_length != nullptr)
    {
        *response_length = 0;
    }

    esp_err_t err = m_flush();
    if (err != ESP_OK)
    {
        return err;
    }

    err = m_write_command_frame(state, data, data_length, timeout_ticks);
    if (err != ESP_OK)
    {
        return err;
    }

    return m_read_response_frame(response, response_data, response_capacity, response_length,
                               timeout_ticks);
}

/**
 * @brief 设置读取模式
 * @param mode 读取模式
 * @param timeout_ticks 超时时间（tick）
 * @return ESP_OK 成功，其他值失败
 */
esp_err_t barcode_scanner::m_set_read_mode(barcode_scanner::read_mode mode, TickType_t timeout_ticks)
{
    const uint8_t data[] = {s_read_mode_command[0], s_read_mode_command[1], s_read_mode_command[2],
                            static_cast<uint8_t>(mode)};

    barcode_scanner::response_state response_state = barcode_scanner::response_state::k_set_failed;
    uint8_t response_data[8] = {};
    std::size_t response_length = 0;
    const esp_err_t err = m_execute_command(barcode_scanner::command_state::k_set, data, sizeof(data), &response_state,
                                          response_data, sizeof(response_data), &response_length,
                                          timeout_ticks);
    if (err != ESP_OK)
    {
        return err;
    }
    if (response_state != barcode_scanner::response_state::k_set_ok)
    {
        return ESP_FAIL;
    }
    if (response_length < sizeof(data) || std::memcmp(response_data, data, sizeof(data)) != 0)
    {
        return ESP_ERR_INVALID_RESPONSE;
    }

    return ESP_OK;
}

/**
 * @brief 查询读取模式
 * @param mode 读取模式（输出参数）
 * @param timeout_ticks 超时时间（tick）
 * @return ESP_OK 成功，其他值失败
 */
esp_err_t barcode_scanner::m_query_read_mode(barcode_scanner::read_mode* mode, TickType_t timeout_ticks)
{
    if (mode == nullptr)
    {
        return ESP_ERR_INVALID_ARG;
    }

    barcode_scanner::response_state response_state =
        barcode_scanner::response_state::k_query_not_supported;
    uint8_t response_data[8] = {};
    std::size_t response_length = 0;
    esp_err_t err = m_execute_command(barcode_scanner::command_state::k_query, s_read_mode_command,
                                    sizeof(s_read_mode_command),
                                    &response_state, response_data, sizeof(response_data),
                                    &response_length, timeout_ticks);
    if (err != ESP_OK)
    {
        return err;
    }
    if (response_state != barcode_scanner::response_state::k_query_ok || response_length < 5 ||
        std::memcmp(response_data, s_read_mode_command, sizeof(s_read_mode_command)) != 0)
    {
        return ESP_ERR_INVALID_RESPONSE;
    }

    switch (response_data[4])
    {
    case 0x00:
        *mode = barcode_scanner::read_mode::k_sense_trigger;
        return ESP_OK;
    case 0x01:
        *mode = barcode_scanner::read_mode::k_level_trigger;
        return ESP_OK;
    case 0x02:
        *mode = barcode_scanner::read_mode::k_continuous;
        return ESP_OK;
    case 0x03:
        *mode = barcode_scanner::read_mode::k_command;
        return ESP_OK;
    default:
        return ESP_ERR_INVALID_RESPONSE;
    }
}

/**
 * @brief 进入命令模式
 * @param timeout_ticks 超时时间（tick）
 * @return ESP_OK 成功，其他值失败
 */
esp_err_t barcode_scanner::m_enter_command_mode(TickType_t timeout_ticks)
{
    return m_set_read_mode(barcode_scanner::read_mode::k_command, timeout_ticks);
}

/**
 * @brief 通过命令启动扫描
 * @param timeout_ticks 超时时间（tick）
 * @return ESP_OK 成功，其他值失败
 */
esp_err_t barcode_scanner::m_command_scan_start(TickType_t timeout_ticks)
{
    return m_set_command_scan_enabled(true, timeout_ticks);
}

/**
 * @brief 通过命令停止扫描
 * @param timeout_ticks 超时时间（tick）
 * @return ESP_OK 成功，其他值失败
 */
esp_err_t barcode_scanner::m_command_scan_stop(TickType_t timeout_ticks)
{
    return m_set_command_scan_enabled(false, timeout_ticks);
}

/**
 * @brief 设置命令扫描使能状态
 * @param enabled true 启用，false 禁用
 * @param timeout_ticks 超时时间（tick）
 * @return ESP_OK 成功，其他值失败
 */
esp_err_t barcode_scanner::m_set_command_scan_enabled(bool enabled, TickType_t timeout_ticks)
{
    const uint8_t data[] = {s_command_scan_command[0], s_command_scan_command[1],
                            s_command_scan_command[2], static_cast<uint8_t>(enabled ? 0x01 : 0x00)};

    barcode_scanner::response_state response_state = barcode_scanner::response_state::k_set_failed;
    uint8_t response_data[8] = {};
    std::size_t response_length = 0;
    const esp_err_t err = m_execute_command(barcode_scanner::command_state::k_set, data, sizeof(data),
                                            &response_state, response_data,
                                            sizeof(response_data), &response_length,
                                            timeout_ticks);
    if (err != ESP_OK)
    {
        return err;
    }
    if (response_state != barcode_scanner::response_state::k_set_ok)
    {
        return ESP_FAIL;
    }
    if (response_length < sizeof(data) || std::memcmp(response_data, data, sizeof(data)) != 0)
    {
        return ESP_ERR_INVALID_RESPONSE;
    }

    return ESP_OK;
}

/**
 * @brief 查询扫描器版本信息
 * @param buffer 输出缓冲区
 * @param buffer_size 缓冲区大小
 * @param timeout_ticks 超时时间（tick）
 * @return ESP_OK 成功，其他值失败
 */
esp_err_t barcode_scanner::m_query_version(char* buffer, std::size_t buffer_size,
                                        TickType_t timeout_ticks)
{
    if (buffer == nullptr || buffer_size == 0)
    {
        return ESP_ERR_INVALID_ARG;
    }

    buffer[0] = '\0';

    barcode_scanner::response_state response_state =
        barcode_scanner::response_state::k_query_not_supported;
    uint8_t response_data[80] = {};
    std::size_t response_length = 0;
    const esp_err_t err = m_execute_command(barcode_scanner::command_state::k_query, s_version_command,
                                          sizeof(s_version_command), &response_state, response_data,
                                          sizeof(response_data), &response_length, timeout_ticks);
    if (err != ESP_OK)
    {
        return err;
    }
    if (response_state != barcode_scanner::response_state::k_query_ok ||
        response_length <= sizeof(s_version_command) ||
        std::memcmp(response_data, s_version_command, sizeof(s_version_command)) != 0)
    {
        return ESP_ERR_INVALID_RESPONSE;
    }

    std::size_t out_index = 0;
    for (std::size_t i = sizeof(s_version_command);
         i < response_length && out_index + 1 < buffer_size;
         ++i)
    {
        if (s_is_line_ending(response_data[i]) || response_data[i] == '\0')
        {
            break;
        }
        buffer[out_index++] = static_cast<char>(response_data[i]);
    }
    buffer[out_index] = '\0';

    return out_index > 0 ? ESP_OK : ESP_ERR_INVALID_RESPONSE;
}

/**
 * @brief 设置扫描器波特率
 * @param code 波特率代码
 * @param update_host_uart 是否同步更新主机 UART 波特率
 * @param timeout_ticks 超时时间（tick）
 * @return ESP_OK 成功，其他值失败
 */
esp_err_t barcode_scanner::m_set_scanner_baud_rate(barcode_scanner::baud_rate_code code,
                                                bool update_host_uart, TickType_t timeout_ticks)
{
    const uint8_t data[] = {s_baud_rate_command[0], s_baud_rate_command[1], s_baud_rate_command[2],
                            static_cast<uint8_t>(code)};

    barcode_scanner::response_state response_state = barcode_scanner::response_state::k_set_failed;
    uint8_t response_data[8] = {};
    std::size_t response_length = 0;
    esp_err_t err = m_execute_command(barcode_scanner::command_state::k_set, data, sizeof(data), &response_state,
                                    response_data, sizeof(response_data), &response_length,
                                    timeout_ticks);
    if (err != ESP_OK)
    {
        return err;
    }
    if (response_state != barcode_scanner::response_state::k_set_ok)
    {
        return ESP_FAIL;
    }
    if (response_length < sizeof(data) || std::memcmp(response_data, data, sizeof(data)) != 0)
    {
        return ESP_ERR_INVALID_RESPONSE;
    }

    if (update_host_uart)
    {
        m_config.baud_rate = s_baud_rate_from_code(code);
        err = uart_set_baudrate(m_config.uart_port, m_config.baud_rate);
        if (err != ESP_OK)
        {
            return err;
        }
    }

    return ESP_OK;
}

/**
 * @brief 设置蜂鸣器使能状态
 * @param enabled true 启用，false 禁用
 * @param timeout_ticks 超时时间（tick）
 * @return ESP_OK 成功，其他值失败
 */
esp_err_t barcode_scanner::m_set_buzzer_enabled(bool enabled, TickType_t timeout_ticks)
{
    // E10Y 蜂鸣器控制指令：0x07 是蜂鸣器命令
    // 格式：{0x07, 0x01(参数长度), 0x01(启用)/0x00(禁用)}
    const uint8_t buzzer_command[] = {0x07, 0x01, static_cast<uint8_t>(enabled ? 0x01 : 0x00)};

    barcode_scanner::response_state response_state = barcode_scanner::response_state::k_set_failed;
    uint8_t response_data[8] = {};
    std::size_t response_length = 0;
    const esp_err_t err = m_execute_command(barcode_scanner::command_state::k_set, 
                                           buzzer_command, sizeof(buzzer_command), 
                                           &response_state, response_data,
                                           sizeof(response_data), &response_length,
                                           timeout_ticks);
    if (err != ESP_OK)
    {
        return err;
    }
    if (response_state != barcode_scanner::response_state::k_set_ok)
    {
        return ESP_FAIL;
    }
    if (response_length < sizeof(buzzer_command) || 
        std::memcmp(response_data, buzzer_command, sizeof(buzzer_command)) != 0)
    {
        return ESP_ERR_INVALID_RESPONSE;
    }

    return ESP_OK;
}

/**
 * @brief 写入命令帧到串口
 * @param state 命令状态
 * @param data 命令数据
 * @param data_length 数据长度
 * @param timeout_ticks 超时时间（tick）
 * @return ESP_OK 成功，其他值失败
 */
esp_err_t barcode_scanner::m_write_command_frame(barcode_scanner::command_state state,
                                                 const uint8_t* data, std::size_t data_length,
                                                 TickType_t timeout_ticks)
{
    if (data_length > s_max_command_data_length ||
        data_length > std::numeric_limits<uint32_t>::max())
    {
        return ESP_ERR_INVALID_SIZE;
    }

    uint8_t frame[s_frame_overhead_length + s_max_command_data_length] = {};
    std::size_t index = 0;
    frame[index++] = s_command_header_0;
    frame[index++] = s_command_header_1;
    frame[index++] = s_default_device_id;
    frame[index++] = static_cast<uint8_t>(state);
    s_append_u32_be(&frame[index], static_cast<uint32_t>(data_length));
    index += 4;
    if (data_length > 0)
    {
        std::memcpy(&frame[index], data, data_length);
    }
    index += data_length;

    const uint16_t crc = s_crc16(frame, index);
    frame[index++] = static_cast<uint8_t>((crc >> 8) & 0xFF);
    frame[index++] = static_cast<uint8_t>(crc & 0xFF);

    const int written =
        uart_write_bytes(m_config.uart_port, reinterpret_cast<const char*>(frame), index);
    if (written != static_cast<int>(index))
    {
        return ESP_FAIL;
    }

    return uart_wait_tx_done(m_config.uart_port, timeout_ticks);
}

/**
 * @brief 从串口读取响应帧
 * @param response 响应状态（输出参数）
 * @param response_data 响应数据缓冲区
 * @param response_capacity 缓冲区容量
 * @param response_length 实际响应长度（输出参数）
 * @param timeout_ticks 超时时间（tick）
 * @return ESP_OK 成功，其他值失败
 */
esp_err_t barcode_scanner::m_read_response_frame(barcode_scanner::response_state* response,
                                                 uint8_t* response_data,
                                                 std::size_t response_capacity,
                                                 std::size_t* response_length,
                                                 TickType_t timeout_ticks)
{
    const TickType_t start_tick = xTaskGetTickCount();
    uint8_t byte = 0;
    bool first_header_seen = false;

    while (true)
    {
        esp_err_t err = m_read_byte(&byte, start_tick, timeout_ticks);
        if (err != ESP_OK)
        {
            return err;
        }

        if (!first_header_seen)
        {
            first_header_seen = byte == s_response_header_0;
            continue;
        }

        if (byte == s_response_header_1)
        {
            break;
        }

        first_header_seen = byte == s_response_header_0;
    }

    uint16_t computed_crc = 0;
    computed_crc = s_crc16_update(computed_crc, s_response_header_0);
    computed_crc = s_crc16_update(computed_crc, s_response_header_1);

    response_header header = {};
    uint8_t fixed[6] = {};
    esp_err_t err = m_read_exact(fixed, sizeof(fixed), start_tick, timeout_ticks);
    if (err != ESP_OK)
    {
        return err;
    }
    for (uint8_t item : fixed)
    {
        computed_crc = s_crc16_update(computed_crc, item);
    }

    header.device_id = fixed[0];
    header.state = fixed[1];
    header.data_length = s_read_u32_be(&fixed[2]);
    if (header.device_id != s_default_device_id ||
        header.data_length > s_max_response_data_length)
    {
        return ESP_ERR_INVALID_RESPONSE;
    }

    bool response_too_small = header.data_length > response_capacity && response_data != nullptr;
    if (response_data == nullptr && header.data_length > 0)
    {
        response_too_small = true;
    }

    uint8_t discard = 0;
    for (uint32_t i = 0; i < header.data_length; ++i)
    {
        uint8_t* target =
            (!response_too_small && response_data != nullptr) ? &response_data[i] : &discard;
        err = m_read_exact(target, 1, start_tick, timeout_ticks);
        if (err != ESP_OK)
        {
            return err;
        }
        computed_crc = s_crc16_update(computed_crc, *target);
    }

    uint8_t crc_bytes[2] = {};
    err = m_read_exact(crc_bytes, sizeof(crc_bytes), start_tick, timeout_ticks);
    if (err != ESP_OK)
    {
        return err;
    }

    const uint16_t received_crc =
        (static_cast<uint16_t>(crc_bytes[0]) << 8) | static_cast<uint16_t>(crc_bytes[1]);
    if (computed_crc != received_crc)
    {
        return ESP_ERR_INVALID_CRC;
    }

    if (response != nullptr)
    {
        *response = static_cast<barcode_scanner::response_state>(header.state);
    }
    if (response_length != nullptr)
    {
        *response_length = header.data_length;
    }

    return response_too_small ? ESP_ERR_NO_MEM : ESP_OK;
}

/**
 * @brief 精确读取指定长度的数据
 * @param data 数据缓冲区
 * @param length 读取长度
 * @param start_tick 开始时刻
 * @param timeout_ticks 超时时间（tick）
 * @return ESP_OK 成功，其他值失败
 */
esp_err_t barcode_scanner::m_read_exact(uint8_t* data, std::size_t length, TickType_t start_tick,
                                     TickType_t timeout_ticks)
{
    std::size_t offset = 0;
    while (offset < length)
    {
        const TickType_t wait_ticks = m_remaining_ticks(start_tick, timeout_ticks);
        const int read = uart_read_bytes(m_config.uart_port, &data[offset], length - offset, wait_ticks);
        if (read < 0)
        {
            return ESP_FAIL;
        }
        if (read == 0)
        {
            return ESP_ERR_TIMEOUT;
        }
        offset += static_cast<std::size_t>(read);
    }

    return ESP_OK;
}

/**
 * @brief 读取单个字节
 * @param byte 输出字节
 * @param start_tick 开始时刻
 * @param timeout_ticks 超时时间（tick）
 * @return ESP_OK 成功，其他值失败
 */
esp_err_t barcode_scanner::m_read_byte(uint8_t* byte, TickType_t start_tick, TickType_t timeout_ticks)
{
    if (byte == nullptr)
    {
        return ESP_ERR_INVALID_ARG;
    }

    return m_read_exact(byte, 1, start_tick, timeout_ticks);
}

/**
 * @brief 计算剩余超时时间
 * @param start_tick 开始时刻
 * @param timeout_ticks 总超时时间
 * @return 剩余超时时间（tick）
 */
TickType_t barcode_scanner::m_remaining_ticks(TickType_t start_tick, TickType_t timeout_ticks) const
{
    if (timeout_ticks == portMAX_DELAY)
    {
        return portMAX_DELAY;
    }

    const TickType_t elapsed = xTaskGetTickCount() - start_tick;
    if (elapsed >= timeout_ticks)
    {
        return 0;
    }

    return timeout_ticks - elapsed;
}

/**
 * @brief 计算 CRC16 校验值
 * @param data 数据指针
 * @param length 数据长度
 * @return CRC16 值
 */
uint16_t barcode_scanner::s_crc16(const uint8_t* data, std::size_t length)
{
    if (data == nullptr && length > 0)
    {
        return 0;
    }

    uint16_t crc = 0;
    for (std::size_t i = 0; i < length; ++i)
    {
        crc = s_crc16_update(crc, data[i]);
    }

    return crc;
}

/**
 * @brief 更新 CRC16 值
 * @param crc 当前 CRC 值
 * @param byte 新字节
 * @return 更新后的 CRC16 值
 */
uint16_t barcode_scanner::s_crc16_update(uint16_t crc, uint8_t byte)
{
    crc ^= byte;
    for (int bit = 0; bit < 8; ++bit)
    {
        if ((crc & 0x0001U) != 0)
        {
            crc = static_cast<uint16_t>((crc >> 1) ^ 0xA001U);
        }
        else
        {
            crc = static_cast<uint16_t>(crc >> 1);
        }
    }

    return crc;
}

/**
 * @brief 从波特率代码获取波特率值
 * @param code 波特率代码
 * @return 波特率值
 */
int barcode_scanner::s_baud_rate_from_code(barcode_scanner::baud_rate_code code)
{
    switch (code)
    {
    case barcode_scanner::baud_rate_code::k_1200:
        return 1200;
    case barcode_scanner::baud_rate_code::k_4800:
        return 4800;
    case barcode_scanner::baud_rate_code::k_9600:
        return 9600;
    case barcode_scanner::baud_rate_code::k_14400:
        return 14400;
    case barcode_scanner::baud_rate_code::k_19200:
        return 19200;
    case barcode_scanner::baud_rate_code::k_38400:
        return 38400;
    case barcode_scanner::baud_rate_code::k_57600:
        return 57600;
    case barcode_scanner::baud_rate_code::k_115200:
        return 115200;
    default:
        return 9600;
    }
}

/**
 * @brief 判断是否为行结束符
 * @param byte 待判断字节
 * @return true 是行结束符，false 不是
 */
bool barcode_scanner::s_is_line_ending(uint8_t byte)
{
    return byte == '\r' || byte == '\n' || byte == '\t' || byte == 0x03;
}

} // namespace bsp
