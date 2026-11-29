/**
 * @file    wifi_service.hpp
 * @brief   Dịch vụ Wi-Fi cho app: quét, kết nối, nhớ nhiều mạng đã từng kết nối được (tối đa
 *          config::WIFI_SAVED_MAX), tự kết nối mạng đã biết có sóng mạnh nhất khi khởi động / mất kết nối.
 *
 * @note    Chỉ dùng trong UI task. Trạng thái được cập nhật bởi framework mỗi config::NET_POLL_PERIOD_MS.
 */
#ifndef FRAMEWORK_WIFI_SERVICE_HPP
#define FRAMEWORK_WIFI_SERVICE_HPP

#include <cstddef>
#include <cstdint>

#include "common/non_copyable.hpp"
#include "common/status.hpp"
#include "framework/config.hpp"

namespace hal {
struct Devices;
struct WifiAp;
} // namespace hal

namespace fw {

constexpr size_t WIFI_SSID_BUF_LEN = 33U;     /**< 32 ký tự + '\0'. */
constexpr size_t WIFI_PASSWORD_BUF_LEN = 65U; /**< 64 ký tự + '\0'. */
constexpr size_t IP_ADDRESS_BUF_LEN = 16U;    /**< "255.255.255.255" + '\0'. */

/** @brief Trạng thái Wi-Fi hiển thị cho app. */
enum class WifiStatus : uint8_t {
    UNAVAILABLE,  /**< Board không có Wi-Fi. */
    DISCONNECTED,
    CONNECTING,
    CONNECTED,
    FAILED        /**< Sai mật khẩu / không tìm thấy mạng. */
};

/** @brief Một mạng tìm thấy (đã lọc trùng SSID, giữ RSSI mạnh nhất). */
struct WifiNetwork {
    char ssid[WIFI_SSID_BUF_LEN];
    int8_t rssi;
    bool secure;
};

/** @brief Dịch vụ Wi-Fi. */
class WifiService : private common::NonCopyable {
public:
    WifiService();

    /** @return true nếu board có Wi-Fi. */
    bool is_available() const;

    /** @return Trạng thái hiện tại. */
    WifiStatus status() const { return m_status; }

    /** @brief Quét mạng (không chặn). Kết quả có khi scan_generation() thay đổi. */
    common::Status scan();

    /** @return true khi đang quét. */
    bool is_scanning() const;

    /** @return Bộ đếm tăng mỗi khi danh sách mạng được cập nhật. */
    uint32_t scan_generation() const { return m_scan_generation; }

    /** @return Số mạng trong danh sách. */
    size_t network_count() const { return m_network_count; }

    /** @return Mạng thứ `index`, NULL nếu ngoài dải. */
    const WifiNetwork* network_at(size_t index) const;

    /**
     * @brief Kết nối (không chặn).
     * @param[in] p_ssid     SSID.
     * @param[in] p_password Mật khẩu ("" cho mạng mở).
     * @param[in] remember   Lưu vào bộ nhớ bền khi kết nối THÀNH CÔNG để tự kết nối lần sau.
     */
    common::Status connect(const char* p_ssid, const char* p_password, bool remember);

    /**
     * @brief Ngắt kết nối. Tạm dừng tự kết nối tới khi người dùng chọn mạng (hoặc khởi động lại).
     * @param[in] forget Đồng thời quên mạng đang dùng.
     */
    common::Status disconnect(bool forget);

    /** @return Số mạng đã lưu. */
    size_t saved_count() const { return m_saved_count; }

    /** @return SSID mạng đã lưu thứ `index` (mới dùng gần nhất trước), NULL nếu ngoài dải. */
    const char* saved_at(size_t index) const;

    /** @return true nếu SSID nằm trong danh sách đã lưu. */
    bool is_saved(const char* p_ssid) const;

    /** @brief Kết nối mạng đã lưu bằng mật khẩu đã nhớ. @return ERR_NOT_FOUND nếu chưa lưu. */
    common::Status connect_saved(const char* p_ssid);

