#pragma once

#include "esp_err.h"
#include <cstddef>
#include <string>
#include <vector>

/**
 * @brief TTS 语音播报模块（基于百度语音合成 API）
 *
 * 通过百度 TTS API 将中文文本转换为 PCM 音频数据，
 * 并通过 I2S 驱动 MAX98357A 进行播放。
 *
 * 使用流程：
 *   1) 调用 m_init() 初始化 I2S 并获取百度 Access Token
 *   2) 调用 m_speak() 播报中文文本（线程安全，会自动同步）
 *   3) 调用 m_deinit() 在不需要时释放资源
 */

namespace app_task::tts_broadcast
{
    /**
     * @brief 初始化 TTS 引擎和音频输出
     * @return ESP_OK 成功
     */
    esp_err_t m_init();

    /**
     * @brief 播报指定的中文文本（阻塞式，播报完成才返回）
     * @param text UTF-8 编码的中文文本
     * @return ESP_OK 成功
     */
    esp_err_t m_speak(const char* text);

    /**
     * @brief 播报长文本（自动分割为60字一组，按顺序播放）
     * @param text UTF-8 编码的中文文本
     * @param chunk_size 每组字数（默认60字）
     * @return ESP_OK 成功
     */
    esp_err_t m_speak_long_text(const char* text, size_t chunk_size = 60);

    /**
     * @brief 使用百度长文本合成API播报长文本（内部自动处理任务创建和查询）
     * @param text UTF-8 编码的中文文本
     * @param timeout_ms 查询超时时间（毫秒）
     * @return ESP_OK 成功
     */
    esp_err_t m_speak_long_text_v2(const char* text, uint32_t timeout_ms = 30000);

    /**
     * @brief 合成语音但不播放（仅返回PCM数据）
     * @param text UTF-8 编码的中文文本
     * @param audio_data 输出PCM音频数据（调用者负责free）
     * @param audio_len 输出音频数据长度（字节）
     * @return ESP_OK 成功
     */
    esp_err_t m_synthesize(const char* text, char** audio_data, int* audio_len);

    /**
     * @brief 流水线播报（播放当前段时预合成下一段，减少停顿）
     * @param segments 文本段落列表（UTF-8编码）
     * @return ESP_OK 成功
     */
    esp_err_t m_speak_pipeline(const std::vector<std::string>& segments);

    /**
     * @brief 释放 TTS 相关资源
     */
    void m_deinit();
} // namespace app_task::tts_broadcast
