/**
 * @file    vfs.cpp
 * @brief   Hiện thực VFS gọn: định tuyến theo đoạn đầu đường dẫn, gốc = volume chính.
 */
#include "drivers/vfs.hpp"

#include <cstdio>
#include <cstring>

namespace drivers {

namespace {

/** @brief Ngữ cảnh lọc khi liệt kê gốc: bỏ mục trùng tên mount (bị che), chuyển tiếp phần còn lại. */
struct RootFilter {
    hal::DirCallback callback;
    void* p_ctx;
    const Vfs* p_vfs;
    bool is_stopped;
};

bool is_mount_name(const Vfs& vfs, const char* p_name)
{
    for (size_t index = 0U; index < vfs.mount_count(); ++index) {
        if (std::strcmp(vfs.mount_name(index), p_name) == 0) {
            return true;
        }
    }
    return false;
}

bool filter_root_entry(const hal::DirEntry& entry, void* p_arg)
{
    auto* const p_filter = static_cast<RootFilter*>(p_arg);
    if (is_mount_name(*p_filter->p_vfs, entry.name)) {
        return true; // Bị volume gắn chồng che.
    }
    p_filter->is_stopped = !p_filter->callback(entry, p_filter->p_ctx);
    return !p_filter->is_stopped;
}

void fill_dir_entry(hal::DirEntry& entry, const char* p_name)
{
    std::memset(&entry, 0, sizeof(entry));
    (void)std::snprintf(entry.name, sizeof(entry.name), "%s", p_name);
    entry.is_dir = true;
}

} // namespace

Vfs::Vfs() : m_p_root(nullptr), m_names{}, m_mounts{}, m_count(0U) {}

common::Status Vfs::mount(const char* p_name, hal::IFileSystem& fs)
{
    if ((p_name == nullptr) || (p_name[0] == '\0') || (std::strlen(p_name) > NAME_MAX_LEN) ||
        (std::strchr(p_name, '/') != nullptr) || is_mount_name(*this, p_name)) {
        return common::Status::ERR_PARAM;
    }
    if (m_count >= MAX_MOUNTS) {
        return common::Status::ERR_FULL;
    }
    (void)std::snprintf(m_names[m_count], sizeof(m_names[m_count]), "%s", p_name);
    m_mounts[m_count] = &fs;
    m_count++;
    return common::Status::OK;
}

const char* Vfs::mount_name(size_t index) const
{
    return (index < m_count) ? m_names[index] : nullptr;
}

hal::IFileSystem* Vfs::mount_fs(size_t index) const
{
    return (index < m_count) ? m_mounts[index] : nullptr;
}

Vfs::Route Vfs::route(const char* p_path) const
{
    const char* p = (p_path != nullptr) ? p_path : "";
    while (*p == '/') {
        ++p;
    }
    Route result{m_p_root, p, 0, false, *p == '\0'};
    const char* const p_slash = std::strchr(p, '/');
    const size_t seg_len = (p_slash != nullptr) ? static_cast<size_t>(p_slash - p) : std::strlen(p);
    for (size_t index = 0U; (seg_len > 0U) && (index < m_count); ++index) {
        if ((std::strlen(m_names[index]) == seg_len) && (std::strncmp(m_names[index], p, seg_len) == 0)) {
            const char* p_sub = (p_slash != nullptr) ? (p_slash + 1) : "";
            while (*p_sub == '/') {
                ++p_sub;
            }
            result = Route{m_mounts[index], p_sub, static_cast<int32_t>(index) + 1, *p_sub == '\0', false};
            break;
        }
    }
    return result;
}

hal::IFileSystem* Vfs::fs_of(hal::FileHandle handle, hal::FileHandle& inner) const
{
    if (handle < 0) {
        return nullptr;
    }
    const int32_t index = handle / HANDLE_STRIDE;
    inner = handle % HANDLE_STRIDE;
    if (index == 0) {
        return m_p_root;
    }
    return (static_cast<size_t>(index) <= m_count) ? m_mounts[index - 1] : nullptr;
}

bool Vfs::is_mounted() const
{
    bool is_any = (m_p_root != nullptr) && m_p_root->is_mounted();
    for (size_t index = 0U; index < m_count; ++index) {
        is_any = is_any || m_mounts[index]->is_mounted();
    }
    return is_any;
}

common::Status Vfs::open(const char* p_path, hal::OpenMode mode, hal::FileHandle& handle)
{
    const Route r = route(p_path);
    handle = hal::INVALID_FILE;
    if ((r.p_fs == nullptr) || r.is_tree_root || r.is_mount_point) {
        return (r.p_fs == nullptr) ? common::Status::ERR_STATE : common::Status::ERR_PARAM; // Thư mục, không phải file.
    }
    hal::FileHandle inner = hal::INVALID_FILE;
    const common::Status status = r.p_fs->open(r.p_sub, mode, inner);
    if (common::is_ok(status)) {
        if ((inner < 0) || (inner >= HANDLE_STRIDE)) {
            r.p_fs->close(inner);
            return common::Status::ERR_FULL;
        }
        handle = (r.index * HANDLE_STRIDE) + inner;
    }
    return status;
}

common::Status Vfs::read(hal::FileHandle handle, uint8_t* p_buf, size_t len, size_t& read_len)
{
    hal::FileHandle inner = hal::INVALID_FILE;
    hal::IFileSystem* const p_fs = fs_of(handle, inner);
    read_len = 0U;
    return (p_fs != nullptr) ? p_fs->read(inner, p_buf, len, read_len) : common::Status::ERR_PARAM;
}

common::Status Vfs::write(hal::FileHandle handle, const uint8_t* p_data, size_t len)
{
    hal::FileHandle inner = hal::INVALID_FILE;
    hal::IFileSystem* const p_fs = fs_of(handle, inner);
    return (p_fs != nullptr) ? p_fs->write(inner, p_data, len) : common::Status::ERR_PARAM;
}

void Vfs::close(hal::FileHandle handle)
{
    hal::FileHandle inner = hal::INVALID_FILE;
    hal::IFileSystem* const p_fs = fs_of(handle, inner);
    if (p_fs != nullptr) {
        p_fs->close(inner);
    }
}

bool Vfs::exists(const char* p_path, bool& is_dir)
{
    const Route r = route(p_path);
    if (r.is_tree_root || r.is_mount_point) {
        is_dir = true;
        return true;
    }
    return (r.p_fs != nullptr) && r.p_fs->exists(r.p_sub, is_dir);
}

common::Status Vfs::list_root(hal::DirCallback callback, void* p_ctx, bool is_detailed)
{
    RootFilter filter{callback, p_ctx, this, false};
    common::Status status = common::Status::OK;
    if ((m_p_root != nullptr) && m_p_root->is_mounted()) {
        status = is_detailed ? m_p_root->list_dir_detailed("", &filter_root_entry, &filter)
                             : m_p_root->list_dir("", &filter_root_entry, &filter);
    }
    for (size_t index = 0U; !filter.is_stopped && (index < m_count); ++index) {
        hal::DirEntry entry{};
        fill_dir_entry(entry, m_names[index]);
        filter.is_stopped = !callback(entry, p_ctx);
    }
    return (m_count > 0U) ? common::Status::OK : status; // Không có thẻ vẫn liệt kê được volume gắn chồng.
}

common::Status Vfs::list_dir(const char* p_path, hal::DirCallback callback, void* p_ctx)
{
    const Route r = route(p_path);
    if (r.is_tree_root) {
        return list_root(callback, p_ctx, false);
    }
    return (r.p_fs != nullptr) ? r.p_fs->list_dir(r.p_sub, callback, p_ctx) : common::Status::ERR_STATE;
}

common::Status Vfs::list_dir_detailed(const char* p_path, hal::DirCallback callback, void* p_ctx)
{
    const Route r = route(p_path);
    if (r.is_tree_root) {
        return list_root(callback, p_ctx, true);
    }
    return (r.p_fs != nullptr) ? r.p_fs->list_dir_detailed(r.p_sub, callback, p_ctx) : common::Status::ERR_STATE;
}

common::Status Vfs::make_dir(const char* p_path)
{
    const Route r = route(p_path);
    if (r.is_tree_root || r.is_mount_point) {
        return common::Status::OK; // Đã tồn tại (thư mục).
    }
    return (r.p_fs != nullptr) ? r.p_fs->make_dir(r.p_sub) : common::Status::ERR_STATE;
}

common::Status Vfs::remove(const char* p_path)
{
    const Route r = route(p_path);
    if (r.is_tree_root || r.is_mount_point) {
        return common::Status::ERR_STATE; // Không xóa được điểm mount.
    }
    return (r.p_fs != nullptr) ? r.p_fs->remove(r.p_sub) : common::Status::ERR_STATE;
}

common::Status Vfs::stat(const char* p_path, hal::DirEntry& entry)
{
    const Route r = route(p_path);
    if (r.is_tree_root || r.is_mount_point) {
        fill_dir_entry(entry, r.is_tree_root ? "/" : m_names[r.index - 1]);
        return common::Status::OK;
    }
    return (r.p_fs != nullptr) ? r.p_fs->stat(r.p_sub, entry) : common::Status::ERR_NOT_FOUND;
}

common::Status Vfs::rename(const char* p_from, const char* p_to)
{
    const Route from = route(p_from);
    const Route to = route(p_to);
    if ((from.p_fs == nullptr) || from.is_mount_point || from.is_tree_root || to.is_mount_point || to.is_tree_root) {
        return common::Status::ERR_PARAM;
    }
    if (from.index != to.index) {
        return common::Status::ERR_NOT_SUPPORTED; // Khác volume: chép rồi xóa ở tầng trên.
    }
    return from.p_fs->rename(from.p_sub, to.p_sub);
}

common::Status Vfs::touch(const char* p_path)
{
    const Route r = route(p_path);
    if (r.is_tree_root || r.is_mount_point) {
        return common::Status::OK;
    }
    return (r.p_fs != nullptr) ? r.p_fs->touch(r.p_sub) : common::Status::ERR_STATE;
}

// Các thao tác cấp volume giữ nghĩa cũ: áp lên volume chính (thẻ SD) – `df`, `mount`, `format`.
common::Status Vfs::get_mount_info(hal::MountInfo& info)
{
    return (m_p_root != nullptr) ? m_p_root->get_mount_info(info) : common::Status::ERR_STATE;
}

common::Status Vfs::format()
{
    return (m_p_root != nullptr) ? m_p_root->format() : common::Status::ERR_STATE;
}

common::Status Vfs::get_capacity(uint64_t& total_bytes, uint64_t& free_bytes)
{
    return (m_p_root != nullptr) ? m_p_root->get_capacity(total_bytes, free_bytes) : common::Status::ERR_STATE;
}

} // namespace drivers
