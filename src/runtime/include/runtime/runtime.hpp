/**
 * @file    runtime.hpp
 * @brief   Runtime app cài thêm (gói .gapp chạy trên máy ảo Lua) – API public.
 *
 * Bố cục trên filesystem (thẻ SD):
 *   install/<tên>.gapp     gói chờ cài (chép từ PC hoặc tải về); cài xong sẽ bị xóa
 *   apps/<id>/             app đã cài: manifest.ini, entry .lua, data.ini (gach.storage)
 */
#ifndef RUNTIME_RUNTIME_HPP
#define RUNTIME_RUNTIME_HPP

#include <cstddef>

#include "common/status.hpp"

namespace hal {
struct Devices;
class IFileSystem;
}
namespace fw {
class AppManager;
}

namespace runtime {

constexpr size_t MAX_PACKAGES = 128U;      /**< Số app cài thêm tối đa (mỗi slot ~0.2 KiB RAM tĩnh + 64 B bộ đệm quét). */
constexpr size_t PACKAGE_ID_BUF_LEN = 32U; /**< Id gói tối đa 31 ký tự + ký tự kết thúc. */

/** @brief Thông tin hiển thị của một gói đã cài. */
struct PackageView {
    const char* p_id;
    const char* p_name;
    const char* p_version;
};

/** @brief Chi tiết manifest của một gói đã cài. */
struct PackageDetails {
    const char* p_id;
    const char* p_name;
    const char* p_version;
    const char* p_entry;
    const char* p_icon;
    uint8_t sdk;
    bool can_storage; /**< permissions=storage */
    bool can_network; /**< permissions=network */
};

/** @brief Trạng thái máy ảo Lua (một app script chạy tại một thời điểm). */
struct ScriptStats {
    bool is_running;      /**< Có app script đang mở. */
    const char* p_app_id; /**< Id app đang chạy ("" nếu không có). */
    bool is_faulted;      /**< App đang hiện màn hình lỗi. */
    const char* p_error;  /**< Lỗi gần nhất của app ("" nếu không có). */
    size_t mem_used;      /**< Byte arena Lua đang dùng. */
    size_t mem_peak;
    size_t mem_capacity;
    size_t widgets;       /**< Widget app đã tạo còn sống. */
    size_t timers;
    size_t handlers;      /**< Callback gach.ui.on. */
};

/** @return true nếu id là gói đã cài; điền details (chuỗi trỏ vào bộ nhớ runtime, dùng ngay). */
bool package_details(const char* p_id, PackageDetails& details);

/** @param[out] stats Trạng thái máy ảo Lua hiện tại. */
void script_stats(ScriptStats& stats);

/**
 * @brief Đánh dấu app script đang chạy (nếu đúng id) là bị buộc dừng: lần đóng kế tiếp KHÔNG chạy on_pause /
 *        on_destroy của app (dùng khi app treo / lỗi). Gọi từ UI task, ngay trước AppManager::close().
 * @return false nếu app đó không phải app script đang chạy.
 */
bool script_mark_killed(const char* p_id);

/** @brief Cắm backend trace + sổ sự kiện. Gọi đầu tiên trong entry point (trước mọi log / sự kiện). */
void diag_install();

/** @brief Sau board_init: nạp sổ lỗi (NVS), ghi lỗi nếu lần reset vừa rồi bất thường / có core dump. */
void diag_boot(const hal::Devices& devices);

/** @brief Ghi một lỗi vào sổ lỗi bền (`gach fault list`). code: "reset", "script", "install"... */
void fault_record(const char* p_code, const char* p_text);

/**
 * @brief Khởi tạo runtime: cài các gói chờ trong install/, đăng ký mọi app trong apps/.
 * @note  Gọi từ entry point của platform, trước fw::start().
 * @return ERR_NOT_SUPPORTED nếu board không có filesystem hoặc arena.
 */
common::Status init(const hal::Devices& devices, fw::AppManager& apps);

/** @return true nếu runtime dùng được (có thẻ nhớ + arena). */
bool is_available();

/** @return Số gói đã cài. */
size_t package_count();

/** @brief Thông tin gói thứ `index`. @return false nếu ngoài dải. */
bool package_at(size_t index, PackageView& out);

/**
 * @brief Cài mọi gói .gapp đang chờ trong install/ (chạy trong UI task, có thể mất vài giây).
 * @param[out] installed Số gói cài thành công.
 * @return OK nếu không có lỗi; lỗi đầu tiên gặp phải (chi tiết: last_error()).
 */
common::Status install_pending(size_t& installed);

// ============================================================================
// Kho ứng dụng trực tuyến (danh mục index.tsv + gói .gapp trên máy chủ tĩnh, VD GitHub Pages)
// ============================================================================
constexpr size_t STORE_MAX_APPS = 64U;
constexpr size_t STORE_URL_LEN = 160U;
constexpr const char* STORE_DEFAULT_URL = "https://tranthanh1699.github.io/gach-os/"; /**< Kho mặc định. */

/** @brief Một app trong danh mục của kho. */
struct StoreApp {
    char id[PACKAGE_ID_BUF_LEN];
    char name[24];
    char version[16];
    char file[64];   /**< Tên gói trên máy chủ (cùng thư mục với index.tsv). */
    char icon[16];
    char sha256[65]; /**< Hex thường. */
    char description[200];
    char category[16];
    uint32_t size;
    uint32_t color;  /**< 0xRRGGBB. */
    uint8_t sdk;
    uint8_t shots;   /**< Số ảnh chụp trên máy chủ (shots/<id>-<1..n>.gimg). */
};

/** @brief Ảnh chụp đã đọc vào bộ đệm của người gọi (định dạng RGB565 / RGB565A8, khớp lv_image_dsc_t). */
struct StoreImage {
    const uint8_t* p_data;
    uint32_t data_size;
    uint16_t width;
    uint16_t height;
    uint16_t stride;
    bool has_alpha;
};

/** @brief Trạng thái việc đang chạy của kho. */
enum class StoreState : uint8_t {
    IDLE,          /**< Không có việc. */
    LOADING_INDEX, /**< Đang tải danh mục. */
    DOWNLOADING,   /**< Đang tải gói. */
    FETCHING_SHOT, /**< Đang tải ảnh chụp (trang chi tiết). */
    DONE,          /**< Việc vừa xong thành công (store_message: kết quả). */
    FAILED         /**< Việc vừa lỗi (store_message: lý do). */
};

/** @return Địa chỉ kho hiện tại (kết thúc bằng '/'). */
const char* store_url();

/** @brief Đổi địa chỉ kho (lưu NVS); NULL / "" = về mặc định. @return false nếu quá dài / sai dạng. */
bool store_set_url(const char* p_url);

/** @brief Bắt đầu tải danh mục <url>index.tsv. @return ERR_STATE nếu đang bận (kể cả gach.net của app). */
common::Status store_refresh();

/** @brief Bắt đầu tải + cài app thứ index của danh mục. */
common::Status store_install(size_t index);

/**
 * @brief Tiến trình (gọi định kỳ trên UI task): xử lý kết quả tải, kiểm SHA-256, cài gói.
 * @return Trạng thái sau khi xử lý; DONE / FAILED giữ tới lần refresh / install kế tiếp.
 */
StoreState store_poll();

/** @brief Tiến độ tải gói (byte). */
void store_progress(size_t& received, size_t& total);

size_t store_count();
const StoreApp& store_app(size_t index);

/** @return Thông báo của việc gần nhất (lỗi hoặc kết quả), "" nếu không có. */
const char* store_message();

/** @return true nếu ảnh chụp thứ n (1..shots) của app đã có trong bộ nhớ đệm trên thẻ. */
bool store_shot_cached(size_t index, uint8_t n);

/** @brief Bắt đầu tải ảnh chụp thứ n của app vào bộ nhớ đệm trên thẻ (store_poll báo xong). */
common::Status store_fetch_shot(size_t index, uint8_t n);

/** @brief Đọc ảnh chụp đã đệm vào p_buf (cap byte). @return false nếu chưa có / hỏng / không đủ chỗ. */
bool store_read_shot(size_t index, uint8_t n, uint8_t* p_buf, size_t cap, StoreImage& out);

/** @return Ký hiệu LVGL của tên icon trong manifest (VD "play"); mặc định biểu tượng file. */
const char* app_icon_symbol(const char* p_name);

/** @brief Gỡ cài đặt (app phải đang không mở). */
common::Status uninstall(const char* p_id);

/** @return Mô tả lỗi gần nhất (chuỗi rỗng nếu không có). */
const char* last_error();

/**
 * @brief Khởi động debug bridge (tool `gach` trên máy tính: cài app, shell, đẩy/kéo file, logcat).
 * @return ERR_NOT_SUPPORTED nếu board không có cổng debug.
 */
common::Status bridge_start(const hal::Devices& devices);

/**
 * @brief Gắn vùng nhớ giữ qua reset mềm (platform cấp, VD PSRAM noinit) cho log: `gach dmesg -p` đọc log của lần
 *        chạy trước (trước reboot / panic / watchdog). Gọi đầu app_main, sau khi cài backend log.
 */
void log_history_set_persist(char* p_buf, size_t capacity);

/**
 * @brief Hệ thống file `proc/` (chỉ đọc): version, uptime, meminfo, cpu, tasks, wifi, apps, mounts.
 * @param[in] devices Thiết bị của board (nguồn số liệu); giữ tham chiếu.
 * @return Volume để gắn vào cây file (VD `devices.p_mounts->mount("proc", ...)`).
 */
hal::IFileSystem& proc_fs(const hal::Devices& devices);

/** @return true khi máy tính đang có phiên trên cổng debug chính (UART): log chỉ đi dạng đóng khung ở đó. */
bool bridge_session_on_primary();

/**
 * @brief Gửi một đoạn log qua bridge (gọi từ hook log của platform, mọi task).
 * @return false nếu không có máy tính đang kết nối -> người gọi tự in log dạng chữ thô.
 */
bool bridge_log(const char* p_text, size_t len);

/**
 * @brief Ghi một đoạn log vào lịch sử (`gach dmesg`), kể cả khi chưa có máy tính kết nối.
 * @note  Platform gọi cho MỌI dòng log (gach log + log của SDK chip), từ mọi task (không gọi trong ISR).
 */
void log_history_append(const char* p_text, size_t len);

} // namespace runtime

#endif /* RUNTIME_RUNTIME_HPP */
