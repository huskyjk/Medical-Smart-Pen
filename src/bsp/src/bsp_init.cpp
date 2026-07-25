#include "bsp_init.hpp"

#include "barcode_scanner_init.hpp"
#include "button_init.hpp"
#include "display_init.hpp"

#include "wifi_init.hpp"
#include "bsp_devices.hpp"

#include "esp_err.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

namespace bsp_init
{
namespace
{

const char* TAG = "bsp_init";

}

esp_err_t bsp_board_init()
{
    ESP_LOGI(TAG, "开始 BSP 板级初始化...");
    
    esp_err_t err = wifi_init::m_init_softap_provisioning();	// SoftAP Provisioning 配网后以 STA 模式连接路由器
    if (err != ESP_OK)
    {
        ESP_LOGE(TAG, "Wi-Fi 初始化失败: %s", esp_err_to_name(err));
        return err;
    }
    ESP_LOGI(TAG, "Wi-Fi 初始化完成，继续初始化外设...");

    err = barcode_scanner_init::m_init();	// 网络准备好后再初始化当前板子的外设
    if (err != ESP_OK)
    {
        ESP_LOGE(TAG, "扫码器初始化失败: %s", esp_err_to_name(err));
        return err;
    }
    ESP_LOGI(TAG, "扫码器初始化完成");

    err = button_init::m_init();	// 初始化按钮
    if (err != ESP_OK)
    {
        ESP_LOGE(TAG, "按钮初始化失败: %s", esp_err_to_name(err));
        return err;
    }
    ESP_LOGI(TAG, "按钮初始化完成");

    err = display_init::m_init();	// 初始化屏幕
    if (err != ESP_OK)
    {
        ESP_LOGE(TAG, "屏幕初始化失败: %s", esp_err_to_name(err));
        return err;
    }
    ESP_LOGI(TAG, "屏幕初始化完成");

    ESP_LOGI(TAG, "BSP 板级初始化全部完成");
    return ESP_OK;
}

}
