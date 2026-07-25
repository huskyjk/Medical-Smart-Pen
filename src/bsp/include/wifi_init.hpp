#pragma once

/*
 * BSP Wi-Fi 初始化接口。
 *
 * 用途:
 * - 初始化 NVS、网络协议栈、默认事件循环和 Wi-Fi STA。
 * - 开发阶段每次启动都进入 SoftAP Provisioning 配网。
 */

#include "esp_err.h"

namespace bsp_init
{
namespace wifi_init
{

esp_err_t m_init_softap_provisioning();

} // namespace wifi_init
} // namespace bsp_init
