/**
 * @file    wifi_service.cpp
 * @brief   Hiện thực dịch vụ Wi-Fi.
 */
#include "framework/wifi_service.hpp"

#include <cstdio>
#include <cstring>

#include "common/event.hpp"
#include "common/log.hpp"
#include "common/string_utils.hpp"
#include "hal_api/board.hpp"
#include "osal/osal.hpp"
#include "storage_keys.hpp"

namespace fw {

namespace {
constexpr const char* TAG = "wifi";
constexpr size_t KEY_BUF_LEN = 16U;               /**< Khóa NVS tối đa 15 ký tự. */
constexpr uint32_t AUTO_SCAN_TIMEOUT_MS = 15000U; /**< Lần quét của tự kết nối không về kết quả: bỏ, thử lại sau. */

void make_key(char* p_out, const char* p_prefix, size_t index)
{
    (void)std::snprintf(p_out, KEY_BUF_LEN, "%s%u", p_prefix, static_cast<unsigned>(index));
}

/** @return true khi `deadline` đã tới (so sánh an toàn khi tick quay vòng). */
bool reached(uint32_t now, uint32_t deadline)
{
    return static_cast<int32_t>(now - deadline) >= 0;
}

WifiStatus to_status(hal::WifiState state)
{
    switch (state) {
    case hal::WifiState::CONNECTING:
        return WifiStatus::CONNECTING;
    case hal::WifiState::CONNECTED:
        return WifiStatus::CONNECTED;
    case hal::WifiState::FAILED:
        return WifiStatus::FAILED;
    case hal::WifiState::DISCONNECTED:
    default:
        return WifiStatus::DISCONNECTED;
    }
}

} // namespace

WifiService::WifiService()
    : m_saved{}, m_saved_count(0U), m_auto_enabled(false), m_auto_scanning(false), m_auto_connecting(false),
      m_auto_tried(0U), m_auto_next_ms(0U), m_auto_scan_gen(0U), m_auto_scan_start_ms(0U), m_p_devices(nullptr),
      m_status(WifiStatus::UNAVAILABLE), m_networks{}, m_network_count(0U), m_hal_scan_generation(0U),
      m_scan_generation(0U), m_ssid{}, m_pending_password{}, m_remember_pending(false)
{
}

bool WifiService::is_available() const
{
    return (m_p_devices != nullptr) && (m_p_devices->p_wifi != nullptr);
}

common::Status WifiService::scan()
{
    return is_available() ? m_p_devices->p_wifi->start_scan() : common::Status::ERR_NOT_SUPPORTED;
}

bool WifiService::is_scanning() const
{
    return is_available() && m_p_devices->p_wifi->is_scanning();
}

const WifiNetwork* WifiService::network_at(size_t index) const
{
    return (index < m_network_count) ? &m_networks[index] : nullptr;
}

common::Status WifiService::connect(const char* p_ssid, const char* p_password, bool remember)
{
    // Người dùng chọn mạng: bật lại tự kết nối, nhưng không chen ngang lần thử này.
    m_auto_enabled = true;
    m_auto_connecting = false;
    m_auto_scanning = false;
    m_auto_next_ms = osal::tick_ms() + config::WIFI_AUTO_RETRY_MS;
    return start_connect(p_ssid, p_password, remember);
}

common::Status WifiService::start_connect(const char* p_ssid, const char* p_password, bool remember)
{
    if (!is_available()) {
        return common::Status::ERR_NOT_SUPPORTED;
    }
    if ((p_ssid == nullptr) || (p_ssid[0] == '\0') || (std::strlen(p_ssid) > hal::WIFI_SSID_MAX_LEN) ||
        ((p_password != nullptr) && (std::strlen(p_password) > hal::WIFI_PASSWORD_MAX_LEN))) {
        return common::Status::ERR_PARAM;
    }
    const common::Status status = m_p_devices->p_wifi->connect(p_ssid, (p_password != nullptr) ? p_password : "");
    if (common::is_ok(status)) {
        (void)common::copy_string(m_ssid, sizeof(m_ssid), p_ssid);
        (void)common::copy_string(m_pending_password, sizeof(m_pending_password), p_password);
        m_remember_pending = remember;
        m_status = WifiStatus::CONNECTING;
    }
    return status;
}

common::Status WifiService::disconnect(bool forget)
{
    if (!is_available()) {
        return common::Status::ERR_NOT_SUPPORTED;
    }
    m_remember_pending = false;
    m_auto_enabled = false; // Người dùng chủ động ngắt: không tự kết nối lại tới khi họ chọn mạng.
    m_auto_connecting = false;
    m_auto_scanning = false;
    if (forget && (m_ssid[0] != '\0')) {
        (void)this->forget(m_ssid);
    }
    const common::Status status = m_p_devices->p_wifi->disconnect();
    if (common::is_ok(status)) {
        m_ssid[0] = '\0';
        m_status = WifiStatus::DISCONNECTED;
    }
    return status;
}

bool WifiService::link_rssi(int8_t& rssi) const
{
    return is_available() && (m_status == WifiStatus::CONNECTED) && m_p_devices->p_wifi->link_rssi(rssi);
}

bool WifiService::ip_address(char* p_buf, size_t buf_len) const
{
    return is_available() && m_p_devices->p_wifi->ip_address(p_buf, buf_len);
}

void WifiService::start()
{
    if (!is_available()) {
        m_status = WifiStatus::UNAVAILABLE;
        return;
    }
    m_status = WifiStatus::DISCONNECTED;
    load_saved();
    migrate_legacy();
    m_auto_enabled = true;
    m_auto_next_ms = osal::tick_ms();
    LOGI(TAG, "%u saved network(s)", static_cast<unsigned>(m_saved_count));
    if (m_saved_count == 0U) {
        return;
    }
    // Đường nhanh: thử ngay mạng dùng gần nhất (thường đang ở chỗ quen). Hỏng -> quét và chọn mạng đã biết mạnh nhất.
    char password[WIFI_PASSWORD_BUF_LEN] = {};
    (void)read_password(m_saved[0].slot, password, sizeof(password));
    if (common::is_ok(start_connect(m_saved[0].ssid, password, false))) {
        m_auto_connecting = true;
        m_auto_tried = 1UL << m_saved[0].slot;
        LOGI(TAG, "auto-connect to last network '%s'", m_saved[0].ssid);
    }
    (void)std::memset(password, 0, sizeof(password));
}

bool WifiService::poll()
{
    if (!is_available()) {
        return false;
    }
    const uint32_t generation = m_p_devices->p_wifi->scan_generation();
    if (generation != m_hal_scan_generation) {
        m_hal_scan_generation = generation;
        refresh_networks();
    }

    const WifiStatus previous = m_status;
    m_status = to_status(m_p_devices->p_wifi->state());
    if (m_status != previous) {
        log_transition(previous);
    }
    const bool just_connected = (m_status == WifiStatus::CONNECTED) && (previous != WifiStatus::CONNECTED);
    if (just_connected && (m_remember_pending || is_saved(m_ssid))) {
        save_credentials(); // Mạng mới: lưu mật khẩu; mạng đã biết: đánh dấu dùng gần nhất.
    }
    auto_step(previous);
    if (m_status != WifiStatus::CONNECTING) {
        // Không giữ mật khẩu trong RAM lâu hơn cần thiết.
        (void)std::memset(m_pending_password, 0, sizeof(m_pending_password));
        m_remember_pending = false;
    }
    return just_connected;
}

void WifiService::log_transition(WifiStatus previous) const
{
    char ip[IP_ADDRESS_BUF_LEN] = {};
    switch (m_status) {
    case WifiStatus::CONNECTED:
        (void)ip_address(ip, sizeof(ip));
        EVENT_I("wifi", "connected to '%s', ip %s", m_ssid, ip);
        break;
    case WifiStatus::FAILED:
        EVENT_W("wifi", "connect to '%s' failed", m_ssid);
        break;
    case WifiStatus::DISCONNECTED:
        if (previous == WifiStatus::CONNECTED) {
            EVENT_I("wifi", "disconnected from '%s'", m_ssid);
        }
        break;
    case WifiStatus::CONNECTING:
        LOGI(TAG, "connecting to '%s'", m_ssid);
        break;
    default:
        break;
    }
}

void WifiService::refresh_networks()
{
    hal::WifiAp results[config::WIFI_MAX_NETWORKS] = {};
    const size_t found = m_p_devices->p_wifi->scan_results(results, config::WIFI_MAX_NETWORKS);

    m_network_count = 0U;
    for (size_t index = 0U; index < found; ++index) {
        const hal::WifiAp& ap = results[index];
        bool duplicate = (ap.ssid[0] == '\0'); // Bỏ mạng ẩn SSID.
        for (size_t kept = 0U; (kept < m_network_count) && !duplicate; ++kept) {
            duplicate = (std::strcmp(m_networks[kept].ssid, ap.ssid) == 0);
        }
        if (!duplicate) {
            // Kết quả HAL đã sắp theo RSSI giảm dần -> bản đầu tiên là mạnh nhất.
            WifiNetwork& net = m_networks[m_network_count];
            (void)common::copy_string(net.ssid, sizeof(net.ssid), ap.ssid);
            net.rssi = ap.rssi;
            net.secure = ap.secure;
            m_network_count++;
        }
    }
    m_scan_generation++;
    LOGD(TAG, "scan: %u network(s)", static_cast<unsigned>(m_network_count));
}

void WifiService::save_credentials()
{
    store_network(m_ssid, m_remember_pending ? m_pending_password : nullptr);
}

common::Status WifiService::save_network(const char* p_ssid, const char* p_password)
{
    if ((m_p_devices == nullptr) || (m_p_devices->p_storage == nullptr)) {
        return common::Status::ERR_NOT_SUPPORTED;
    }
    if ((p_ssid == nullptr) || (p_ssid[0] == '\0') || (std::strlen(p_ssid) > hal::WIFI_SSID_MAX_LEN) ||
        (p_password == nullptr) || (std::strlen(p_password) > hal::WIFI_PASSWORD_MAX_LEN)) {
        return common::Status::ERR_PARAM;
    }
    store_network(p_ssid, p_password);
    return common::Status::OK;
}

void WifiService::store_network(const char* p_ssid, const char* p_password)
{
    hal::IKeyValueStore* const p_store = m_p_devices->p_storage;
    if ((p_store == nullptr) || (p_ssid[0] == '\0')) {
        return;
    }
    int32_t top_rank = 0;
    for (size_t index = 0U; index < m_saved_count; ++index) {
        top_rank = (m_saved[index].rank > top_rank) ? m_saved[index].rank : top_rank;
    }
    const int existing = find_saved(p_ssid);
    uint8_t slot = 0U;
    if (existing >= 0) {
        slot = m_saved[existing].slot;
    } else if (m_saved_count < config::WIFI_SAVED_MAX) {
        bool used[config::WIFI_SAVED_MAX] = {};
        for (size_t index = 0U; index < m_saved_count; ++index) {
            used[m_saved[index].slot] = true;
        }
        while (used[slot]) {
            ++slot;
        }
    } else {
        slot = m_saved[m_saved_count - 1U].slot; // Đầy: thay mạng lâu không dùng nhất.
    }
    char key[KEY_BUF_LEN];
    make_key(key, storage_key::WIFI_SAVED_SSID, slot);
    (void)p_store->set_string(key, p_ssid);
    if (p_password != nullptr) { // nullptr: mạng đã biết, giữ mật khẩu cũ (chỉ đánh dấu dùng gần nhất).
        make_key(key, storage_key::WIFI_SAVED_PASS, slot);
        (void)p_store->set_string(key, p_password);
    }
    make_key(key, storage_key::WIFI_SAVED_RANK, slot);
    (void)p_store->set_i32(key, top_rank + 1);
    load_saved();
}

void WifiService::load_saved()
{
    m_saved_count = 0U;
    hal::IKeyValueStore* const p_store = m_p_devices->p_storage;
    if (p_store == nullptr) {
        return;
    }
    char key[KEY_BUF_LEN];
    for (size_t slot = 0U; slot < config::WIFI_SAVED_MAX; ++slot) {
        SavedNetwork& entry = m_saved[m_saved_count];
        make_key(key, storage_key::WIFI_SAVED_SSID, slot);
        if (!common::is_ok(p_store->get_string(key, entry.ssid, sizeof(entry.ssid))) || (entry.ssid[0] == '\0')) {
            continue;
        }
        make_key(key, storage_key::WIFI_SAVED_RANK, slot);
        entry.rank = 0;
        (void)p_store->get_i32(key, entry.rank);
        entry.slot = static_cast<uint8_t>(slot);
        m_saved_count++;
    }
    sort_saved();
}

void WifiService::migrate_legacy()
{
    hal::IKeyValueStore* const p_store = m_p_devices->p_storage;
    if (p_store == nullptr) {
        return;
    }
    char ssid[WIFI_SSID_BUF_LEN] = {};
    if (!common::is_ok(p_store->get_string(storage_key::WIFI_SSID, ssid, sizeof(ssid))) || (ssid[0] == '\0')) {
        return;
    }
    // Bản cũ chỉ nhớ một mạng: đưa vào danh sách rồi xóa khóa cũ.
    (void)common::copy_string(m_ssid, sizeof(m_ssid), ssid);
    (void)p_store->get_string(storage_key::WIFI_PASSWORD, m_pending_password, sizeof(m_pending_password));
    m_remember_pending = true;
    save_credentials();
    m_remember_pending = false;
    (void)std::memset(m_pending_password, 0, sizeof(m_pending_password));
    m_ssid[0] = '\0';
    (void)p_store->erase(storage_key::WIFI_SSID);
    (void)p_store->erase(storage_key::WIFI_PASSWORD);
    LOGI(TAG, "migrated saved network '%s'", ssid);
}

void WifiService::sort_saved()
{
    for (size_t index = 1U; index < m_saved_count; ++index) { // Chèn (tối đa WIFI_SAVED_MAX phần tử).
        const SavedNetwork entry = m_saved[index];
        size_t pos = index;
        while ((pos > 0U) && (m_saved[pos - 1U].rank < entry.rank)) {
            m_saved[pos] = m_saved[pos - 1U];
            --pos;
        }
        m_saved[pos] = entry;
    }
}

int WifiService::find_saved(const char* p_ssid) const
{
    for (size_t index = 0U; (p_ssid != nullptr) && (index < m_saved_count); ++index) {
        if (std::strcmp(m_saved[index].ssid, p_ssid) == 0) {
            return static_cast<int>(index);
        }
    }
    return -1;
}

bool WifiService::read_password(uint8_t slot, char* p_out, size_t out_len) const
{
    hal::IKeyValueStore* const p_store = m_p_devices->p_storage;
    char key[KEY_BUF_LEN];
    make_key(key, storage_key::WIFI_SAVED_PASS, slot);
    p_out[0] = '\0';
    return (p_store != nullptr) && common::is_ok(p_store->get_string(key, p_out, out_len));
}

const char* WifiService::saved_at(size_t index) const
{
    return (index < m_saved_count) ? m_saved[index].ssid : nullptr;
}

bool WifiService::is_saved(const char* p_ssid) const
{
    return find_saved(p_ssid) >= 0;
}

common::Status WifiService::connect_saved(const char* p_ssid)
{
    const int index = find_saved(p_ssid);
    if (index < 0) {
        return common::Status::ERR_NOT_FOUND;
    }
    char password[WIFI_PASSWORD_BUF_LEN] = {};
    (void)read_password(m_saved[index].slot, password, sizeof(password));
    const common::Status status = connect(p_ssid, password, false);
    (void)std::memset(password, 0, sizeof(password));
    return status;
}

common::Status WifiService::forget(const char* p_ssid)
{
    const int index = find_saved(p_ssid);
    hal::IKeyValueStore* const p_store = (m_p_devices != nullptr) ? m_p_devices->p_storage : nullptr;
    if ((index < 0) || (p_store == nullptr)) {
        return common::Status::ERR_NOT_FOUND;
    }
    const uint8_t slot = m_saved[index].slot;
    char key[KEY_BUF_LEN];
    make_key(key, storage_key::WIFI_SAVED_SSID, slot);
    (void)p_store->erase(key);
    make_key(key, storage_key::WIFI_SAVED_PASS, slot);
    (void)p_store->erase(key);
    make_key(key, storage_key::WIFI_SAVED_RANK, slot);
    (void)p_store->erase(key);
    EVENT_I("wifi", "forgot network '%s'", p_ssid);
    load_saved();
    return common::Status::OK;
}

bool WifiService::auto_try_next()
{
    // Kết quả quét đã sắp theo RSSI giảm dần: mạng đã biết đầu tiên chưa thử là mạnh nhất.
    for (size_t index = 0U; index < m_network_count; ++index) {
        const int saved = find_saved(m_networks[index].ssid);
        if (saved < 0) {
            continue;
        }
        const uint32_t bit = 1UL << m_saved[saved].slot;
        if ((m_auto_tried & bit) != 0U) {
            continue;
        }
        m_auto_tried |= bit;
        char password[WIFI_PASSWORD_BUF_LEN] = {};
        (void)read_password(m_saved[saved].slot, password, sizeof(password));
        LOGI(TAG, "auto-connect to known network '%s' (%d dBm)", m_networks[index].ssid,
             static_cast<int>(m_networks[index].rssi));
        const bool is_started = common::is_ok(start_connect(m_networks[index].ssid, password, false));
        (void)std::memset(password, 0, sizeof(password));
        if (is_started) {
            m_auto_connecting = true;
            return true;
        }
    }
    return false;
}

void WifiService::auto_step(WifiStatus previous)
{
    (void)previous;
    if (!m_auto_enabled || (m_saved_count == 0U)) {
        return;
    }
    const uint32_t now = osal::tick_ms();
    if (m_status == WifiStatus::CONNECTED) {
        m_auto_connecting = false;
        m_auto_scanning = false;
        m_auto_tried = 0U;
        m_auto_next_ms = now; // Mất kết nối sau này: quét lại ngay.
        return;
    }
    if (m_status == WifiStatus::CONNECTING) {
        return; // Driver đang thử (kể cả tự thử lại khi mất sóng).
    }
    if (m_auto_connecting) { // Lần tự kết nối vừa thất bại: thử mạng đã biết kế tiếp trong lần quét này.
        m_auto_connecting = false;
        if (!auto_try_next()) {
            // Chưa quét lần nào (đường nhanh lúc khởi động hỏng): quét ngay, giữ đánh dấu mạng vừa thử.
            const bool has_scan = (m_scan_generation != 0U);
            m_auto_tried = has_scan ? 0U : m_auto_tried;
            m_auto_next_ms = has_scan ? (now + config::WIFI_AUTO_RETRY_MS) : now;
        }
        return;
    }
    if (m_auto_scanning) {
        if (m_scan_generation != m_auto_scan_gen) {
            m_auto_scanning = false;
            if (!auto_try_next()) {
                m_auto_tried = 0U;
                m_auto_next_ms = now + config::WIFI_AUTO_RETRY_MS;
            }
        } else if (reached(now, m_auto_scan_start_ms + AUTO_SCAN_TIMEOUT_MS)) {
            m_auto_scanning = false;
            m_auto_next_ms = now + config::WIFI_AUTO_RETRY_MS;
        }
        return;
    }
    if (reached(now, m_auto_next_ms) && common::is_ok(scan())) {
        m_auto_scanning = true;
        m_auto_scan_gen = m_scan_generation;
        m_auto_scan_start_ms = now;
    }
}

} // namespace fw
