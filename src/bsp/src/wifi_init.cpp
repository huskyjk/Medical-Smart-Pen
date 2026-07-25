#include "wifi_init.hpp"

#include <cstdio>
#include <cstring>

#include "esp_check.h"				// ESP_RETURN_ON_ERROR：调用失败就记录日志并返回错误码
#include "esp_event.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_netif.h"				// netif 是 network interface，表示 TCP/IP 网络接口
#include "esp_netif_ip_addr.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"	// EventGroup 用多个 bit 表示异步事件状态
#include "network_provisioning/manager.h"
#include "network_provisioning/scheme_softap.h"
#include "nvs_flash.h"
#include "wifi_provisioning_config.hpp"

namespace bsp_init::wifi_init
{
namespace
{

namespace prov_cfg = provisioning_config;

const char* TAG = "wifi_init";

constexpr EventBits_t k_wifi_connected_bit = BIT0;	// EventGroup 中的第 0 位：STA 已获取 IP
constexpr EventBits_t k_wifi_failed_bit = BIT1;		// EventGroup 中的第 1 位：连接或配网失败
constexpr int k_wifi_max_retry_count = 5;
constexpr TickType_t k_provisioning_timeout = pdMS_TO_TICKS(180000);

EventGroupHandle_t s_wifi_event_group = nullptr;	// Wi-Fi/Provisioning 事件回调和初始化流程之间用它传递结果
int s_wifi_retry_count = 0;
bool s_provisioning_running = false;
bool s_provisioning_success = false;

esp_err_t s_init_nvs()
{
    esp_err_t err = nvs_flash_init();												// Wi-Fi 驱动需要 NVS 保存射频校准等数据
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND)	// 分区满或版本变化时需要擦除重建
    {
        ESP_LOGW(TAG, "NVS 需要重新初始化，正在擦除 NVS 分区");
        ESP_RETURN_ON_ERROR(nvs_flash_erase(), TAG, "擦除 NVS 失败");
        err = nvs_flash_init();
    }
    return err;
}

void s_build_service_name(char* service_name, std::size_t service_name_size)
{
    if (service_name == nullptr || service_name_size == 0)
    {
        return;
    }

    uint8_t mac[6] = {};
    ESP_ERROR_CHECK_WITHOUT_ABORT(esp_read_mac(mac, ESP_MAC_WIFI_SOFTAP));
    std::snprintf(service_name, service_name_size, "PROV_%02X%02X%02X",
                  mac[3], mac[4], mac[5]);
}

void s_wifi_event_handler(void* arg, esp_event_base_t event_base, int32_t event_id,
                          void* event_data)
{
    if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_AP_START)
    {
        ESP_LOGI(TAG, "SoftAP 热点已启动");
        return;
    }

    if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_AP_STOP)
    {
        ESP_LOGI(TAG, "SoftAP 热点已停止");
        return;
    }

    if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_AP_STACONNECTED)
    {
        const auto* connected_event = static_cast<wifi_event_ap_staconnected_t*>(event_data);
        ESP_LOGI(TAG, "手机已连接 SoftAP, AID: %d", connected_event->aid);
        return;
    }

    if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_AP_STADISCONNECTED)
    {
        const auto* disconnected_event =
            static_cast<wifi_event_ap_stadisconnected_t*>(event_data);
        ESP_LOGI(TAG, "手机已断开 SoftAP, AID: %d", disconnected_event->aid);
        return;
    }

    if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_STA_DISCONNECTED)
    {
        const auto* disconnect_event = static_cast<wifi_event_sta_disconnected_t*>(event_data);
        if (s_provisioning_running)
        {
            ESP_LOGW(TAG, "Provisioning Wi-Fi 连接失败，原因码: %d",
                     static_cast<int>(disconnect_event->reason));
            return;
        }

        if (s_wifi_retry_count < k_wifi_max_retry_count)
        {
            ++s_wifi_retry_count;
            ESP_LOGW(TAG, "Wi-Fi 断开，正在第 %d/%d 次重连，原因码: %d",
                     s_wifi_retry_count, k_wifi_max_retry_count,
                     static_cast<int>(disconnect_event->reason));
            esp_wifi_connect();
        }
        else
        {
            ESP_LOGE(TAG, "Wi-Fi 连接失败，已达到最大重试次数，原因码: %d",
                     static_cast<int>(disconnect_event->reason));
            xEventGroupSetBits(s_wifi_event_group, k_wifi_failed_bit);
        }
        return;
    }

    if (event_base == IP_EVENT && event_id == IP_EVENT_STA_GOT_IP)
    {
        const auto* got_ip_event = static_cast<ip_event_got_ip_t*>(event_data);
        s_wifi_retry_count = 0;
        ESP_LOGI(TAG, "Wi-Fi 已连接, IP 地址: " IPSTR,
                 IP2STR(&got_ip_event->ip_info.ip));
        xEventGroupSetBits(s_wifi_event_group, k_wifi_connected_bit);
    }
}

