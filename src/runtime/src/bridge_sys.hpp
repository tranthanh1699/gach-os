/**
 * @file    bridge_sys.hpp
 * @brief   [Private] Lệnh introspection của debug bridge (sysinfo, ps, top, heap, memmap, health...).
 */
#ifndef RUNTIME_BRIDGE_SYS_HPP
#define RUNTIME_BRIDGE_SYS_HPP

#include <cstddef>
#include <cstdint>

#include "hal_api/board.hpp"

namespace runtime {

/** @brief Việc chạy trên task UI (stack lớn, được gọi LVGL / mở app). */
using UiFn = void (*)(void* p_ctx);

/**
 * @brief Hẹn fn chạy trên task UI rồi chờ xong (tối đa 5 s).
 * @return false nếu UI không xử lý kịp (treo).
 */
bool bridge_run_on_ui(UiFn fn, void* p_ctx);

/** @brief Nhận một dòng log (không có '\n'). */
using LineFn = void (*)(const char* p_line, void* p_ctx);

/** @brief Duyệt từng dòng của lịch sử log (cũ -> mới). */
void bridge_for_each_log_line(LineFn fn, void* p_ctx);

/**
 * @brief Lệnh quản lý app (`app list|info|launch|stop|restart|kill|install|uninstall|enable|disable|status|logs|
 *        permissions|inspect`).
 * @return false nếu không phải lệnh `app`.
 */
bool bridge_app_command(uint8_t id, size_t argc, char* const p_args[], const hal::Devices& devices);

/** @brief Phiên `gach` mới: thư mục hiện tại về "/". */
void bridge_fs_begin_session(const hal::Devices& devices);

/** @brief Đường dẫn người dùng (tương đối thư mục hiện tại / tuyệt đối) -> tương đối gốc thẻ. */
bool bridge_fs_resolve(const char* p_in, char* p_out, size_t out_len);

/**
 * @brief Lệnh filesystem kiểu Linux (cd pwd ls mkdir rm rmdir cp mv cat head tail stat du df find grep touch tree
 *        mount format).
 * @return false nếu không phải lệnh của nhóm này.
 */
bool bridge_fs_command(uint8_t id, size_t argc, char* const p_args[], const hal::Devices& devices);

/**
 * @brief Lệnh chẩn đoán (log [n] | log filter, trace, event, fault, crash, watchdog).
 * @return false nếu không phải lệnh của nhóm này.
 */
bool bridge_diag_command(uint8_t id, size_t argc, char* const p_args[], const hal::Devices& devices);

/**
 * @brief Lệnh kho trực tuyến (`store url|refresh|list|install`).
 * @return false nếu không phải lệnh `store`.
 */
bool bridge_store_command(uint8_t id, size_t argc, char* const p_args[]);

/**
 * @brief Chạm giả (`input tap|press|swipe|drag`).
 * @return false nếu không phải lệnh `input`.
 */
bool bridge_input_command(uint8_t id, size_t argc, char* const p_args[]);

/** @brief Lệnh `wifi ...` (bridge_wifi.cpp). @return false nếu không phải lệnh wifi. */
bool bridge_wifi_command(uint8_t id, size_t argc, char* const p_args[]);

/** @brief Lệnh `mirror start|stop|key|stat` (bridge_mirror.cpp). @return false nếu không phải lệnh mirror. */
bool bridge_mirror_command(uint8_t id, size_t argc, char* const p_args[], const hal::Devices& devices);

/** @brief Dừng phản chiếu màn hình (mất phiên / lệnh stop). */
void bridge_mirror_stop();

/** @brief Việc định kỳ của lệnh input (trả quyền cảm ứng thật sau `input up`). Gọi mỗi vòng của task bridge. */
void bridge_input_poll();

/** @brief Thả chạm giả ngay và trả quyền cho cảm ứng thật (mirror dừng / mất phiên). */
void bridge_input_release();

/** @brief Gửi một dòng kết quả (khung TEXT) của lệnh id. */
void bridge_text(uint8_t id, const char* p_text);

/** @brief Kết thúc lệnh id (khung RESP). */
void bridge_resp(uint8_t id, bool is_ok, const char* p_text);

/**
 * @brief Gửi một khung thô (đóng khung COBS + CRC) qua cổng đang có phiên.
 * @param[in] lock_timeout_ms Chờ khóa TX tối đa (0 = không chờ, dùng cho luồng hình).
 * @return false nếu cổng bận / lỗi / len > bridge_max_data().
 */
bool bridge_send(uint8_t type, uint8_t id, const uint8_t* p_data, size_t len, uint32_t lock_timeout_ms);

/** @return Dữ liệu tối đa mỗi khung trên cổng đang dùng (UART 256, USB 4096). */
size_t bridge_max_data();

/** @brief Chờ ACK (khung 0x03) của máy tính cho đoạn id – cơ chế dừng-và-chờ của pull. Chỉ gọi từ task bridge. */
bool bridge_wait_ack(uint8_t id, uint32_t timeout_ms);

/**
 * @brief Xử lý lệnh introspection.
 * @return false nếu không phải lệnh của nhóm này (bridge xử lý tiếp / báo unknown).
 */
bool bridge_sys_command(uint8_t id, size_t argc, char* const p_args[], const hal::Devices& devices);


} // namespace runtime

#endif /* RUNTIME_BRIDGE_SYS_HPP */
