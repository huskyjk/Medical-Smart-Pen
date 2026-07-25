#pragma once

#include "driver/i2s_std.h"
#include "esp_err.h"
#include <cstdint>

/**
 * @brief MAX98357A 数字音频功放驱动
 *
 * MAX98357A 通过 I2S 接口接收 PCM 数据并直接驱动扬声器。
 * - DIN (DOUT)  : GPIO7  - I2S 数据输入
 * - BCLK        : GPIO15 - I2S 位时钟
 * - LRCK (WS)   : GPIO16 - I2S 字选择时钟
 */

namespace bsp::audio
{
    // 音频采样率
    constexpr uint32_t k_sample_rate = 16000;  // 16 kHz，TTS 输出采样率
    constexpr uint32_t k_bits_per_sample = 16; // 16 位 PCM
    constexpr uint32_t k_channels = 1;         // 单声道
    constexpr uint32_t k_buffer_size = 4096;   // DMA 缓冲区大小

    /**
     * @brief 初始化 I2S 接口及 MAX98357A
     * @return ESP_OK 成功；其他值表示失败
     */
    esp_err_t m_init();

    /**
     * @brief 写入 PCM 数据到 I2S DMA 缓冲区
     * @param data PCM 数据指针
     * @param size 数据字节数
     * @param timeout_ms 写入超时时间（毫秒）
     * @return 实际写入字节数，负值表示错误
     */
    int m_write(const void* data, size_t size, int timeout_ms = 1000);

    /**
     * @brief 清空 I2S DMA 缓冲区
     */
    void m_clear_buffer();

    /**
     * @brief 播放测试音频（生成正弦波）
     * @param frequency 频率（Hz）
     * @param duration_ms 持续时间（毫秒）
     */
    void m_play_test_tone(uint32_t frequency = 440, uint32_t duration_ms = 1000);
} // namespace bsp::audio
