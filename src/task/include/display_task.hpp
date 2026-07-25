#pragma once

/*
 * 药品信息显示任务接口
 * @brief 药品信息显示任务接口
 *
 * 任务会通过屏幕显示药品信息、UI界面和操作提示。       
 */

#include "esp_err.h"

namespace app_task
{
namespace display_task
{

esp_err_t m_start();

} // namespace display_task
} // namespace app_task