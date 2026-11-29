/**
 * @file    bridge_wifi.cpp
 * @brief   Lệnh `wifi` của debug bridge: trạng thái, mạng đã lưu, lưu / quên / kết nối (cài Wi-Fi từ máy tính).
 *
 * WifiService chỉ dùng trong UI task -> mọi lệnh giữ fw::UiLock. SSID / mật khẩu không có dấu cách (bridge tách
 * tham số theo dấu cách).
 */
#include <cstdio>
#include <cstring>

#include "bridge_sys.hpp"
#include "framework/services.hpp"
#include "framework/system.hpp"
#include "framework/ui_lock.hpp"
#include "framework/wifi_service.hpp"

namespace runtime {

namespace {

constexpr size_t TEXT_LEN = 160U;

const char* status_text(fw::WifiStatus status)
{
    switch (status) {
    case fw::WifiStatus::UNAVAILABLE: return "unavailable";
    case fw::WifiStatus::CONNECTING: return "connecting";
    case fw::WifiStatus::CONNECTED: return "connected";
    case fw::WifiStatus::FAILED: return "failed";
    case fw::WifiStatus::DISCONNECTED:
    default: return "disconnected";
    }
}

void cmd_status(uint8_t id)
{
    char text[TEXT_LEN];
    {
        fw::UiLock lock;
        const fw::WifiService& wifi = fw::services().wifi();
        char ip[fw::IP_ADDRESS_BUF_LEN] = {};
        (void)wifi.ip_address(ip, sizeof(ip));
        (void)std::snprintf(text, sizeof(text), "%s ssid=%s ip=%s saved=%u", status_text(wifi.status()),
                            (wifi.current_ssid()[0] != '\0') ? wifi.current_ssid() : "-", (ip[0] != '\0') ? ip : "-",
                            static_cast<unsigned>(wifi.saved_count()));
    }
    bridge_resp(id, true, text);
}

void cmd_saved(uint8_t id)
{
    char lines[fw::config::WIFI_SAVED_MAX][fw::WIFI_SSID_BUF_LEN] = {};
    size_t count = 0U;
    {
        fw::UiLock lock;
        const fw::WifiService& wifi = fw::services().wifi();
        for (; count < wifi.saved_count(); ++count) {
            (void)std::snprintf(lines[count], sizeof(lines[count]), "%s", wifi.saved_at(count));
        }
    }
    for (size_t index = 0U; index < count; ++index) {
        bridge_text(id, lines[index]); // Gửi ngoài khóa: không giữ UI chờ cổng USB/UART.
    }
    bridge_resp(id, true, (count == 0U) ? "no saved networks" : nullptr);
}

} // namespace

bool bridge_wifi_command(uint8_t id, size_t argc, char* const p_args[])
{
    if ((argc == 0U) || (std::strcmp(p_args[0], "wifi") != 0)) {
        return false;
    }
    const char* const p_sub = (argc > 1U) ? p_args[1] : "status";
    const char* const p_ssid = (argc > 2U) ? p_args[2] : nullptr;
    const char* const p_pass = (argc > 3U) ? p_args[3] : "";
    common::Status status = common::Status::OK;
    if (std::strcmp(p_sub, "status") == 0) {
        cmd_status(id);
        return true;
    }
    if (std::strcmp(p_sub, "saved") == 0) {
        cmd_saved(id);
        return true;
    }
    if ((p_ssid == nullptr) && (std::strcmp(p_sub, "disconnect") != 0)) {
        bridge_resp(id, false, "usage: wifi [status] | saved | save <ssid> [pass] | forget <ssid> | "
                               "connect <ssid> [pass] | disconnect");
        return true;
    }
    {
        fw::UiLock lock;
        fw::WifiService& wifi = fw::services().wifi();
        if (std::strcmp(p_sub, "save") == 0) {
            status = wifi.save_network(p_ssid, p_pass);
        } else if (std::strcmp(p_sub, "forget") == 0) {
            status = wifi.forget(p_ssid);
        } else if (std::strcmp(p_sub, "connect") == 0) {
            status = ((argc <= 3U) && wifi.is_saved(p_ssid)) ? wifi.connect_saved(p_ssid)
                                                              : wifi.connect(p_ssid, p_pass, true);
        } else if (std::strcmp(p_sub, "disconnect") == 0) {
            status = wifi.disconnect(false);
        } else {
            status = common::Status::ERR_PARAM;
        }
    }
    bridge_resp(id, common::is_ok(status), common::is_ok(status) ? nullptr : "failed (unknown ssid / bad args?)");
    return true;
}

} // namespace runtime
