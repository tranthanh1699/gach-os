/**
 * @file    script_fs.cpp
 * @brief   gach.fs (SDK v9): file cho app Lua – `proc/` chỉ đọc (không cần quyền) + thư mục riêng của app trên flash
 *          `data/apps/<id>/` (quyền `storage`). App không thoát được ra ngoài hai vùng này.
 */
#include <cstdio>
#include <cstring>

#include "fs_utils.hpp"
#include "hal_api/filesystem.hpp"
#include "lua.hpp"
#include "manifest.hpp"
#include "osal/osal.hpp"
#include "script_host.hpp"

namespace runtime {

namespace {

constexpr size_t FS_IO_MAX = 16U * 1024U;        /**< Byte tối đa mỗi lần read / write (file lớn: đọc theo khúc). */
constexpr size_t FS_LIST_MAX = 128U;             /**< Mục tối đa mỗi lần list. */
constexpr size_t FS_PATH_LEN = hal::FS_PATH_MAX_LEN + 1U;
constexpr size_t SKIP_CHUNK = 512U;
constexpr const char* APP_DATA_ROOT = "data/apps"; /**< Thư mục riêng: data/apps/<id> (flash, xem VFS). */
constexpr const char* PROC_PREFIX = "proc";
constexpr uint32_t FS_QUOTA_BYTES = 1024U * 1024U; /**< Hạn mức thư mục riêng mỗi app (flash dùng chung 8000 KB). */
constexpr uint32_t FS_BLOCK_BYTES = 4096U;         /**< Đơn vị cấp phát LittleFS: mỗi file / thư mục tính tròn lên. */
constexpr size_t FS_DIR_QUEUE = 64U;               /**< Thư mục tối đa khi tính dung lượng (vượt: coi như đầy). */

uint8_t s_io_buf[FS_IO_MAX]; /**< Bộ đệm đọc (runtime .bss trong PSRAM). */
char s_dir_queue[FS_DIR_QUEUE][FS_PATH_LEN]; /**< Hàng đợi duyệt theo chiều rộng khi tính dung lượng (không đệ quy). */

/** @return Byte tính vào hạn mức cho một file (ít nhất một khối, tròn lên theo khối). */
uint32_t charged_bytes(uint32_t size)
{
    const uint32_t blocks = (size + FS_BLOCK_BYTES - 1U) / FS_BLOCK_BYTES;
    return ((blocks == 0U) ? 1U : blocks) * FS_BLOCK_BYTES;
}

/** @brief Ngữ cảnh tính dung lượng: cộng file, xếp hàng thư mục con. */
struct UsageScan {
    const char* p_dir;
    size_t tail;
    uint64_t used;
    bool is_overflow;
};

bool scan_entry(const hal::DirEntry& entry, void* p_arg)
{
    auto* const p_scan = static_cast<UsageScan*>(p_arg);
    if (!entry.is_dir) {
        p_scan->used += charged_bytes(entry.size);
        return true;
    }
    p_scan->used += FS_BLOCK_BYTES;
    if (p_scan->tail >= FS_DIR_QUEUE) {
        p_scan->is_overflow = true;
        return false;
    }
    const int written = std::snprintf(s_dir_queue[p_scan->tail], FS_PATH_LEN, "%s/%s", p_scan->p_dir, entry.name);
    if ((written > 0) && (static_cast<size_t>(written) < FS_PATH_LEN)) {
        p_scan->tail++;
    }
    return true;
}

/** @brief Đường dẫn app đã được kiểm và dịch sang cây file. */
struct Resolved {
    char path[FS_PATH_LEN];
    bool is_proc;
};

/** @return true nếu đoạn đường dẫn có ".." hoặc '\'. */
bool is_unsafe(const char* p_path)
{
    if (std::strchr(p_path, '\\') != nullptr) {
        return true;
    }
    const char* p = p_path;
    while (*p != '\0') {
        const char* const p_end = std::strchr(p, '/');
        const size_t len = (p_end != nullptr) ? static_cast<size_t>(p_end - p) : std::strlen(p);
        if ((len == 2U) && (p[0] == '.') && (p[1] == '.')) {
            return true;
        }
        p += len;
        while (*p == '/') {
            ++p;
        }
    }
    return false;
}

/** @return true nếu đường dẫn thuộc procfs ("proc" hoặc "proc/..."). */
bool is_proc_path(const char* p_path)
{
    const size_t prefix_len = std::strlen(PROC_PREFIX);
    return (std::strncmp(p_path, PROC_PREFIX, prefix_len) == 0) &&
           ((p_path[prefix_len] == '\0') || (p_path[prefix_len] == '/'));
}

} // namespace

/** @brief Bindings gach.fs (friend của ScriptHost). */
struct FsApi {
    static ScriptHost& host(lua_State* p_lua) { return *ScriptHost::from_lua(p_lua); }

