// tts_broadcast_task.cpp
// TTS 语音播报模块：使用百度语音合成 API 将中文文本转换为语音并通过 I2S 播放。
// 使用固定 Access Token（有效期30天），过期后需在 Kconfig 中手动更新。

#include "tts_broadcast_task.hpp"

#include "esp_err.h"
#include "esp_log.h"
#include "esp_http_client.h"
#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "sdkconfig.h"

#include "audio_driver.hpp"

#include <cstring>
#include <cctype>
#include <strings.h>  // strcasecmp
#include <mutex>
#include "esp_netif.h"
#include "esp_netif_ip_addr.h"

namespace app_task::tts_broadcast
{
    const char* TAG = "tts_broadcast";
    std::mutex s_play_mutex;                   // 保护 TTS 串行播放
    bool s_initialized = false;
    SemaphoreHandle_t s_synth_semaphore = nullptr;  // 限制并发合成任务数

namespace
{

    // 百度 TTS API 配置（使用HTTP，官方文档支持）
    const char* k_tts_url = "http://tsn.baidu.com/text2audio";
    
    // HTTP响应上下文
    struct HttpResponseContext {
        char* buffer;
        int buffer_size;
        int total_read;
        char content_type[128];  // 保存Content-Type
        bool content_type_found;
    };
    
    // HTTP事件处理器
    static esp_err_t http_event_handler(esp_http_client_event_t *evt) {
        HttpResponseContext* ctx = (HttpResponseContext*)evt->user_data;
        
        switch (evt->event_id) {
            case HTTP_EVENT_ON_CONNECTED:
                ESP_LOGD(TAG, "HTTP连接建立");
                break;
            case HTTP_EVENT_HEADERS_SENT:
                ESP_LOGD(TAG, "HTTP请求头已发送");
                break;
            case HTTP_EVENT_ON_HEADER:
                if (strcasecmp(evt->header_key, "Content-Type") == 0 && ctx != nullptr) {
                    strncpy(ctx->content_type, evt->header_value, sizeof(ctx->content_type) - 1);
                    ctx->content_type[sizeof(ctx->content_type) - 1] = '\0';
                    ctx->content_type_found = true;
                }
                break;
            case HTTP_EVENT_ON_DATA:
                if (ctx->buffer != nullptr && ctx->total_read + evt->data_len <= ctx->buffer_size) {
                    memcpy(ctx->buffer + ctx->total_read, evt->data, evt->data_len);
                    ctx->total_read += evt->data_len;
                    ESP_LOGD(TAG, "HTTP数据接收: %d字节，总计: %d字节", evt->data_len, ctx->total_read);
                } else if (ctx->buffer != nullptr) {
                    ESP_LOGW(TAG, "缓冲区溢出，已读取 %d/%d 字节", ctx->total_read, ctx->buffer_size);
                }
                break;
            case HTTP_EVENT_ON_FINISH:
                ESP_LOGD(TAG, "HTTP请求完成");
                break;
            case HTTP_EVENT_DISCONNECTED:
                ESP_LOGD(TAG, "HTTP连接断开");
                break;
            case HTTP_EVENT_REDIRECT:
                break;
            default:
                break;
        }
        return ESP_OK;
    }

    // URL 编码（百分号编码）- 使用堆内存
    char* s_url_encode(const char* src)
    {
        size_t len = strlen(src);
        char* dest = (char*)malloc(len * 3 + 1);
        if (dest == nullptr) return nullptr;

        char* p = dest;
        while (*src)
        {
            char c = *src;
            if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' || c == '~')
            {
                *p++ = c;
            }
            else
            {
                snprintf(p, 4, "%%%02X", (unsigned char)c);
                p += 3;
            }
            src++;
        }
        *p = '\0';
        return dest;
    }

    // 两次 URL 编码（百度API推荐）
    char* s_double_url_encode(const char* src)
    {
        char* first = s_url_encode(src);
        if (first == nullptr) return nullptr;
        char* second = s_url_encode(first);
        free(first);
        return second;
    }

    // JSON 字符串转义（为 s_create_tts_task 提供安全的 JSON 插入）
    char* s_json_escape(const char* src)
    {
        if (src == nullptr) return nullptr;
        size_t len = strlen(src);
        // 每个字符最多可能变成 4 个字符（对于一个字节变成 \u00XX）
        char* dest = (char*)malloc(len * 4 + 1);
        if (dest == nullptr) return nullptr;

        char* p = dest;
        while (*src)
        {
            unsigned char c = *src;
            switch (c)
            {
                case '"':
                    *p++ = '\\';
                    *p++ = '"';
                    break;
                case '\\':
                    *p++ = '\\';
                    *p++ = '\\';
                    break;
                case '\n':
                    *p++ = '\\';
                    *p++ = 'n';
                    break;
                case '\r':
                    *p++ = '\\';
                    *p++ = 'r';
                    break;
                case '\t':
                    *p++ = '\\';
                    *p++ = 't';
                    break;
                case '\b':
                    *p++ = '\\';
                    *p++ = 'b';
                    break;
                case '\f':
                    *p++ = '\\';
                    *p++ = 'f';
                    break;
                default:
                    if (c < 0x20 || c == 0x7F)
                    {
                        // 控制字符用 \u00XX 格式
                        snprintf(p, 7, "\\u00%02X", c);
                        p += 6;
                    }
                    else
                    {
                        *p++ = c;
                    }
                    break;
            }
            src++;
        }
        *p = '\0';
        return dest;
    }

