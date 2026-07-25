#pragma once

/*
 * BSP 按钮初始化接口。
 *
 * 用途:
 * - 初始化按钮 GPIO 为输入模式，带内部上拉
 * - 提供按钮状态检测函数
 */

#include "esp_err.h"

namespace bsp_init::button_init
{

// 初始化按钮
esp_err_t m_init();

// 检测按钮是否被按下（返回 true 表示按下）
bool m_is_pressed();

// 等待按钮按下（阻塞）
void m_wait_for_press();

} // namespace bsp_init::button_init