    /** @brief Cộng thời gian chờ flash / thẻ vào hạn chạy của script (thời gian của hệ thống, không phải script). */
    static void credit_io(lua_State* p_lua, uint32_t start_ms) { host(p_lua).m_deadline += osal::tick_ms() - start_ms; }

    /** @brief Kiểm + dịch đường dẫn ở `arg`. Lỗi Lua nếu không an toàn / thiếu quyền. */
    static Resolved resolve(lua_State* p_lua, int arg, bool is_optional)
    {
        const char* p_in = is_optional ? luaL_optstring(p_lua, arg, "") : luaL_checkstring(p_lua, arg);
        while (*p_in == '/') {
            ++p_in;
        }
        if (is_unsafe(p_in)) {
            (void)luaL_error(p_lua, "path must stay inside the app folder (no '..' or '\\')");
        }
        Resolved out{};
        out.is_proc = is_proc_path(p_in);
        int written = 0;
        if (out.is_proc) {
            written = std::snprintf(out.path, sizeof(out.path), "%s", p_in);
        } else {
            if ((host(p_lua).m_manifest.permissions & PERMISSION_STORAGE) == 0U) {
                (void)luaL_error(p_lua, "permission 'storage' not declared in manifest");
            }
            const bool is_root = (p_in[0] == '\0') || (std::strcmp(p_in, ".") == 0);
            written = std::snprintf(out.path, sizeof(out.path), "%s/%s%s%s", APP_DATA_ROOT,
                                    host(p_lua).m_manifest.id, is_root ? "" : "/", is_root ? "" : p_in);
        }
        if ((written <= 0) || (static_cast<size_t>(written) >= sizeof(out.path))) {
            (void)luaL_error(p_lua, "path too long");
        }
        return out;
    }

    static void require_writable(lua_State* p_lua, const Resolved& target)
    {
        if (target.is_proc) {
            (void)luaL_error(p_lua, "proc/ is read-only");
        }
    }

    static int fail(lua_State* p_lua, const char* p_message)
    {
        lua_pushnil(p_lua);
        lua_pushstring(p_lua, p_message);
        return 2;
    }

    /** @brief Tạo thư mục riêng của app (và cha) nếu chưa có. */
    static common::Status ensure_app_root(lua_State* p_lua)
    {
        char root[FS_PATH_LEN];
        (void)std::snprintf(root, sizeof(root), "%s/%s", APP_DATA_ROOT, host(p_lua).m_manifest.id);
        return make_dirs(*host(p_lua).m_p_fs, root);
    }

    /** @return Byte đã dùng trong thư mục riêng (tính lần đầu bằng cách duyệt cây, sau đó cập nhật theo thao tác). */
    static uint32_t usage(lua_State* p_lua)
    {
        ScriptHost& h = host(p_lua);
        if (h.m_fs_known) {
            return h.m_fs_used;
        }
        UsageScan scan{nullptr, 1U, 0U, false};
        (void)std::snprintf(s_dir_queue[0], FS_PATH_LEN, "%s/%s", APP_DATA_ROOT, h.m_manifest.id);
        for (size_t head = 0U; (head < scan.tail) && !scan.is_overflow; ++head) {
            scan.p_dir = s_dir_queue[head];
            (void)h.m_p_fs->list_dir_detailed(s_dir_queue[head], &scan_entry, &scan); // Chưa có thư mục: 0 byte.
        }
        // Quá nhiều thư mục để đếm: coi như đầy (chặn ghi thêm) thay vì cho vượt hạn mức.
        h.m_fs_used = (scan.is_overflow || (scan.used > FS_QUOTA_BYTES)) ? FS_QUOTA_BYTES
                                                                          : static_cast<uint32_t>(scan.used);
        h.m_fs_known = true;
        return h.m_fs_used;
    }

