/**
 * @file    proc_fs.cpp
 * @brief   `proc/` (ý tưởng procfs của NuttX/Linux): trạng thái hệ thống dưới dạng file chữ, chỉ đọc.
 *
 * Nội dung sinh tại lúc open() vào bộ đệm tĩnh của file đó (tối đa PROC_MAX_OPEN file mở cùng lúc), đọc tuần tự
 * tới hết. Kích thước báo 0 như /proc của Linux. Dùng được từ `gach cat proc/...`, app Lua có quyền storage,
 * System Monitor...
 */
#include <cstdarg>
#include <cstdio>
#include <cstring>

#include "framework/app.hpp"
#include "framework/app_manager.hpp"
#include "framework/services.hpp"
#include "framework/system.hpp"
#include "framework/ui_lock.hpp"
#include "framework/wifi_service.hpp"
#include "hal_api/board.hpp"
#include "osal/osal.hpp"
#include "runtime/runtime.hpp"
#include "runtime/sdk_version.hpp"

namespace runtime {

namespace {

constexpr size_t PROC_MAX_OPEN = 2U;
constexpr size_t PROC_BUF_LEN = 4096U;
constexpr size_t PROC_MAX_TASKS = 32U;
constexpr uint32_t MS_PER_S = 1000U;
constexpr uint32_t BYTES_PER_KB = 1024U;
constexpr uint64_t BYTES_PER_KB_64 = 1024U;

/** @brief Bộ đệm có giới hạn: printf nối thêm, tràn thì cắt (không bao giờ ghi quá). */
class Writer {
public:
    Writer(char* p_buf, size_t cap) : m_p_buf(p_buf), m_cap(cap), m_len(0U) { m_p_buf[0] = '\0'; }

    [[gnu::format(printf, 2, 3)]] void printf(const char* p_fmt, ...)
    {
        if (m_len + 1U >= m_cap) {
            return;
        }
        va_list args;
        va_start(args, p_fmt);
        const int written = std::vsnprintf(&m_p_buf[m_len], m_cap - m_len, p_fmt, args);
        va_end(args);
        if (written > 0) {
            const size_t room = m_cap - m_len - 1U;
            m_len += (static_cast<size_t>(written) < room) ? static_cast<size_t>(written) : room;
        }
    }

