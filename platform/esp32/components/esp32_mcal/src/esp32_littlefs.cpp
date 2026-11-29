/**
 * @file    esp32_littlefs.cpp
 * @brief   Hiện thực LittleFS trên flash (esp_littlefs).
 */
#include "esp32_mcal/esp32_littlefs.hpp"

#include <cstdio>

#include "esp_littlefs.h"
#include "esp_log.h"
#include "esp_partition.h"

namespace esp32_mcal {

namespace {
constexpr const char* TAG = "littlefs";
constexpr const char* MOUNT_POINT = "/data";
constexpr uint32_t BYTES_PER_KB = 1024U;
} // namespace

Esp32LittleFs::Esp32LittleFs() : Esp32PosixFileSystem(MOUNT_POINT), m_p_label(nullptr) {}

common::Status Esp32LittleFs::mount(const char* p_partition_label)
{
    if (m_is_mounted) {
        return common::Status::ERR_STATE;
    }
    if (esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_ANY, p_partition_label) == nullptr) {
        ESP_LOGW(TAG, "no '%s' partition: /data unavailable", p_partition_label);
        return common::Status::ERR_NOT_FOUND;
    }
    esp_vfs_littlefs_conf_t conf{};
    conf.base_path = MOUNT_POINT;
    conf.partition_label = p_partition_label;
    conf.format_if_mount_failed = true; // Lần đầu (phân vùng trống) hoặc hỏng: format, dữ liệu cũ mất.
    conf.dont_mount = false;
    if (esp_vfs_littlefs_register(&conf) != ESP_OK) {
        ESP_LOGE(TAG, "mount '%s' failed", p_partition_label);
        return common::Status::ERR_IO;
    }
    m_p_label = p_partition_label;
    m_is_mounted = true;
    size_t total = 0U;
    size_t used = 0U;
    (void)esp_littlefs_info(p_partition_label, &total, &used);
    ESP_LOGI(TAG, "%s mounted: %u KB, %u KB used", MOUNT_POINT, static_cast<unsigned>(total / BYTES_PER_KB),
             static_cast<unsigned>(used / BYTES_PER_KB));
    return common::Status::OK;
}

common::Status Esp32LittleFs::get_capacity(uint64_t& total_bytes, uint64_t& free_bytes)
{
    size_t total = 0U;
    size_t used = 0U;
    if (!m_is_mounted || (esp_littlefs_info(m_p_label, &total, &used) != ESP_OK)) {
        return common::Status::ERR_STATE;
    }
    total_bytes = total;
    free_bytes = (total > used) ? (total - used) : 0U;
    return common::Status::OK;
}

common::Status Esp32LittleFs::get_mount_info(hal::MountInfo& info)
{
    info = hal::MountInfo{};
    if (!m_is_mounted) {
        return common::Status::ERR_STATE;
    }
    (void)std::snprintf(info.mount_point, sizeof(info.mount_point), "%s", MOUNT_POINT);
    (void)std::snprintf(info.fs_type, sizeof(info.fs_type), "LittleFS");
    (void)std::snprintf(info.device, sizeof(info.device), "%s", m_p_label);
    (void)std::snprintf(info.media, sizeof(info.media), "flash");
    return common::Status::OK;
}

common::Status Esp32LittleFs::format()
{
    if (!m_is_mounted) {
        return common::Status::ERR_STATE;
    }
    close_all();
    return (esp_littlefs_format(m_p_label) == ESP_OK) ? common::Status::OK : common::Status::ERR_IO;
}

} // namespace esp32_mcal
