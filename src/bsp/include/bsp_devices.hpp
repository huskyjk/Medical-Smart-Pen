#pragma once

/*
 * BSP 外设对象声明
 *
 * 本文件只声明开发板上实际存在的全局外设对象。对象由 bsp_devices.cpp 定义，
 * 由 bsp_init.cpp 完成板级初始化，业务任务可直接引用这些对象。
 */

#include "barcode_scanner.hpp"
#include "display.hpp"

namespace bsp_devices
{

extern bsp::barcode_scanner g_barcode_scanner;
extern bsp::display g_screen_display;    

} // namespace bsp_devices