    size_t length() const { return m_len; }

private:
    char* m_p_buf;
    size_t m_cap;
    size_t m_len;
};

const hal::Devices* s_p_devices = nullptr;

const char* task_state(hal::TaskState state)
{
    switch (state) {
    case hal::TaskState::RUNNING: return "R";
    case hal::TaskState::READY: return "r";
    case hal::TaskState::BLOCKED: return "B";
    case hal::TaskState::SUSPENDED: return "S";
    case hal::TaskState::DELETED: return "D";
    default: return "?";
    }
}

const char* reset_name(hal::ResetReason reason)
{
    switch (reason) {
    case hal::ResetReason::POWER_ON: return "power_on";
    case hal::ResetReason::EXTERNAL: return "external";
    case hal::ResetReason::SOFTWARE: return "software";
    case hal::ResetReason::PANIC: return "panic";
    case hal::ResetReason::INT_WATCHDOG: return "int_watchdog";
    case hal::ResetReason::TASK_WATCHDOG: return "task_watchdog";
    case hal::ResetReason::OTHER_WATCHDOG: return "watchdog";
    case hal::ResetReason::BROWNOUT: return "brownout";
    case hal::ResetReason::DEEP_SLEEP: return "deep_sleep";
    default: return "other";
    }
}

const char* wifi_status_name(fw::WifiStatus status)
{
    switch (status) {
    case fw::WifiStatus::UNAVAILABLE: return "unavailable";
    case fw::WifiStatus::CONNECTING: return "connecting";
    case fw::WifiStatus::CONNECTED: return "connected";
    case fw::WifiStatus::FAILED: return "failed";
    default: return "disconnected";
    }
}

// ---- Nội dung từng file ----
void gen_version(Writer& out)
{
    hal::FirmwareInfo fw_info{};
    hal::ChipDetails chip{};
    (void)s_p_devices->p_system->get_firmware_info(fw_info);
    (void)s_p_devices->p_system->get_chip_details(chip);
    out.printf("os         gach-os %s\n", fw_info.version);
    out.printf("build      %s %s\n", fw_info.build_date, fw_info.build_time);
    out.printf("board      %s\n", s_p_devices->p_board_name);
    out.printf("chip       %s rev %u.%u, %u core(s) @ %u MHz\n", chip.model, static_cast<unsigned>(chip.revision / 100U),
               static_cast<unsigned>(chip.revision % 100U), static_cast<unsigned>(chip.cores),
               static_cast<unsigned>(chip.cpu_mhz));
    out.printf("chip_sdk   %s\n", fw_info.sdk_version);
    out.printf("gach_sdk   %u\n", static_cast<unsigned>(SDK_VERSION));
}

void gen_uptime(Writer& out)
{
    hal::BootInfo boot{};
    (void)s_p_devices->p_system->get_boot_info(boot);
    out.printf("uptime_s   %u\n", static_cast<unsigned>(osal::tick_ms() / MS_PER_S));
    out.printf("boot_count %u\n", static_cast<unsigned>(boot.boot_count));
    out.printf("reset      %s\n", reset_name(boot.reason));
}

void gen_meminfo(Writer& out)
{
    hal::MemoryStats mem{};
    (void)s_p_devices->p_system->get_memory_stats(mem);
    out.printf("internal_total_kb   %u\n", static_cast<unsigned>(mem.internal_total / BYTES_PER_KB));
    out.printf("internal_free_kb    %u\n", static_cast<unsigned>(mem.internal_free / BYTES_PER_KB));
    out.printf("internal_min_kb     %u\n", static_cast<unsigned>(mem.internal_min / BYTES_PER_KB));
    out.printf("internal_largest_kb %u\n", static_cast<unsigned>(mem.internal_largest / BYTES_PER_KB));
    out.printf("psram_total_kb      %u\n", static_cast<unsigned>(mem.psram_total / BYTES_PER_KB));
    out.printf("psram_free_kb       %u\n", static_cast<unsigned>(mem.psram_free / BYTES_PER_KB));
    out.printf("psram_min_kb        %u\n", static_cast<unsigned>(mem.psram_min / BYTES_PER_KB));
}

void gen_cpu(Writer& out)
{
    hal::CpuStats cpu{};
    (void)s_p_devices->p_system->get_cpu_stats(cpu);
    for (uint8_t core = 0U; (core < cpu.core_count) && (core < hal::SYSTEM_MAX_CORES); ++core) {
        out.printf("core%u_load_pct %u\n", static_cast<unsigned>(core), static_cast<unsigned>(cpu.load_pct[core]));
    }
    out.printf("tasks          %u\n", static_cast<unsigned>(cpu.task_count));
}

hal::TaskInfo s_tasks[PROC_MAX_TASKS];

void gen_tasks(Writer& out)
{
    size_t count = 0U;
    uint64_t total = 0U;
    if (!common::is_ok(s_p_devices->p_system->get_tasks(s_tasks, PROC_MAX_TASKS, count, total))) {
        out.printf("not supported\n");
        return;
    }
    out.printf("%-16s %s %4s %4s %8s\n", "NAME", "S", "PRIO", "CORE", "STK_FREE");
    for (size_t index = 0U; index < count; ++index) {
        const hal::TaskInfo& task = s_tasks[index];
        out.printf("%-16s %s %4u %4d %8u\n", task.name, task_state(task.state), static_cast<unsigned>(task.priority),
                   static_cast<int>(task.core), static_cast<unsigned>(task.stack_free_min));
    }
}

void gen_wifi(Writer& out)
{
    fw::UiLock lock; // WifiService chỉ dùng trong UI task (UiLock đệ quy: an toàn khi gọi từ chính UI task).
    const fw::WifiService& wifi = fw::services().wifi();
    char ip[fw::IP_ADDRESS_BUF_LEN] = {};
    int8_t rssi = 0;
    (void)wifi.ip_address(ip, sizeof(ip));
    out.printf("status     %s\n", wifi_status_name(wifi.status()));
    out.printf("ssid       %s\n", (wifi.current_ssid()[0] != '\0') ? wifi.current_ssid() : "-");
    out.printf("ip         %s\n", (ip[0] != '\0') ? ip : "-");
    if (wifi.link_rssi(rssi)) {
        out.printf("rssi_dbm   %d\n", static_cast<int>(rssi));
    }
    out.printf("saved      %u\n", static_cast<unsigned>(wifi.saved_count()));
}

void gen_apps(Writer& out)
{
    fw::UiLock lock;
    const fw::AppManager& apps = fw::app_manager();
    const fw::App* const p_front = apps.foreground();
    out.printf("%-24s %-18s %s\n", "ID", "NAME", "STATE");
    for (size_t index = 0U; index < apps.count(); ++index) {
        const fw::App* const p_app = apps.at(index);
        if (p_app == nullptr) {
            continue;
        }
        bool is_open = false;
        for (size_t level = 0U; level < apps.stack_depth(); ++level) {
            is_open = is_open || (apps.stack_at(level) == p_app);
        }
        const char* p_state = (p_app == p_front) ? "foreground" : (is_open ? "background" : "stopped");
        if (!apps.is_enabled(p_app->info().p_id)) {
            p_state = "disabled";
        }
        out.printf("%-24s %-18s %s\n", p_app->info().p_id, p_app->info().p_name, p_state);
    }
}

void mount_line(Writer& out, const char* p_where, hal::IFileSystem* p_fs)
{
    hal::MountInfo info{};
    uint64_t total = 0U;
    uint64_t free_bytes = 0U;
    const bool is_up = (p_fs != nullptr) && p_fs->is_mounted();
    if (is_up) {
        (void)p_fs->get_mount_info(info);
        (void)p_fs->get_capacity(total, free_bytes);
    }
    out.printf("%-6s %-9s %10llu %10llu %s\n", p_where, is_up ? info.fs_type : "-",
               static_cast<unsigned long long>(total / BYTES_PER_KB_64),
               static_cast<unsigned long long>(free_bytes / BYTES_PER_KB_64), is_up ? "mounted" : "absent");
}

void gen_mounts(Writer& out)
{
    out.printf("%-6s %-9s %10s %10s %s\n", "PATH", "TYPE", "TOTAL_KB", "FREE_KB", "STATE");
    const hal::IMountTable* const p_table = s_p_devices->p_mounts;
    if (p_table == nullptr) {
        mount_line(out, "/", s_p_devices->p_fs);
        return;
    }
    mount_line(out, "/", p_table->root());
    for (size_t index = 0U; index < p_table->mount_count(); ++index) {
        char where[24];
        (void)std::snprintf(where, sizeof(where), "/%s", p_table->mount_name(index));
        hal::IFileSystem* const p_fs = p_table->mount_fs(index);
        if (std::strcmp(p_table->mount_name(index), "proc") == 0) {
            out.printf("%-6s %-9s %10s %10s %s\n", where, "procfs", "-", "-", "mounted");
        } else {
            mount_line(out, where, p_fs);
        }
    }
}

/** @brief Một file trong proc/. */
struct ProcEntry {
    const char* p_name;
    void (*generate)(Writer& out);
};

const ProcEntry ENTRIES[] = {
    {"version", &gen_version}, {"uptime", &gen_uptime}, {"meminfo", &gen_meminfo}, {"cpu", &gen_cpu},
    {"tasks", &gen_tasks},     {"wifi", &gen_wifi},     {"apps", &gen_apps},       {"mounts", &gen_mounts},
};

const ProcEntry* find_entry(const char* p_path)
{
    while ((p_path != nullptr) && (*p_path == '/')) {
        ++p_path;
    }
    for (const ProcEntry& entry : ENTRIES) {
        if ((p_path != nullptr) && (std::strcmp(entry.p_name, p_path) == 0)) {
            return &entry;
        }
    }
    return nullptr;
}

bool is_dir_path(const char* p_path)
{
    while ((p_path != nullptr) && (*p_path == '/')) {
        ++p_path;
    }
    return (p_path == nullptr) || (*p_path == '\0');
}

/** @brief procfs: IFileSystem chỉ đọc. */
class ProcFs final : public hal::IFileSystem {
public:
    bool is_mounted() const override { return s_p_devices != nullptr; }

