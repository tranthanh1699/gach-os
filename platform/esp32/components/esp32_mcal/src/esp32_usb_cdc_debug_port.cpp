/**
 * @file    esp32_usb_cdc_debug_port.cpp
 * @brief   Hiện thực cổng debug trên TinyUSB CDC-ACM (USB OTG HS của ESP32-P4).
 */
#include "esp32_mcal/esp32_usb_cdc_debug_port.hpp"

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "sdkconfig.h"

#if CONFIG_TINYUSB_CDC_ENABLED
#include "tinyusb.h"
#include "tinyusb_cdc_acm.h"
#include "tinyusb_default_config.h"
#endif

namespace esp32_mcal {

#if CONFIG_TINYUSB_CDC_ENABLED

namespace {

constexpr const char* TAG = "usb_dbg";
constexpr tinyusb_cdcacm_itf_t ITF = TINYUSB_CDC_ACM_0;
constexpr uint32_t WRITE_TIMEOUT_MS = 50U;  /**< Máy tính ngừng đọc -> bỏ dữ liệu thay vì giữ task gọi lâu. */
constexpr uint32_t WRITE_RETRY_MS = 1U;
constexpr size_t USB_TASK_STACK_BYTES = 4096U;
constexpr uint8_t USB_TASK_PRIORITY = 5U;
constexpr int USB_TASK_CORE = 0;            /**< Core 0 (việc nền); UI ở core 1. */

SemaphoreHandle_t s_rx_signal = nullptr;    /**< Báo có dữ liệu mới (từ task TinyUSB). */
SemaphoreHandle_t s_tx_mutex = nullptr;

/**
 * @return Máy tính đang mở cổng. Hỏi TinyUSB (đã enumerate + DTR) thay vì nhớ cờ DTR: rút cáp thì TinyUSB xóa
 *         line state mà không gọi callback, cờ tự nhớ sẽ kẹt ở "đang mở".
 */
bool host_open()
{
    return tud_cdc_n_connected(static_cast<uint8_t>(ITF));
}

/** @brief Rút cáp / bus treo: đánh thức read() để task bridge thấy cổng đã mất ngay. */
void on_usb_event(tinyusb_event_t* p_event, void* p_arg)
{
    (void)p_arg;
    if ((p_event->id == TINYUSB_EVENT_DETACHED) || (p_event->id == TINYUSB_EVENT_SUSPENDED)) {
        (void)xSemaphoreGive(s_rx_signal);
    }
}

void on_rx(int itf, cdcacm_event_t* p_event)
{
    (void)itf;
    (void)p_event;
    (void)xSemaphoreGive(s_rx_signal);
}


} // namespace

common::Status Esp32UsbCdcDebugPort::init()
{
    if (m_is_initialized) {
        return common::Status::ERR_STATE;
    }
    s_rx_signal = xSemaphoreCreateBinary();
    s_tx_mutex = xSemaphoreCreateMutex();
    if ((s_rx_signal == nullptr) || (s_tx_mutex == nullptr)) {
        return common::Status::ERR_NO_MEM;
    }
    tinyusb_config_t usb_cfg = TINYUSB_DEFAULT_CONFIG();
    usb_cfg.port = TINYUSB_PORT_HIGH_SPEED_0;
    usb_cfg.task.size = USB_TASK_STACK_BYTES;
    usb_cfg.task.priority = USB_TASK_PRIORITY;
    usb_cfg.task.xCoreID = USB_TASK_CORE;
    usb_cfg.event_cb = &on_usb_event;
    esp_err_t err = tinyusb_driver_install(&usb_cfg);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "tinyusb_driver_install: %s", esp_err_to_name(err));
        return common::Status::ERR_IO;
    }
    tinyusb_config_cdcacm_t acm_cfg{};
    acm_cfg.cdc_port = ITF;
    acm_cfg.callback_rx = &on_rx;
    err = tinyusb_cdcacm_init(&acm_cfg);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "tinyusb_cdcacm_init: %s", esp_err_to_name(err));
        return common::Status::ERR_IO;
    }
    m_is_initialized = true;
    return common::Status::OK;
}

