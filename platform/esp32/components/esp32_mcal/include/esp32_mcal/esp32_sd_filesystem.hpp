/**
 * @file    esp32_sd_filesystem.hpp
 * @brief   hal::IFileSystem trên thẻ microSD (SPI hoặc SDMMC native, FAT) qua VFS của ESP-IDF.
 */
#ifndef ESP32_MCAL_ESP32_SD_FILESYSTEM_HPP
#define ESP32_MCAL_ESP32_SD_FILESYSTEM_HPP

#include <cstddef>
#include <cstdio>

#include "driver/gpio.h"
#include "driver/spi_common.h"
#include "esp32_mcal/esp32_posix_filesystem.hpp"
#include "sdmmc_cmd.h" // sdmmc_card_t là typedef struct ẩn danh -> không forward-declare được.
#include "soc/soc_caps.h"

namespace esp32_mcal {

#if SOC_SDMMC_HOST_SUPPORTED
/** @brief Cấu hình thẻ SD trên controller SDMMC native (chân IOMUX của slot, không cần khai báo). */
struct SdmmcConfig {
    int slot;              /**< SDMMC_HOST_SLOT_0 / SDMMC_HOST_SLOT_1. */
    uint8_t bus_width;     /**< 1 hoặc 4 bit. */
    int max_freq_khz;      /**< VD SDMMC_FREQ_HIGHSPEED. */
    int pwr_ldo_channel;   /**< Kênh LDO on-chip cấp nguồn thẻ (ESP32-P4), < 0 = không dùng. */
};
#endif

/** @brief Thẻ SD mount tại "/sd". Đường dẫn HAL tương đối được ánh xạ thành "/sd/<path>". */
class Esp32SdFileSystem final : public Esp32PosixFileSystem {
public:

    Esp32SdFileSystem();

    /**
     * @brief Mount thẻ (bus SPI phải được khởi tạo trước bởi Esp32SpiBus).
     * @return ERR_IO nếu không có thẻ / thẻ không định dạng FAT.
     */
    common::Status mount(spi_host_device_t host, gpio_num_t cs);

#if SOC_SDMMC_HOST_SUPPORTED
    /**
     * @brief Mount thẻ trên controller SDMMC native.
     *
     * @note Controller SDMMC có thể dùng chung với slot khác (VD esp_hosted SDIO tới chip Wi-Fi phụ):
     *       khi mount lỗi, controller KHÔNG bị deinit để không làm sập slot còn lại.
     * @return ERR_IO nếu không có thẻ / thẻ không định dạng FAT / không cấp được nguồn LDO.
     */
    common::Status mount_sdmmc(const SdmmcConfig& cfg);
#endif

    common::Status get_capacity(uint64_t& total_bytes, uint64_t& free_bytes) override;
    common::Status get_mount_info(hal::MountInfo& info) override;
    common::Status format() override;

private:
    sdmmc_card_t* m_p_card;
};

} // namespace esp32_mcal

#endif /* ESP32_MCAL_ESP32_SD_FILESYSTEM_HPP */
