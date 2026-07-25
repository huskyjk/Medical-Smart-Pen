// medicine_lookup_task.cpp
// 药品查询任务模块：负责从扫码器读取条码，向后端服务器发起查询请求，解析并打印查询结果。
// 主要职责：
// - 与 `bsp_devices::g_barcode_scanner` 交互，读取条码数据
// - 构建查询 URL 并通过 HTTP GET 获取服务器响应
// - 解析 JSON 响应并将关键信息打印到日志
// - 将流程封装为 FreeRTOS 任务，由 `m_start()` 创建并启动
//
// 说明：文件内辅助函数均在匿名命名空间中定义为模块私有实现，导出入口为 `m_start()`。

#include "medicine_lookup_task.hpp"

#include <cctype>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "bsp_devices.hpp"
#include "button_init.hpp"
#include "cJSON.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "sdkconfig.h"
#include "tts_broadcast_task.hpp"
#include "medicine_cache.hpp"

#ifdef CONFIG_MBEDTLS_CERTIFICATE_BUNDLE
#include "esp_crt_bundle.h"
#endif

namespace app_task::medicine_lookup_task
{
namespace
{
// 日志 TAG，标记本模块的日志来源
const char* TAG = "medicine_lookup";

// 缓冲区与超时等配置常量：根据设备内存与网络性能设定
constexpr std::size_t k_barcode_buffer_size = 64;         // 条码缓冲区大小（包含终结符）
constexpr std::size_t k_url_buffer_size = 256;            // 查询 URL 缓冲区大小
constexpr std::size_t k_http_response_capacity = 262144;  // 最大 HTTP 响应体容量（256KB）
constexpr std::size_t k_http_chunk_size = 1024;           // HTTP 响应读取缓冲区大小（增大以提高读取效率）
constexpr int k_http_timeout_ms = 10000;                  // HTTP 请求超时时间（毫秒）- 缩短到10秒
constexpr int k_http_max_retries = 2;                      // HTTP 最大重试次数（减少重试次数）
constexpr TickType_t k_http_retry_delay_ticks = pdMS_TO_TICKS(1000);  // HTTP 重试延迟缩短到1秒
constexpr TickType_t k_scan_timeout_ticks = pdMS_TO_TICKS(5000);    // 扫码单次超时（优化：从10秒减到5秒）
constexpr TickType_t k_scan_retry_delay_ticks = pdMS_TO_TICKS(1000);// 扫码重试延迟
constexpr uint32_t k_task_stack_size = 8192;              // 任务栈大小（字节）
constexpr UBaseType_t k_task_priority = 5;                // 任务优先级
constexpr TickType_t k_network_wait_timeout_ticks = pdMS_TO_TICKS(10000);  // 网络等待超时（缩短到10秒）
constexpr TickType_t k_network_wait_interval_ticks = pdMS_TO_TICKS(200);   // 网络检查间隔（缩短到200毫秒）

// HTTP 查询响应封装
struct lookup_response
{
    int http_status = 0;     // HTTP 状态码
    std::string body;        // 响应体
};

// 检查网络是否连接（等待IP地址获取）
bool s_wait_for_network()
{
    TickType_t start_tick = xTaskGetTickCount();
    while ((xTaskGetTickCount() - start_tick) < k_network_wait_timeout_ticks)
    {
        esp_netif_ip_info_t ip_info = {};
        esp_netif_get_ip_info(esp_netif_get_handle_from_ifkey("WIFI_STA_DEF"), &ip_info);
        
        if (ip_info.ip.addr != 0)
        {
            ESP_LOGI(TAG, "网络已连接，IP: " IPSTR, IP2STR(&ip_info.ip));
            return true;
        }
        
        ESP_LOGW(TAG, "等待网络连接...");
        vTaskDelay(k_network_wait_interval_ticks);
    }
    
    ESP_LOGE(TAG, "网络连接超时");
    return false;
}

// 判断字符是否为需修剪的空白字符（回车、换行、制表、空格）
// 用于扫码结果的首尾空白剔除
bool s_is_trim_char(char ch)
{
    return ch == '\r' || ch == '\n' || ch == '\t' || ch == ' ';
}

// 原地修剪字符串两端的空白字符（会修改输入缓冲区）
// 处理步骤：计算有效区间 -> 将有效区间前移 -> 写入终结符
void s_trim_in_place(char* text)
{
    if (text == nullptr)
    {
        return;
    }

    std::size_t start = 0;
    std::size_t end = std::strlen(text);
    // 跳过左侧空白
    while (start < end && s_is_trim_char(text[start]))
    {
        ++start;
    }
    // 跳过右侧空白
    while (end > start && s_is_trim_char(text[end - 1]))
    {
        --end;
    }

    if (start > 0)
    {
        // 将有效内容前移到缓冲区开头
        std::memmove(text, text + start, end - start);
    }
    // 写入字符串终结符
    text[end - start] = '\0';
}

// 简单校验：条码必须为非空且仅包含数字字符
bool s_barcode_is_valid(const char* barcode)
{
    if (barcode == nullptr || barcode[0] == '\0')
    {
        return false;
    }

    for (const char* cursor = barcode; *cursor != '\0'; ++cursor)
    {
        if (!std::isdigit(static_cast<unsigned char>(*cursor)))
        {
            return false;
        }
    }
    return true;
}

// 根据极速数据 API 构建查询 URL
// 格式: https://api.jisuapi.com/medicine/detail?appkey=xxx&barcode=xxx
esp_err_t s_build_lookup_url(const char* appkey, const char* barcode, char* url,
                             std::size_t url_size)
{
    if (appkey == nullptr || appkey[0] == '\0' || barcode == nullptr || url == nullptr || url_size == 0)
    {
        return ESP_ERR_INVALID_ARG;
    }

    const int written = std::snprintf(url, url_size, "https://api.jisuapi.com/medicine/detail?appkey=%s&barcode=%s",
                                      appkey, barcode);
    if (written < 0 || static_cast<std::size_t>(written) >= url_size)
    {
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

// 调用底层扫码器读取一次条码，成功时将条码写入缓冲区并修剪空白
// 返回值说明：ESP_OK 成功；ESP_ERR_TIMEOUT 超时；ESP_ERR_INVALID_RESPONSE 读到空字符串；ESP_ERR_INVALID_ARG 参数错误
esp_err_t s_scan_barcode(char* barcode, std::size_t barcode_size)
{
    if (barcode == nullptr || barcode_size == 0)
    {
        return ESP_ERR_INVALID_ARG;
    }

    barcode[0] = '\0';
    std::size_t bytes_read = 0;
    esp_err_t err = bsp_devices::g_barcode_scanner.m_scan_once(barcode, barcode_size,
                                                               &bytes_read,
                                                               k_scan_timeout_ticks);
    if (err != ESP_OK)
    {
        return err;
    }

    // 去除首尾空白
    s_trim_in_place(barcode);
    if (barcode[0] == '\0' || bytes_read == 0)
    {
        // 虽然底层返回 OK，但内容为空，视为无效响应
        return ESP_ERR_INVALID_RESPONSE;
    }

    return ESP_OK;
}

// 执行简单的 HTTP GET 请求并将响应写入 lookup_response
// 注意：该实现会把响应全部缓冲到内存中，响应体过大时会返回错误以避免内存耗尽
esp_err_t s_http_get(const char* url, lookup_response* response)
{
    if (url == nullptr || response == nullptr)
    {
        return ESP_ERR_INVALID_ARG;
    }

    response->http_status = 0;
    response->body.clear();
    response->body.reserve(k_http_response_capacity);

    esp_http_client_config_t config = {};
    config.url = url;
    config.method = HTTP_METHOD_GET;
    config.timeout_ms = k_http_timeout_ms;
    config.buffer_size = k_http_chunk_size * 4;
    config.buffer_size_tx = 4096;
    config.user_agent = "Mozilla/4.0 (compatible; MSIE 8.0; Windows NT 6.0; Trident/4.0; SLCC1; .NET CLR 2.0.50727; .NET CLR 3.0.04506; customie8)";
    config.disable_auto_redirect = false;
    config.skip_cert_common_name_check = true;
    config.crt_bundle_attach = esp_crt_bundle_attach;
    
    // 初始化 HTTP 客户端
    esp_http_client_handle_t client = esp_http_client_init(&config);
    if (client == nullptr)
    {
        ESP_LOGE(TAG, "HTTP 客户端初始化失败");
        return ESP_ERR_NO_MEM;
    }

    // 添加认证 header（如果配置了 token）
    #ifdef CONFIG_PEN_AUTH_TOKEN
    esp_http_client_set_header(client, "Authorization", "Bearer " CONFIG_PEN_AUTH_TOKEN);
    #endif
    
    // 打开连接并发送请求
    esp_err_t err = esp_http_client_open(client, 0);
    if (err != ESP_OK)
    {
        ESP_LOGE(TAG, "HTTP 连接失败: %s", esp_err_to_name(err));
        esp_http_client_cleanup(client);
        return err;
    }
    
    // 读取并忽略响应头（检查是否成功）
    const int64_t content_length = esp_http_client_fetch_headers(client);
    if (content_length < 0)
    {
        ESP_LOGE(TAG, "HTTP 响应头读取失败");
        esp_http_client_close(client);
        esp_http_client_cleanup(client);
        return ESP_FAIL;
    }
    
    // 保存 HTTP 状态码
    response->http_status = esp_http_client_get_status_code(client);
    
    // 逐块读取响应体
    char chunk[k_http_chunk_size] = {};
    while (true)
    {
        const int read_len = esp_http_client_read(client, chunk, sizeof(chunk));
        if (read_len < 0)
        {
            ESP_LOGE(TAG, "HTTP 响应体读取失败");
            esp_http_client_close(client);
            esp_http_client_cleanup(client);
            return ESP_FAIL;
        }
        if (read_len == 0)
        {
             // 读取完毕
            break;
        }
        // 检查总长度是否超过预设容量
        if (response->body.size() + static_cast<std::size_t>(read_len) > k_http_response_capacity)
        {
            ESP_LOGE(TAG, "HTTP 响应超过 %u 字节，无法完整解析",
                     static_cast<unsigned int>(k_http_response_capacity));
            esp_http_client_close(client);
            esp_http_client_cleanup(client);
            return ESP_ERR_NO_MEM;
        }
        response->body.append(chunk, static_cast<std::size_t>(read_len));
    }

    // 关闭并清理客户端
    esp_http_client_close(client);
    esp_http_client_cleanup(client);
    return ESP_OK;
}

// 从 cJSON 对象中安全读取字符串字段，若不存在则返回空字符串
const char* s_json_string(const cJSON* object, const char* key)
{
    if (object == nullptr || key == nullptr)
    {
        return "";
    }

    const cJSON* value = cJSON_GetObjectItemCaseSensitive(object, key);
    return cJSON_IsString(value) && value->valuestring != nullptr ? value->valuestring : "";
}

// UTF-8 安全截断：在指定位置往前找到完整的 UTF-8 字符边界
static std::string s_utf8_truncate(const std::string& str, size_t max_len)
{
    if (str.length() <= max_len) return str;
    
    size_t truncate_pos = max_len;
    // 往前查找完整的 UTF-8 字符（最多回退3字节）
    for (int i = 0; i < 3 && truncate_pos > 0; i++) {
        unsigned char c = static_cast<unsigned char>(str[truncate_pos - 1]);
        // 如果是 UTF-8 继续字节（10xxxxxx），继续往前找
        if ((c & 0xC0) == 0x80) {
            truncate_pos--;
        } else {
            break;
        }
    }
    return str.substr(0, truncate_pos);
}

// 从响应中提取药品关键信息并构建播报文本
// 适配极速数据 API 返回格式
std::string s_extract_medicine_info(const char* content)
{
    std::string result;
    if (content == nullptr) return result;

    const size_t k_max_result_length = 2500;  // 增大限制，支持更长的播报文本

    bool is_json = (strstr(content, "\"status\"") != nullptr ||
                    strstr(content, "\"result\"") != nullptr ||
                    strstr(content, "\"name\"") != nullptr);

    if (is_json) {
        cJSON* root = cJSON_Parse(content);
        if (root != nullptr) {
            const cJSON* status = cJSON_GetObjectItemCaseSensitive(root, "status");
            if (cJSON_IsNumber(status) && status->valueint == 0) {
                const cJSON* result_obj = cJSON_GetObjectItemCaseSensitive(root, "result");
                if (cJSON_IsObject(result_obj)) {
                    // 1. 药品名称
                    const char* name = s_json_string(result_obj, "name");
                    if (name[0] != '\0' && result.length() < k_max_result_length) {
                        result += std::string("药品名称：") + name + "。";
                    }
                    
                    // 2. 规格
                    const char* spec = s_json_string(result_obj, "spec");
                    if (spec[0] != '\0' && result.length() < k_max_result_length) {
                        result += std::string("，规格：") + spec + "。";
                    }
                    
                    // 3. 从 desc 中提取功效、用法、注意事项
                    const char* desc = s_json_string(result_obj, "desc");
                    if (desc[0] != '\0') {
                        std::string desc_str(desc);
                        
                        // 3.1 功效（功能主治/适应症）
                        size_t func_start = desc_str.find("【功能主治");
                        if (func_start == std::string::npos) func_start = desc_str.find("【适应症");
                        if (func_start != std::string::npos) {
                            func_start = desc_str.find("】", func_start);
                            if (func_start != std::string::npos && func_start + 1 < desc_str.length()) {
                                func_start++;
                                size_t func_end = desc_str.find("【", func_start);
                                if (func_end == std::string::npos) func_end = desc_str.find("\n", func_start);
                                if (func_end != std::string::npos) {
                                    std::string func = desc_str.substr(func_start, func_end - func_start);
                                    // 去除首尾空格
                                    size_t last = func.find_last_not_of(" \t\n\r");
                                    if (last != std::string::npos) func.erase(last + 1);
                                    size_t first = func.find_first_not_of(" \t\n\r");
                                    if (first != std::string::npos) func.erase(0, first);
                                    if (!func.empty() && result.length() < k_max_result_length) {
                                        result += std::string("功效：") + func + "。";
                                    }
                                }
                            }
                        }
                        
                        // 3.2 用法（用法用量）
                        size_t usage_start = desc_str.find("【用法用量");
                        if (usage_start != std::string::npos) {
                            usage_start = desc_str.find("】", usage_start);
                            if (usage_start != std::string::npos && usage_start + 1 < desc_str.length()) {
                                usage_start++;
                                size_t usage_end = desc_str.find("【", usage_start);
                                if (usage_end == std::string::npos) usage_end = desc_str.find("\n", usage_start);
                                if (usage_end != std::string::npos) {
                                    std::string usage = desc_str.substr(usage_start, usage_end - usage_start);
                                    // 去除首尾空格
                                    size_t last = usage.find_last_not_of(" \t\n\r");
                                    if (last != std::string::npos) usage.erase(last + 1);
                                    size_t first = usage.find_first_not_of(" \t\n\r");
                                    if (first != std::string::npos) usage.erase(0, first);
                                    if (!usage.empty() && result.length() < k_max_result_length) {
                                        result += std::string("用法：") + usage + "。";
                                    }
                                }
                            }
                        }
                        
                        // 3.3 注意事项
                        size_t notice_start = desc_str.find("【注意事项");
                        if (notice_start != std::string::npos) {
                            notice_start = desc_str.find("】", notice_start);
                            if (notice_start != std::string::npos && notice_start + 1 < desc_str.length()) {
                                notice_start++;
                                size_t notice_end = desc_str.find("【", notice_start);
                                if (notice_end == std::string::npos) notice_end = desc_str.find("\n\n", notice_start);
                                if (notice_end == std::string::npos) notice_end = desc_str.length();
                                std::string notice = desc_str.substr(notice_start, notice_end - notice_start);
                                // 去除首尾空格
                                size_t last = notice.find_last_not_of(" \t\n\r");
                                if (last != std::string::npos) notice.erase(last + 1);
                                size_t first = notice.find_first_not_of(" \t\n\r");
                                if (first != std::string::npos) notice.erase(0, first);
                                if (!notice.empty() && result.length() < k_max_result_length) {
                                    result += std::string("注意事项：") + notice + "。";
                                }
                            }
                        }
                    }
                }
            }
            cJSON_Delete(root);
        }
    }

    if (result.empty()) {
        ESP_LOGW(TAG, "无法提取药品关键信息");
    }

    // 使用 UTF-8 安全截断，避免在多字节字符中间截断
    if (result.length() > k_max_result_length) {
        result = s_utf8_truncate(result, k_max_result_length);
    }

    return result;
}

// 将 lookup_response 中的 JSON 响应解析并以日志形式打印有用字段
// 适配极速数据 API 返回格式：status=0 表示成功，result 对象包含药品信息
void s_print_lookup_result(const lookup_response& response)
{
    if (response.http_status != 200)
    {
        // 非 200 直接记录错误与原始响应体
        ESP_LOGE(TAG, "服务器错误: HTTP %d, 响应: %s", response.http_status, response.body.c_str());
        return;
    }

    cJSON* root = cJSON_Parse(response.body.c_str());
    if (root == nullptr)
    {
        // JSON 解析失败，打印原始响应用于排查
        ESP_LOGE(TAG, "JSON 解析失败，响应体: %s", response.body.c_str());
        return;
    }

    const cJSON* status = cJSON_GetObjectItemCaseSensitive(root, "status");
    if (!cJSON_IsNumber(status) || status->valueint != 0)
    {
        // 服务器返回状态非0表示查询失败，打印 msg 字段
        ESP_LOGE(TAG, "查询失败: %s", s_json_string(root, "msg"));
        cJSON_Delete(root);
        return;
    }

    const cJSON* result = cJSON_GetObjectItemCaseSensitive(root, "result");
    if (!cJSON_IsObject(result))
    {
        // result 字段缺失或不是对象
        ESP_LOGE(TAG, "响应缺少 result 对象");
        cJSON_Delete(root);
        return;
    }

    ESP_LOGI(TAG, "查询成功");
    cJSON_Delete(root);
}

void s_speak_text(const std::string& text)
{
    const size_t max_segment_len = 120;
    size_t pos = 0;
    size_t text_len = text.length();
    std::vector<std::string> sentences;
    
    while (pos < text_len)
    {
        size_t sentence_start = pos;
        size_t sentence_end = pos;
        
        while (sentence_end < text_len)
        {
            bool is_punctuation = false;
            size_t char_len = 1;
            
            unsigned char c = static_cast<unsigned char>(text[sentence_end]);
            
            if (c < 0x80)
            {
                if (c == ',' || c == ';' || c == '!' || c == '?' || c == ':')
                {
                    is_punctuation = true;
                    char_len = 1;
                }
                else if (c == '.')
                {
                    bool is_decimal_point = false;
                    if (sentence_end > 0 && sentence_end + 1 < text_len)
                    {
                        unsigned char prev_c = static_cast<unsigned char>(text[sentence_end - 1]);
                        unsigned char next_c = static_cast<unsigned char>(text[sentence_end + 1]);
                        if (isdigit(prev_c) && isdigit(next_c))
                        {
                            is_decimal_point = true;
                        }
                    }
                    if (!is_decimal_point)
                    {
                        is_punctuation = true;
                        char_len = 1;
                    }
                }
            }
            else if ((c & 0xE0) == 0xC0)
            {
                char_len = 2;
            }
            else if ((c & 0xF0) == 0xE0)
            {
                char_len = 3;
                if (sentence_end + 2 < text_len)
                {
                    unsigned char c2 = static_cast<unsigned char>(text[sentence_end + 1]);
                    unsigned char c3 = static_cast<unsigned char>(text[sentence_end + 2]);
                    if (c == 0xE3 && c2 == 0x80)
                    {
                        if (c3 == 0x82 || c3 == 0x8C || c3 == 0x9F || c3 == 0x9B || c3 == 0x8A || c3 == 0x81)
                        {
                            is_punctuation = true;
                        }
                    }
                }
            }
            else if ((c & 0xF8) == 0xF0)
            {
                char_len = 4;
            }
            
            sentence_end += char_len;
            
            if (is_punctuation)
            {
                break;
            }
        }
        
        if (sentence_end > text_len)
        {
            sentence_end = text_len;
        }
        
        std::string sentence = text.substr(sentence_start, sentence_end - sentence_start);
        size_t first = sentence.find_first_not_of(" \t\n\r");
        size_t last = sentence.find_last_not_of(" \t\n\r");
        if (first != std::string::npos && last != std::string::npos)
        {
            sentence = sentence.substr(first, last - first + 1);
        }
        
        if (!sentence.empty())
        {
            sentences.push_back(sentence);
        }
        
        pos = sentence_end;
    }
    
    std::vector<std::string> segments;
    std::string current_segment;
    
    for (const std::string& sentence : sentences)
    {
        if (current_segment.empty())
        {
            current_segment = sentence;
        }
        else
        {
            size_t combined_len = current_segment.length() + sentence.length();
            if (combined_len <= max_segment_len)
            {
                current_segment += sentence;
            }
            else
            {
                segments.push_back(current_segment);
                current_segment = sentence;
            }
        }
    }
    
    if (!current_segment.empty())
    {
        segments.push_back(current_segment);
    }
    
    if (segments.size() == 1)
    {
        app_task::tts_broadcast::m_speak(segments[0].c_str());
    }
    else
    {
        app_task::tts_broadcast::m_speak_pipeline(segments);
    }
    
    app_task::tts_broadcast::m_speak("播报完成，请继续扫码。");
}

// 任务主函数：
// - 初始化延迟后读取配置的 appkey
// - 验证 appkey 是否配置
// - 进入循环：等待扫码 -> 校验条码 -> 构建查询 URL -> 发起 HTTP GET -> 解析并打印
void s_task_main(void* arg)
{
    (void)arg;
    
    // 启动后短延时，确保系统其他模块就绪
    vTaskDelay(pdMS_TO_TICKS(1000));
    const char* appkey = CONFIG_JISU_API_APPKEY;

    ESP_LOGI(TAG, "药品查询任务启动（使用极速数据 API）");
    if (appkey == nullptr || appkey[0] == '\0')
    {
        ESP_LOGE(TAG, "未配置极速数据 API 的 appkey，请在 Kconfig 中设置 CONFIG_JISU_API_APPKEY");
        vTaskDelete(nullptr);
        return;
    }
    ESP_LOGI(TAG, "等待按下按钮开始扫码");

    char barcode[k_barcode_buffer_size] = {};
    char url[k_url_buffer_size] = {};

    while (true)
    {
        // 等待按钮按下
        bsp_init::button_init::m_wait_for_press();
        ESP_LOGI(TAG, "按钮按下，开始扫码");
        
        // 读取一次条码（阻塞到超时或读取到数据）
        esp_err_t err = s_scan_barcode(barcode, sizeof(barcode));
        if (err == ESP_ERR_TIMEOUT)
        {
            // 超时只是警告，继续等待下一次扫描
            ESP_LOGW(TAG, "扫码超时，继续等待");
            continue;
        }
        if (err == ESP_ERR_NO_MEM)
        {
            // 扫描结果过长（底层写入超出缓冲区）
            ESP_LOGW(TAG, "扫码结果超过 %u 字节，已忽略",
                     static_cast<unsigned int>(sizeof(barcode) - 1));
            vTaskDelay(k_scan_retry_delay_ticks);
            continue;
        }
        if (err != ESP_OK)
        {
            // 其它错误记录后延迟重试
            ESP_LOGE(TAG, "扫码失败: %s", esp_err_to_name(err));
            vTaskDelay(k_scan_retry_delay_ticks);
            continue;
        }
        // 基本校验：仅处理纯数字条码
        if (!s_barcode_is_valid(barcode))
        {
            ESP_LOGW(TAG, "扫码结果不是纯数字条码，已忽略: %s", barcode);
            vTaskDelay(k_scan_retry_delay_ticks);
            continue;
        }
        // 扫码成功
        ESP_LOGI(TAG, "扫码成功: %s", barcode);
        
        // 先检查本地缓存
        std::string cached_name;
        std::string cached_content;
        if (app_task::medicine_cache::m_check_cache(barcode, cached_name, cached_content))
        {
            ESP_LOGI(TAG, "使用本地缓存数据");
            s_speak_text(cached_content);
            vTaskDelay(k_scan_retry_delay_ticks);
            continue;
        }
        
        err = s_build_lookup_url(appkey, barcode, url, sizeof(url));
        if (err != ESP_OK)
        {
            ESP_LOGE(TAG, "URL 构建失败");
            continue;
        }

        // 检查网络连接状态（断电后可能需要重新连接）
        if (!s_wait_for_network())
        {
            ESP_LOGE(TAG, "网络未连接，请检查WiFi");
            continue;
        }

        lookup_response response;
        
        // HTTP 请求带重试机制
        int retry_count = 0;
        esp_err_t http_err = ESP_FAIL;
        while (retry_count < k_http_max_retries)
        {
            http_err = s_http_get(url, &response);
            if (http_err == ESP_OK)
            {
                break;
            }
            
            retry_count++;
            ESP_LOGW(TAG, "HTTP 失败 (%d/%d): %s", retry_count, k_http_max_retries, esp_err_to_name(http_err));
            vTaskDelay(k_http_retry_delay_ticks);
        }
        
        if (http_err != ESP_OK)
        {
            ESP_LOGE(TAG, "查询失败，请检查服务器连接");
            // TTS 提示：连接失败
            app_task::tts_broadcast::m_speak("查询失败，请检查服务器连接。");
            continue;
        }
        // 解析并打印查询结果
        s_print_lookup_result(response);
        
        // 提取播报内容
        std::string medicine_content = s_extract_medicine_info(response.body.c_str());
        
        if (medicine_content.empty())
        {
            ESP_LOGW(TAG, "未能提取到药品关键信息");
            app_task::tts_broadcast::m_speak("未获取到药品详细信息。");
            vTaskDelay(k_scan_retry_delay_ticks);
            continue;
        }
        
        // 语音播报药品信息（分段播报）
        s_speak_text(medicine_content);
        
        // 添加到本地缓存（提取药品名称）
        std::string medicine_name = "未知药品";
        cJSON* root = cJSON_Parse(response.body.c_str());
        if (root != nullptr)
        {
            const cJSON* status = cJSON_GetObjectItemCaseSensitive(root, "status");
            if (cJSON_IsNumber(status) && status->valueint == 0)
            {
                const cJSON* result_obj = cJSON_GetObjectItemCaseSensitive(root, "result");
                if (cJSON_IsObject(result_obj))
                {
                    const char* name = s_json_string(result_obj, "name");
                    if (name[0] != '\0')
                    {
                        medicine_name = name;
                    }
                }
            }
            cJSON_Delete(root);
        }
        
        app_task::medicine_cache::m_add_to_cache(barcode, medicine_name, medicine_content);
        
        // 查询完成后等待短暂延迟再继续下一次扫描
        vTaskDelay(k_scan_retry_delay_ticks);
    }
}

} // namespace

// 对外接口：创建并启动药品查询任务
// 返回：ESP_OK 表示成功创建任务；ESP_ERR_NO_MEM 表示创建失败
esp_err_t m_start()
{
    BaseType_t task_created = xTaskCreate(s_task_main, "medicine_lookup",
                                          k_task_stack_size, nullptr,
                                          k_task_priority, nullptr);
    if (task_created != pdPASS)
    {
        ESP_LOGE(TAG, "创建药品查询任务失败");
        return ESP_ERR_NO_MEM;
    }

    return ESP_OK;
}

} // namespace app_task::medicine_lookup_task