    // 调用百度 TTS API 获取 PCM 音频
    esp_err_t s_synthesize_speech(const char* text, char** audio_data, int* audio_len)
    {
        // 检查 Token 是否配置
        const char* token = CONFIG_BAIDU_TTS_ACCESS_TOKEN;
        if (token == nullptr || token[0] == '\0')
        {
            ESP_LOGE(TAG, "未配置百度 TTS Access Token，请在 Kconfig 中设置 BAIDU_TTS_ACCESS_TOKEN");
            return ESP_ERR_INVALID_ARG;
        }

        // 检查文本长度（百度API限制：每次请求不超过120 GBK字节，约60个汉字）
        // 超长文本截断处理，避免合成失败
        size_t text_len = strlen(text);
        const char* speak_text = text;
        if (text_len > 120)
        {
            ESP_LOGW(TAG, "文本长度 %zu 超过限制，截断为120字节", text_len);
            // 截断文本（简单截断，不考虑GBK编码边界）
            static char truncated_text[121];
            strncpy(truncated_text, text, 120);
            truncated_text[120] = '\0';
            speak_text = truncated_text;
        }

        // 两次 URL 编码（百度API推荐）
        char* encoded_text = s_double_url_encode(speak_text);
        if (encoded_text == nullptr)
        {
            ESP_LOGE(TAG, "URL 编码失败");
            return ESP_ERR_NO_MEM;
        }

        // 构建 POST 请求数据
        // aue=4: pcm-16k格式（裸PCM数据，无需处理WAV文件头）
        // per=0: 度小美（基础音库，标准女声）
        // spd=5: 语速中等 (0-15)
        // pit=5: 音调中等 (0-15)
        // vol=15: 最大音量 (0-15)
        size_t post_data_len = strlen(encoded_text) + strlen(token) + 200;
        char* post_data = (char*)malloc(post_data_len);
        if (post_data == nullptr)
        {
            ESP_LOGE(TAG, "POST 数据缓冲区分配失败");
            free(encoded_text);
            return ESP_ERR_NO_MEM;
        }
        // 注意：官方代码中cuid参数在POST数据中，不需要单独设置header
        snprintf(post_data, post_data_len,
                 "tex=%s&tok=%s&cuid=esp32s3&ctp=1&lan=zh&per=0&spd=5&pit=5&vol=9&aue=4",
                 encoded_text, token);
        free(encoded_text);

        // 分配响应缓冲区（优先使用PSRAM，支持大音频文件）
        int buffer_size = 1048576;  // 1MB缓冲区，支持长音频
        char* response_buffer = (char*)heap_caps_malloc(buffer_size, MALLOC_CAP_SPIRAM);
        if (response_buffer == nullptr) {
            ESP_LOGE(TAG, "响应缓冲区分配失败");
            free(post_data);
            return ESP_ERR_NO_MEM;
        }
        
        // 设置响应上下文
        HttpResponseContext response_ctx = {
            .buffer = response_buffer,
            .buffer_size = buffer_size,
            .total_read = 0,
            .content_type = "",
            .content_type_found = false
        };

        esp_http_client_config_t config{};
        config.url = k_tts_url;
        config.method = HTTP_METHOD_POST;
        config.timeout_ms = 60000;  // 增加超时时间到60秒
        config.buffer_size = 16384;  // 增大缓冲区
        config.buffer_size_tx = 16384;
        config.event_handler = http_event_handler;
        config.user_data = &response_ctx;

        esp_http_client_handle_t client = esp_http_client_init(&config);
        if (client == nullptr)
        {
            ESP_LOGE(TAG, "HTTP 客户端初始化失败");
            free(post_data);
            free(response_buffer);
            return ESP_FAIL;
        }

        // 设置 POST 请求头和数据（与官方API一致）
        esp_http_client_set_header(client, "Content-Type", "application/x-www-form-urlencoded");
        esp_http_client_set_header(client, "Accept", "*/*");
        esp_http_client_set_header(client, "cuid", "esp32s3");
        esp_http_client_set_post_field(client, post_data, strlen(post_data));

        // 使用esp_http_client_perform自动处理请求和响应（最多重试3次）
        const int max_retries = 3;
        int retry_count = 0;
        esp_err_t err = ESP_FAIL;
        
        while (retry_count < max_retries) {
            response_ctx.total_read = 0;  // 重置读取计数
            err = esp_http_client_perform(client);
            
            if (err == ESP_OK) {
                break;
            }
            
            retry_count++;
            ESP_LOGE(TAG, "TTS 请求失败 (第%d/%d次): %s", retry_count, max_retries, esp_err_to_name(err));
            
            if (retry_count < max_retries) {
                vTaskDelay(pdMS_TO_TICKS(1000));  // 等待1秒后重试
                // 重新初始化客户端
                esp_http_client_cleanup(client);
                client = esp_http_client_init(&config);
                if (client == nullptr) {
                    ESP_LOGE(TAG, "HTTP 客户端重新初始化失败");
                    free(post_data);
                    free(response_buffer);
                    return ESP_FAIL;
                }
                esp_http_client_set_header(client, "Content-Type", "application/x-www-form-urlencoded");
                esp_http_client_set_header(client, "Accept", "*/*");
                esp_http_client_set_header(client, "cuid", "esp32s3");
                esp_http_client_set_post_field(client, post_data, strlen(post_data));
            }
        }
        
        free(post_data);
        
        if (err != ESP_OK)
        {
            ESP_LOGE(TAG, "TTS 请求失败: %s", esp_err_to_name(err));
            esp_http_client_cleanup(client);
            free(response_buffer);
            return err;
        }

        int http_status = esp_http_client_get_status_code(client);
        
        // 使用HTTP事件处理器中保存的Content-Type（更可靠）
        const char* content_type = response_ctx.content_type_found ? response_ctx.content_type : nullptr;
        
        // 检查HTTP状态码
        if (http_status != 200)
        {
            ESP_LOGE(TAG, "TTS HTTP 错误: %d", http_status);
            if (response_ctx.total_read > 0) {
                response_buffer[response_ctx.total_read] = '\0';
                ESP_LOGE(TAG, "错误响应: %s", response_buffer);
            }
            esp_http_client_cleanup(client);
            free(response_buffer);
            return ESP_FAIL;
        }
        
        // 检查Content-Type是否正确
        bool is_audio = false;
        if (content_type != nullptr) {
            if (strstr(content_type, "audio") != nullptr) {
                is_audio = true;
            } else if (strstr(content_type, "application/json") != nullptr) {
                ESP_LOGE(TAG, "检测到JSON错误响应");
                // 打印JSON错误内容
                if (response_ctx.total_read > 0) {
                    response_buffer[response_ctx.total_read] = '\0';
                    ESP_LOGE(TAG, "错误响应: %s", response_buffer);
                }
                esp_http_client_cleanup(client);
                free(response_buffer);
                return ESP_FAIL;
            } else if (strstr(content_type, "application/x-www-form-urlencoded") != nullptr) {
                ESP_LOGE(TAG, "检测到表单响应，可能是API错误");
                // 检查数据是否全零（可能是Token过期或参数错误）
                bool all_zero = true;
                for (int i = 0; i < response_ctx.total_read && i < 100; i++) {
                    if (response_buffer[i] != 0) {
                        all_zero = false;
                        break;
                    }
                }
                if (all_zero) {
                    ESP_LOGE(TAG, "响应数据前100字节全为0，可能是Token过期或参数错误");
                    // 打印Token信息（部分）
                    const char* token = CONFIG_BAIDU_TTS_ACCESS_TOKEN;
                    ESP_LOGE(TAG, "当前Token: %s", token);
                }
                // 打印响应内容（尝试检测是否为二进制数据）
                if (response_ctx.total_read > 0) {
                    // 检查是否包含可打印字符
                    bool has_printable = false;
                    for (int i = 0; i < response_ctx.total_read && i < 100; i++) {
                        if (isprint(response_buffer[i])) {
                            has_printable = true;
                            break;
                        }
                    }
                    if (has_printable) {
                        response_buffer[response_ctx.total_read] = '\0';
                        ESP_LOGE(TAG, "响应内容: %s", response_buffer);
                    } else {
                        // 打印十六进制数据
                        ESP_LOGE(TAG, "响应为二进制数据，前64字节:");
                        char hex_buf[256];
                        int dump_len = response_ctx.total_read < 64 ? response_ctx.total_read : 64;
                        for (int i = 0; i < dump_len; i++) {
                            snprintf(hex_buf + (i * 3), 4, "%02X ", (unsigned char)response_buffer[i]);
                        }
                        ESP_LOGE(TAG, "%s", hex_buf);
                    }
                }
                esp_http_client_cleanup(client);
                free(response_buffer);
                return ESP_FAIL;
            } else {
                ESP_LOGW(TAG, "未知Content-Type: %s", content_type);
                // 如果Content-Type不是audio，严格检查响应数据
                if (response_ctx.total_read > 0) {
                    response_buffer[response_ctx.total_read] = '\0';
                    // 检查是否包含错误信息
                    if (strstr(response_buffer, "err_no") != nullptr || 
                        strstr(response_buffer, "err_msg") != nullptr ||
                        strstr(response_buffer, "error") != nullptr) {
                        ESP_LOGE(TAG, "API错误响应: %s", response_buffer);
                        esp_http_client_cleanup(client);
                        free(response_buffer);
                        return ESP_FAIL;
                    }
                }
                // 否则尝试播放（可能是PCM数据但Content-Type不正确）
                is_audio = true;
            }
        } else {
            ESP_LOGW(TAG, "Content-Type为空");
            is_audio = true;
        }
        
        // 检查是否是音频响应
        if (!is_audio) {
            ESP_LOGE(TAG, "未检测到音频响应，可能是API错误");
            if (response_ctx.total_read > 0) {
                response_buffer[response_ctx.total_read] = '\0';
                ESP_LOGE(TAG, "响应内容: %s", response_buffer);
            }
            esp_http_client_cleanup(client);
            free(response_buffer);
            return ESP_FAIL;
        }

        // 检查是否读取到数据
        if (response_ctx.total_read <= 0) {
            ESP_LOGE(TAG, "响应数据为空");
            esp_http_client_cleanup(client);
            free(response_buffer);
            return ESP_FAIL;
        }
        
        // 检查数据是否全为0（静音数据，说明API可能返回了错误）
        bool all_zero = true;
        for (int i = 0; i < response_ctx.total_read && i < 256; i++) {
            if (response_buffer[i] != 0) {
                all_zero = false;
                break;
            }
        }
        if (all_zero) {
            ESP_LOGE(TAG, "音频数据全为0，可能是API错误或Token过期");
            esp_http_client_cleanup(client);
            free(response_buffer);
            return ESP_FAIL;
        }
        
        // 检查是否是JSON错误响应
        if (strstr(response_buffer, "err_no") != nullptr || strstr(response_buffer, "err_msg") != nullptr) {
            ESP_LOGE(TAG, "API错误: %s", response_buffer);
            esp_http_client_cleanup(client);
            free(response_buffer);
            return ESP_FAIL;
        }

        esp_http_client_cleanup(client);

        // 重新分配精确大小的缓冲区（优先使用PSRAM）
        char* audio_buffer = (char*)heap_caps_malloc(response_ctx.total_read, MALLOC_CAP_SPIRAM);
        if (audio_buffer == nullptr) {
            ESP_LOGE(TAG, "音频缓冲区分配失败");
            free(response_buffer);
            return ESP_ERR_NO_MEM;
        }
        
        memcpy(audio_buffer, response_buffer, response_ctx.total_read);
        free(response_buffer);

        *audio_data = audio_buffer;
        *audio_len = response_ctx.total_read;
        return ESP_OK;
    }
} // namespace

esp_err_t m_init()
{
    if (s_initialized)
    {
        return ESP_OK;
    }

    // 初始化 I2S 音频输出（MAX98357A）
    esp_err_t err = bsp::audio::m_init();
    if (err != ESP_OK)
    {
        ESP_LOGE(TAG, "音频驱动初始化失败: %s", esp_err_to_name(err));
        return err;
    }
    
    // 检查 Token 是否配置
    const char* token = CONFIG_BAIDU_TTS_ACCESS_TOKEN;
    if (token == nullptr || token[0] == '\0')
    {
        ESP_LOGW(TAG, "未配置百度 TTS Access Token，请在 Kconfig 中设置 BAIDU_TTS_ACCESS_TOKEN");
        ESP_LOGW(TAG, "获取地址: https://aip.baidubce.com/oauth/2.0/token?client_id=UyaUtefh2ctS2GCP7MLzAP4s&client_secret=15bxWjmvn8BZGynhxqFQt1h8cNqmcr8p&grant_type=client_credentials");
    }

    s_initialized = true;
    s_synth_semaphore = xSemaphoreCreateCounting(2, 2);
    ESP_LOGI(TAG, "百度 TTS 播报模块初始化完成（使用固定 Token，PCM格式）");
    return ESP_OK;
}

esp_err_t m_speak(const char* text)
{
    if (!s_initialized)
    {
        ESP_LOGE(TAG, "TTS 未初始化，请先调用 m_init()");
        return ESP_ERR_INVALID_STATE;
    }
    if (text == nullptr || text[0] == '\0')
    {
        return ESP_ERR_INVALID_ARG;
    }

    ESP_LOGI(TAG, "正在播报: %s", text);

    std::lock_guard<std::mutex> lock(s_play_mutex);
    bsp::audio::m_clear_buffer();

    char* audio_data = nullptr;
    int audio_len = 0;
    esp_err_t err = s_synthesize_speech(text, &audio_data, &audio_len);
    if (err != ESP_OK)
    {
        ESP_LOGE(TAG, "TTS 合成失败");
        return err;
    }

    // 播放 PCM 音频（aue=4 返回裸PCM数据：16-bit, 16000Hz, 单声道）
    
    // #region fix-point FP1: 跳过静音前缀
    // 百度TTS PCM数据前28字节为静音前缀，需要跳过
    int skip_bytes = 0;
    for (int i = 0; i < audio_len && i < 100; i++) {
        if (audio_data[i] != 0) {
            skip_bytes = i;
            break;
        }
    }
    
    if (skip_bytes > 0) {
        audio_data += skip_bytes;
        audio_len -= skip_bytes;
    }
    // #endregion fix-point FP1
    
    int written = bsp::audio::m_write(audio_data, audio_len, 10000);
    free(audio_data - skip_bytes);  // 释放原始缓冲区

    if (written < 0)
    {
        ESP_LOGE(TAG, "I2S 播放失败");
        return ESP_FAIL;
    }

    ESP_LOGI(TAG, "播报完成");
    return ESP_OK;
}

esp_err_t m_synthesize(const char* text, char** audio_data, int* audio_len)
{
    if (!s_initialized)
    {
        ESP_LOGE(TAG, "TTS 未初始化，请先调用 m_init()");
        return ESP_ERR_INVALID_STATE;
    }
    if (text == nullptr || text[0] == '\0')
    {
        return ESP_ERR_INVALID_ARG;
    }

    return s_synthesize_speech(text, audio_data, audio_len);
}

esp_err_t m_speak_pipeline(const std::vector<std::string>& segments)
{
    if (!s_initialized)
    {
        ESP_LOGE(TAG, "TTS 未初始化，请先调用 m_init()");
        return ESP_ERR_INVALID_STATE;
    }
    if (segments.empty())
    {
        return ESP_ERR_INVALID_ARG;
    }

    std::lock_guard<std::mutex> lock(s_play_mutex);
    
    ESP_LOGI(TAG, "正在分段播报，共 %zu 段", segments.size());
    
    // 多线程并行合成：同时启动多个合成任务
    std::vector<char*> audio_buffers(segments.size(), nullptr);
    std::vector<int> audio_lengths(segments.size(), 0);
    std::vector<int> synth_errors(segments.size(), ESP_OK);
    std::vector<int> synth_done(segments.size(), 0);  // 用 int 代替 bool，可以取地址
    std::vector<TaskHandle_t> synth_tasks(segments.size(), nullptr);
    
    // 合成任务参数结构体
    struct SynthParams {
        size_t idx;
        const std::string* text;
        char** buf;
        int* len;
        int* err;
        int* done;
    };
    
    // 合成任务函数
    auto synth_func = [](void* arg) {
        SynthParams* params = static_cast<SynthParams*>(arg);
        
        xSemaphoreTake(s_synth_semaphore, portMAX_DELAY);
        params->err[0] = m_synthesize(params->text->c_str(), params->buf, params->len);
        xSemaphoreGive(s_synth_semaphore);
        
        params->done[0] = 1;
        
        delete params;
        vTaskDelete(nullptr);
    };
    
    // 立即启动所有合成任务（并行）
    for (size_t i = 0; i < segments.size(); i++)
    {
        SynthParams* params = new SynthParams{
            i, &segments[i], &audio_buffers[i], &audio_lengths[i], &synth_errors[i], &synth_done[i]
        };
        
        xTaskCreate(synth_func, "tts_synth", 4096, params, 5, &synth_tasks[i]);
    }
    
    // 按顺序播放：等待当前段合成完成后立即播放
    for (size_t i = 0; i < segments.size(); i++)
    {
        // 等待当前段合成完成
        while (synth_done[i] == 0)
        {
            vTaskDelay(pdMS_TO_TICKS(10));
        }
        
        if (synth_errors[i] != ESP_OK)
        {
            ESP_LOGE(TAG, "第 %zu 段合成失败，跳过", i + 1);
            continue;
        }
        
        if (audio_buffers[i] == nullptr || audio_lengths[i] == 0)
        {
            ESP_LOGW(TAG, "第 %zu 段音频数据为空，跳过", i + 1);
            continue;
        }
        
        // 立即播放当前段（其他段仍在后台合成）
        ESP_LOGI(TAG, "正在播报第 %zu 段: %s", i + 1, segments[i].c_str());
        int written = bsp::audio::m_write(audio_buffers[i], audio_lengths[i], 10000);
        if (written < 0)
        {
            ESP_LOGE(TAG, "第 %zu 段播放失败", i + 1);
        }
        free(audio_buffers[i]);
        audio_buffers[i] = nullptr;
    }
    
    return ESP_OK;
}

esp_err_t m_speak_long_text(const char* text, size_t chunk_size)
{
    if (!s_initialized)
    {
        ESP_LOGE(TAG, "TTS 未初始化，请先调用 m_init()");
        return ESP_ERR_INVALID_STATE;
    }
    if (text == nullptr || text[0] == '\0')
    {
        return ESP_ERR_INVALID_ARG;
    }

    // 计算文本长度
    size_t text_len = strlen(text);
    
    // 如果文本长度小于等于chunk_size，直接调用m_speak
    if (text_len <= chunk_size)
    {
        return m_speak(text);
    }

    // 分割文本并逐组播放
    size_t processed = 0;
    int chunk_num = 0;

    while (processed < text_len)
    {
        // 计算当前组的起始位置
        const char* chunk_start = text + processed;
        
        // 计算当前组的长度（确保不超过剩余文本）
        size_t current_chunk_len = chunk_size;
        if (processed + current_chunk_len > text_len)
        {
            current_chunk_len = text_len - processed;
        }

        // 如果不是最后一组，需要找到合适的断点（句号、逗号、换行等）
        if (processed + current_chunk_len < text_len)
        {
            // 尝试在chunk_start + current_chunk_len附近找到断点
            const char* break_point = chunk_start + current_chunk_len;
            
            // 向后查找断点（最多回退20个字符）
            for (int i = 0; i < 20 && break_point > chunk_start; i++)
            {
                break_point--;
                unsigned char c = (unsigned char)*break_point;
                // 常见断点：句号、逗号、顿号、分号、感叹号、问号（UTF-8编码）
                // 句号(。) = 0xE5,0x85,0x94
                // 逗号(，) = 0xE5,0x8C,0x96
                // 感叹号(!) = 0x21
                if (c == 0x21 || c == 0x3F || c == 0x2C)  // ASCII标点
                {
                    current_chunk_len = break_point - chunk_start + 1;
                    break;
                }
                else if (c == 0xE5)  // 可能是中文标点
                {
                    // 检查是否是句号、逗号等
                    unsigned char c1 = (unsigned char)*(break_point + 1);
                    unsigned char c2 = (unsigned char)*(break_point + 2);
                    // 句号：0xE5 0x85 0x94
                    // 逗号：0xE5 0x8C 0x96
                    // 顿号：0xE3 0x80 0x81
                    // 分号：0xEF 0xBC 0x9B
                    // 感叹号：0xEF 0xBC 0x81
                    // 问号：0xEF 0xBC 0x9F
                    if ((c == 0xE5 && c1 == 0x85 && c2 == 0x94) ||   // 句号
                        (c == 0xE5 && c1 == 0x8C && c2 == 0x96) ||   // 逗号
                        (c == 0xE3 && c1 == 0x80 && c2 == 0x81) ||   // 顿号
                        (c == 0xEF && c1 == 0xBC && c2 == 0x9B) ||   // 分号
                        (c == 0xEF && c1 == 0xBC && c2 == 0x81) ||   // 感叹号
                        (c == 0xEF && c1 == 0xBC && c2 == 0x9F))     // 问号
                    {
                        current_chunk_len = break_point - chunk_start + 1;
                        break;
                    }
                }
            }
        }

        // 提取当前组的文本
        char* chunk_text = (char*)heap_caps_malloc(current_chunk_len + 1, MALLOC_CAP_SPIRAM);
        if (chunk_text == nullptr)
        {
            ESP_LOGE(TAG, "分割文本缓冲区分配失败");
            return ESP_ERR_NO_MEM;
        }
        strncpy(chunk_text, chunk_start, current_chunk_len);
        chunk_text[current_chunk_len] = '\0';

        chunk_num++;

        // 播放当前组
        esp_err_t err = m_speak(chunk_text);
        free(chunk_text);

        if (err != ESP_OK)
        {
            ESP_LOGE(TAG, "第 %d 组播报失败", chunk_num);
            return err;
        }

        // 更新已处理的字符数
        processed += current_chunk_len;

        // 组间添加短暂延迟（可选，让语音更自然）
        vTaskDelay(pdMS_TO_TICKS(200));
    }

    return ESP_OK;
}

// 百度长文本合成API：创建任务
static esp_err_t s_create_tts_task(const char* text, char* task_id, size_t task_id_size)
{
    const char* token = CONFIG_BAIDU_TTS_ACCESS_TOKEN;
    if (token == nullptr || token[0] == '\0')
    {
        ESP_LOGE(TAG, "未配置百度 TTS Access Token");
        return ESP_ERR_INVALID_ARG;
    }

    // 使用HTTPS（已配置证书捆绑）
    // 创建长文本合成任务
    char url[512];
    snprintf(url, sizeof(url), "https://aip.baidubce.com/rpc/2.0/tts/v1/create?access_token=%s", token);

    // 构建 JSON 请求体，按 API 要求使用 text 数组
    // 先对文本进行 JSON 转义，避免特殊字符破坏 JSON 格式
    char* escaped_text = s_json_escape(text);
    if (escaped_text == nullptr)
    {
        ESP_LOGE(TAG, "JSON 转义失败");
        return ESP_ERR_NO_MEM;
    }

    size_t post_data_len = strlen(escaped_text) * 2 + 512;
    char* post_data = (char*)malloc(post_data_len);
    if (post_data == nullptr)
    {
        ESP_LOGE(TAG, "POST 数据缓冲区分配失败");
        free(escaped_text);
        return ESP_ERR_NO_MEM;
    }

    // 构建 JSON 格式: {"text":["内容"],"format":"pcm-16k","voice":0,"lang":"zh",...}
    // 注意：voice=1 表示度小宇，voice=0 表示度小美
    // format有效值：mp3-16k, mp3-48k, wav, pcm-8k, pcm-16k
    // 先使用最小参数集测试：text 和 lang 是必需参数
    snprintf(post_data, post_data_len,
             "{\"text\":[\"%s\"],\"format\":\"pcm-16k\",\"voice\":0,\"lang\":\"zh\",\"speed\":5,\"pitch\":5,\"volume\":12,\"enable_subtitle\":0}",
             escaped_text);

    free(escaped_text);  // 释放转义后的文本

    // 分配响应缓冲区（通过事件处理器收集数据）
    const int response_buffer_size = 1048576;  // 1MB缓冲区
    HttpResponseContext response_ctx = {
        .buffer = (char*)heap_caps_malloc(response_buffer_size, MALLOC_CAP_SPIRAM),
        .buffer_size = response_buffer_size,
        .total_read = 0,
        .content_type = "",
        .content_type_found = false
    };
    if (response_ctx.buffer == nullptr)
    {
        ESP_LOGE(TAG, "响应缓冲区分配失败");
        free(post_data);
        return ESP_ERR_NO_MEM;
    }
    memset(response_ctx.buffer, 0, response_buffer_size);

    // HTTPS配置
    esp_http_client_config_t config = {};
    config.url = url;
    config.method = HTTP_METHOD_POST;
    config.timeout_ms = 10000;
    config.buffer_size = 8192;
    config.buffer_size_tx = 8192;
    config.event_handler = http_event_handler;
    config.user_data = &response_ctx;

    esp_http_client_handle_t client = esp_http_client_init(&config);
    if (client == nullptr)
    {
        ESP_LOGE(TAG, "HTTP客户端初始化失败");
        free(post_data);
        free(response_ctx.buffer);
        return ESP_FAIL;
    }

    // 设置请求头
    esp_http_client_set_header(client, "Content-Type", "application/json");
    esp_http_client_set_header(client, "Accept", "application/json");

    // 设置POST数据
    esp_http_client_set_post_field(client, post_data, strlen(post_data));

    // 执行请求
    esp_err_t err = esp_http_client_perform(client);
    free(post_data);
    if (err != ESP_OK)
    {
        ESP_LOGE(TAG, "HTTP请求失败: %s", esp_err_to_name(err));
        esp_http_client_cleanup(client);
        free(response_ctx.buffer);
        return err;
    }

    int status_code = esp_http_client_get_status_code(client);

    if (status_code != 200)
    {
        ESP_LOGE(TAG, "创建任务失败，状态码: %d", status_code);
        esp_http_client_cleanup(client);
        free(response_ctx.buffer);
        return ESP_FAIL;
    }

    // 确保响应数据以null结尾
    response_ctx.buffer[response_ctx.total_read] = '\0';
    
    if (response_ctx.total_read > 0)
    {
        // 解析JSON获取task_id
        // 响应格式: {"log_id":"xxx","task_id":"xxx","task_status":"Created"}
        char* task_id_start = strstr(response_ctx.buffer, "\"task_id\":\"");
        if (task_id_start != nullptr)
        {
            task_id_start += strlen("\"task_id\":\"");
            char* task_id_end = strchr(task_id_start, '"');
            if (task_id_end != nullptr)
            {
                int id_len = task_id_end - task_id_start;
                if (id_len > 0 && id_len < (int)task_id_size)
                {
                    strncpy(task_id, task_id_start, id_len);
                    task_id[id_len] = '\0';
                    esp_http_client_cleanup(client);
                    free(response_ctx.buffer);
                    return ESP_OK;
                }
            }
        }

        // 检查是否有错误
        char* error_start = strstr(response_ctx.buffer, "\"error_code\"");
        if (error_start != nullptr)
        {
            ESP_LOGE(TAG, "API错误: %s", response_ctx.buffer);
            esp_http_client_cleanup(client);
            free(response_ctx.buffer);
            return ESP_FAIL;
        }
    }

    ESP_LOGE(TAG, "未找到task_id");
    esp_http_client_cleanup(client);
    free(response_ctx.buffer);
    return ESP_ERR_NOT_FOUND;
}

// 百度长文本合成API：查询任务状态
typedef enum {
    TASK_STATUS_PENDING = 0,
    TASK_STATUS_RUNNING = 1,
    TASK_STATUS_SUCCESS = 2,
    TASK_STATUS_FAIL = 3,
} TaskStatus;

typedef struct {
    TaskStatus status;
    char* audio_data;
    int audio_len;
    char error_msg[256];
} TtsQueryResult;

static esp_err_t s_query_tts_task(const char* task_id, TtsQueryResult* result)
{
    const char* token = CONFIG_BAIDU_TTS_ACCESS_TOKEN;
    if (token == nullptr || token[0] == '\0')
    {
        ESP_LOGE(TAG, "未配置百度 TTS Access Token");
        return ESP_ERR_INVALID_ARG;
    }

    // 初始化结果
    memset(result, 0, sizeof(TtsQueryResult));
    result->status = TASK_STATUS_PENDING;

    // 查询长文本合成任务结果（HTTPS）
    char url[512];
    snprintf(url, sizeof(url), "https://aip.baidubce.com/rpc/2.0/tts/v1/query?access_token=%s", token);

    // 构建JSON请求体
    char post_data[512];
    snprintf(post_data, sizeof(post_data), "{\"task_ids\":[\"%s\"]}", task_id);

    // 分配响应缓冲区（通过事件处理器收集数据）- JSON响应通常只有几百字节
    const int RESPONSE_BUFFER_SIZE = 65536;  // 64KB足够
    HttpResponseContext response_ctx = {
        .buffer = (char*)malloc(RESPONSE_BUFFER_SIZE),
        .buffer_size = RESPONSE_BUFFER_SIZE,
        .total_read = 0,
        .content_type = "",
        .content_type_found = false
    };
    if (response_ctx.buffer == nullptr)
    {
        ESP_LOGE(TAG, "响应缓冲区分配失败");
        return ESP_ERR_NO_MEM;
    }
    memset(response_ctx.buffer, 0, RESPONSE_BUFFER_SIZE);

    // HTTPS配置
    esp_http_client_config_t config = {};
    config.url = url;
    config.method = HTTP_METHOD_POST;
    config.timeout_ms = 5000;  // 5秒超时，加快响应
    config.buffer_size = 8192;
    config.buffer_size_tx = 8192;
    config.event_handler = http_event_handler;
    config.user_data = &response_ctx;

    esp_http_client_handle_t client = esp_http_client_init(&config);
    if (client == nullptr)
    {
        ESP_LOGE(TAG, "HTTP客户端初始化失败");
        free(response_ctx.buffer);
        return ESP_ERR_NO_MEM;
    }

    // 设置请求头
    esp_http_client_set_header(client, "Content-Type", "application/json");
    esp_http_client_set_header(client, "Accept", "application/json");

    // 设置POST数据
    esp_http_client_set_post_field(client, post_data, strlen(post_data));

    // 执行请求
    esp_err_t err = esp_http_client_perform(client);
    if (err != ESP_OK)
    {
        ESP_LOGE(TAG, "HTTP请求失败: %s", esp_err_to_name(err));
        esp_http_client_cleanup(client);
        free(response_ctx.buffer);
        return err;
    }

    int status_code = esp_http_client_get_status_code(client);

    if (status_code != 200)
    {
        ESP_LOGE(TAG, "查询任务失败，状态码: %d", status_code);
        esp_http_client_cleanup(client);
        free(response_ctx.buffer);
        return ESP_FAIL;
    }

    // 确保响应数据以null结尾
    response_ctx.buffer[response_ctx.total_read] = '\0';

    if (response_ctx.total_read <= 0)
    {
        ESP_LOGE(TAG, "读取响应失败");
        esp_http_client_cleanup(client);
        free(response_ctx.buffer);
        return ESP_FAIL;
    }

    // 解析JSON
    // 响应格式: {"tasks_info":[{"task_status":"Success","task_result":{"audio":"base64数据"}}]}
    char* status_start = strstr(response_ctx.buffer, "\"task_status\":\"");
    if (status_start == nullptr)
    {
        ESP_LOGE(TAG, "未找到task_status");
        esp_http_client_cleanup(client);
        free(response_ctx.buffer);
        return ESP_ERR_NOT_FOUND;
    }

    status_start += strlen("\"task_status\":\"");
    if (strncmp(status_start, "Running", 7) == 0)
    {
        result->status = TASK_STATUS_RUNNING;
    }
    else if (strncmp(status_start, "Success", 7) == 0 || strncmp(status_start, "success", 7) == 0)
    {
        result->status = TASK_STATUS_SUCCESS;

        // 提取speech_url
        char* url_start = strstr(response_ctx.buffer, "\"speech_url\":\"");
        if (url_start != nullptr)
        {
            url_start += strlen("\"speech_url\":\"");
            char* url_end = strstr(url_start, "\"");
            if (url_end != nullptr)
            {
                int url_len = url_end - url_start;
                if (url_len > 0 && url_len < 2048)
                {
                    char speech_url[2048];
                    strncpy(speech_url, url_start, url_len);
                    speech_url[url_len] = '\0';

                    // 分配音频缓冲区（4MB）- 使用PSRAM
                    char* audio_buffer = (char*)heap_caps_malloc(4194304, MALLOC_CAP_SPIRAM);
                    if (audio_buffer == nullptr)
                    {
                        ESP_LOGE(TAG, "音频缓冲区分配失败，尝试使用内部RAM");
                        // 降级到内部RAM
                        audio_buffer = (char*)malloc(4194304);
                        if (audio_buffer == nullptr)
                        {
                            ESP_LOGE(TAG, "内部RAM分配也失败");
                            esp_http_client_cleanup(client);
                            free(response_ctx.buffer);
                            return ESP_ERR_NO_MEM;
                        }
                    }

                    // 设置下载响应上下文
                    HttpResponseContext download_ctx = {
                        .buffer = audio_buffer,
                        .buffer_size = 4194304,
                        .total_read = 0,
                        .content_type = "",
                        .content_type_found = false
                    };

                    // 下载音频（使用事件处理器收集Chunked编码数据）
                    esp_http_client_config_t download_config = {};
                    download_config.url = speech_url;
                    download_config.timeout_ms = 30000;
                    download_config.buffer_size = 8192;
                    download_config.buffer_size_tx = 8192;
                    download_config.event_handler = http_event_handler;
                    download_config.user_data = &download_ctx;

                    esp_http_client_handle_t download_client = esp_http_client_init(&download_config);
                    if (download_client == nullptr)
                    {
                        ESP_LOGE(TAG, "下载客户端初始化失败");
                        free(audio_buffer);
                        esp_http_client_cleanup(client);
                        free(response_ctx.buffer);
                        return ESP_FAIL;
                    }

                    esp_err_t download_err = esp_http_client_perform(download_client);
                    if (download_err != ESP_OK)
                    {
                        ESP_LOGE(TAG, "音频下载失败: %s", esp_err_to_name(download_err));
                        esp_http_client_cleanup(download_client);
                        free(audio_buffer);
                        esp_http_client_cleanup(client);
                        free(response_ctx.buffer);
                        return download_err;
                    }

                    int download_status = esp_http_client_get_status_code(download_client);

                    if (download_status == 200 && download_ctx.total_read > 0)
                    {
                        // 重新分配精确大小的缓冲区
                        result->audio_data = (char*)malloc(download_ctx.total_read);
                        if (result->audio_data == nullptr)
                        {
                            ESP_LOGE(TAG, "音频数据缓冲区分配失败");
                            esp_http_client_cleanup(download_client);
                            free(audio_buffer);
                            esp_http_client_cleanup(client);
                            free(response_ctx.buffer);
                            return ESP_ERR_NO_MEM;
                        }
                        memcpy(result->audio_data, audio_buffer, download_ctx.total_read);
                        result->audio_len = download_ctx.total_read;
                    }
                    else
                    {
                        ESP_LOGE(TAG, "下载失败，状态码: %d, 读取字节: %d", download_status, download_ctx.total_read);
                        free(audio_buffer);
                        result->audio_data = nullptr;
                        result->audio_len = 0;
                    }

                    esp_http_client_cleanup(download_client);
                    free(audio_buffer);
                }
            }
        }
        else
        {
            ESP_LOGW(TAG, "未找到speech_url");
        }
    }
    else if (strncmp(status_start, "Fail", 4) == 0 || strncmp(status_start, "Failure", 7) == 0)
    {
        result->status = TASK_STATUS_FAIL;
        ESP_LOGE(TAG, "任务失败");

        // 提取错误信息
        char* msg_start = strstr(response_ctx.buffer, "\"err_msg\":\"");
        if (msg_start == nullptr)
        {
            msg_start = strstr(response_ctx.buffer, "\"error_msg\":\"");
        }
        if (msg_start != nullptr)
        {
            // 跳过引号
            while (*msg_start != '"' && *msg_start != '\0') msg_start++;
            if (*msg_start == '"') msg_start++;
            char* msg_end = strchr(msg_start, '"');
            if (msg_end != nullptr)
            {
                int msg_len = msg_end - msg_start;
                if (msg_len < 256 && msg_len > 0)
                {
                    strncpy(result->error_msg, msg_start, msg_len);
                    result->error_msg[msg_len] = '\0';
                    ESP_LOGE(TAG, "错误信息: %s", result->error_msg);
                }
            }
        }
    }
    else
    {
        ESP_LOGW(TAG, "未知任务状态: %.50s", status_start);
    }

    esp_http_client_cleanup(client);
    free(response_ctx.buffer);
    return ESP_OK;
}

esp_err_t m_speak_long_text_v2(const char* text, uint32_t timeout_ms)
{
    if (!s_initialized)
    {
        ESP_LOGE(TAG, "TTS 未初始化，请先调用 m_init()");
        return ESP_ERR_INVALID_STATE;
    }
    if (text == nullptr || text[0] == '\0')
    {
        return ESP_ERR_INVALID_ARG;
    }

    // 1. 创建合成任务
    char task_id[128] = {0};
    esp_err_t err = s_create_tts_task(text, task_id, sizeof(task_id));
    if (err != ESP_OK)
    {
        ESP_LOGE(TAG, "创建合成任务失败");
        return err;
    }

    // 2. 轮询查询任务状态
    uint32_t start_time = xTaskGetTickCount() * portTICK_PERIOD_MS;
    TtsQueryResult query_result;
    bool task_completed = false;

    while (!task_completed)
    {
        // 检查超时
        uint32_t elapsed = xTaskGetTickCount() * portTICK_PERIOD_MS - start_time;
        if (elapsed > timeout_ms)
        {
            ESP_LOGE(TAG, "查询超时(%ums)", timeout_ms);
            return ESP_ERR_TIMEOUT;
        }

        // 查询任务状态
        err = s_query_tts_task(task_id, &query_result);
        if (err != ESP_OK)
        {
            ESP_LOGE(TAG, "查询任务失败");
            return err;
        }

        switch (query_result.status)
        {
        case TASK_STATUS_RUNNING:
            vTaskDelay(pdMS_TO_TICKS(300));  // 等待300毫秒，加快轮询
            break;

        case TASK_STATUS_SUCCESS:
            task_completed = true;

            if (query_result.audio_data != nullptr && query_result.audio_len > 0)
            {
                // 播放音频
                std::lock_guard<std::mutex> lock(s_play_mutex);

                // 跳过静音前缀（前28字节）
                int skip_bytes = 28;
                if (query_result.audio_len > skip_bytes)
                {
                    int written = bsp::audio::m_write(query_result.audio_data + skip_bytes,
                                                    query_result.audio_len - skip_bytes,
                                                    30000);
                    if (written < 0)
                    {
                        ESP_LOGE(TAG, "I2S 播放失败");
                        free(query_result.audio_data);
                        return ESP_FAIL;
                    }
                    ESP_LOGI(TAG, "播报完成");
                }

                free(query_result.audio_data);
            }
            else
            {
                ESP_LOGE(TAG, "未获取到音频数据");
                return ESP_FAIL;
            }
            break;

        case TASK_STATUS_FAIL:
            ESP_LOGE(TAG, "任务失败: %s", query_result.error_msg);
            return ESP_FAIL;

        default:
            vTaskDelay(pdMS_TO_TICKS(1000));
            break;
        }
    }

    return ESP_OK;
}

void m_deinit()
{
    s_initialized = false;
}
} // namespace app_task::tts_broadcast