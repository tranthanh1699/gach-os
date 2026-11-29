/**
 * @file    esp32_littlefs.hpp
 * @brief   hal::IFileSystem trên LittleFS trong một phân vùng flash (lưu bền, không cần thẻ SD, chịu mất điện).
 */
#ifndef ESP32_MCAL_ESP32_LITTLEFS_HPP
#define ESP32_MCAL_ESP32_LITTLEFS_HPP

#include "esp32_mcal/esp32_posix_filesystem.hpp"

namespace esp32_mcal {

/** @brief LittleFS (joltwallet/littlefs) mount tại "/data". */
class Esp32LittleFs final : public Esp32PosixFileSystem {
public:
    Esp32LittleFs();

    /**
     * @brief Mount phân vùng; chưa có filesystem (lần đầu) thì tự format.
     * @param[in] p_partition_label Nhãn trong partitions.csv (chuỗi hằng).
     * @return ERR_NOT_FOUND nếu không có phân vùng, ERR_IO nếu mount / format lỗi.
     */
    common::Status mount(const char* p_partition_label);

    common::Status get_capacity(uint64_t& total_bytes, uint64_t& free_bytes) override;
    common::Status get_mount_info(hal::MountInfo& info) override;
    common::Status format() override;

private:
    const char* m_p_label;
};

} // namespace esp32_mcal

#endif /* ESP32_MCAL_ESP32_LITTLEFS_HPP */
