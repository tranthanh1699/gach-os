/**
 * @file    esp32_usb_cdc_debug_port.hpp
 * @brief   hal::IDebugPort trên USB device (TinyUSB CDC-ACM) – cổng USB 2.0 High-Speed của ESP32-P4.
 *
 * Máy tính thấy một cổng /dev/ttyACM* (product "gach-os"). Khung lớn (4 KiB) vì băng thông cao; ghi có giới
 * hạn thời gian để task gọi không bị treo khi máy tính ngừng đọc / rút cáp.
 */
#ifndef ESP32_MCAL_ESP32_USB_CDC_DEBUG_PORT_HPP
#define ESP32_MCAL_ESP32_USB_CDC_DEBUG_PORT_HPP

#include <cstddef>
#include <cstdint>

#include "common/non_copyable.hpp"
#include "hal_api/debug_port.hpp"

namespace esp32_mcal {

/** @brief Cổng debug qua USB CDC-ACM (một thể hiện duy nhất: callback TinyUSB không có tham số người dùng). */
class Esp32UsbCdcDebugPort final : public hal::IDebugPort, private common::NonCopyable {
public:
    Esp32UsbCdcDebugPort() : m_is_initialized(false) {}

    common::Status init() override;
    size_t read(uint8_t* p_buf, size_t len, uint32_t timeout_ms) override;
    common::Status write(const uint8_t* p_data, size_t len) override;
    common::Status write_nowait(const uint8_t* p_data, size_t len) override;
    size_t max_data() const override { return USB_MAX_DATA; }
    bool is_connected() const override;

    /** @brief Dữ liệu tối đa mỗi khung trên USB HS. */
    static constexpr size_t USB_MAX_DATA = 4096U;

private:
    bool m_is_initialized;
};

} // namespace esp32_mcal

#endif /* ESP32_MCAL_ESP32_USB_CDC_DEBUG_PORT_HPP */