    /** @return Số thư mục trên đường tới `p_dir` (trong thư mục riêng) chưa tồn tại – mỗi cái tốn một khối khi tạo. */
    static uint32_t missing_dirs(lua_State* p_lua, const char* p_dir)
    {
        char prefix[FS_PATH_LEN];
        const size_t root_len = std::strlen(APP_DATA_ROOT) + 1U + std::strlen(host(p_lua).m_manifest.id);
        uint32_t missing = 0U;
        const size_t len = std::strlen(p_dir);
        for (size_t end = root_len + 1U; end <= len; ++end) { // Gốc thư mục riêng không tính (như lúc duyệt cây).
            if ((end == len) || (p_dir[end] == '/')) {
                (void)std::snprintf(prefix, sizeof(prefix), "%.*s", static_cast<int>(end), p_dir);
                bool is_dir = false;
                missing += host(p_lua).m_p_fs->exists(prefix, is_dir) ? 0U : 1U;
            }
        }
        return missing;
    }

    /** @brief Cập nhật số byte đã dùng (đã biết) theo thay đổi. */
    static void charge(lua_State* p_lua, int64_t delta)
    {
        ScriptHost& h = host(p_lua);
        const int64_t next = static_cast<int64_t>(h.m_fs_used) + delta;
        h.m_fs_used = (next < 0) ? 0U : static_cast<uint32_t>(next);
    }

    // ---- gach.fs.usage() -> used, quota ----
    static int usage_fn(lua_State* p_lua)
    {
        if ((host(p_lua).m_manifest.permissions & PERMISSION_STORAGE) == 0U) {
            return luaL_error(p_lua, "permission 'storage' not declared in manifest");
        }
        const uint32_t start = osal::tick_ms();
        const uint32_t used = usage(p_lua);
        credit_io(p_lua, start);
        lua_pushinteger(p_lua, static_cast<lua_Integer>(used));
        lua_pushinteger(p_lua, static_cast<lua_Integer>(FS_QUOTA_BYTES));
        return 2;
    }

    // ---- gach.fs.read(path [, offset [, max]]) ----
    static int read(lua_State* p_lua)
    {
        const Resolved target = resolve(p_lua, 1, false);
        const lua_Integer offset = luaL_optinteger(p_lua, 2, 0);
        const lua_Integer max = luaL_optinteger(p_lua, 3, static_cast<lua_Integer>(FS_IO_MAX));
        luaL_argcheck(p_lua, offset >= 0, 2, "offset must be >= 0");
        luaL_argcheck(p_lua, (max >= 0) && (max <= static_cast<lua_Integer>(FS_IO_MAX)), 3, "max must be 0..16384");
        hal::IFileSystem& fs = *host(p_lua).m_p_fs;
        const uint32_t start = osal::tick_ms();
        hal::FileHandle handle = hal::INVALID_FILE;
        if (!common::is_ok(fs.open(target.path, hal::OpenMode::READ, handle))) {
            credit_io(p_lua, start);
            return fail(p_lua, "no such file");
        }
        // HAL không có seek: bỏ qua `offset` byte bằng cách đọc (file trong app thường nhỏ).
        bool is_ok = true;
        for (lua_Integer skipped = 0; is_ok && (skipped < offset);) {
            const size_t want = ((offset - skipped) < static_cast<lua_Integer>(SKIP_CHUNK))
                                    ? static_cast<size_t>(offset - skipped)
                                    : SKIP_CHUNK;
            size_t got = 0U;
            is_ok = common::is_ok(fs.read(handle, s_io_buf, want, got)) && (got > 0U);
            skipped += static_cast<lua_Integer>(got);
        }
        size_t total = 0U;
        while (is_ok && (total < static_cast<size_t>(max))) {
            size_t got = 0U;
            is_ok = common::is_ok(fs.read(handle, &s_io_buf[total], static_cast<size_t>(max) - total, got));
            if (got == 0U) {
                break;
            }
            total += got;
        }
        fs.close(handle);
        credit_io(p_lua, start);
        lua_pushlstring(p_lua, reinterpret_cast<const char*>(s_io_buf), total); // Quá cuối file: chuỗi rỗng.
        return 1;
    }

