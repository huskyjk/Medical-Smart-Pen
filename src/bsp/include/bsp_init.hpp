#pragma once

/*
 * BSP 初始化接口。
 *
 * 本文件提供开发板级外设初始化入口。具体外设对象在 bsp_devices.cpp 中定义，
 * init 组件只负责调用统一初始化函数。
 */

#include "esp_err.h"

namespace bsp_init
{

esp_err_t bsp_board_init();

} // namespace bsp_init
