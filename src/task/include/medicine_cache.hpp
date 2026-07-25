#pragma once

#include "esp_err.h"
#include <string>

namespace app_task::medicine_cache
{
    esp_err_t m_init();
    
    bool m_check_cache(const std::string& barcode, std::string& name, std::string& content);
    
    esp_err_t m_add_to_cache(const std::string& barcode, const std::string& name, const std::string& content);
    
    void m_deinit();
}
