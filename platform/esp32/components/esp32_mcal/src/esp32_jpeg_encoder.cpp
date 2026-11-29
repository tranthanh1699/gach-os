/**
 * @file    esp32_jpeg_encoder.cpp
 * @brief   Bộ nén JPEG phần cứng của ESP32-P4.
 */
#include "esp32_mcal/esp32_jpeg_encoder.hpp"

#include "esp_log.h"
#include "soc/soc_caps.h"

#if SOC_JPEG_CODEC_SUPPORTED
#include "driver/jpeg_encode.h"
#endif

namespace esp32_mcal {

#if SOC_JPEG_CODEC_SUPPORTED

namespace {
constexpr const char* TAG = "jpeg_enc";
constexpr int ENCODE_TIMEOUT_MS = 200;   /**< Một ảnh 1280x800 mất vài chục ms; lỗi phần cứng không treo task. */
constexpr size_t OUT_BYTES_PER_PIXEL = 1U; /**< JPEG UI (q <= 95) luôn nhỏ hơn 1 byte/pixel. */
constexpr size_t RGB565_BYTES = 2U;
constexpr uint8_t QUALITY_MIN = 1U;
constexpr uint8_t QUALITY_MAX = 100U;
} // namespace

common::Status Esp32JpegEncoder::init(uint16_t max_w, uint16_t max_h)
{
    if (m_p_engine != nullptr) {
        return common::Status::ERR_STATE;
    }
    jpeg_encode_engine_cfg_t engine_cfg{};
    engine_cfg.timeout_ms = ENCODE_TIMEOUT_MS;
    jpeg_encoder_handle_t p_engine = nullptr;
    if (jpeg_new_encoder_engine(&engine_cfg, &p_engine) != ESP_OK) {
        ESP_LOGE(TAG, "jpeg_new_encoder_engine failed");
        return common::Status::ERR_IO;
    }
    m_max_pixels = static_cast<size_t>(max_w) * max_h;
    jpeg_encode_memory_alloc_cfg_t mem_cfg{};
    mem_cfg.buffer_direction = JPEG_ENC_ALLOC_OUTPUT_BUFFER;
    size_t allocated = 0U;
    m_p_out = static_cast<uint8_t*>(jpeg_alloc_encoder_mem(m_max_pixels * OUT_BYTES_PER_PIXEL, &mem_cfg, &allocated));
    if (m_p_out == nullptr) {
        (void)jpeg_del_encoder_engine(p_engine);
        return common::Status::ERR_NO_MEM;
    }
    m_out_capacity = allocated;
    m_p_engine = p_engine;
    return common::Status::OK;
}

common::Status Esp32JpegEncoder::encode_rgb565(const uint16_t* p_pixels, uint16_t width, uint16_t height,
                                               uint8_t quality, const uint8_t*& p_jpeg, size_t& len)
{
    if (m_p_engine == nullptr) {
        return common::Status::ERR_STATE;
    }
    const size_t pixels = static_cast<size_t>(width) * height;
    if ((p_pixels == nullptr) || (pixels == 0U) || (pixels > m_max_pixels)) {
        return common::Status::ERR_PARAM;
    }
    jpeg_encode_cfg_t cfg{};
    cfg.width = width;
    cfg.height = height;
    cfg.src_type = JPEG_ENCODE_IN_FORMAT_RGB565;
    cfg.sub_sample = JPEG_DOWN_SAMPLING_YUV420;
    cfg.image_quality = (quality < QUALITY_MIN) ? QUALITY_MIN : ((quality > QUALITY_MAX) ? QUALITY_MAX : quality);
    uint32_t out_size = 0U;
    const esp_err_t err = jpeg_encoder_process(static_cast<jpeg_encoder_handle_t>(m_p_engine), &cfg,
                                               reinterpret_cast<const uint8_t*>(p_pixels),
                                               static_cast<uint32_t>(pixels * RGB565_BYTES), m_p_out,
                                               static_cast<uint32_t>(m_out_capacity), &out_size);
    if (err != ESP_OK) {
        return common::Status::ERR_IO;
    }
    p_jpeg = m_p_out;
    len = out_size;
    return common::Status::OK;
}

#else // !SOC_JPEG_CODEC_SUPPORTED

common::Status Esp32JpegEncoder::init(uint16_t max_w, uint16_t max_h)
{
    (void)max_w;
    (void)max_h;
    return common::Status::ERR_NOT_SUPPORTED;
}

common::Status Esp32JpegEncoder::encode_rgb565(const uint16_t* p_pixels, uint16_t width, uint16_t height,
                                               uint8_t quality, const uint8_t*& p_jpeg, size_t& len)
{
    (void)p_pixels;
    (void)width;
    (void)height;
    (void)quality;
    p_jpeg = nullptr;
    len = 0U;
    return common::Status::ERR_NOT_SUPPORTED;
}

#endif

} // namespace esp32_mcal