    common::Status open(const char* p_path, hal::OpenMode mode, hal::FileHandle& handle) override
    {
        handle = hal::INVALID_FILE;
        const ProcEntry* const p_entry = find_entry(p_path);
        if (mode != hal::OpenMode::READ) {
            return common::Status::ERR_NOT_SUPPORTED;
        }
        if ((p_entry == nullptr) || !is_mounted()) {
            return common::Status::ERR_NOT_FOUND;
        }
        size_t slot = PROC_MAX_OPEN;
        {
            osal::LockGuard guard(lock());
            for (size_t index = 0U; index < PROC_MAX_OPEN; ++index) {
                if (!m_slots[index].is_used) {
                    m_slots[index].is_used = true;
                    slot = index;
                    break;
                }
            }
        }
        if (slot == PROC_MAX_OPEN) {
            return common::Status::ERR_NO_MEM;
        }
        Writer out(m_slots[slot].buffer, sizeof(m_slots[slot].buffer));
        p_entry->generate(out); // Ngoài khóa slot: gen_wifi/gen_apps lấy UiLock.
        m_slots[slot].length = out.length();
        m_slots[slot].pos = 0U;
        handle = static_cast<hal::FileHandle>(slot);
        return common::Status::OK;
    }

    common::Status read(hal::FileHandle handle, uint8_t* p_buf, size_t len, size_t& read_len) override
    {
        read_len = 0U;
        Slot* const p_slot = slot_of(handle);
        if ((p_slot == nullptr) || (p_buf == nullptr)) {
            return common::Status::ERR_PARAM;
        }
        const size_t left = p_slot->length - p_slot->pos;
        read_len = (len < left) ? len : left;
        std::memcpy(p_buf, &p_slot->buffer[p_slot->pos], read_len);
        p_slot->pos += read_len;
        return common::Status::OK;
    }

