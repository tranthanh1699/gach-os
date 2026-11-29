/**
 * @file    esp32_sd_filesystem.cpp
 * @brief   Hiện thực filesystem thẻ SD (esp_vfs_fat + sdspi / sdmmc).
 */
#include "esp32_mcal/esp32_sd_filesystem.hpp"

#include <cstdio>
#include <cstring>
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>

#include "driver/sdspi_host.h"
#include "esp_vfs_fat.h"
#include "sdmmc_cmd.h"
#include "diskio_sdmmc.h"
#include "sd_protocol_defs.h"
#include "ff.h"
#include <utime.h>
#if SOC_SDMMC_HOST_SUPPORTED
#include "driver/sdmmc_host.h"
#endif
#if SOC_SDMMC_HOST_SUPPORTED && SOC_GP_LDO_SUPPORTED
#include "sd_pwr_ctrl_by_on_chip_ldo.h"
#endif

namespace esp32_mcal {

namespace {

constexpr const char* MOUNT_POINT = "/sd";
constexpr int VFS_MAX_FILES = 6;
constexpr size_t ALLOCATION_UNIT = 16U * 1024U;

#if SOC_SDMMC_HOST_SUPPORTED
/** @brief Thay cho sdmmc_host_deinit khi mount lỗi: giữ controller cho slot khác đang dùng chung. */
esp_err_t keep_host_alive()
{
    return ESP_OK;
}
#endif

} // namespace

Esp32SdFileSystem::Esp32SdFileSystem() : Esp32PosixFileSystem(MOUNT_POINT), m_p_card(nullptr) {}

common::Status Esp32SdFileSystem::mount(spi_host_device_t host, gpio_num_t cs)
{
    if (m_is_mounted) {
        return common::Status::ERR_STATE;
    }
    sdmmc_host_t host_cfg = SDSPI_HOST_DEFAULT();
    host_cfg.slot = host;
    sdspi_device_config_t slot_cfg = SDSPI_DEVICE_CONFIG_DEFAULT();
    slot_cfg.gpio_cs = cs;
    slot_cfg.host_id = host;

    esp_vfs_fat_sdmmc_mount_config_t mount_cfg{};
    mount_cfg.format_if_mount_failed = false; // Không bao giờ tự format thẻ của người dùng.
    mount_cfg.max_files = VFS_MAX_FILES;
    mount_cfg.allocation_unit_size = ALLOCATION_UNIT;

    if (esp_vfs_fat_sdspi_mount(MOUNT_POINT, &host_cfg, &slot_cfg, &mount_cfg, &m_p_card) != ESP_OK) {
        m_p_card = nullptr;
        return common::Status::ERR_IO;
    }
    m_is_mounted = true;
    return common::Status::OK;
}

#if SOC_SDMMC_HOST_SUPPORTED
common::Status Esp32SdFileSystem::mount_sdmmc(const SdmmcConfig& cfg)
{
    if (m_is_mounted) {
        return common::Status::ERR_STATE;
    }
    sdmmc_host_t host_cfg = SDMMC_HOST_DEFAULT();
    host_cfg.slot = cfg.slot;
    host_cfg.max_freq_khz = cfg.max_freq_khz;
    host_cfg.deinit = &keep_host_alive;

#if SOC_GP_LDO_SUPPORTED
    if (cfg.pwr_ldo_channel >= 0) {
        sd_pwr_ctrl_ldo_config_t ldo_cfg{};
        ldo_cfg.ldo_chan_id = cfg.pwr_ldo_channel;
        sd_pwr_ctrl_handle_t p_pwr = nullptr;
        if (sd_pwr_ctrl_new_on_chip_ldo(&ldo_cfg, &p_pwr) != ESP_OK) {
            return common::Status::ERR_IO;
        }
        host_cfg.pwr_ctrl_handle = p_pwr;
    }
#endif

    sdmmc_slot_config_t slot_cfg = SDMMC_SLOT_CONFIG_DEFAULT();
    slot_cfg.width = cfg.bus_width;

    esp_vfs_fat_sdmmc_mount_config_t mount_cfg{};
    mount_cfg.format_if_mount_failed = false; // Không bao giờ tự format thẻ của người dùng.
    mount_cfg.max_files = VFS_MAX_FILES;
    mount_cfg.allocation_unit_size = ALLOCATION_UNIT;

    if (esp_vfs_fat_sdmmc_mount(MOUNT_POINT, &host_cfg, &slot_cfg, &mount_cfg, &m_p_card) != ESP_OK) {
        m_p_card = nullptr;
#if SOC_GP_LDO_SUPPORTED
        if (host_cfg.pwr_ctrl_handle != nullptr) {
            (void)sd_pwr_ctrl_del_on_chip_ldo(host_cfg.pwr_ctrl_handle); // Trả kênh LDO khi không có thẻ.
        }
#endif
        return common::Status::ERR_IO;
    }
    m_is_mounted = true;
    return common::Status::OK;
}
#endif

common::Status Esp32SdFileSystem::get_capacity(uint64_t& total_bytes, uint64_t& free_bytes)
{
    if (!m_is_mounted) {
        return common::Status::ERR_STATE;
    }
    return (esp_vfs_fat_info(MOUNT_POINT, &total_bytes, &free_bytes) == ESP_OK) ? common::Status::OK
                                                                                 : common::Status::ERR_IO;
}

common::Status Esp32SdFileSystem::get_mount_info(hal::MountInfo& info)
{
    info = hal::MountInfo{};
    if (!m_is_mounted || (m_p_card == nullptr)) {
        return common::Status::ERR_STATE;
    }
    (void)std::snprintf(info.mount_point, sizeof(info.mount_point), "%s", MOUNT_POINT);
    (void)std::snprintf(info.device, sizeof(info.device), "%.*s", static_cast<int>(sizeof(m_p_card->cid.name)),
                        m_p_card->cid.name);
    const char* p_media = "SDSC";
    if (m_p_card->is_mmc != 0U) {
        p_media = "MMC";
    } else if ((m_p_card->ocr & SD_OCR_SDHC_CAP) != 0U) {
        constexpr uint64_t SDXC_MIN_BYTES = 32ULL * 1024U * 1024U * 1024U; // > 32 GB: SDXC
        const uint64_t bytes = static_cast<uint64_t>(m_p_card->csd.capacity) * m_p_card->csd.sector_size;
        p_media = (bytes > SDXC_MIN_BYTES) ? "SDXC" : "SDHC";
    } else {
        // SDSC (<= 2 GB).
    }
    (void)std::snprintf(info.media, sizeof(info.media), "%s", p_media);
    info.bus_width = static_cast<uint8_t>(1U << m_p_card->log_bus_width);
    info.freq_khz = static_cast<uint32_t>(m_p_card->real_freq_khz);
    info.sector_size = static_cast<uint32_t>(m_p_card->csd.sector_size);

    char drive[8];
    (void)std::snprintf(drive, sizeof(drive), "%u:", static_cast<unsigned>(ff_diskio_get_pdrv_card(m_p_card)));
    FATFS* p_fs = nullptr;
    DWORD free_clusters = 0U;
    if (f_getfree(drive, &free_clusters, &p_fs) == FR_OK) {
        static const char* const TYPES[] = {"?", "FAT12", "FAT16", "FAT32", "exFAT"};
        const unsigned type = p_fs->fs_type;
        (void)std::snprintf(info.fs_type, sizeof(info.fs_type), "%s", (type < 5U) ? TYPES[type] : "FAT");
        info.cluster_size = static_cast<uint32_t>(p_fs->csize) * info.sector_size;
    } else {
        (void)std::snprintf(info.fs_type, sizeof(info.fs_type), "FAT");
    }
    return common::Status::OK;
}

common::Status Esp32SdFileSystem::format()
{
    if (!m_is_mounted || (m_p_card == nullptr)) {
        return common::Status::ERR_STATE;
    }
    close_all();
    return (esp_vfs_fat_sdcard_format(MOUNT_POINT, m_p_card) == ESP_OK) ? common::Status::OK : common::Status::ERR_IO;
}

} // namespace esp32_mcal
