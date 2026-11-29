/**
 * @file    storage_keys.hpp
 * @brief   [Private] Danh sách khóa lưu trữ của framework (tập trung để tránh trùng, <= 15 ký tự).
 */
#ifndef FRAMEWORK_STORAGE_KEYS_HPP
#define FRAMEWORK_STORAGE_KEYS_HPP

namespace fw {
namespace storage_key {

constexpr const char* WIFI_SSID = "wifi_ssid";       /**< [Cũ] một mạng – chuyển sang danh sách lúc khởi động. */
constexpr const char* WIFI_PASSWORD = "wifi_pass";   /**< [Cũ] */
constexpr const char* WIFI_SAVED_SSID = "wifi_s";    /**< + chỉ số 0..WIFI_SAVED_MAX-1: SSID mạng đã lưu. */
constexpr const char* WIFI_SAVED_PASS = "wifi_p";    /**< + chỉ số: mật khẩu. */
constexpr const char* WIFI_SAVED_RANK = "wifi_r";    /**< + chỉ số: thứ tự dùng gần nhất (lớn = mới).  */
constexpr const char* UTC_OFFSET_MIN = "tz_offset_min";
constexpr const char* APPS_DISABLED = "apps_disabled"; /**< Id các app bị tắt, cách nhau dấu phẩy. */

} // namespace storage_key
} // namespace fw

#endif /* FRAMEWORK_STORAGE_KEYS_HPP */
