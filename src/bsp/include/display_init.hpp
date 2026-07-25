#pragma once

/*
 * 屏幕 BSP 初始化接口
 *
 * 本文件提供屏幕的板级初始化封装，配置开发板特定的引脚连接。
 */

#include "esp_err.h"

namespace display_init
{

esp_err_t m_init();

} // namespace display_init