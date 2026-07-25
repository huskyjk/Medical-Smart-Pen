#include "bsp_devices.hpp"

namespace bsp_devices
{

bsp::barcode_scanner g_barcode_scanner;	// 全局设备对象，业务代码可以通过 bsp_devices 访问同一个扫码器
bsp::display g_screen_display;              // 全局屏幕对象，业务代码可以通过 bsp_devices 访问同一个屏幕

}