    // ---- gach.fs.write(path, data) ----
    static int write(lua_State* p_lua)
    {
        const Resolved target = resolve(p_lua, 1, false);
        require_writable(p_lua, target);
        size_t len = 0U;
        const char* const p_data = luaL_checklstring(p_lua, 2, &len);
        luaL_argcheck(p_lua, len <= FS_IO_MAX, 2, "data too long (max 16384 bytes per call)");
        hal::IFileSystem& fs = *host(p_lua).m_p_fs;
        const uint32_t start = osal::tick_ms();
        char parent[FS_PATH_LEN];
        (void)std::snprintf(parent, sizeof(parent), "%s", target.path);
        char* const p_slash = std::strrchr(parent, '/');
        if (p_slash != nullptr) {
            *p_slash = '\0';
        }
        // Hạn mức: dung lượng mới = đã dùng - bản cũ của file + bản mới + thư mục cha sắp tạo.
        const uint32_t used = usage(p_lua);
        hal::DirEntry old{};
        const bool has_old = common::is_ok(fs.stat(target.path, old)) && !old.is_dir;
        const int64_t delta = static_cast<int64_t>(charged_bytes(static_cast<uint32_t>(len))) -
                              (has_old ? static_cast<int64_t>(charged_bytes(old.size)) : 0) +
                              (static_cast<int64_t>(missing_dirs(p_lua, parent)) * FS_BLOCK_BYTES);
        if ((static_cast<int64_t>(used) + delta) > static_cast<int64_t>(FS_QUOTA_BYTES)) {
            credit_io(p_lua, start);
            return fail(p_lua, "storage quota exceeded (1 MiB per app)");
        }
        (void)ensure_app_root(p_lua);
        common::Status status = make_dirs(fs, parent);
        hal::FileHandle handle = hal::INVALID_FILE;
        if (common::is_ok(status)) {
            status = fs.open(target.path, hal::OpenMode::WRITE, handle);
        }
        if (common::is_ok(status)) {
            status = fs.write(handle, reinterpret_cast<const uint8_t*>(p_data), len);
            fs.close(handle);
        }
        credit_io(p_lua, start);
        if (!common::is_ok(status)) {
            host(p_lua).m_fs_known = false; // Ghi dở: đếm lại lần sau cho đúng.
            return fail(p_lua, "write failed (no flash storage or full?)");
        }
        charge(p_lua, delta);
        lua_pushboolean(p_lua, 1);
        return 1;
    }

    /** @brief Ngữ cảnh list: đẩy từng mục vào bảng kết quả trên stack Lua. */
    struct ListCtx {
        lua_State* p_lua;
        lua_Integer count;
    };

    static bool push_entry(const hal::DirEntry& entry, void* p_arg)
    {
        auto* const p_ctx = static_cast<ListCtx*>(p_arg);
        lua_State* const p_lua = p_ctx->p_lua;
        lua_createtable(p_lua, 0, 3);
        lua_pushstring(p_lua, entry.name);
        lua_setfield(p_lua, -2, "name");
        lua_pushboolean(p_lua, entry.is_dir ? 1 : 0);
        lua_setfield(p_lua, -2, "dir");
        lua_pushinteger(p_lua, static_cast<lua_Integer>(entry.size));
        lua_setfield(p_lua, -2, "size");
        lua_rawseti(p_lua, -2, ++p_ctx->count);
        return p_ctx->count < static_cast<lua_Integer>(FS_LIST_MAX);
    }

    // ---- gach.fs.list([path]) ----
    static int list(lua_State* p_lua)
    {
        const Resolved target = resolve(p_lua, 1, true);
        hal::IFileSystem& fs = *host(p_lua).m_p_fs;
        const uint32_t start = osal::tick_ms();
        if (!target.is_proc) {
            (void)ensure_app_root(p_lua); // Thư mục riêng chưa từng ghi: liệt kê rỗng thay vì lỗi.
        }
        lua_newtable(p_lua);
        ListCtx ctx{p_lua, 0};
        const common::Status status = fs.list_dir_detailed(target.path, &FsApi::push_entry, &ctx);
        credit_io(p_lua, start);
        if (!common::is_ok(status)) {
            lua_pop(p_lua, 1);
            return fail(p_lua, "no such folder");
        }
        return 1;
    }

