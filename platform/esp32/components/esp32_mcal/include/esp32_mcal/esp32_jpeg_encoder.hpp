/**
 * @file    esp32_jpeg_encoder.hpp
 * @brief   hal::IImageEncoder trên bộ mã hóa JPEG phần cứng (ESP32-P4, esp_driver_jpeg).
 */
#ifndef ESP32_MCAL_ESP32_JPEG_ENCODER_HPP
#define ESP32_MCAL_ESP32_JPEG_ENCODER_HPP

#include <cstddef>
#include <cstdint>

#include "common/non_copyable.hpp"
#include "hal_api/image_encoder.hpp"

namespace esp32_mcal {

/** @brief JPEG phần cứng: YUV420, bộ đệm ra cấp một lần lúc init (PSRAM, căn theo DMA/cache). */
class Esp32JpegEncoder final : public hal::IImageEncoder, private common::NonCopyable {
public:
    Esp32JpegEncoder() : m_p_engine(nullptr), m_p_out(nullptr), m_out_capacity(0U), m_max_pixels(0U) {}

    /**
     * @brief Tạo engine và bộ đệm ra cho ảnh tối đa max_w x max_h.
     * @return ERR_NOT_SUPPORTED nếu chip không có JPEG codec.
     */
    common::Status init(uint16_t max_w, uint16_t max_h);

    common::Status encode_rgb565(const uint16_t* p_pixels, uint16_t width, uint16_t height, uint8_t quality,
                                 const uint8_t*& p_jpeg, size_t& len) override;

private:
    void* m_p_engine;      /**< jpeg_encoder_handle_t (ẩn kiểu SDK khỏi header). */
    uint8_t* m_p_out;
    size_t m_out_capacity;
    size_t m_max_pixels;
};

} // namespace esp32_mcal

#endif /* ESP32_MCAL_ESP32_JPEG_ENCODER_HPP */
