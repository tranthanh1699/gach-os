/**
 * @file    image_encoder.hpp
 * @brief   HAL contract: bộ nén ảnh (JPEG) – thường là khối phần cứng (ESP32-P4 JPEG codec).
 */
#ifndef HAL_API_IMAGE_ENCODER_HPP
#define HAL_API_IMAGE_ENCODER_HPP

#include <cstddef>
#include <cstdint>

#include "common/status.hpp"

namespace hal {

/** @brief Nén ảnh RGB565 thành JPEG. Không gọi đồng thời từ nhiều task. */
class IImageEncoder {
public:
    virtual ~IImageEncoder() = default;

    /**
     * @brief Nén một ảnh.
     * @param[in]  p_pixels RGB565 byte thấp trước, hàng liền nhau (có thể là framebuffer).
     * @param[in]  width, height Kích thước ảnh.
     * @param[in]  quality  1..100.
     * @param[out] p_jpeg   Dữ liệu JPEG trong bộ đệm của encoder; hợp lệ tới lần gọi encode kế tiếp.
     * @param[out] len      Số byte JPEG.
     * @return ERR_PARAM nếu ảnh lớn hơn khả năng của encoder; ERR_IO nếu phần cứng lỗi.
     */
    virtual common::Status encode_rgb565(const uint16_t* p_pixels, uint16_t width, uint16_t height, uint8_t quality,
                                         const uint8_t*& p_jpeg, size_t& len) = 0;
};

} // namespace hal

#endif /* HAL_API_IMAGE_ENCODER_HPP */