size_t Esp32UsbCdcDebugPort::read(uint8_t* p_buf, size_t len, uint32_t timeout_ms)
{
    if (!m_is_initialized || (p_buf == nullptr) || (len == 0U)) {
        return 0U;
    }
    size_t got = 0U;
    if ((tinyusb_cdcacm_read(ITF, p_buf, len, &got) == ESP_OK) && (got > 0U)) {
        return got;
    }
    if (xSemaphoreTake(s_rx_signal, pdMS_TO_TICKS(timeout_ms)) != pdTRUE) {
        return 0U;
    }
    got = 0U;
    (void)tinyusb_cdcacm_read(ITF, p_buf, len, &got);
    return got;
}

common::Status Esp32UsbCdcDebugPort::write(const uint8_t* p_data, size_t len)
{
    if (!m_is_initialized) {
        return common::Status::ERR_STATE;
    }
    if (!host_open()) {
        return common::Status::ERR_STATE; // Không ai mở cổng / đã rút cáp: không đổ dữ liệu vào bộ đệm.
    }
    if (xSemaphoreTake(s_tx_mutex, pdMS_TO_TICKS(WRITE_TIMEOUT_MS)) != pdTRUE) {
        return common::Status::ERR_TIMEOUT;
    }
    const TickType_t start = xTaskGetTickCount();
    size_t sent = 0U;
    while (sent < len) {
        const size_t queued = tinyusb_cdcacm_write_queue(ITF, &p_data[sent], len - sent);
        sent += queued;
        if (sent >= len) {
            break;
        }
        if (((xTaskGetTickCount() - start) > pdMS_TO_TICKS(WRITE_TIMEOUT_MS)) || !host_open()) {
            break;
        }
        // Bộ đệm TX đầy: đẩy ra endpoint (không chờ – bản có chờ in cảnh báo mỗi lần hết giờ) rồi nhường CPU.
        (void)tinyusb_cdcacm_write_flush(ITF, 0U);
        vTaskDelay(pdMS_TO_TICKS(WRITE_RETRY_MS));
    }
    (void)tinyusb_cdcacm_write_flush(ITF, 0U); // Không chặn: TinyUSB gửi tiếp phần còn lại.
    (void)xSemaphoreGive(s_tx_mutex);
    return (sent == len) ? common::Status::OK : common::Status::ERR_TIMEOUT;
}

common::Status Esp32UsbCdcDebugPort::write_nowait(const uint8_t* p_data, size_t len)
{
    if (!m_is_initialized || !host_open()) {
        return common::Status::ERR_STATE;
    }
    if (xSemaphoreTake(s_tx_mutex, 0U) != pdTRUE) {
        return common::Status::ERR_FULL;
    }
    common::Status status = common::Status::ERR_FULL;
    if (tud_cdc_n_write_available(static_cast<uint8_t>(ITF)) >= len) {
        const size_t queued = tinyusb_cdcacm_write_queue(ITF, p_data, len);
        (void)tinyusb_cdcacm_write_flush(ITF, 0U);
        status = (queued == len) ? common::Status::OK : common::Status::ERR_IO;
    }
    (void)xSemaphoreGive(s_tx_mutex);
    return status;
}

bool Esp32UsbCdcDebugPort::is_connected() const
{
    return m_is_initialized && host_open();
}

#else // !CONFIG_TINYUSB_CDC_ENABLED – chip không có USB device: cổng không tồn tại.

common::Status Esp32UsbCdcDebugPort::init()
{
    return common::Status::ERR_NOT_SUPPORTED;
}

size_t Esp32UsbCdcDebugPort::read(uint8_t* p_buf, size_t len, uint32_t timeout_ms)
{
    (void)p_buf;
    (void)len;
    (void)timeout_ms;
    return 0U;
}

common::Status Esp32UsbCdcDebugPort::write(const uint8_t* p_data, size_t len)
{
    (void)p_data;
    (void)len;
    return common::Status::ERR_NOT_SUPPORTED;
}

common::Status Esp32UsbCdcDebugPort::write_nowait(const uint8_t* p_data, size_t len)
{
    return write(p_data, len);
}

bool Esp32UsbCdcDebugPort::is_connected() const
{
    return false;
}

#endif

} // namespace esp32_mcal