void s_provisioning_event_handler(void* arg, esp_event_base_t event_base,
                                  int32_t event_id, void* event_data)
{
    if (event_base != NETWORK_PROV_EVENT)
    {
        return;
    }

    switch (event_id)
    {
    case NETWORK_PROV_START:
        ESP_LOGI(TAG, "SoftAP Provisioning 已启动");
        break;

    case NETWORK_PROV_WIFI_CRED_RECV:
    {
        const auto* wifi_sta_config = static_cast<wifi_sta_config_t*>(event_data);
        ESP_LOGI(TAG, "已收到 Wi-Fi 凭据, SSID: %s",
                 reinterpret_cast<const char*>(wifi_sta_config->ssid));
        break;
    }

    case NETWORK_PROV_WIFI_CRED_FAIL:
    {
        const auto* reason =
            static_cast<network_prov_wifi_sta_fail_reason_t*>(event_data);
        ESP_LOGE(TAG, "SoftAP Provisioning 连接失败: %s",
                 *reason == NETWORK_PROV_WIFI_STA_AUTH_ERROR ?
                     "Wi-Fi 密码认证失败" :
                     "找不到目标 AP");
        s_provisioning_success = false;
        break;
    }

    case NETWORK_PROV_WIFI_CRED_SUCCESS:
        ESP_LOGI(TAG, "SoftAP Provisioning 配网成功");
        s_provisioning_success = true;
        break;

    case NETWORK_PROV_END:
        ESP_LOGI(TAG, "SoftAP Provisioning 已结束");
        s_provisioning_running = false;
        network_prov_mgr_deinit();
        xEventGroupSetBits(s_wifi_event_group,
                           s_provisioning_success ? k_wifi_connected_bit :
                                                     k_wifi_failed_bit);
        break;

    default:
        break;
    }
}

esp_err_t s_wait_for_wifi(TickType_t timeout_ticks)
{
    const EventBits_t bits = xEventGroupWaitBits(s_wifi_event_group,
                                                 k_wifi_connected_bit | k_wifi_failed_bit,
                                                 pdFALSE, pdFALSE, timeout_ticks);
    if ((bits & k_wifi_connected_bit) != 0)
    {
        return ESP_OK;
    }
    if ((bits & k_wifi_failed_bit) != 0)
    {
        return ESP_FAIL;
    }

    ESP_LOGE(TAG, "Wi-Fi 连接超时");
    return ESP_ERR_TIMEOUT;
}

esp_err_t s_start_softap_provisioning()
{
    char service_name[16] = {};
    s_build_service_name(service_name, sizeof(service_name));

    ESP_LOGI(TAG, "进入 SoftAP Provisioning");
    ESP_LOGI(TAG, "手机连接热点 SSID: %s, 密码: %s",
             service_name, prov_cfg::k_softap_service_key);
    ESP_LOGI(TAG, "Provisioning username: %s, password: %s",
             prov_cfg::k_username, prov_cfg::k_password);

    s_wifi_retry_count = 0;
    s_provisioning_running = true;
    s_provisioning_success = false;
    xEventGroupClearBits(s_wifi_event_group, k_wifi_connected_bit | k_wifi_failed_bit);

    ESP_ERROR_CHECK_WITHOUT_ABORT(esp_wifi_disconnect());

    network_prov_security_t security = NETWORK_PROV_SECURITY_2;
    network_prov_security2_params_t security_params = {
        .salt = prov_cfg::k_sec2_salt,
        .salt_len = prov_cfg::k_sec2_salt_len,
        .verifier = prov_cfg::k_sec2_verifier,
        .verifier_len = prov_cfg::k_sec2_verifier_len
    };
    ESP_RETURN_ON_ERROR(network_prov_mgr_start_provisioning(security,
                                                            &security_params,
                                                            service_name,
                                                            prov_cfg::k_softap_service_key),
                        TAG, "启动 SoftAP Provisioning 失败");

    const esp_err_t err = s_wait_for_wifi(k_provisioning_timeout);
    if (err != ESP_OK && s_provisioning_running)
    {
        ESP_LOGW(TAG, "SoftAP Provisioning 未完成，正在停止服务");
        network_prov_mgr_stop_provisioning();
    }
    return err;
}

} // namespace