    common::Status write(hal::FileHandle handle, const uint8_t* p_data, size_t len) override
    {
        (void)handle;
        (void)p_data;
        (void)len;
        return common::Status::ERR_NOT_SUPPORTED;
    }

    void close(hal::FileHandle handle) override
    {
        Slot* const p_slot = slot_of(handle);
        if (p_slot != nullptr) {
            osal::LockGuard guard(lock());
            p_slot->is_used = false;
        }
    }

    bool exists(const char* p_path, bool& is_dir) override
    {
        is_dir = is_dir_path(p_path);
        return is_dir || (find_entry(p_path) != nullptr);
    }

    common::Status list_dir(const char* p_path, hal::DirCallback callback, void* p_ctx) override
    {
        if (!is_dir_path(p_path) || (callback == nullptr)) {
            return common::Status::ERR_NOT_FOUND;
        }
        for (const ProcEntry& entry : ENTRIES) {
            hal::DirEntry item{};
            (void)std::snprintf(item.name, sizeof(item.name), "%s", entry.p_name);
            if (!callback(item, p_ctx)) {
                break;
            }
        }
        return common::Status::OK;
    }

    common::Status stat(const char* p_path, hal::DirEntry& entry) override
    {
        entry = hal::DirEntry{};
        if (is_dir_path(p_path)) {
            (void)std::snprintf(entry.name, sizeof(entry.name), "proc");
            entry.is_dir = true;
            return common::Status::OK;
        }
        const ProcEntry* const p_entry = find_entry(p_path);
        if (p_entry == nullptr) {
            return common::Status::ERR_NOT_FOUND;
        }
        (void)std::snprintf(entry.name, sizeof(entry.name), "%s", p_entry->p_name);
        return common::Status::OK; // Kích thước 0 (như /proc của Linux): đọc tới hết.
    }

    common::Status make_dir(const char* p_path) override
    {
        (void)p_path;
        return common::Status::ERR_NOT_SUPPORTED;
    }

    common::Status remove(const char* p_path) override
    {
        (void)p_path;
        return common::Status::ERR_NOT_SUPPORTED;
    }

private:
    struct Slot {
        bool is_used;
        size_t length;
        size_t pos;
        char buffer[PROC_BUF_LEN];
    };

    Slot* slot_of(hal::FileHandle handle)
    {
        return ((handle >= 0) && (static_cast<size_t>(handle) < PROC_MAX_OPEN) && m_slots[handle].is_used)
                   ? &m_slots[handle]
                   : nullptr;
    }

    static osal::Mutex& lock()
    {
        static osal::Mutex s_mutex; // Tạo khi dùng lần đầu (sau khi RTOS chạy).
        return s_mutex;
    }

    Slot m_slots[PROC_MAX_OPEN] = {};
};

ProcFs s_proc;

} // namespace

hal::IFileSystem& proc_fs(const hal::Devices& devices)
{
    s_p_devices = &devices;
    return s_proc;
}

} // namespace runtime
