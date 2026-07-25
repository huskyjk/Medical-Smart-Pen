#include "button_init.hpp"

#include "driver/gpio.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

namespace bsp_init::button_init
{
namespace
{

const char* TAG = "button_init";
constexpr gpio_num_t k_button_gpio = GPIO_NUM_1;  // 使用 GPIO1 
constexpr int k_debounce_delay_ms = 50;           // 去抖动延时

} // namespace

esp_err_t m_init()
{
    gpio_config_t io_conf = {};
    io_conf.pin_bit_mask = 1ULL << static_cast<uint32_t>(k_button_gpio);
    io_conf.mode = GPIO_MODE_INPUT;
    io_conf.pull_up_en = GPIO_PULLUP_ENABLE;   // 内部上拉
    io_conf.pull_down_en = GPIO_PULLDOWN_DISABLE;
    io_conf.intr_type = GPIO_INTR_DISABLE;

    const esp_err_t err = gpio_config(&io_conf);
    if (err != ESP_OK)
    {
        ESP_LOGE(TAG, "按钮配置失败: %s", esp_err_to_name(err));
        return err;
    }

    ESP_LOGI(TAG, "按钮初始化完成: GPIO%d", static_cast<int>(k_button_gpio));
    return ESP_OK;
}

bool m_is_pressed()
{
    // 因为是上拉输入，按下时为低电平
    return gpio_get_level(k_button_gpio) == 0;
}

void m_wait_for_press()
{
    // 等待按钮按下（带去抖动）
    while (true)
    {
        // 检测到按下
        if (m_is_pressed())
        {
            // 延时去抖动
            vTaskDelay(pdMS_TO_TICKS(k_debounce_delay_ms));
            // 再次确认
            if (m_is_pressed())
            {
                // 等待释放
                while (m_is_pressed())
                {
                    vTaskDelay(pdMS_TO_TICKS(10));
                }
                return;
            }
        }
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}

} // namespace bsp_init::button_init