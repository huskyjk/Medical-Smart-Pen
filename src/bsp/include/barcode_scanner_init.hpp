#pragma once

/*
 * BSP 扫码器初始化接口。
 *
 * 本文件只负责声明开发板上扫码器的板级初始化入口，具体引脚配置在
 * barcode_scanner_init.cpp 中维护。
 */

#include "esp_err.h"

namespace bsp_init
{
namespace barcode_scanner_init
{

esp_err_t m_init();

} // namespace barcode_scanner_init
} // namespace bsp_init