esp_err_t m_init_softap_provisioning()
{
    ESP_RETURN_ON_ERROR(s_init_nvs(), TAG, "NVS 初始化失败");
    ESP_RETURN_ON_ERROR(esp_netif_init(), TAG, "网络协议栈初始化失败");

    esp_err_t err = esp_event_loop_create_default();
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE)	// 默认事件循环已经存在时可以继续
    {
        ESP_LOGE(TAG, "默认事件循环创建失败: %s", esp_err_to_name(err));
        return err;
    }

    esp_netif_t* sta_netif = esp_netif_create_default_wifi_sta();
    if (sta_netif == nullptr)
    {
        ESP_LOGE(TAG, "默认 Wi-Fi STA netif 创建失败");
        return ESP_FAIL;
    }

    esp_netif_t* ap_netif = esp_netif_create_default_wifi_ap();
    if (ap_netif == nullptr)
    {
        ESP_LOGE(TAG, "默认 Wi-Fi AP netif 创建失败");
        return ESP_FAIL;
    }

    s_wifi_event_group = xEventGroupCreate();
    if (s_wifi_event_group == nullptr)
    {
        ESP_LOGE(TAG, "Wi-Fi 事件组创建失败");
        return ESP_ERR_NO_MEM;
    }

    wifi_init_config_t init_config = WIFI_INIT_CONFIG_DEFAULT();
    ESP_RETURN_ON_ERROR(esp_wifi_init(&init_config), TAG, "Wi-Fi 驱动初始化失败");

    network_prov_mgr_config_t prov_config = {
        .scheme = network_prov_scheme_softap,
        .scheme_event_handler = NETWORK_PROV_EVENT_HANDLER_NONE,
        .app_event_handler = NETWORK_PROV_EVENT_HANDLER_NONE,
        .network_prov_wifi_conn_cfg = {
            .wifi_conn_attempts = k_wifi_max_retry_count
        }
    };
    ESP_RETURN_ON_ERROR(network_prov_mgr_init(prov_config),
                        TAG, "Provisioning Manager 初始化失败");

    ESP_RETURN_ON_ERROR(esp_event_handler_instance_register(WIFI_EVENT, ESP_EVENT_ANY_ID,
                                                           &s_wifi_event_handler, nullptr, nullptr),
                        TAG, "注册 Wi-Fi 事件处理失败");
    ESP_RETURN_ON_ERROR(esp_event_handler_instance_register(IP_EVENT, IP_EVENT_STA_GOT_IP,
                                                           &s_wifi_event_handler, nullptr, nullptr),
                        TAG, "注册 IP 事件处理失败");
    ESP_RETURN_ON_ERROR(esp_event_handler_instance_register(NETWORK_PROV_EVENT,
                                                           ESP_EVENT_ANY_ID,
                                                           &s_provisioning_event_handler,
                                                           nullptr, nullptr),
                        TAG, "注册 Provisioning 事件处理失败");

    ESP_RETURN_ON_ERROR(esp_wifi_set_storage(WIFI_STORAGE_FLASH),
                        TAG, "设置 Wi-Fi Flash 配置失败");
    ESP_RETURN_ON_ERROR(esp_wifi_set_mode(WIFI_MODE_STA),
                        TAG, "设置 Wi-Fi STA 模式失败");
    ESP_RETURN_ON_ERROR(esp_wifi_start(), TAG, "启动 Wi-Fi 失败");

    // 生产模式：先检查是否有保存的 Wi-Fi 凭据
    wifi_config_t saved_config = {};
    err = esp_wifi_get_config(WIFI_IF_STA, &saved_config);
    if (err == ESP_OK && strlen(reinterpret_cast<const char*>(saved_config.sta.ssid)) > 0)
    {
        // 有保存的凭据，尝试自动连接
        ESP_LOGI(TAG, "发现已保存的 Wi-Fi 凭据，SSID: %s",
                 reinterpret_cast<const char*>(saved_config.sta.ssid));
        ESP_LOGI(TAG, "尝试自动连接...");
        
        s_wifi_retry_count = 0;
        xEventGroupClearBits(s_wifi_event_group, k_wifi_connected_bit | k_wifi_failed_bit);
        
        err = esp_wifi_connect();
        if (err == ESP_OK)
        {
            // 等待连接结果
            err = s_wait_for_wifi(k_provisioning_timeout); // 30秒超时  
            if (err == ESP_OK)
            {
                ESP_LOGI(TAG, "自动连接成功");
                return ESP_OK;
            }
            ESP_LOGW(TAG, "自动连接失败: %s，进入配网模式", esp_err_to_name(err));
        }
        else
        {
            ESP_LOGW(TAG, "发起连接失败: %s，进入配网模式", esp_err_to_name(err));
        }
    }
    else
    {
        ESP_LOGI(TAG, "未发现保存的 Wi-Fi 凭据，进入配网模式");
    }

    // 没有保存的凭据或连接失败，进入配网模式
    return s_start_softap_provisioning();
}

} // namespace bsp_init::wifi_init
