/**
 * @file    debug_bridge.cpp
 * @brief   Debug bridge kiểu adb trên hal::IDebugPort: lệnh shell, đẩy/kéo file, cài/gỡ app, log.
 *
 * Giao thức (chi tiết: docs/debug_bridge.md). Khung = 0x00 | COBS(type | id | data | crc16_le) | 0x00.
 *   Máy tính -> board : CMD (dòng lệnh), DATA (đoạn file khi push), ACK (xác nhận đoạn khi pull), PING
 *   Board -> máy tính : RESP (status | chữ), TEXT (dòng kết quả dài), DATA, ACK, LOG, HELLO
 * Khi chưa có máy tính kết nối, log đi ra dạng chữ thô như bình thường (idf.py monitor vẫn đọc được);
 * có khung hợp lệ từ máy tính -> chuyển sang đóng khung log. Im lặng quá SESSION_TIMEOUT_MS -> về chữ thô.
 */
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "common/string_utils.hpp"
#include "bridge_sys.hpp"
#include "common/log.hpp"
#include "frame_codec.hpp"
#include "log_history.hpp"
#include "framework/system.hpp"
#include "framework/ui_lock.hpp"
#include "hal_api/board.hpp"
#include "lvgl.h"
#include "osal/osal.hpp"
#include "runtime/runtime.hpp"
#include "runtime/sdk_version.hpp"

