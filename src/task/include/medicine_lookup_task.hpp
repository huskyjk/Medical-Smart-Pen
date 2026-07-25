#pragma once

/*
 * 药品查询业务任务接口。
 *
 * 任务会通过 BSP 中的扫码器扫描药品条码，查询服务器后把药品信息打印到日志。
 */

#include "esp_err.h"

namespace app_task
{
namespace medicine_lookup_task
{

esp_err_t m_start();

} // namespace medicine_lookup_task
} // namespace app_task
