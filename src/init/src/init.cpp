// init.cpp
// 系统初始化入口。负责调用 BSP 层初始化并启动应用级任务。
// 本文件放在匿名命名空间内的 `SystemInitializer` 用于封装初始化流程，
// `app_main` 为 FreeRTOS 应用入口点。

#include "bsp_init.hpp"               // 板级支持包初始化接口
#include "display_task.hpp"          // 显示任务接口
#include "medicine_lookup_task.hpp"  // 药品查询任务接口
#include "tts_broadcast_task.hpp"    // TTS 语音播报接口
#include "medicine_cache.hpp"        // 药品缓存模块接口

#include "esp_err.h"                 // ESP 错误码定义
#include "esp_heap_caps.h"           // 堆/PSRAM 查询接口（可选）
#include "esp_log.h"                 // 日志接口
#include "freertos/FreeRTOS.h"      // FreeRTOS 基本类型
#include "freertos/task.h"          // FreeRTOS 任务相关 API

namespace
{

// 日志 TAG，用于区分日志来源
const char* TAG = "init";

// 封装系统初始化流程的类，避免向全局暴露实现细节
class SystemInitializer
{
    public:
        // 执行初始化操作：
        // 1) 调用 BSP 层初始化硬件与板级资源
        // 2) 启动应用任务（显示任务和药品查询任务）
        // 返回 ESP_OK 表示成功，否则返回具体错误码
        esp_err_t start()
        {
                // 1) 初始化板级支持包（GPIO、外设等）
                esp_err_t err = bsp_init::bsp_board_init();
                if (err != ESP_OK)
                {
                        // 初始化失败时记录错误并返回，避免继续执行后续步骤
                        ESP_LOGE(TAG, "BSP 初始化失败: %s", esp_err_to_name(err));
                        return err;
                }

                // 2) 初始化 TTS 语音播报模块（在启动应用任务之前）
                err = app_task::tts_broadcast::m_init();
                if (err != ESP_OK)
                {
                        ESP_LOGW(TAG, "TTS 初始化失败: %s（语音播报功能不可用）", esp_err_to_name(err));
                        // TTS 初始化失败不阻塞后续任务
                }

                // 2.5) 初始化药品缓存模块
                err = app_task::medicine_cache::m_init();
                if (err != ESP_OK)
                {
                        ESP_LOGW(TAG, "药品缓存初始化失败: %s（将使用网络查询）", esp_err_to_name(err));
                        // 缓存初始化失败不阻塞后续任务
                }

                // 3) 启动显示任务（UI 界面显示）
                err = app_task::display_task::m_start();
                if (err != ESP_OK)
                {
                        ESP_LOGE(TAG, "显示任务启动失败: %s", esp_err_to_name(err));
                        return err;
                }

                // 4) 启动药品查询任务（应用级任务），具体实现由对应模块负责
                err = app_task::medicine_lookup_task::m_start();
                if (err != ESP_OK)
                {
                        ESP_LOGE(TAG, "药品查询任务启动失败: %s", esp_err_to_name(err));
                        return err;
                }

                // 全部初始化步骤完成
                ESP_LOGI(TAG, "系统初始化完成");
                
                // 播报提示音：引导用户扫码
                app_task::tts_broadcast::m_speak("请扫码以查询药品信息。");
                
                return ESP_OK;
        }

    private:
        // 可选的 PSRAM 信息打印函数，当前被注释掉以节省启动开销。
        // 如需调试 PSRAM，可启用该函数以查看总容量与剩余可用量。
        // void log_psram_info() const
        // {
        //     const size_t total_psram = heap_caps_get_total_size(MALLOC_CAP_SPIRAM);
        //     const size_t free_psram = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);

        //     ESP_LOGI(TAG, "PSRAM 总容量: %zu 字节 (%.2f MB)", total_psram,
        //              static_cast<double>(total_psram) / (1024.0 * 1024.0));
        //     ESP_LOGI(TAG, "PSRAM 剩余可用: %zu 字节", free_psram);
        // }
};

} // namespace

extern "C" void app_main(void)
{
    static SystemInitializer initializer;
    const esp_err_t err = initializer.start();

    if (err != ESP_OK)
    {
        ESP_LOGE(TAG, "初始化失败");
    }

    vTaskDelete(nullptr);
}