    /**
     * @brief Lưu sẵn một mạng (không kết nối) làm mạng dùng gần nhất – VD cài Wi-Fi từ máy tính (`gach wifi save`).
     * @param[in] p_password Mật khẩu ("" cho mạng mở).
     */
    common::Status save_network(const char* p_ssid, const char* p_password);

    /** @brief Quên một mạng đã lưu (xóa mật khẩu khỏi bộ nhớ bền). */
    common::Status forget(const char* p_ssid);

    /** @return SSID đang kết nối / đang thử ("" nếu không có). */
    const char* current_ssid() const { return m_ssid; }

    /**
     * @brief Cường độ sóng của mạng đang kết nối (dBm).
     * @note Có thể chậm vài ms (P4: hỏi chip Wi-Fi phụ qua RPC) – đừng gọi mỗi khung hình.
     * @return false nếu chưa kết nối / không hỗ trợ.
     */
    bool link_rssi(int8_t& rssi) const;

    /** @brief Địa chỉ IP hiện tại. @return false nếu chưa có. */
    bool ip_address(char* p_buf, size_t buf_len) const;

    /** @brief [Nội bộ framework] Gắn thiết bị. */
    void bind(const hal::Devices& devices) { m_p_devices = &devices; }

    /** @brief [Nội bộ framework] Nạp mạng đã lưu và bắt đầu tự kết nối (nếu có). */
    void start();

    /**
     * @brief [Nội bộ framework] Đồng bộ trạng thái từ HAL. Gọi định kỳ trong UI task.
     * @return true đúng một lần tại thời điểm vừa kết nối thành công (cạnh lên).
     */
    bool poll();

private:
    /** @brief Một mạng đã lưu (mật khẩu chỉ đọc từ NVS khi cần). */
    struct SavedNetwork {
        char ssid[WIFI_SSID_BUF_LEN];
        int32_t rank;   /**< Lớn hơn = dùng gần hơn. */
        uint8_t slot;   /**< Ô lưu trong NVS. */
    };

    void refresh_networks();
    void log_transition(WifiStatus previous) const;
    void save_credentials();
    void store_network(const char* p_ssid, const char* p_password);
    void load_saved();
    void migrate_legacy();
    void sort_saved();
    int find_saved(const char* p_ssid) const;
    bool read_password(uint8_t slot, char* p_out, size_t out_len) const;
    void auto_step(WifiStatus previous);
    bool auto_try_next();
    common::Status start_connect(const char* p_ssid, const char* p_password, bool remember);

    SavedNetwork m_saved[config::WIFI_SAVED_MAX];
    size_t m_saved_count;
    bool m_auto_enabled;        /**< Tắt khi người dùng chủ động ngắt. */
    bool m_auto_scanning;       /**< Đang chờ kết quả quét của tự kết nối. */
    bool m_auto_connecting;     /**< Lần kết nối hiện tại do tự kết nối khởi phát. */
    uint32_t m_auto_tried;      /**< Bit theo ô NVS: đã thử trong vòng hiện tại. */
    uint32_t m_auto_next_ms;    /**< Thời điểm quét lại (0 = ngay khi rảnh). */
    uint32_t m_auto_scan_gen;   /**< scan_generation lúc tự kết nối bắt đầu quét. */
    uint32_t m_auto_scan_start_ms;

    const hal::Devices* m_p_devices;
    WifiStatus m_status;
    WifiNetwork m_networks[config::WIFI_MAX_NETWORKS];
    size_t m_network_count;
    uint32_t m_hal_scan_generation;
    uint32_t m_scan_generation;
    char m_ssid[WIFI_SSID_BUF_LEN];
    char m_pending_password[WIFI_PASSWORD_BUF_LEN];
    bool m_remember_pending;
};

static_assert(config::WIFI_SAVED_MAX <= 32U, "m_auto_tried là mặt nạ 32 bit");

} // namespace fw

#endif /* FRAMEWORK_WIFI_SERVICE_HPP */
