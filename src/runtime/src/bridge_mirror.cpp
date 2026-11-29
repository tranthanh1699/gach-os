/**
 * @file    bridge_mirror.cpp
 * @brief   Lệnh `mirror` của debug bridge: phản chiếu màn hình kiểu scrcpy qua cổng USB HS.
 *
 * Task gach_mirror (core 0) nén JPEG phần cứng thẳng framebuffer đang hiển thị (hướng vật lý của panel, không copy,
 * không PPA) mỗi khi LVGL vẽ xong khung mới (fw::frame_seq() đổi), rồi gửi các khung VIDEO (0x87) không cần ACK
 * (id của khung: 0 = mảnh đầu, 1 = mảnh tiếp):
 *   mảnh đầu : seq u32 | w u16 | h u16 | rot u16 (độ, máy tính xoay theo chiều kim đồng hồ) | total u32 | jpeg...
 *   mảnh sau : seq u32 | offset u32 | jpeg...
 * Màn đứng yên -> không gửi gì. Máy tính đọc chậm -> bỏ khung (luôn gửi trạng thái mới nhất), UI không bị chậm.
 */
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "bridge_sys.hpp"
#include "framework/system.hpp"
#include "hal_api/board.hpp"
#include "osal/osal.hpp"

namespace runtime {

namespace {

constexpr uint8_t TYPE_VIDEO = 0x87U;
constexpr uint8_t VIDEO_ID_FIRST = 0U;       /**< id của khung VIDEO: mảnh đầu (có kích thước, góc xoay, tổng). */
constexpr uint8_t VIDEO_ID_NEXT = 1U;        /**< mảnh tiếp (có offset). */
constexpr uint32_t FPS_DEFAULT = 30U;
constexpr uint32_t FPS_MIN = 1U;
constexpr uint32_t FPS_MAX = 60U;
constexpr uint32_t QUALITY_DEFAULT = 80U;
constexpr uint32_t QUALITY_MIN = 10U;
constexpr uint32_t QUALITY_MAX = 95U;
constexpr uint32_t MS_PER_S = 1000U;
constexpr uint32_t IDLE_POLL_MS = 50U;       /**< Mirror tắt: task chỉ ngủ. */
constexpr uint32_t FLUSH_WAIT_STEP_MS = 2U;
constexpr uint32_t SEND_LOCK_TIMEOUT_MS = 20U;
constexpr size_t FIRST_HEADER_BYTES = 14U;   /**< seq4 w2 h2 rot2 total4 */
constexpr size_t NEXT_HEADER_BYTES = 8U;     /**< seq4 offset4 */
constexpr size_t PART_MAX = 4096U;
constexpr size_t MIN_MAX_DATA = 1024U;       /**< Cổng nhỏ hơn (UART 256) không đủ băng thông cho hình. */
constexpr uint32_t TASK_STACK_BYTES = 4U * 1024U;
constexpr uint8_t TASK_PRIORITY = 1U;        /**< Dưới bridge (2) và UI. */
constexpr int8_t TASK_CORE = 0;              /**< Việc nền ở core 0, UI ở core 1. */
constexpr size_t TEXT_LEN = 160U;
constexpr uint32_t BYTES_PER_KB = 1024U;
constexpr uint8_t BYTE_SHIFT = 8U;
constexpr uint8_t BYTE_MASK = 0xFFU;
constexpr uint32_t U16_MASK = 0xFFFFU;

const hal::Devices* s_p_devices = nullptr;
bool s_is_task_created = false;
volatile bool s_is_on = false;
volatile bool s_need_key = false;            /**< Gửi ảnh dù màn không đổi (bắt đầu, mảnh mất, ảnh có thể bị xé). */
volatile uint32_t s_fps = FPS_DEFAULT;
volatile uint32_t s_quality = QUALITY_DEFAULT;

struct Stats {
    uint32_t frames;
    uint32_t dropped;
    uint32_t bytes;
    uint64_t encode_us;
    uint64_t wait_us;    /**< Chờ flush rảnh. */
    uint64_t send_us;
    uint32_t last_bytes;
    uint32_t start_ms;
};
Stats s_stats{};
uint32_t s_video_seq = 0U;
uint8_t s_part[PART_MAX];

void put_u16(uint8_t* p_out, uint32_t value)
{
    p_out[0] = static_cast<uint8_t>(value & BYTE_MASK);
    p_out[1] = static_cast<uint8_t>((value >> BYTE_SHIFT) & BYTE_MASK);
}

void put_u32(uint8_t* p_out, uint32_t value)
{
    put_u16(p_out, value & U16_MASK);
    put_u16(&p_out[2], value >> (2U * BYTE_SHIFT));
}

/** @brief Gửi một ảnh JPEG thành các mảnh VIDEO; false nếu một mảnh không gửi được (ảnh bị bỏ). */
bool send_image(const hal::ScanoutView& view, const uint8_t* p_jpeg, size_t len)
{
    const size_t max_data = (bridge_max_data() < PART_MAX) ? bridge_max_data() : PART_MAX;
    const uint32_t seq = ++s_video_seq;
    size_t offset = 0U;
    bool is_first = true;
    while (is_first || (offset < len)) {
        size_t header = 0U;
        put_u32(&s_part[0], seq);
        if (is_first) {
            put_u16(&s_part[4], view.width);
            put_u16(&s_part[6], view.height);
            put_u16(&s_part[8], view.rotate_cw_deg);
            put_u32(&s_part[10], static_cast<uint32_t>(len));
            header = FIRST_HEADER_BYTES;
        } else {
            put_u32(&s_part[4], static_cast<uint32_t>(offset));
            header = NEXT_HEADER_BYTES;
        }
        const size_t room = max_data - header;
        const size_t take = ((len - offset) < room) ? (len - offset) : room;
        (void)std::memcpy(&s_part[header], &p_jpeg[offset], take);
        const uint8_t part_id = is_first ? VIDEO_ID_FIRST : VIDEO_ID_NEXT;
        if (!bridge_send(TYPE_VIDEO, part_id, s_part, header + take, SEND_LOCK_TIMEOUT_MS)) {
            return false;
        }
        offset += take;
        is_first = false;
    }
    return true;
}

/** @brief Chờ lần flush đang chạy xong (framebuffer ổn định), tối đa timeout_ms. */
void wait_flush_idle(uint32_t timeout_ms)
{
    for (uint32_t waited = 0U; !fw::is_flush_idle() && (waited < timeout_ms); waited += FLUSH_WAIT_STEP_MS) {
        osal::delay_ms(FLUSH_WAIT_STEP_MS);
    }
}

/** @brief Nén và gửi ảnh hiện tại; cập nhật thống kê. */
void capture_once(uint32_t period_ms)
{
    if (bridge_max_data() < MIN_MAX_DATA) { // Phiên đã chuyển sang cổng chậm (UART): không đẩy hình qua đó.
        s_is_on = false;
        return;
    }
    hal::ScanoutView view{};
    if (!common::is_ok(s_p_devices->p_display->scanout(view))) {
        s_is_on = false;
        return;
    }
    const uint32_t seq_before = fw::frame_seq();
    const uint32_t wait_start_us = osal::time_us();
    wait_flush_idle(period_ms);
    const uint32_t start_us = osal::time_us();
    s_stats.wait_us += start_us - wait_start_us;
    const uint8_t* p_jpeg = nullptr;
    size_t len = 0U;
    const common::Status status = s_p_devices->p_image_encoder->encode_rgb565(
        view.p_pixels, view.width, view.height, static_cast<uint8_t>(s_quality), p_jpeg, len);
    s_stats.encode_us += osal::time_us() - start_us;
    // UI vẽ khung mới trong lúc nén -> ảnh có thể bị xé: gửi lại ở chu kỳ sau kể cả khi màn đứng yên sau đó.
    s_need_key = (fw::frame_seq() != seq_before);
    const uint32_t send_start_us = osal::time_us();
    const bool is_sent = common::is_ok(status) && send_image(view, p_jpeg, len);
    s_stats.send_us += osal::time_us() - send_start_us;
    if (!is_sent) {
        ++s_stats.dropped;
        s_need_key = true;
        return;
    }
    ++s_stats.frames;
    s_stats.bytes += static_cast<uint32_t>(len);
    s_stats.last_bytes = static_cast<uint32_t>(len);
}

void mirror_task(void* p_arg)
{
    (void)p_arg;
    uint32_t last_seq = 0U;
    for (;;) {
        if (!s_is_on) {
            osal::delay_ms(IDLE_POLL_MS);
            continue;
        }
        const uint32_t period_ms = MS_PER_S / s_fps;
        const uint32_t cycle_start = osal::tick_ms();
        const uint32_t seq = fw::frame_seq();
        if ((seq != last_seq) || s_need_key) {
            last_seq = seq;
            capture_once(period_ms);
        }
        const uint32_t spent = osal::tick_ms() - cycle_start;
        osal::delay_ms((spent < period_ms) ? (period_ms - spent) : 1U);
    }
}

uint32_t parse_clamped(const char* p_text, uint32_t fallback, uint32_t min_value, uint32_t max_value)
{
    if (p_text == nullptr) {
        return fallback;
    }
    const auto value = static_cast<uint32_t>(std::strtoul(p_text, nullptr, 10));
    return (value < min_value) ? min_value : ((value > max_value) ? max_value : value);
}

void cmd_start(uint8_t id, const char* p_fps, const char* p_quality)
{
    hal::ScanoutView view{};
    if ((s_p_devices->p_image_encoder == nullptr) || (s_p_devices->p_display == nullptr) ||
        !common::is_ok(s_p_devices->p_display->scanout(view))) {
        bridge_resp(id, false, "not supported on this board");
        return;
    }
    if (bridge_max_data() < MIN_MAX_DATA) {
        bridge_resp(id, false, "mirror needs the USB port (gach -p /dev/ttyACM*)");
        return;
    }
    if (!s_is_task_created) {
        const common::Status status = osal::task_create(
            osal::TaskConfig{"gach_mirror", TASK_STACK_BYTES, TASK_PRIORITY, TASK_CORE}, &mirror_task, nullptr);
        if (!common::is_ok(status)) {
            bridge_resp(id, false, "cannot create mirror task");
            return;
        }
        s_is_task_created = true;
    }
    s_fps = parse_clamped(p_fps, FPS_DEFAULT, FPS_MIN, FPS_MAX);
    s_quality = parse_clamped(p_quality, QUALITY_DEFAULT, QUALITY_MIN, QUALITY_MAX);
    s_stats = Stats{0U, 0U, 0U, 0U, 0U, 0U, 0U, osal::tick_ms()};
    s_need_key = true;
    s_is_on = true;
    char text[TEXT_LEN];
    (void)std::snprintf(text, sizeof(text), "%ux%u rot=%u fps=%u quality=%u", static_cast<unsigned>(view.width),
                        static_cast<unsigned>(view.height), static_cast<unsigned>(view.rotate_cw_deg),
                        static_cast<unsigned>(s_fps), static_cast<unsigned>(s_quality));
    bridge_resp(id, true, text);
}

void cmd_stat(uint8_t id)
{
    const Stats stats = s_stats;
    const uint32_t elapsed_ms = osal::tick_ms() - stats.start_ms;
    const uint32_t safe_ms = (elapsed_ms == 0U) ? 1U : elapsed_ms;
    const uint32_t frames = (stats.frames == 0U) ? 1U : stats.frames;
    char text[TEXT_LEN];
    (void)std::snprintf(text, sizeof(text),
                        "on=%u frames=%u dropped=%u fps=%u kbps=%u avg_encode_us=%u avg_wait_us=%u avg_send_us=%u "
                        "last_kb=%u",
                        s_is_on ? 1U : 0U, static_cast<unsigned>(stats.frames), static_cast<unsigned>(stats.dropped),
                        static_cast<unsigned>((static_cast<uint64_t>(stats.frames) * MS_PER_S) / safe_ms),
                        static_cast<unsigned>((static_cast<uint64_t>(stats.bytes) * MS_PER_S) / (safe_ms * BYTES_PER_KB)),
                        static_cast<unsigned>(stats.encode_us / frames), static_cast<unsigned>(stats.wait_us / frames),
                        static_cast<unsigned>(stats.send_us / frames),
                        static_cast<unsigned>(stats.last_bytes / BYTES_PER_KB));
    bridge_resp(id, true, text);
}

} // namespace

bool bridge_mirror_command(uint8_t id, size_t argc, char* const p_args[], const hal::Devices& devices)
{
    if ((argc == 0U) || (std::strcmp(p_args[0], "mirror") != 0)) {
        return false;
    }
    s_p_devices = &devices;
    const char* const p_sub = (argc > 1U) ? p_args[1] : "";
    if (std::strcmp(p_sub, "start") == 0) {
        cmd_start(id, (argc > 2U) ? p_args[2] : nullptr, (argc > 3U) ? p_args[3] : nullptr);
    } else if (std::strcmp(p_sub, "stop") == 0) {
        bridge_mirror_stop();
        bridge_resp(id, true, nullptr);
    } else if (std::strcmp(p_sub, "key") == 0) {
        s_need_key = true;
        bridge_resp(id, true, nullptr);
    } else if (std::strcmp(p_sub, "stat") == 0) {
        cmd_stat(id);
    } else {
        bridge_resp(id, false, "usage: mirror start [fps 1..60] [quality 10..95] | stop | key | stat");
    }
    return true;
}

void bridge_mirror_stop()
{
    s_is_on = false;
    bridge_input_release(); // Trang mirror đóng giữa lúc kéo: không để chạm giả kẹt (cảm ứng thật bị khóa).
}

} // namespace runtime
