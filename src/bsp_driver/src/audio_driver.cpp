#include "audio_driver.hpp"

#include <cmath>  // sinf
#include "driver/i2s_std.h"
#include "esp_log.h"
#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"

namespace bsp::audio
{
namespace
{
const char* TAG = "audio_driver";

// MAX98357A 引脚定义（用户指定）
constexpr gpio_num_t k_dout_pin = GPIO_NUM_7;  // DIN/DOUT 连接 GPIO7
constexpr gpio_num_t k_bclk_pin = GPIO_NUM_15; // BCLK 连接 GPIO15
constexpr gpio_num_t k_lrc_pin = GPIO_NUM_16;  // LRCK 连接 GPIO16

// I2S 端口
constexpr int k_i2s_port_num = 0;

// I2S 配置优化（参考ESP32-audioI2S库）
constexpr int k_dma_desc_num = 8;      // 增加DMA描述符数量
constexpr int k_dma_frame_num = 1023;  // DMA帧大小（不能超过1023）

i2s_chan_handle_t s_tx_handle = nullptr;
bool s_initialized = false;
} // namespace

esp_err_t m_init()
{
    if (s_initialized)
    {
        return ESP_OK;
    }

    // 1. 创建 I2S TX 通道（优化配置）
    i2s_chan_config_t chan_cfg = {};
    chan_cfg.id = k_i2s_port_num;
    chan_cfg.role = I2S_ROLE_MASTER;
    chan_cfg.dma_desc_num = k_dma_desc_num;       // 增加描述符数量
    chan_cfg.dma_frame_num = k_dma_frame_num;     // 增加帧大小
    chan_cfg.auto_clear = true;                   // 自动清除 DMA 缓冲区
    esp_err_t err = i2s_new_channel(&chan_cfg, &s_tx_handle, nullptr);
    if (err != ESP_OK)
    {
        ESP_LOGE(TAG, "创建 I2S 通道失败: %s", esp_err_to_name(err));
        return err;
    }

    // 2. 配置 I2S 标准模式（参考ESP32-audioI2S配置）
    i2s_std_config_t std_cfg = {};
    std_cfg.clk_cfg.sample_rate_hz = k_sample_rate;
    std_cfg.clk_cfg.clk_src = I2S_CLK_SRC_DEFAULT;
    std_cfg.clk_cfg.mclk_multiple = I2S_MCLK_MULTIPLE_256;

    // MAX98357A最佳配置（参考小智项目NoAudioCodec实现）
    std_cfg.slot_cfg.data_bit_width = I2S_DATA_BIT_WIDTH_32BIT;
    std_cfg.slot_cfg.slot_bit_width = I2S_SLOT_BIT_WIDTH_AUTO;
    std_cfg.slot_cfg.slot_mode = I2S_SLOT_MODE_MONO;
    std_cfg.slot_cfg.slot_mask = I2S_STD_SLOT_LEFT;
    std_cfg.slot_cfg.ws_width = I2S_DATA_BIT_WIDTH_32BIT;
    std_cfg.slot_cfg.ws_pol = false;       // LRCLK低电平=左声道（标准I2S Philips格式）
    std_cfg.slot_cfg.bit_shift = true;     // Philips格式
    #ifdef I2S_HW_VERSION_2
        std_cfg.slot_cfg.left_align = true;
        std_cfg.slot_cfg.big_endian = false;
        std_cfg.slot_cfg.bit_order_lsb = false;
    #endif



    std_cfg.gpio_cfg.bclk = k_bclk_pin;
    std_cfg.gpio_cfg.ws = k_lrc_pin;
    std_cfg.gpio_cfg.dout = k_dout_pin;
    std_cfg.gpio_cfg.din = GPIO_NUM_NC;
    std_cfg.gpio_cfg.invert_flags.mclk_inv = false;
    std_cfg.gpio_cfg.invert_flags.bclk_inv = false;
    std_cfg.gpio_cfg.invert_flags.ws_inv = false;

    err = i2s_channel_init_std_mode(s_tx_handle, &std_cfg);
    if (err != ESP_OK)
    {
        ESP_LOGE(TAG, "初始化 I2S 标准模式失败: %s", esp_err_to_name(err));
        i2s_del_channel(s_tx_handle);
        s_tx_handle = nullptr;
        return err;
    }

    // 3. 设置 DMA 缓冲区大小（优化）
    size_t dma_buf_size = k_dma_frame_num * sizeof(int16_t) * k_dma_desc_num;

    // 4. 启动 I2S 通道
    err = i2s_channel_enable(s_tx_handle);
    if (err != ESP_OK)
    {
        ESP_LOGE(TAG, "启动 I2S 通道失败: %s", esp_err_to_name(err));
        i2s_del_channel(s_tx_handle);
        s_tx_handle = nullptr;
        return err;
    }

    s_initialized = true;
    ESP_LOGI(TAG, "MAX98357A 初始化完成");
    return ESP_OK;
}

int m_write(const void* data, size_t size, int timeout_ms)
{
    if (!s_initialized || s_tx_handle == nullptr)
    {
        ESP_LOGE(TAG, "音频驱动未初始化");
        return -1;
    }
    
    const int16_t* src = (const int16_t*)data;
    size_t samples = size / sizeof(int16_t);
    

    
    // 音量控制参数（移到前面，分块处理也需要）
    const int output_volume = 100;
    int32_t volume_factor = static_cast<int32_t>(pow(static_cast<double>(output_volume) / 100.0, 2) * 65536.0);
    const float hardware_gain = 6.0f;
    
    // 分配32位缓冲区（优先使用PSRAM，因为音频数据量大）
    size_t buffer_size = samples * sizeof(int32_t);
    int32_t* buffer = (int32_t*)heap_caps_malloc(buffer_size, MALLOC_CAP_SPIRAM);
    
    if (buffer == nullptr) {
        ESP_LOGW(TAG, "PSRAM分配失败(%zu字节)，尝试内部RAM", buffer_size);
        buffer = (int32_t*)malloc(buffer_size);
    }
    
    if (buffer == nullptr) {
        ESP_LOGE(TAG, "内存分配失败，改用分块播放");
        // 分块处理：每次处理8KB数据块
        const size_t chunk_samples = 4096;  // 8KB / 2 = 4096个样本
        // 优先使用PSRAM分配分块缓冲区
        int32_t* chunk_buffer = (int32_t*)heap_caps_malloc(chunk_samples * sizeof(int32_t), MALLOC_CAP_SPIRAM);
        if (chunk_buffer == nullptr) {
            ESP_LOGW(TAG, "分块缓冲区PSRAM分配失败，尝试内部RAM");
            chunk_buffer = (int32_t*)malloc(chunk_samples * sizeof(int32_t));
        }
        if (chunk_buffer == nullptr) {
            ESP_LOGE(TAG, "分块缓冲区也分配失败");
            return -1;
        }
        
        size_t total_written = 0;
        for (size_t i = 0; i < samples; i += chunk_samples) {
            size_t chunk_count = (samples - i > chunk_samples) ? chunk_samples : (samples - i);
            
            // 转换16bit到32bit并应用音量
            for (size_t j = 0; j < chunk_count; j++) {
                int64_t temp = static_cast<int64_t>(src[i + j]) * volume_factor * hardware_gain;
                if (temp > INT32_MAX) {
                    chunk_buffer[j] = INT32_MAX;
                } else if (temp < INT32_MIN) {
                    chunk_buffer[j] = INT32_MIN;
                } else {
                    chunk_buffer[j] = static_cast<int32_t>(temp);
                }
            }
            
            size_t bytes_written = 0;
            esp_err_t err = i2s_channel_write(s_tx_handle, chunk_buffer, 
                                             chunk_count * sizeof(int32_t), 
                                             &bytes_written, pdMS_TO_TICKS(1000));
            if (err != ESP_OK) {
                ESP_LOGE(TAG, "分块播放失败: %s", esp_err_to_name(err));
                free(chunk_buffer);
                return -1;
            }
            total_written += bytes_written;
        }
        
        free(chunk_buffer);
        return static_cast<int>(total_written);
    }
    
    int clip_count = 0;
    for (size_t i = 0; i < samples; i++) {
        // 使用int64_t进行乘法运算防止溢出
        int64_t temp = static_cast<int64_t>(src[i]) * volume_factor * hardware_gain;
        
        // 限制在32位范围
        if (temp > INT32_MAX) {
            buffer[i] = INT32_MAX;
            clip_count++;
        } else if (temp < INT32_MIN) {
            buffer[i] = INT32_MIN;
            clip_count++;
        } else {
            buffer[i] = static_cast<int32_t>(temp);
        }
    }
    
    size_t bytes_written = 0;
    esp_err_t err = i2s_channel_write(s_tx_handle, buffer, samples * sizeof(int32_t), &bytes_written, pdMS_TO_TICKS(timeout_ms));
    
    free(buffer);
    
    if (err != ESP_OK)
    {
        ESP_LOGE(TAG, "I2S 写入失败: %s", esp_err_to_name(err));
        return -1;
    }
    return static_cast<int>(bytes_written);
}

void m_clear_buffer()
{
    if (!s_initialized || s_tx_handle == nullptr)
    {
        return;
    }
    i2s_channel_disable(s_tx_handle);
    i2s_channel_enable(s_tx_handle);
}

void m_play_test_tone(uint32_t frequency, uint32_t duration_ms)
{
    if (!s_initialized || s_tx_handle == nullptr)
    {
        return;
    }
    
    // 生成正弦波数据（使用32位格式，参考小智项目实现）
    const uint32_t samples = (k_sample_rate * duration_ms) / 1000;
    int32_t* buffer = (int32_t*)malloc(samples * sizeof(int32_t));
    if (buffer == nullptr) {
        ESP_LOGE(TAG, "缓冲区分配失败");
        return;
    }
    
    const float omega = 2.0f * 3.1415926f * frequency / k_sample_rate;
    
    // 音量控制（参考小智项目）
    const int output_volume = 100;
    int32_t volume_factor = static_cast<int32_t>(pow(static_cast<double>(output_volume) / 100.0, 2) * 65536.0);
    const float hardware_gain = 6.0f;
    
    for (uint32_t i = 0; i < samples; i++) {
        // 生成正弦波，使用最大振幅
        int16_t sample_16 = static_cast<int16_t>(32767.0f * sinf(omega * i));
        
        // 转换为32位并应用音量（包括硬件增益）
        int64_t temp = static_cast<int64_t>(sample_16) * volume_factor * hardware_gain;
        if (temp > INT32_MAX) {
            buffer[i] = INT32_MAX;
        } else if (temp < INT32_MIN) {
            buffer[i] = INT32_MIN;
        } else {
            buffer[i] = static_cast<int32_t>(temp);
        }
    }
    
    // 播放
    size_t bytes_written = 0;
    esp_err_t err = i2s_channel_write(s_tx_handle, buffer, samples * sizeof(int32_t), &bytes_written, pdMS_TO_TICKS(duration_ms + 1000));
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "测试音频播放失败: %s", esp_err_to_name(err));
    }
    
    free(buffer);
    
    // 等待播放完成
    vTaskDelay(pdMS_TO_TICKS(duration_ms + 100));
}

void m_deinit()
{
    if (!s_initialized)
    {
        return;
    }
    if (s_tx_handle != nullptr)
    {
        i2s_channel_disable(s_tx_handle);
        i2s_del_channel(s_tx_handle);
        s_tx_handle = nullptr;
    }
    s_initialized = false;
    ESP_LOGI(TAG, "音频驱动已释放");
}
} // namespace bsp::audio