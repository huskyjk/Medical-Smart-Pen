#include "display_task.hpp"

#include "bsp_devices.hpp"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

namespace app_task::display_task
{
namespace
{

const char* TAG = "display_task";

// 颜色定义 (RGB565)
constexpr uint16_t k_color_black = 0x0000;
constexpr uint16_t k_color_white = 0xFFFF;
constexpr uint16_t k_color_red = 0xF800;
constexpr uint16_t k_color_green = 0x07E0;
constexpr uint16_t k_color_blue = 0x001F;
constexpr uint16_t k_color_yellow = 0xFFE0;
constexpr uint16_t k_color_cyan = 0x07FF;
constexpr uint16_t k_color_orange = 0xFC00;

// 预定义颜色数组
constexpr uint16_t k_colors[] = {
    k_color_red, k_color_green, k_color_blue, k_color_yellow, k_color_cyan, k_color_orange
};

// 任务配置
constexpr uint32_t k_task_stack_size = 4096;
constexpr UBaseType_t k_task_priority = 3;

// 绘制药品图标（简化版药瓶形状）
void s_draw_medicine_icon(uint16_t x, uint16_t y, uint16_t color)
{
    // 药瓶主体
    bsp_devices::g_screen_display.m_draw_rect(x + 5, y + 10, 30, 40, color);
    // 药瓶瓶口
    bsp_devices::g_screen_display.m_draw_rect(x + 12, y + 2, 16, 10, color);
    // 药瓶标签
    bsp_devices::g_screen_display.m_fill_rect(x + 8, y + 20, 24, 20, k_color_white);
}

// 绘制状态指示器
void s_draw_status_indicator(uint16_t x, uint16_t y, bool active)
{
    const uint16_t color = active ? k_color_green : k_color_red;
    bsp_devices::g_screen_display.m_fill_rect(x, y, 8, 8, color);
}

// 绘制进度条
void s_draw_progress_bar(uint16_t x, uint16_t y, uint16_t width, uint16_t progress_percent)
{
    bsp_devices::g_screen_display.m_draw_rect(x, y, width, 10, k_color_white);
    const uint16_t fill_width = (width - 2) * progress_percent / 100;
    if (fill_width > 0)
    {
        bsp_devices::g_screen_display.m_fill_rect(x + 1, y + 1, fill_width, 8, k_color_green);
    }
}

// 显示药品信息
void s_display_medicine_info(const char* name, const char* dosage, const char* notes)
{
    bsp_devices::g_screen_display.m_clear(k_color_black);
    
    // 顶部标题栏
    bsp_devices::g_screen_display.m_fill_rect(0, 0, 240, 30, k_color_blue);
    bsp_devices::g_screen_display.m_draw_string(20, 8, "药品信息", k_color_white, k_color_blue);
    
    // 药品图标
    s_draw_medicine_icon(20, 50, k_color_cyan);
    
    // 药品名称
    bsp_devices::g_screen_display.m_draw_string(60, 50, "名称:", k_color_yellow, k_color_black);
    bsp_devices::g_screen_display.m_draw_string(60, 65, name, k_color_white, k_color_black);
    
    // 用法用量
    bsp_devices::g_screen_display.m_draw_string(60, 85, "用法:", k_color_yellow, k_color_black);
    bsp_devices::g_screen_display.m_draw_string(60, 100, dosage, k_color_white, k_color_black);
    
    // 注意事项
    bsp_devices::g_screen_display.m_fill_rect(10, 130, 220, 60, 0x1111);
    bsp_devices::g_screen_display.m_draw_string(15, 135, "注意事项:", k_color_orange, 0x1111);
    bsp_devices::g_screen_display.m_draw_string(15, 150, notes, k_color_white, 0x1111);
    
    // 底部状态栏
    bsp_devices::g_screen_display.m_fill_rect(0, 220, 240, 20, 0x3333);
    bsp_devices::g_screen_display.m_draw_string(10, 224, "按按钮扫描药品", k_color_white, 0x3333);
}

// 显示主界面
void s_display_main_screen()
{
    bsp_devices::g_screen_display.m_clear(k_color_black);
    
    // 顶部标题栏
    bsp_devices::g_screen_display.m_fill_rect(0, 0, 240, 40, k_color_blue);     
    bsp_devices::g_screen_display.m_draw_string(30, 10, "药品点读笔", k_color_white, k_color_blue);
    
    // 药品图标（中心）
    s_draw_medicine_icon(105, 60, k_color_cyan);
    
    // 扫描提示
    bsp_devices::g_screen_display.m_draw_string(20, 130, "按按钮开始扫描", k_color_yellow, k_color_black);
    bsp_devices::g_screen_display.m_draw_string(40, 150, "药品条形码", k_color_white, k_color_black);
    
    // 底部功能栏
    bsp_devices::g_screen_display.m_fill_rect(0, 200, 240, 40, 0x2222);
    
    // 功能图标和文字
    bsp_devices::g_screen_display.m_draw_string(20, 210, "[扫描]", k_color_green, 0x2222);
    bsp_devices::g_screen_display.m_draw_string(100, 210, "[GPS]", k_color_orange, 0x2222);
    bsp_devices::g_screen_display.m_draw_string(180, 210, "[设置]", k_color_cyan, 0x2222);
}

// 显示扫描中状态
void s_display_scanning()
{
    bsp_devices::g_screen_display.m_clear(k_color_black);
    
    // 扫描动画框
    bsp_devices::g_screen_display.m_draw_rect(40, 60, 160, 120, k_color_green);
    bsp_devices::g_screen_display.m_draw_rect(45, 65, 150, 110, k_color_green);
    
    // 扫描线动画提示
    bsp_devices::g_screen_display.m_draw_hline(50, 120, 140, k_color_red);
    
    // 提示文字
    bsp_devices::g_screen_display.m_draw_string(50, 200, "正在扫描...", k_color_yellow, k_color_black); 
}

// 显示查询结果
void s_display_lookup_result(const char* barcode, bool success)
{
    bsp_devices::g_screen_display.m_clear(k_color_black);
    
    // 顶部标题
    bsp_devices::g_screen_display.m_fill_rect(0, 0, 240, 30, success ? k_color_green : k_color_red);
    bsp_devices::g_screen_display.m_draw_string(40, 8, success ? "查询成功" : "查询失败", k_color_white, 
                                                  success ? k_color_green : k_color_red);
    
    // 条码显示
    bsp_devices::g_screen_display.m_draw_string(20, 50, "条码:", k_color_yellow, k_color_black);
    bsp_devices::g_screen_display.m_draw_string(70, 50, barcode, k_color_white, k_color_black);
    
    // 状态指示
    bsp_devices::g_screen_display.m_draw_string(20, 100, "状态:", k_color_yellow, k_color_black);
    s_draw_status_indicator(70, 100, success);
    
    // 药品信息区域
    bsp_devices::g_screen_display.m_fill_rect(10, 130, 220, 70, 0x1111);
    if (success)
    {
        bsp_devices::g_screen_display.m_draw_string(20, 140, "药品名称: 阿莫西林", k_color_white, 0x1111);
        bsp_devices::g_screen_display.m_draw_string(20, 160, "生产企业: XXX制药", k_color_white, 0x1111);
        bsp_devices::g_screen_display.m_draw_string(20, 180, "规格: 0.5g*24片", k_color_white, 0x1111);
    }
    else
        {
        bsp_devices::g_screen_display.m_draw_string(20, 150, "未找到该药品信息", k_color_red, 0x1111);
        bsp_devices::g_screen_display.m_draw_string(20, 170, "请检查条码是否正确", k_color_white, 0x1111);
    }
    
    // 返回提示
    bsp_devices::g_screen_display.m_draw_string(20, 220, "按按钮返回主界面", k_color_cyan, k_color_black);
}

// 显示GPS状态
void s_display_gps_info(float lat, float lon)
{
    bsp_devices::g_screen_display.m_clear(k_color_black);
    
    // 顶部标题
    bsp_devices::g_screen_display.m_fill_rect(0, 0, 240, 30, k_color_orange);
    bsp_devices::g_screen_display.m_draw_string(50, 8, "GPS 定位", k_color_white, k_color_orange);
    
    // 坐标信息
    bsp_devices::g_screen_display.m_draw_string(20, 50, "纬度:", k_color_yellow, k_color_black);
    char lat_str[20];
    snprintf(lat_str, sizeof(lat_str), "%.6f", lat);
    bsp_devices::g_screen_display.m_draw_string(70, 50, lat_str, k_color_white, k_color_black);
    
    bsp_devices::g_screen_display.m_draw_string(20, 80, "经度:", k_color_yellow, k_color_black);
    char lon_str[20];
    snprintf(lon_str, sizeof(lon_str), "%.6f", lon);
    bsp_devices::g_screen_display.m_draw_string(70, 80, lon_str, k_color_white, k_color_black);
    
    // 位置状态指示
    bsp_devices::g_screen_display.m_draw_string(20, 120, "定位状态:", k_color_yellow, k_color_black);
    s_draw_status_indicator(100, 120, true);
    
    // 地图提示
    bsp_devices::g_screen_display.m_fill_rect(20, 150, 200, 50, 0x1111);
    bsp_devices::g_screen_display.m_draw_string(30, 160, "当前位置已记录", k_color_green, 0x1111);
    bsp_devices::g_screen_display.m_draw_string(30, 180, "可上传至服务器", k_color_white, 0x1111);
    
    // 返回提示
    bsp_devices::g_screen_display.m_draw_string(20, 220, "按按钮返回", k_color_cyan, k_color_black);
}

// 显示欢迎/启动界面
void s_display_welcome()
{
    bsp_devices::g_screen_display.m_clear(k_color_black);
    
    // Logo 区域
    bsp_devices::g_screen_display.m_fill_rect(60, 30, 120, 80, k_color_blue);
    s_draw_medicine_icon(90, 45, k_color_white);
    
    // 文字
    bsp_devices::g_screen_display.m_draw_string(40, 130, "药品点读笔", k_color_cyan, k_color_black);
    bsp_devices::g_screen_display.m_draw_string(55, 155, "智能药品识别", k_color_white, k_color_black);
    
    // 进度条
    s_draw_progress_bar(30, 190, 180, 0);
    
    // 加载提示
    bsp_devices::g_screen_display.m_draw_string(60, 210, "系统加载中...", k_color_yellow, k_color_black);
    
    // 模拟加载进度
    for (int i = 0; i <= 100; i += 10)
    {
        s_draw_progress_bar(30, 190, 180, i);
        vTaskDelay(pdMS_TO_TICKS(50));
    }
}

// 演示模式：展示各种UI元素
void s_demo_mode()
{
    // 演示颜色
    bsp_devices::g_screen_display.m_clear(k_color_black);
    bsp_devices::g_screen_display.m_draw_string(30, 10, "颜色演示", k_color_white, k_color_black);
    
    for (int i = 0; i < 6; ++i)
    {
        bsp_devices::g_screen_display.m_fill_rect(10 + i * 38, 40, 35, 80, k_colors[i]);
    }
    
    bsp_devices::g_screen_display.m_draw_string(10, 140, "绘图函数演示", k_color_white, k_color_black);
    
    // 画点
    for (int i = 0; i < 50; ++i)
    {
        bsp_devices::g_screen_display.m_draw_pixel(10 + i * 4, 170, k_color_red);
    }
    
    // 画线
    bsp_devices::g_screen_display.m_draw_hline(10, 185, 200, k_color_green);    
    bsp_devices::g_screen_display.m_draw_vline(120, 185, 30, k_color_blue);
    
    // 画矩形
    bsp_devices::g_screen_display.m_draw_rect(10, 200, 100, 30, k_color_yellow);
    bsp_devices::g_screen_display.m_fill_rect(130, 200, 100, 30, k_color_cyan);
    
    vTaskDelay(pdMS_TO_TICKS(3000));
}

void s_task_main(void* arg)
{
    (void)arg;
    
    ESP_LOGI(TAG, "显示任务启动");
    
    // 启动界面
    s_display_welcome();
    vTaskDelay(pdMS_TO_TICKS(1000));
    
    // 演示模式
    s_demo_mode();
    
    // 主界面
    s_display_main_screen();
    
    // 演示各种显示效果
    while (true)
    {
        // 扫描界面
        s_display_scanning();
        vTaskDelay(pdMS_TO_TICKS(2000));
        
        // 查询结果
        s_display_lookup_result("6901234567890", true);
        vTaskDelay(pdMS_TO_TICKS(2000));
        
        // GPS 信息
        s_display_gps_info(39.9042f, 116.4074f);
        vTaskDelay(pdMS_TO_TICKS(2000));
        
        // 药品信息
        s_display_medicine_info("阿莫西林胶囊", "口服，一次0.5g，一日4次", "对本品过敏者禁用");
        vTaskDelay(pdMS_TO_TICKS(2000));
        
        // 返回主界面
        s_display_main_screen();
        vTaskDelay(pdMS_TO_TICKS(3000));
    }
}

} // namespace

// 对外接口：创建并启动显示任务
esp_err_t m_start()
{
    BaseType_t task_created = xTaskCreate(s_task_main, "display_task",
                                          k_task_stack_size, nullptr,
                                          k_task_priority, nullptr);
    if (task_created != pdPASS)
    {
        ESP_LOGE(TAG, "创建显示任务失败");
        return ESP_ERR_NO_MEM;
    }

    return ESP_OK;
}

} // namespace app_task::display_task