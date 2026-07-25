#include "medicine_cache.hpp"

#include "esp_err.h"
#include "esp_log.h"
#include "esp_vfs.h"
#include "esp_spiffs.h"
#include "cJSON.h"

#include <cstring>
#include <string>
#include <fstream>
#include <sys/stat.h>

namespace
{
const char* TAG = "medicine_cache";
const char* CACHE_FILE = "/spiffs/medicine_guides.json";
bool s_initialized = false;

esp_err_t s_mount_spiffs()
{
    esp_vfs_spiffs_conf_t conf = {
        .base_path = "/spiffs",
        .partition_label = NULL,
        .max_files = 5,
        .format_if_mount_failed = true
    };

    esp_err_t ret = esp_vfs_spiffs_register(&conf);
    if (ret != ESP_OK)
    {
        if (ret == ESP_FAIL)
        {
            ESP_LOGE(TAG, "SPIFFS 挂载失败，需要格式化");
            return ret;
        }
        else if (ret == ESP_ERR_NOT_FOUND)
        {
            ESP_LOGE(TAG, "SPIFFS 分区未找到");
            return ret;
        }
        else
        {
            ESP_LOGE(TAG, "SPIFFS 挂载失败: %s", esp_err_to_name(ret));
            return ret;
        }
    }

    size_t total = 0, used = 0;
    ret = esp_spiffs_info(NULL, &total, &used);
    if (ret != ESP_OK)
    {
        ESP_LOGE(TAG, "SPIFFS 获取信息失败: %s", esp_err_to_name(ret));
        return ret;
    }

    return ESP_OK;
}

bool s_file_exists(const char* path)
{
    struct stat st;
    return (stat(path, &st) == 0);
}

esp_err_t s_create_empty_cache()
{
    FILE* f = fopen(CACHE_FILE, "w");
    if (!f)
    {
        ESP_LOGE(TAG, "创建缓存文件失败");
        return ESP_FAIL;
    }
    fprintf(f, "{}");
    fclose(f);
    return ESP_OK;
}
}

namespace app_task::medicine_cache
{
esp_err_t m_init()
{
    if (s_initialized)
    {
        return ESP_OK;
    }

    esp_err_t err = s_mount_spiffs();
    if (err != ESP_OK)
    {
        return err;
    }

    if (!s_file_exists(CACHE_FILE))
    {
        err = s_create_empty_cache();
        if (err != ESP_OK)
        {
            return err;
        }
    }

    s_initialized = true;
    ESP_LOGI(TAG, "药品缓存模块初始化完成");
    return ESP_OK;
}

bool m_check_cache(const std::string& barcode, std::string& name, std::string& content)
{
    if (!s_initialized)
    {
        return false;
    }

    FILE* f = fopen(CACHE_FILE, "r");
    if (!f)
    {
        ESP_LOGW(TAG, "打开缓存文件失败");
        return false;
    }

    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    fseek(f, 0, SEEK_SET);

    if (size <= 0)
    {
        fclose(f);
        return false;
    }

    char* buffer = (char*)malloc(size + 1);
    if (!buffer)
    {
        fclose(f);
        ESP_LOGE(TAG, "内存分配失败");
        return false;
    }

    fread(buffer, 1, size, f);
    buffer[size] = '\0';
    fclose(f);

    cJSON* root = cJSON_Parse(buffer);
    free(buffer);

    if (!root)
    {
        ESP_LOGE(TAG, "解析缓存文件失败");
        return false;
    }

    cJSON* item = cJSON_GetObjectItem(root, barcode.c_str());
    if (!item || !cJSON_IsObject(item))
    {
        cJSON_Delete(root);
        return false;
    }

    cJSON* name_item = cJSON_GetObjectItem(item, "name");
    cJSON* content_item = cJSON_GetObjectItem(item, "content");

    if (name_item && cJSON_IsString(name_item))
    {
        name = name_item->valuestring;
    }
    if (content_item && cJSON_IsString(content_item))
    {
        content = content_item->valuestring;
    }

    cJSON_Delete(root);

    return true;
}

esp_err_t m_add_to_cache(const std::string& barcode, const std::string& name, const std::string& content)
{
    if (!s_initialized)
    {
        return ESP_ERR_INVALID_STATE;
    }

    FILE* f = fopen(CACHE_FILE, "r");
    if (!f)
    {
        ESP_LOGE(TAG, "打开缓存文件失败");
        return ESP_FAIL;
    }

    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    fseek(f, 0, SEEK_SET);

    char* buffer = (char*)malloc(size + 1);
    if (!buffer)
    {
        fclose(f);
        ESP_LOGE(TAG, "内存分配失败");
        return ESP_FAIL;
    }

    fread(buffer, 1, size, f);
    buffer[size] = '\0';
    fclose(f);

    cJSON* root = cJSON_Parse(buffer);
    free(buffer);

    if (!root)
    {
        root = cJSON_CreateObject();
    }

    cJSON* item = cJSON_CreateObject();
    cJSON_AddStringToObject(item, "name", name.c_str());
    cJSON_AddStringToObject(item, "content", content.c_str());
    cJSON_AddItemToObject(root, barcode.c_str(), item);

    char* json_str = cJSON_Print(root);
    cJSON_Delete(root);

    if (!json_str)
    {
        ESP_LOGE(TAG, "序列化失败");
        return ESP_FAIL;
    }

    f = fopen(CACHE_FILE, "w");
    if (!f)
    {
        free(json_str);
        ESP_LOGE(TAG, "写入缓存文件失败");
        return ESP_FAIL;
    }

    fprintf(f, "%s", json_str);
    fclose(f);
    free(json_str);

    return ESP_OK;
}

void m_deinit()
{
    esp_vfs_spiffs_unregister(NULL);
    s_initialized = false;
}
}