namespace runtime {

namespace {

// ---- Giao thức ----
constexpr uint8_t PROTOCOL_VERSION = 2U;            /**< v2: khung lớn theo cổng (HELLO báo mtu). */
constexpr uint8_t TYPE_CMD = 0x01U;
constexpr uint8_t TYPE_DATA_IN = 0x02U;
constexpr uint8_t TYPE_ACK_IN = 0x03U;
constexpr uint8_t TYPE_PING = 0x04U;
constexpr uint8_t TYPE_RESP = 0x81U;
constexpr uint8_t TYPE_DATA_OUT = 0x82U;
constexpr uint8_t TYPE_ACK_OUT = 0x83U;
constexpr uint8_t TYPE_LOG = 0x84U;
constexpr uint8_t TYPE_HELLO = 0x85U;
constexpr uint8_t TYPE_TEXT = 0x86U;
constexpr uint8_t STATUS_OK = 0U;
constexpr uint8_t STATUS_ERROR = 1U;
constexpr uint8_t FRAME_DELIMITER = 0x00U;

constexpr size_t HEADER_BYTES = 2U;                   /**< type + id */
constexpr size_t CRC_BYTES = 2U;
constexpr size_t MAX_DATA_LIMIT = 4096U;              /**< Dữ liệu tối đa mỗi khung trên mọi cổng (USB HS). */
constexpr size_t CMD_LINE_MAX = 256U;                 /**< Dòng lệnh dài nhất. */
constexpr size_t LOG_CHUNK = 256U;                    /**< >= dòng log dài nhất (kể cả '\n'). */
constexpr size_t MAX_PAYLOAD = HEADER_BYTES + MAX_DATA_LIMIT + CRC_BYTES;
constexpr size_t MAX_ENCODED = MAX_PAYLOAD + (MAX_PAYLOAD / 254U) + 2U;
constexpr size_t RX_LINE_MAX = MAX_ENCODED + 8U;      /**< Khung dài hơn -> rác, bỏ qua. */
constexpr size_t TEXT_BUF_LEN = 200U;
constexpr size_t CMD_ARGS_MAX = 12U; /**< Lệnh + tham số (VD grep -n -i -r <text> <path>). */
constexpr uint8_t BYTE_MASK = 0xFFU;
constexpr uint8_t BYTE_SHIFT = 8U;

// ---- Thời gian ----
constexpr uint32_t READ_TIMEOUT_MS = 50U;
constexpr uint32_t SESSION_TIMEOUT_MS = 5000U;        /**< Tool gửi PING mỗi ~1 s khi đang kết nối. */
constexpr uint32_t PULL_ACK_TIMEOUT_MS = 2000U;
constexpr uint32_t LOG_RETRY_COUNT = 3U;              /**< Log gặp FIFO đầy: số lần thử lại (mỗi lần 1 ms). */
constexpr uint32_t LOG_RETRY_DELAY_MS = 1U;
constexpr uint32_t LOG_LOCK_TIMEOUT_MS = 20U;         /**< Không chờ lâu trong đường log (có thể gọi lồng). */
constexpr uint32_t REBOOT_DELAY_MS = 200U;            /**< Cho RESP kịp ra dây trước khi khởi động lại. */
constexpr uint32_t TASK_STACK_BYTES = 6U * 1024U;
constexpr uint8_t TASK_PRIORITY = 2U;                 /**< Dưới task UI: bridge không làm giật giao diện. */
constexpr int8_t TASK_CORE = 0;                        /**< Việc nền ở core 0, UI ở core 1 (fw::config::UI_TASK_CORE). */
constexpr size_t READ_CHUNK = 2048U;
constexpr uint32_t IDLE_WAIT_MS = 5U;                 /**< Cả hai cổng rỗng: chờ cổng phiên ngắn rồi hỏi lại. */
constexpr size_t PORT_COUNT = 2U;                     /**< Cổng chính (UART) + cổng phụ (USB). */

const hal::Devices* s_p_devices = nullptr;
hal::IDebugPort* s_p_port = nullptr;                  /**< Cổng của phiên hiện tại (TX đi ra đây). */
hal::IDebugPort* s_ports[PORT_COUNT] = {};
size_t s_port_count = 0U;
bool s_is_tx_busy = false;                            /**< Chống vào lại cùng task (mutex OSAL là đệ quy). */
bool s_is_running = false;
volatile bool s_is_session = false;                   /**< Có máy tính đang kết nối (log đóng khung). */
volatile uint32_t s_last_rx_ms = 0U;

uint8_t s_tx_payload[MAX_PAYLOAD];
uint8_t s_tx_frame[MAX_ENCODED + 2U];
/** @brief Trạng thái tách khung riêng của từng cổng (hai cổng nhận xen kẽ). */
struct RxState {
    uint8_t line[RX_LINE_MAX];
    size_t len;
    bool is_overflow;
    uint8_t chunk[READ_CHUNK];
    size_t chunk_len;
    size_t chunk_pos;
};

RxState s_rx[PORT_COUNT];
uint8_t s_rx_payload[MAX_PAYLOAD];
uint8_t s_pull_chunk[MAX_DATA_LIMIT];                 /**< Đoạn file khi pull (stack bridge quá nhỏ cho 4 KiB). */

// Trạng thái push (máy tính -> board).
hal::FileHandle s_push_handle = hal::INVALID_FILE;
uint32_t s_push_remaining = 0U;
uint8_t s_push_id = 0U;

/** @brief Một khung đã giải mã. */
struct Frame {
    uint8_t type;
    uint8_t id;
    const uint8_t* p_data;
    size_t len;
};

osal::Mutex& tx_mutex()
{
    static osal::Mutex s_mutex; // Tạo khi dùng lần đầu (sau khi RTOS sẵn sàng).
    return s_mutex;
}

/** @return Dữ liệu tối đa mỗi khung trên cổng đang dùng. */
size_t port_max_data()
{
    if (s_p_port == nullptr) {
        return hal::IDebugPort::DEFAULT_MAX_DATA;
    }
    const size_t limit = s_p_port->max_data();
    return (limit < MAX_DATA_LIMIT) ? limit : MAX_DATA_LIMIT;
}

/** @brief Đóng khung và ghi ra cổng (một lần ghi liền khối). */
bool send_frame(uint8_t type, uint8_t id, const uint8_t* p_data, size_t len, uint32_t lock_timeout_ms)
{
    if ((s_p_port == nullptr) || (len > port_max_data()) || !tx_mutex().lock(lock_timeout_ms)) {
        return false;
    }
    if (s_is_tx_busy) { // Log phát sinh ngay trong đường ghi (driver UART) -> bỏ, không ghi đè buffer đang gửi.
        tx_mutex().unlock();
        return false;
    }
    s_is_tx_busy = true;
    s_tx_payload[0] = type;
    s_tx_payload[1] = id;
    if (len > 0U) {
        (void)std::memcpy(&s_tx_payload[HEADER_BYTES], p_data, len);
    }
    const uint16_t crc = codec::crc16(s_tx_payload, HEADER_BYTES + len);
    s_tx_payload[HEADER_BYTES + len] = static_cast<uint8_t>(crc & BYTE_MASK);
    s_tx_payload[HEADER_BYTES + len + 1U] = static_cast<uint8_t>(crc >> BYTE_SHIFT);
    s_tx_frame[0] = FRAME_DELIMITER;
    const size_t encoded = codec::cobs_encode(s_tx_payload, HEADER_BYTES + len + CRC_BYTES, &s_tx_frame[1],
                                              sizeof(s_tx_frame) - 2U);
    bool is_ok = false;
    if (encoded > 0U) {
        s_tx_frame[encoded + 1U] = FRAME_DELIMITER;
        // Log: không chờ cổng (máy tính đọc chậm / vừa rút cáp) – thà bỏ một dòng còn hơn làm chậm task đang log.
        if (type == TYPE_LOG) {
            // FIFO đang đầy hình (mirror): thử lại vài lần, tối đa ~LOG_RETRY_COUNT ms.
            for (uint32_t attempt = 0U; !is_ok && (attempt <= LOG_RETRY_COUNT); ++attempt) {
                is_ok = common::is_ok(s_p_port->write_nowait(s_tx_frame, encoded + 2U));
                if (!is_ok && (attempt < LOG_RETRY_COUNT)) {
                    osal::delay_ms(LOG_RETRY_DELAY_MS);
                }
            }
        } else {
            is_ok = common::is_ok(s_p_port->write(s_tx_frame, encoded + 2U));
        }
    }
    s_is_tx_busy = false;
    tx_mutex().unlock();
    return is_ok;
}

void send_text(uint8_t id, const char* p_text)
{
    (void)send_frame(TYPE_TEXT, id, reinterpret_cast<const uint8_t*>(p_text), std::strlen(p_text), osal::WAIT_FOREVER);
}

/** @brief Phản hồi kết thúc một lệnh: [status][chữ]. */
void send_resp(uint8_t id, bool is_ok, const char* p_text)
{
    uint8_t data[TEXT_BUF_LEN + 1U];
    data[0] = is_ok ? STATUS_OK : STATUS_ERROR;
    size_t len = (p_text != nullptr) ? std::strlen(p_text) : 0U;
    len = (len > TEXT_BUF_LEN) ? TEXT_BUF_LEN : len;
    if (len > 0U) {
        (void)std::memcpy(&data[1], p_text, len);
    }
    (void)send_frame(TYPE_RESP, id, data, len + 1U, osal::WAIT_FOREVER);
}

hal::IFileSystem* filesystem()
{
    hal::IFileSystem* const p_fs = (s_p_devices != nullptr) ? s_p_devices->p_fs : nullptr;
    return ((p_fs != nullptr) && p_fs->is_mounted()) ? p_fs : nullptr;
}

// ============================================================================
// Lệnh
// ============================================================================
// ---- help ----
struct HelpEntry {
    const char* p_group;
    const char* p_usage;
    const char* p_text;
};

// Một nguồn cho mọi lệnh (cả lệnh chạy phía máy tính trong `gach shell`, đánh dấu [pc]).
const HelpEntry HELP[] = {
    {"system", "sysinfo", "chip, revision, MAC, memory sizes, devices"},
    {"system", "version", "firmware, chip SDK, LVGL, app SDK versions"},
    {"system", "uptime", "time since boot, boot count, last reset"},
    {"system", "cpuinfo", "architecture, cores, clock, load per core"},
    {"system", "coreinfo", "per-core load, pinned tasks, running task"},
    {"system", "resetinfo", "why the device last restarted (+ hints)"},
    {"system", "bootinfo", "boot count, reset reason, running partition"},
    {"system", "stats", "one-screen summary: cpu, memory, display, temp, sd, wifi"},
    {"system", "health", "grade the device: OK / INFO / WARN / BAD per check"},
    {"system", "reboot", "restart the device"},
    {"memory", "meminfo", "internal RAM, PSRAM and UI heap summary"},
    {"memory", "heap", "every heap region: free, min, largest block, blocks"},
    {"memory", "heap trace start [n]", "record allocations not yet freed (leak hunting)"},
    {"memory", "heap trace stop|dump [n]|status", "stop recording / list live blocks / summary"},
    {"memory", "memmap", "heap regions, Lua arena, flash partitions"},
    {"tasks", "ps", "all RTOS tasks: state, priority, core, stack, cpu"},
    {"tasks", "top [rows]", "cpu % per task over 1 s (live in gach shell, Ctrl-C)"},
    {"tasks", "taskinfo <name|id>", "details of one task"},
    {"tasks", "stack", "tasks sorted by lowest free stack"},
    {"apps", "app list", "every app: type, version, state, enabled"},
    {"apps", "app info <id>", "manifest / metadata of one app"},
    {"apps", "app inspect <id>", "info + live resources (Lua memory, widgets, files)"},
    {"apps", "app status", "foreground app, back stack, script VM"},
    {"apps", "app launch|stop|restart <id>", "open / close / reopen an app"},
    {"apps", "app kill <id>", "force-close a script app without running its code"},
    {"apps", "app enable|disable <id>", "show / hide an app (kept after reboot)"},
    {"apps", "app install [file.gapp]", "[pc] push + install a package (no arg: install /install)"},
    {"apps", "app uninstall <id>", "remove an installed app and its data"},
    {"apps", "app permissions <id>", "what the app is allowed to use"},
    {"apps", "app logs <id> [n]", "last n log lines of an app (default 40)"},
    {"store", "store list | store refresh", "apps in the online store (index.tsv) / reload the index"},
    {"store", "store install <id>", "download, verify (SHA-256) and install an app from the store"},
    {"store", "store url [url|default]", "show / change the store address (e.g. http://<pc-ip>:8000/)"},
    {"files", "cd [dir] | pwd", "change / show the current directory (/ = card root, .., ~)"},
    {"files", "ls [-l] [-a] [path]", "list a directory (-l details, -a hidden files)"},
    {"files", "mkdir [-p] <dir>", "create a directory (-p: with parents)"},
    {"files", "rm [-r] [-f] <path>... | rmdir <dir>", "remove files / folders (-r recursive) / an empty folder"},
    {"files", "cp [-r] <src> <dst> | mv <src> <dst>", "copy (-r folders) / move or rename"},
    {"files", "cat [-n] <file>", "print a text file (-n line numbers, max 2000 lines)"},
    {"files", "head [-n N] <file> | tail [-n N] <file>", "first / last N lines (default 10)"},
    {"files", "stat <path> | touch <file>", "file details / create or update a file"},
    {"files", "du [-s] [path] | df", "size of a folder per entry / card usage"},
    {"files", "find [path] [-name '*.lua'] [-type f|d]", "find files by name pattern"},
    {"files", "grep [-i] [-n] [-r] <text> <path>", "search text in a file / folder (-r)"},
    {"files", "tree [-L N] [-a] [path]", "folder tree (-L max depth, -a hidden)"},
    {"files", "mount | format --yes", "card / filesystem info / ERASE the whole card"},
    {"files", "push <local> <remote>", "[pc] copy a file to the card"},
    {"files", "pull <remote> [local|-]", "[pc] copy a file from the card"},
    {"logs", "logcat [-f]", "[pc] log history then live log (-f: live only)"},
    {"logs", "dmesg [-p]", "log history (32 KB, from boot); -p = previous run (before reboot/crash)"},
    {"logs", "log [n] [-l e|w|i|d|v]", "last n log lines (default 50), optionally only level w or worse"},
    {"logs", "log level [tag] [e|w|i|d|v|n]", "show / change log levels (same as loglevel)"},
    {"logs", "log filter <tag|text> [-l w] [-n N]", "log lines containing text, at level w or worse"},
    {"logs", "log tail | log export <file>", "[pc] live log only / save the history to a file"},
    {"diag", "diagnose", "health + faults + crash + recent errors + hints"},
    {"diag", "trace start|stop|status", "record timing events (render, flush, touch, app open...)"},
    {"diag", "trace export <file.json>", "[pc] save the trace for chrome://tracing / ui.perfetto.dev"},
    {"diag", "event list [n] | event monitor", "system events (app, wifi, install, errors) / [pc] follow live"},
    {"diag", "fault list|clear", "fault log kept across reboots (resets, crashes, script errors)"},
    {"diag", "crash info|clear", "last crash dump: task, pc, cause / erase it"},
    {"diag", "crash test --yes", "deliberately crash to check the core dump works"},
    {"diag", "crash dump [file]", "[pc] copy the core dump to the computer and decode it"},
    {"diag", "watchdog info", "task / interrupt watchdog settings"},
    {"ui", "home | back", "press Home / Back"},
    {"ui", "input tap x y | input press x y [ms]", "fake touch: tap / long press at screen pixel (1280x800)"},
    {"ui", "input swipe x1 y1 x2 y2 [ms]", "fake swipe (scroll, change page)"},
    {"ui", "input drag x1 y1 x2 y2 [hold_ms] [ms]", "long press then drag (move an icon)"},
    {"ui", "input down x y | input move x y | input up x y", "live touch, returns at once (gach mirror)"},
    {"ui", "mirror start [fps] [quality] | stop | key | stat", "stream the screen as JPEG over USB (gach mirror)"},
    {"system", "wifi [status] | saved | save <ssid> [pass] | forget <ssid> | connect <ssid> [pass] | disconnect",
     "Wi-Fi state and saved networks (auto-connects to the strongest known one)"},
    {"ui", "screenshot [scale] [file.png]", "[pc] capture the screen (scale 1-8, default 4 = 320x200) to a PNG"},
    {"ui", "perf [reset|bench]", "redraw statistics / full-screen redraw benchmark"},
    {"ui", "uidiag", "UI task state (works even when the UI hangs)"},
    {"legacy", "info | mem | apps | launch <id> | install | uninstall <id>", "older short forms"},
};
const char* const HELP_GROUPS[] = {"system", "memory", "tasks", "apps", "store", "files", "logs", "diag", "ui", "legacy"};

/** @brief Từ thứ index (0-based) của chuỗi, phân cách bởi dấu cách; "" nếu không có. */
void nth_word(const char* p_text, size_t index, char* p_out, size_t out_len)
{
    p_out[0] = '\0';
    size_t word = 0U;
    while (*p_text != '\0') {
        while (*p_text == ' ') {
            ++p_text;
        }
        const char* const p_start = p_text;
        while ((*p_text != ' ') && (*p_text != '\0')) {
            ++p_text;
        }
        if ((word++ == index) && (p_text > p_start)) {
            const auto len = static_cast<size_t>(p_text - p_start);
            (void)std::snprintf(p_out, out_len, "%.*s", static_cast<int>(len), p_start);
            return;
        }
    }
}

/**
 * @brief Một dòng tổng quan của nhóm: tên các lệnh (mỗi phương án "a | b" một tên). Nhóm mà mọi lệnh cùng tiền tố
 *        (VD "app ...") thì hiện "app list|info|...".
 */
void help_overview_line(uint8_t id, const char* p_group)
{
    constexpr size_t WORD_LEN = 24U;
    char first[WORD_LEN] = {};
    bool is_family = true;
    size_t entries = 0U;
    for (const HelpEntry& entry : HELP) {
        if (std::strcmp(entry.p_group, p_group) != 0) {
            continue;
        }
        char word[WORD_LEN];
        nth_word(entry.p_usage, 0U, word, sizeof(word));
        ++entries;
        if (first[0] == '\0') {
            (void)std::snprintf(first, sizeof(first), "%s", word);
        } else if (std::strcmp(first, word) != 0) {
            is_family = false;
        }
    }
    is_family = is_family && (entries >= 2U); // "Cùng tiền tố" chỉ có nghĩa khi nhóm có nhiều lệnh.
    char text[TEXT_BUF_LEN];
    int used = std::snprintf(text, sizeof(text), "  %-7s %s", p_group, is_family ? first : "");
    const char* p_sep = is_family ? " " : "";
    for (const HelpEntry& entry : HELP) {
        if (std::strcmp(entry.p_group, p_group) != 0) {
            continue;
        }
        // Mỗi phương án "a ... | b ..." -> tên lệnh (hoặc lệnh con nếu là nhóm cùng tiền tố).
        const char* p_alt = entry.p_usage;
        while ((p_alt != nullptr) && (used > 0) && (static_cast<size_t>(used) < sizeof(text))) {
            char word[WORD_LEN];
            nth_word(p_alt, is_family ? 1U : 0U, word, sizeof(word));
            char padded[WORD_LEN + 2U];
            (void)std::snprintf(padded, sizeof(padded), " %s ", word);
            char haystack[TEXT_BUF_LEN + 2U];
            (void)std::snprintf(haystack, sizeof(haystack), "%s ", &text[9]); // Bỏ nhãn nhóm khi so trùng.
            for (char* p = haystack; *p != '\0'; ++p) {
                *p = (*p == '|') ? ' ' : *p;
            }
            if ((word[0] != '\0') && (std::strstr(haystack, padded) == nullptr)) {
                used += std::snprintf(&text[used], sizeof(text) - static_cast<size_t>(used), "%s%s", p_sep, word);
                p_sep = is_family ? "|" : " ";
            }
            const char* const p_next = std::strstr(p_alt, " | ");
            p_alt = (p_next != nullptr) ? (p_next + 3) : nullptr;
        }
    }
    send_text(id, text);
}

void cmd_help(uint8_t id, const char* p_topic)
{
    char text[TEXT_BUF_LEN];
    if (p_topic == nullptr) {
        send_text(id, "gach shell - type `help <group>` or `help <command>` for details");
        for (const char* const p_group : HELP_GROUPS) {
            help_overview_line(id, p_group);
        }
        send_resp(id, true, "[pc] = runs on the computer side of `gach shell`");
        return;
    }
    size_t shown = 0U;
    for (const HelpEntry& entry : HELP) {
        const bool group_match = std::strcmp(entry.p_group, p_topic) == 0;
        const bool cmd_match = std::strncmp(entry.p_usage, p_topic, std::strlen(p_topic)) == 0;
        if (group_match || cmd_match) {
            (void)std::snprintf(text, sizeof(text), "  %-38s %s", entry.p_usage, entry.p_text);
            send_text(id, text);
            ++shown;
        }
    }
    send_resp(id, shown > 0U, (shown > 0U) ? nullptr : "no such group / command (type help)");
}

void cmd_info(uint8_t id)
{
    hal::SystemInfo info{};
    s_p_devices->p_system->get_info(info);
    char text[TEXT_BUF_LEN];
    (void)std::snprintf(text, sizeof(text), "board=%s chip=%s cores=%u mhz=%u flash_kb=%u sdk=%u bridge=%u sd=%s",
                        s_p_devices->p_board_name, (info.p_chip_name != nullptr) ? info.p_chip_name : "?",
                        static_cast<unsigned>(info.cpu_cores), static_cast<unsigned>(info.cpu_freq_mhz),
                        static_cast<unsigned>(info.flash_size_kb), static_cast<unsigned>(SDK_VERSION),
                        static_cast<unsigned>(PROTOCOL_VERSION), (filesystem() != nullptr) ? "yes" : "no");
    send_resp(id, true, text);
}

void cmd_mem(uint8_t id)
{
    hal::SystemInfo info{};
    s_p_devices->p_system->get_info(info);
    char text[TEXT_BUF_LEN];
    (void)std::snprintf(text, sizeof(text), "heap_free=%u heap_min=%u uptime_ms=%u",
                        static_cast<unsigned>(info.heap_free_bytes), static_cast<unsigned>(info.heap_min_bytes),
                        static_cast<unsigned>(osal::tick_ms()));
    hal::MemoryStats mem{};
    if (s_p_devices->p_system->get_memory_stats(mem) == common::Status::OK) {
        char detail[TEXT_BUF_LEN];
        (void)std::snprintf(detail, sizeof(detail),
                            "internal free=%u min=%u largest=%u total=%u | psram free=%u min=%u total=%u",
                            static_cast<unsigned>(mem.internal_free), static_cast<unsigned>(mem.internal_min),
                            static_cast<unsigned>(mem.internal_largest), static_cast<unsigned>(mem.internal_total),
                            static_cast<unsigned>(mem.psram_free), static_cast<unsigned>(mem.psram_min),
                            static_cast<unsigned>(mem.psram_total));
        send_text(id, detail);
    }
    lv_mem_monitor_t mon{};
    {
        fw::UiLock lock; // Heap LVGL chỉ an toàn khi đọc trong ngữ cảnh UI.
        lv_mem_monitor(&mon);
    }
    char lvgl_text[TEXT_BUF_LEN];
    (void)std::snprintf(lvgl_text, sizeof(lvgl_text), "lvgl free=%u total=%u used=%u%% frag=%u%% max_used=%u",
                        static_cast<unsigned>(mon.free_size), static_cast<unsigned>(mon.total_size),
                        static_cast<unsigned>(mon.used_pct), static_cast<unsigned>(mon.frag_pct),
                        static_cast<unsigned>(mon.max_used));
    send_text(id, lvgl_text);
    send_resp(id, true, text);
}

void cmd_apps(uint8_t id)
{
    size_t count = 0U;
    {
        fw::UiLock lock;
        count = package_count();
        for (size_t index = 0U; index < count; ++index) {
            PackageView view{};
            if (package_at(index, view)) {
                char text[TEXT_BUF_LEN];
                (void)std::snprintf(text, sizeof(text), "%s\t%s\t%s", view.p_id, view.p_version, view.p_name);
                send_text(id, text);
            }
        }
    }
    char text[TEXT_BUF_LEN];
    (void)std::snprintf(text, sizeof(text), "%u package(s)", static_cast<unsigned>(count));
    send_resp(id, true, text);
}

void close_push()
{
    hal::IFileSystem* const p_fs = filesystem();
    if ((s_push_handle != hal::INVALID_FILE) && (p_fs != nullptr)) {
        fw::UiLock lock;
        p_fs->close(s_push_handle);
    }
    s_push_handle = hal::INVALID_FILE;
    s_push_remaining = 0U;
}

void cmd_push(uint8_t id, const char* p_path, const char* p_size)
{
    hal::IFileSystem* const p_fs = filesystem();
    if ((p_fs == nullptr) || (p_path == nullptr) || (p_size == nullptr)) {
        send_resp(id, false, (p_fs == nullptr) ? "no sd card" : "usage: push <path> <size>");
        return;
    }
    close_push();
    common::Status status = common::Status::OK;
    {
        fw::UiLock lock;
        char resolved[hal::FS_PATH_MAX_LEN + 1U];
        status = bridge_fs_resolve(p_path, resolved, sizeof(resolved))
                     ? p_fs->open(resolved, hal::OpenMode::WRITE, s_push_handle)
                     : common::Status::ERR_PARAM;
    }
    if (!common::is_ok(status)) {
        s_push_handle = hal::INVALID_FILE;
        send_resp(id, false, "cannot open file");
        return;
    }
    s_push_remaining = static_cast<uint32_t>(std::strtoul(p_size, nullptr, 10));
    s_push_id = id;
    if (s_push_remaining == 0U) {
        close_push();
    }
    send_resp(id, true, "ready"); // Máy tính bắt đầu gửi DATA (nếu size > 0).
}

/** @brief Một đoạn dữ liệu push: ghi rồi ACK; đủ kích thước -> đóng file và RESP kết thúc. */
void on_push_data(const Frame& frame)
{
    hal::IFileSystem* const p_fs = filesystem();
    if ((s_push_handle == hal::INVALID_FILE) || (p_fs == nullptr) || (frame.len > s_push_remaining)) {
        const uint8_t status = STATUS_ERROR;
        (void)send_frame(TYPE_ACK_OUT, frame.id, &status, 1U, osal::WAIT_FOREVER);
        close_push();
        return;
    }
    // Không giữ UiLock khi ghi: file đã mở thuộc riêng bridge, FILE* an toàn đa luồng; chỉ open/close
    // đụng bảng slot dùng chung. Giữ khóa ở đây sẽ phải chờ UI vẽ xong mỗi khung (chậm gấp ~3 lần).
    const common::Status write_status = p_fs->write(s_push_handle, frame.p_data, frame.len);
    const uint8_t status = common::is_ok(write_status) ? STATUS_OK : STATUS_ERROR;
    (void)send_frame(TYPE_ACK_OUT, frame.id, &status, 1U, osal::WAIT_FOREVER);
    if (!common::is_ok(write_status)) {
        close_push();
        return;
    }
    s_push_remaining -= static_cast<uint32_t>(frame.len);
    if (s_push_remaining == 0U) {
        close_push();
        send_resp(s_push_id, true, "done");
    }
}

bool read_frame(Frame& frame, uint32_t timeout_ms); // Dùng trong pull (chờ ACK).

/** @brief Lệnh đến giữa lúc đang chờ ACK (máy tính cũ đã bỏ giao dịch): giữ lại cho vòng lặp chính chạy. */
struct StashedCommand {
    bool is_set;
    uint8_t id;
    size_t len;
    uint8_t data[CMD_LINE_MAX];
};
StashedCommand s_stash{};

/** @brief Chờ ACK của máy tính cho đoạn id (dừng-và-chờ). Có lệnh mới đến -> hủy truyền, giữ lệnh lại. */
bool wait_ack(uint8_t id, uint32_t timeout_ms)
{
    Frame ack{};
    const uint32_t start = osal::tick_ms();
    while ((osal::tick_ms() - start) < timeout_ms) {
        if (!read_frame(ack, READ_TIMEOUT_MS)) {
            continue;
        }
        if ((ack.type == TYPE_ACK_IN) && (ack.id == id)) {
            return true;
        }
        if ((ack.type == TYPE_CMD) && (ack.len <= CMD_LINE_MAX)) {
            s_stash.is_set = true;
            s_stash.id = ack.id;
            s_stash.len = ack.len;
            (void)std::memcpy(s_stash.data, ack.p_data, ack.len);
            return false;
        }
    }
    return false;
}

void cmd_pull(uint8_t id, const char* p_path)
{
    hal::IFileSystem* const p_fs = filesystem();
    if ((p_fs == nullptr) || (p_path == nullptr)) {
        send_resp(id, false, (p_fs == nullptr) ? "no sd card" : "missing path");
        return;
    }
    hal::FileHandle handle = hal::INVALID_FILE;
    common::Status status = common::Status::OK;
    {
        fw::UiLock lock;
        char resolved[hal::FS_PATH_MAX_LEN + 1U];
        status = bridge_fs_resolve(p_path, resolved, sizeof(resolved)) ? p_fs->open(resolved, hal::OpenMode::READ, handle)
                                                                         : common::Status::ERR_PARAM;
    }
    if (!common::is_ok(status)) {
        send_resp(id, false, "cannot open file");
        return;
    }
    send_resp(id, true, "sending");
    uint8_t* const p_chunk = s_pull_chunk;
    const size_t chunk_size = port_max_data();
    uint8_t seq = 0U;
    bool is_ok = true;
    for (;;) {
        size_t got = 0U;
        status = p_fs->read(handle, p_chunk, chunk_size, got); // File riêng của bridge: không cần UiLock.
        if (!common::is_ok(status)) {
            is_ok = false;
            break;
        }
        // Đoạn rỗng = hết file. Mỗi đoạn chờ ACK của máy tính (dừng-và-chờ: chắc chắn qua UART).
        (void)send_frame(TYPE_DATA_OUT, seq, p_chunk, got, osal::WAIT_FOREVER);
        if (!wait_ack(seq, PULL_ACK_TIMEOUT_MS)) {
            is_ok = false;
            break;
        }
        if (got == 0U) {
            break;
        }
        ++seq;
    }
    {
        fw::UiLock lock;
        p_fs->close(handle);
    }
    if (!is_ok) {
        send_resp(id, false, "transfer aborted");
    }
}

void cmd_install(uint8_t id)
{
    size_t installed = 0U;
    common::Status status = common::Status::OK;
    {
        fw::UiLock lock; // Đăng ký app vào AppManager phải chạy cùng ngữ cảnh với UI.
        status = install_pending(installed);
    }
    char text[TEXT_BUF_LEN];
    if (common::is_ok(status)) {
        (void)std::snprintf(text, sizeof(text), "installed %u package(s)%s%s", static_cast<unsigned>(installed),
                            (last_error()[0] != '\0') ? " - " : "", last_error());
    } else {
        (void)std::snprintf(text, sizeof(text), "install failed: %s", last_error());
    }
    send_resp(id, common::is_ok(status), text);
}

void cmd_uninstall(uint8_t id, const char* p_id)
{
    if (p_id == nullptr) {
        send_resp(id, false, "usage: uninstall <id>");
        return;
    }
    common::Status status = common::Status::OK;
    {
        fw::UiLock lock;
        status = uninstall(p_id);
    }
    send_resp(id, common::is_ok(status), common::is_ok(status) ? "removed" : last_error());
}

// ---- Log ----
/** @brief In lại lịch sử log (từng dòng một khung TEXT). */
/** @brief dmesg -p: log của lần chạy trước (vùng noinit), từng dòng. */
void cmd_dmesg_previous(uint8_t id)
{
    size_t len = 0U;
    const char* const p_text = log_history::previous(len);
    if (p_text == nullptr) {
        send_resp(id, true, "no previous log");
        return;
    }
    char line[LOG_CHUNK + 1U];
    size_t used = 0U;
    for (size_t index = 0U; index < len; ++index) {
        const char ch = p_text[index];
        if ((ch == '\n') || (used == LOG_CHUNK)) {
            line[used] = '\0';
            send_text(id, line);
            used = 0U;
            if (ch == '\n') {
                continue;
            }
        }
        line[used++] = ch;
    }
    if (used > 0U) {
        line[used] = '\0';
        send_text(id, line);
    }
    send_resp(id, true, nullptr);
}

void cmd_dmesg(uint8_t id)
{
    bridge_for_each_log_line([](const char* p_line, void* p_ctx) {
        send_text(*static_cast<uint8_t*>(p_ctx), p_line);
    }, &id);
    send_resp(id, true, nullptr);
}

/** @brief loglevel: xem / đổi mức log toàn cục hoặc theo tag. */
void cmd_loglevel(uint8_t id, const char* p_arg1, const char* p_arg2)
{
    namespace glog = common::log;
    glog::Level level = glog::Level::INFO;
    if (p_arg1 != nullptr) {
        const bool is_global = (p_arg2 == nullptr);
        const char* const p_level = is_global ? p_arg1 : p_arg2;
        if (!glog::parse_level(p_level, level)) {
            send_resp(id, false, "level must be n, e, w, i, d or v");
            return;
        }
        if (is_global) {
            glog::set_level(level);
        } else if (!glog::set_level(p_arg1, level)) {
            send_resp(id, false, "too many tag overrides");
            return;
        }
    }
    char text[TEXT_BUF_LEN];
    int used = std::snprintf(text, sizeof(text), "global=%c", glog::level_char(glog::global_level()));
    for (size_t index = 0U; (index < glog::tag_level_count()) && (used > 0) && (static_cast<size_t>(used) < sizeof(text));
         ++index) {
        const glog::TagLevel& entry = glog::tag_level_at(index);
        used += std::snprintf(&text[used], sizeof(text) - static_cast<size_t>(used), " %s=%c", entry.tag,
                              glog::level_char(entry.level));
    }
    send_resp(id, true, text);
}

// ---- Điều khiển app: chạy trên task UI ----
// Mở/đóng app chạy on_create/on_resume/on_back của app (máy ảo Lua, dựng UI, layout LVGL): sâu hơn nhiều so với
// stack 6 KiB của bridge (đã gặp tràn stack khi launch). Bridge chỉ hẹn một lv_timer chạy một lần trên task UI
// rồi chờ cờ hoàn tất (đọc dưới UiLock, cùng cách với perf bench).
struct UiJob {
    UiFn fn;
    void* p_ctx;
    bool is_done;
};

UiJob s_ui_job;

void ui_job_cb(lv_timer_t* p_timer)
{
    (void)p_timer;
    s_ui_job.fn(s_ui_job.p_ctx);
    s_ui_job.is_done = true;
}

struct LaunchCtx {
    const char* p_app;
    common::Status status;
};

void cmd_launch(uint8_t id, const char* p_app)
{
    if (p_app == nullptr) {
        send_resp(id, false, "usage: launch <app_id>");
        return;
    }
    LaunchCtx ctx{p_app, common::Status::OK};
    if (!bridge_run_on_ui([](void* p) {
            auto* const p_job = static_cast<LaunchCtx*>(p);
            p_job->status = fw::app_manager().launch(p_job->p_app);
        }, &ctx)) {
        send_resp(id, false, "ui busy (timeout)");
        return;
    }
    send_resp(id, common::is_ok(ctx.status), common::is_ok(ctx.status) ? nullptr : "no such app (or disabled)");
}

void cmd_navigate(uint8_t id, bool is_home)
{
    const bool is_ok = is_home ? bridge_run_on_ui([](void*) { fw::app_manager().home(); }, nullptr)
                               : bridge_run_on_ui([](void*) { fw::app_manager().back(); }, nullptr);
    send_resp(id, is_ok, is_ok ? nullptr : "ui busy (timeout)");
}

/** @brief Hiệu năng vẽ của LVGL trong cửa sổ đo hiện tại (perf reset = bắt đầu cửa sổ mới). */
void cmd_perf(uint8_t id, const char* p_arg)
{
    fw::PerfStats stats{};
    const bool is_reset = (p_arg != nullptr) && (std::strcmp(p_arg, "reset") == 0);
    const bool is_bench = (p_arg != nullptr) && (std::strcmp(p_arg, "bench") == 0);
    constexpr uint32_t BENCH_ROUNDS = 20U;
    constexpr uint32_t BENCH_POLL_MS = 50U;
    constexpr uint32_t BENCH_TIMEOUT_MS = 15000U;
    if (is_bench) {
        // Vẽ phải chạy trên stack của task UI (stack bridge nhỏ): đặt lịch rồi chờ ngoài khóa.
        {
            fw::UiLock lock;
            fw::perf_bench_start(BENCH_ROUNDS);
        }
        bool is_done = false;
        for (uint32_t waited = 0U; !is_done && (waited < BENCH_TIMEOUT_MS); waited += BENCH_POLL_MS) {
            osal::delay_ms(BENCH_POLL_MS);
            fw::UiLock lock;
            is_done = fw::perf_bench_result(stats);
        }
        if (!is_done) {
            send_resp(id, false, "bench timeout");
            return;
        }
    } else {
        fw::UiLock lock;
        fw::perf_snapshot(stats, is_reset);
    }
    constexpr uint32_t US_PER_MS = 1000U;
    constexpr uint32_t MS_PER_S = 1000U;
    constexpr uint32_t PERCENT = 100U;
    const uint32_t frames = (stats.frames == 0U) ? 1U : stats.frames;
    const uint32_t window = (stats.window_ms == 0U) ? 1U : stats.window_ms;
    char text[TEXT_BUF_LEN];
    (void)std::snprintf(text, sizeof(text),
                        "window=%ums frames=%u fps=%u.%u avg_frame=%uus max_frame=%uus flush=%u%% of render "
                        "flushes/frame=%u px/frame=%u busy=%u%%",
                        static_cast<unsigned>(stats.window_ms), static_cast<unsigned>(stats.frames),
                        static_cast<unsigned>((stats.frames * MS_PER_S) / window),
                        static_cast<unsigned>(((stats.frames * MS_PER_S * 10U) / window) % 10U),
                        static_cast<unsigned>(stats.render_us / frames), static_cast<unsigned>(stats.max_frame_us),
                        static_cast<unsigned>((stats.render_us == 0U) ? 0U
                                                                      : ((static_cast<uint64_t>(stats.flush_us) * PERCENT) /
                                                                         stats.render_us)),
                        static_cast<unsigned>(stats.flush_count / frames), static_cast<unsigned>(stats.flushed_px / frames),
                        static_cast<unsigned>((static_cast<uint64_t>(stats.render_us) * PERCENT) /
                                              (static_cast<uint64_t>(window) * US_PER_MS)));
    send_resp(id, true, text);
}

/** @brief Tách dòng lệnh thành các từ (sửa tại chỗ). */
size_t split_args(char* p_line, char* p_args[], size_t max_args)
{
    size_t count = 0U;
    char* p = p_line;
    while ((*p != '\0') && (count < max_args)) {
        while (*p == ' ') {
            *p++ = '\0';
        }
        if (*p == '\0') {
            break;
        }
        p_args[count++] = p;
        while ((*p != '\0') && (*p != ' ')) {
            ++p;
        }
    }
    return count;
}

void on_command(const Frame& frame)
{
    if (frame.len > CMD_LINE_MAX) {
        send_resp(frame.id, false, "command too long");
        return;
    }
    char line[CMD_LINE_MAX + 1U];
    (void)std::memcpy(line, frame.p_data, frame.len);
    line[frame.len] = '\0';
    char* args[CMD_ARGS_MAX] = {};
    const size_t argc = split_args(line, args, CMD_ARGS_MAX);
    const char* const p_cmd = (argc > 0U) ? args[0] : "";
    const char* const p_arg1 = (argc > 1U) ? args[1] : nullptr;
    const char* const p_arg2 = (argc > 2U) ? args[2] : nullptr;
    const uint8_t id = frame.id;

    if ((std::strcmp(p_cmd, "help") == 0) || (p_cmd[0] == '\0')) {
        cmd_help(id, p_arg1);
    } else if (std::strcmp(p_cmd, "info") == 0) {
        cmd_info(id);
    } else if (std::strcmp(p_cmd, "mem") == 0) {
        cmd_mem(id);
    } else if (std::strcmp(p_cmd, "apps") == 0) {
        cmd_apps(id);
    } else if (std::strcmp(p_cmd, "push") == 0) {
        cmd_push(id, p_arg1, p_arg2);
    } else if (std::strcmp(p_cmd, "pull") == 0) {
        cmd_pull(id, p_arg1);
    } else if ((std::strcmp(p_cmd, "dmesg") == 0) && (p_arg1 != nullptr) && (std::strcmp(p_arg1, "-p") == 0)) {
        cmd_dmesg_previous(id);
    } else if (std::strcmp(p_cmd, "dmesg") == 0) {
        cmd_dmesg(id);
    } else if (std::strcmp(p_cmd, "loglevel") == 0) {
        cmd_loglevel(id, p_arg1, p_arg2);
    } else if ((std::strcmp(p_cmd, "log") == 0) && (p_arg1 != nullptr) && (std::strcmp(p_arg1, "level") == 0)) {
        cmd_loglevel(id, p_arg2, (argc > 3U) ? args[3] : nullptr);
    } else if (std::strcmp(p_cmd, "install") == 0) {
        cmd_install(id);
    } else if (std::strcmp(p_cmd, "uninstall") == 0) {
        cmd_uninstall(id, p_arg1);
    } else if (std::strcmp(p_cmd, "launch") == 0) {
        cmd_launch(id, p_arg1);
    } else if ((std::strcmp(p_cmd, "home") == 0) || (std::strcmp(p_cmd, "back") == 0)) {
        cmd_navigate(id, std::strcmp(p_cmd, "home") == 0);
    } else if (std::strcmp(p_cmd, "uidiag") == 0) {
        fw::UiDiag diag{};
        fw::ui_diag(diag); // Không khóa: đọc được cả khi UI treo.
        char text[TEXT_BUF_LEN];
        (void)std::snprintf(text, sizeof(text), "loops=%u phase=%u for=%ums flush#%u (%ld,%ld)-(%ld,%ld)%s",
                            static_cast<unsigned>(diag.loop_count), static_cast<unsigned>(diag.phase),
                            static_cast<unsigned>(osal::tick_ms() - diag.phase_since_ms),
                            static_cast<unsigned>(diag.flush_count), static_cast<long>(diag.flush_x1),
                            static_cast<long>(diag.flush_y1), static_cast<long>(diag.flush_x2),
                            static_cast<long>(diag.flush_y2), diag.flush_pending ? " PENDING" : "");
        send_resp(id, true, text);
    } else if (std::strcmp(p_cmd, "perf") == 0) {
        cmd_perf(id, p_arg1);
    } else if (std::strcmp(p_cmd, "reboot") == 0) {
        send_resp(id, true, "rebooting");
        osal::delay_ms(REBOOT_DELAY_MS);
        s_p_devices->p_system->restart();
    } else if (bridge_fs_command(id, argc, args, *s_p_devices)) {
        // Lệnh filesystem (bridge_fs.cpp) – thay ls / mkdir / rm cũ.
    } else if (bridge_wifi_command(id, argc, args)) {
        // Wi-Fi: trạng thái, mạng đã lưu, lưu / quên / kết nối (bridge_wifi.cpp).
    } else if (bridge_mirror_command(id, argc, args, *s_p_devices)) {
        // Phản chiếu màn hình qua USB (bridge_mirror.cpp).
    } else if (bridge_input_command(id, argc, args)) {
        // Chạm giả (bridge_input.cpp).
    } else if (bridge_store_command(id, argc, args)) {
        // Kho trực tuyến (bridge_store.cpp).
    } else if (bridge_app_command(id, argc, args, *s_p_devices)) {
        // Lệnh `app ...` (bridge_app.cpp).
    } else if (bridge_diag_command(id, argc, args, *s_p_devices)) {
        // Chẩn đoán: log, trace, event, fault, crash, watchdog (bridge_diag.cpp).
    } else if (bridge_sys_command(id, argc, args, *s_p_devices)) {
        // Lệnh introspection (bridge_sys.cpp).
    } else {
        send_resp(id, false, "unknown command (try: help)");
    }
}

// ============================================================================
// Nhận khung
// ============================================================================
/** @brief Xử lý một khối byte giữa hai byte 0: giải COBS, kiểm CRC. */
bool decode_line(const RxState& rx, Frame& frame)
{
    const size_t len = codec::cobs_decode(rx.line, rx.len, s_rx_payload, sizeof(s_rx_payload));
    if (len < (HEADER_BYTES + CRC_BYTES)) {
        return false;
    }
    const size_t body = len - CRC_BYTES;
    const uint16_t crc = static_cast<uint16_t>(s_rx_payload[body] | (s_rx_payload[body + 1U] << BYTE_SHIFT));
    if (crc != codec::crc16(s_rx_payload, body)) {
        return false;
    }
    frame = Frame{s_rx_payload[0], s_rx_payload[1], &s_rx_payload[HEADER_BYTES], body - HEADER_BYTES};
    return true;
}

/** @brief Tách khung từ phần byte đã đọc của một cổng; true nếu ra một khung hợp lệ. */
bool take_frame(RxState& rx, Frame& frame)
{
    while (rx.chunk_pos < rx.chunk_len) {
        const uint8_t byte = rx.chunk[rx.chunk_pos++];
        if (byte != FRAME_DELIMITER) {
            if (rx.len < sizeof(rx.line)) {
                rx.line[rx.len++] = byte;
            } else {
                rx.is_overflow = true; // Rác quá dài: bỏ tới byte 0 kế tiếp.
            }
            continue;
        }
        const bool is_frame = (rx.len > 0U) && !rx.is_overflow && decode_line(rx, frame);
        rx.len = 0U;
        rx.is_overflow = false;
        if (is_frame) {
            return true;
        }
    }
    return false;
}

/** @brief Hết phiên (máy tính ngắt / đổi cổng): dừng mọi việc đang làm cho máy tính cũ. */
void end_session_work()
{
    close_push();
    bridge_mirror_stop(); // Cũng trả quyền cảm ứng thật nếu đang chạm giả.
}

/** @brief Khung hợp lệ đầu tiên từ một cổng: phiên (và mọi khung gửi đi) chuyển sang cổng đó. */
void claim_session(hal::IDebugPort* p_port)
{
    s_last_rx_ms = osal::tick_ms();
    const bool is_new = !s_is_session || (p_port != s_p_port);
    if (s_is_session && (p_port != s_p_port)) {
        end_session_work(); // Đổi cổng (VD rút USB, máy tính chuyển sang UART): mirror không chạy trên cổng chậm.
    }
    if (is_new) {
        osal::LockGuard guard(tx_mutex()); // Không đổi cổng giữa lúc một khung đang ghi.
        s_p_port = p_port;
        bridge_fs_begin_session(*s_p_devices); // Phiên mới: thư mục hiện tại về "/".
    }
    s_is_session = true;
}

bool read_frame(Frame& frame, uint32_t timeout_ms)
{
    const uint32_t start = osal::tick_ms();
    do {
        bool has_data = false;
        // Hỏi mọi cổng không chờ: cổng im lặng không được làm chậm cổng đang truyền (USB HS).
        for (size_t index = 0U; index < s_port_count; ++index) {
            RxState& rx = s_rx[index];
            if (take_frame(rx, frame)) {
                claim_session(s_ports[index]);
                return true;
            }
            rx.chunk_len = s_ports[index]->read(rx.chunk, sizeof(rx.chunk), 0U);
            rx.chunk_pos = 0U;
            has_data = has_data || (rx.chunk_len > 0U);
            if (take_frame(rx, frame)) {
                claim_session(s_ports[index]);
                return true;
            }
        }
        if (!has_data) {
            // Rỗng hết: chờ ngắn trên cổng của phiên (byte đến cổng kia vẫn nằm trong bộ đệm driver).
            const size_t wait_index = ((s_port_count > 1U) && (s_p_port == s_ports[1])) ? 1U : 0U;
            RxState& rx = s_rx[wait_index];
            rx.chunk_len = s_ports[wait_index]->read(rx.chunk, sizeof(rx.chunk), IDLE_WAIT_MS);
            rx.chunk_pos = 0U;
            if (take_frame(rx, frame)) {
                claim_session(s_ports[wait_index]);
                return true;
            }
        }
    } while ((osal::tick_ms() - start) < timeout_ms);
    return false;
}

void bridge_task(void* p_arg)
{
    (void)p_arg;
    char hello[TEXT_BUF_LEN];
    // Không phát gì cho tới khi máy tính lên tiếng: idf.py monitor vẫn chỉ thấy log chữ thô.
    for (;;) {
        Frame frame{};
        bridge_input_poll();
        if (s_stash.is_set) { // Lệnh đến giữa một lần truyền bị hủy: chạy ngay.
            s_stash.is_set = false;
            on_command(Frame{TYPE_CMD, s_stash.id, s_stash.data, s_stash.len});
            continue;
        }
        if (!read_frame(frame, READ_TIMEOUT_MS)) {
            const bool is_timeout = (osal::tick_ms() - s_last_rx_ms) > SESSION_TIMEOUT_MS;
            if (s_is_session && (is_timeout || !s_p_port->is_connected())) {
                s_is_session = false; // Máy tính đã ngắt / rút cáp: log về dạng chữ thô.
                end_session_work();
            }
            continue;
        }
        switch (frame.type) {
        case TYPE_CMD:
            on_command(frame);
            break;
        case TYPE_DATA_IN:
            on_push_data(frame);
            break;
        case TYPE_PING:
            // mtu theo cổng vừa gửi PING (phiên có thể chuyển giữa UART và USB).
            (void)std::snprintf(hello, sizeof(hello), "gach-bridge %u %s mtu=%u",
                                static_cast<unsigned>(PROTOCOL_VERSION), s_p_devices->p_board_name,
                                static_cast<unsigned>(port_max_data()));
            (void)send_frame(TYPE_HELLO, frame.id, reinterpret_cast<const uint8_t*>(hello), std::strlen(hello),
                             osal::WAIT_FOREVER);
            break;
        default:
            break; // ACK lạc (pull đã hủy) hoặc loại khung chưa hỗ trợ.
        }
    }
}

} // namespace

common::Status bridge_start(const hal::Devices& devices)
{
    if (s_is_running) {
        return common::Status::ERR_STATE;
    }
    if ((devices.p_debug_port == nullptr) || (devices.p_system == nullptr)) {
        return common::Status::ERR_NOT_SUPPORTED;
    }
    common::Status status = devices.p_debug_port->init();
    if (!common::is_ok(status)) {
        return status;
    }
    s_p_devices = &devices;
    s_p_port = devices.p_debug_port;
    s_ports[s_port_count++] = devices.p_debug_port;
    if (devices.p_debug_port_alt != nullptr) {
        const common::Status alt_status = devices.p_debug_port_alt->init();
        if (common::is_ok(alt_status)) {
            s_ports[s_port_count++] = devices.p_debug_port_alt;
        } else {
            LOGW("bridge", "second debug port unavailable (status=%u)", static_cast<unsigned>(alt_status));
        }
    }
    status = osal::task_create(osal::TaskConfig{"gach_bridge", TASK_STACK_BYTES, TASK_PRIORITY, TASK_CORE},
                               &bridge_task, nullptr);
    s_is_running = common::is_ok(status);
    return status;
}

bool bridge_run_on_ui(UiFn fn, void* p_ctx)
{
    constexpr uint32_t POLL_MS = 20U;
    constexpr uint32_t TIMEOUT_MS = 5000U;
    {
        fw::UiLock lock;
        s_ui_job = UiJob{fn, p_ctx, false};
        lv_timer_t* const p_timer = lv_timer_create(&ui_job_cb, 0U, nullptr);
        lv_timer_set_repeat_count(p_timer, 1); // Một lần rồi tự xóa.
    }
    for (uint32_t waited = 0U; waited < TIMEOUT_MS; waited += POLL_MS) {
        osal::delay_ms(POLL_MS);
        fw::UiLock lock;
        if (s_ui_job.is_done) {
            return true;
        }
    }
    return false;
}

void bridge_for_each_log_line(LineFn fn, void* p_ctx)
{
    constexpr size_t CHUNK = LOG_CHUNK; // Mỗi dòng log đi trọn một lần gọi.
    char chunk[CHUNK + 1U];
    uint32_t pos = 0U;
    const uint32_t end = log_history::total(); // Log phát sinh trong lúc duyệt không làm vòng lặp kéo dài mãi.
    while (pos < end) {
        const uint32_t chunk_pos = pos;
        const size_t count = log_history::read(pos, chunk, CHUNK);
        if (count == 0U) {
            break;
        }
        size_t start = 0U;
        for (size_t index = 0U; index < count; ++index) {
            if (chunk[index] == '\n') {
                chunk[index] = '\0';
                fn(&chunk[start], p_ctx);
                start = index + 1U;
            }
        }
        const bool is_tail = start < count;
        if (is_tail && (start == 0U) && (count == CHUNK)) {
            chunk[count] = '\0';
            fn(chunk, p_ctx); // Dòng dài hơn một khối: từng khúc.
        } else if (is_tail && (pos < end)) {
            pos = chunk_pos + static_cast<uint32_t>(start); // Đọc lại dòng dở ở lượt sau cho trọn.
        } else if (is_tail) {
            chunk[count] = '\0';
            fn(&chunk[start], p_ctx); // Dòng cuối chưa có '\n'.
        } else {
            // Khối kết thúc đúng ở '\n'.
        }
    }
}

void bridge_text(uint8_t id, const char* p_text)
{
    send_text(id, p_text);
}

void bridge_resp(uint8_t id, bool is_ok, const char* p_text)
{
    send_resp(id, is_ok, p_text);
}

bool bridge_send(uint8_t type, uint8_t id, const uint8_t* p_data, size_t len, uint32_t lock_timeout_ms)
{
    return send_frame(type, id, p_data, len, lock_timeout_ms);
}

size_t bridge_max_data()
{
    return port_max_data();
}

bool bridge_wait_ack(uint8_t id, uint32_t timeout_ms)
{
    return wait_ack(id, timeout_ms);
}

void log_history_append(const char* p_text, size_t len)
{
    log_history::append(p_text, len);
}

void log_history_set_persist(char* p_buf, size_t capacity)
{
    log_history::set_persist(p_buf, capacity);
}

bool bridge_session_on_primary()
{
    return s_is_running && s_is_session && (s_port_count > 0U) && (s_p_port == s_ports[0]);
}

bool bridge_log(const char* p_text, size_t len)
{
    if (!s_is_running || !s_is_session) {
        return false; // Không có máy tính: người gọi in chữ thô như bình thường.
    }
    const size_t max_data = port_max_data();
    for (size_t offset = 0U; offset < len; offset += max_data) {
        const size_t chunk = ((len - offset) < max_data) ? (len - offset) : max_data;
        if (!send_frame(TYPE_LOG, 0U, reinterpret_cast<const uint8_t*>(&p_text[offset]), chunk, LOG_LOCK_TIMEOUT_MS)) {
            return true; // Bận (gọi lồng từ trong đường ghi): bỏ dòng log thay vì làm hỏng khung.
        }
    }
    return true;
}

} // namespace runtime