    // ---- gach.fs.exists(path) -> bool, is_dir ----
    static int exists(lua_State* p_lua)
    {
        const Resolved target = resolve(p_lua, 1, false);
        const uint32_t start = osal::tick_ms();
        bool is_dir = false;
        const bool is_found = host(p_lua).m_p_fs->exists(target.path, is_dir);
        credit_io(p_lua, start);
        lua_pushboolean(p_lua, is_found ? 1 : 0);
        lua_pushboolean(p_lua, (is_found && is_dir) ? 1 : 0);
        return 2;
    }

    // ---- gach.fs.stat(path) -> {size, dir, mtime} | nil ----
    static int stat(lua_State* p_lua)
    {
        const Resolved target = resolve(p_lua, 1, false);
        const uint32_t start = osal::tick_ms();
        hal::DirEntry entry{};
        const common::Status status = host(p_lua).m_p_fs->stat(target.path, entry);
        credit_io(p_lua, start);
        if (!common::is_ok(status)) {
            return fail(p_lua, "no such file");
        }
        lua_createtable(p_lua, 0, 3);
        lua_pushinteger(p_lua, static_cast<lua_Integer>(entry.size));
        lua_setfield(p_lua, -2, "size");
        lua_pushboolean(p_lua, entry.is_dir ? 1 : 0);
        lua_setfield(p_lua, -2, "dir");
        lua_pushinteger(p_lua, static_cast<lua_Integer>(entry.mtime));
        lua_setfield(p_lua, -2, "mtime");
        return 1;
    }

    // ---- gach.fs.mkdir(path) ----
    static int mkdir(lua_State* p_lua)
    {
        const Resolved target = resolve(p_lua, 1, false);
        require_writable(p_lua, target);
        const uint32_t start = osal::tick_ms();
        const int64_t delta = static_cast<int64_t>(missing_dirs(p_lua, target.path)) * FS_BLOCK_BYTES;
        if ((static_cast<int64_t>(usage(p_lua)) + delta) > static_cast<int64_t>(FS_QUOTA_BYTES)) {
            credit_io(p_lua, start);
            return fail(p_lua, "storage quota exceeded (1 MiB per app)");
        }
        (void)ensure_app_root(p_lua);
        const common::Status status = make_dirs(*host(p_lua).m_p_fs, target.path);
        credit_io(p_lua, start);
        if (!common::is_ok(status)) {
            return fail(p_lua, "mkdir failed");
        }
        charge(p_lua, delta);
        lua_pushboolean(p_lua, 1);
        return 1;
    }

    // ---- gach.fs.remove(path) ----
    static int remove(lua_State* p_lua)
    {
        const Resolved target = resolve(p_lua, 1, false);
        require_writable(p_lua, target);
        luaL_argcheck(p_lua, std::strchr(target.path + std::strlen(APP_DATA_ROOT) + 1U, '/') != nullptr, 1,
                      "cannot remove the app folder itself");
        hal::IFileSystem& fs = *host(p_lua).m_p_fs;
        const uint32_t start = osal::tick_ms();
        (void)usage(p_lua); // Đảm bảo bộ đếm đã có trước khi trừ.
        hal::DirEntry entry{};
        const bool is_found = common::is_ok(fs.stat(target.path, entry));
        const common::Status status = is_found ? fs.remove(target.path) : common::Status::ERR_NOT_FOUND;
        credit_io(p_lua, start);
        if (!common::is_ok(status)) {
            return fail(p_lua, is_found ? "remove failed (folder not empty?)" : "no such file");
        }
        charge(p_lua, -static_cast<int64_t>(entry.is_dir ? FS_BLOCK_BYTES : charged_bytes(entry.size)));
        lua_pushboolean(p_lua, 1);
        return 1;
    }
};

void ScriptHost::register_fs(lua_State* p_lua)
{
    static const luaL_Reg FS[] = {{"read", FsApi::read},   {"write", FsApi::write},   {"list", FsApi::list},
                                  {"exists", FsApi::exists}, {"stat", FsApi::stat},     {"mkdir", FsApi::mkdir},
                                  {"remove", FsApi::remove}, {"usage", FsApi::usage_fn}, {nullptr, nullptr}};
    luaL_newlib(p_lua, FS);
}

} // namespace runtime
