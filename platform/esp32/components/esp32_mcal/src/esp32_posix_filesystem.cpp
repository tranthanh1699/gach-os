/**
 * @file    esp32_posix_filesystem.cpp
 * @brief   Phần dùng chung của các filesystem trên VFS của ESP-IDF (FAT trên thẻ SD, LittleFS trên flash):
 *          ánh xạ đường dẫn tương đối -> mount point native và thao tác POSIX.
 */
#include "esp32_mcal/esp32_posix_filesystem.hpp"

#include <cstdio>
#include <cstring>
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>
#include <utime.h>

namespace esp32_mcal {

namespace {
constexpr size_t NATIVE_PATH_LEN = hal::FS_PATH_MAX_LEN + 16U;
constexpr mode_t DIR_MODE = 0775;
} // namespace

Esp32PosixFileSystem::Esp32PosixFileSystem(const char* p_mount_point)
    : m_p_mount_point(p_mount_point), m_files{}, m_is_mounted(false)
{
}

void Esp32PosixFileSystem::close_all()
{
    for (FILE*& p_file : m_files) {
        if (p_file != nullptr) {
            (void)std::fclose(p_file);
            p_file = nullptr;
        }
    }
}

namespace {
void fill_from_stat(const struct stat& info, hal::DirEntry& entry)
{
    entry.is_dir = S_ISDIR(info.st_mode);
    entry.size = entry.is_dir ? 0U : static_cast<uint32_t>(info.st_size);
    entry.mtime = (info.st_mtime > 0) ? static_cast<uint32_t>(info.st_mtime) : 0U;
}
} // namespace

bool Esp32PosixFileSystem::to_native(const char* p_path, char* p_out, size_t out_len) const
{
    if ((p_path == nullptr) || (std::strlen(p_path) > hal::FS_PATH_MAX_LEN)) {
        return false;
    }
    const int written = std::snprintf(p_out, out_len, "%s/%s", m_p_mount_point, p_path);
    return (written > 0) && (static_cast<size_t>(written) < out_len);
}

FILE* Esp32PosixFileSystem::file_of(hal::FileHandle handle) const
{
    if ((handle < 0) || (static_cast<size_t>(handle) >= MAX_OPEN_FILES)) {
        return nullptr;
    }
    return m_files[handle];
}

common::Status Esp32PosixFileSystem::open(const char* p_path, hal::OpenMode mode, hal::FileHandle& handle)
{
    handle = hal::INVALID_FILE;
    char native[NATIVE_PATH_LEN];
    if (!m_is_mounted || !to_native(p_path, native, sizeof(native))) {
        return m_is_mounted ? common::Status::ERR_PARAM : common::Status::ERR_STATE;
    }
    for (size_t index = 0U; index < MAX_OPEN_FILES; ++index) {
        if (m_files[index] == nullptr) {
            FILE* const p_file = std::fopen(native, (mode == hal::OpenMode::READ) ? "rb" : "wb");
            if (p_file == nullptr) {
                return (mode == hal::OpenMode::READ) ? common::Status::ERR_NOT_FOUND : common::Status::ERR_IO;
            }
            m_files[index] = p_file;
            handle = static_cast<hal::FileHandle>(index);
            return common::Status::OK;
        }
    }
    return common::Status::ERR_NO_MEM;
}

common::Status Esp32PosixFileSystem::read(hal::FileHandle handle, uint8_t* p_buf, size_t len, size_t& read_len)
{
    read_len = 0U;
    FILE* const p_file = file_of(handle);
    if ((p_file == nullptr) || (p_buf == nullptr)) {
        return common::Status::ERR_PARAM;
    }
    read_len = std::fread(p_buf, 1U, len, p_file);
    return ((read_len < len) && (std::ferror(p_file) != 0)) ? common::Status::ERR_IO : common::Status::OK;
}

common::Status Esp32PosixFileSystem::write(hal::FileHandle handle, const uint8_t* p_data, size_t len)
{
    FILE* const p_file = file_of(handle);
    if ((p_file == nullptr) || ((p_data == nullptr) && (len > 0U))) {
        return common::Status::ERR_PARAM;
    }
    return (std::fwrite(p_data, 1U, len, p_file) == len) ? common::Status::OK : common::Status::ERR_IO;
}

void Esp32PosixFileSystem::close(hal::FileHandle handle)
{
    FILE* const p_file = file_of(handle);
    if (p_file != nullptr) {
        (void)std::fclose(p_file);
        m_files[handle] = nullptr;
    }
}

bool Esp32PosixFileSystem::exists(const char* p_path, bool& is_dir)
{
    is_dir = false;
    char native[NATIVE_PATH_LEN];
    struct stat info {};
    if (!m_is_mounted || !to_native(p_path, native, sizeof(native)) || (::stat(native, &info) != 0)) {
        return false;
    }
    is_dir = S_ISDIR(info.st_mode);
    return true;
}

common::Status Esp32PosixFileSystem::list_dir(const char* p_path, hal::DirCallback callback, void* p_ctx)
{
    char native[NATIVE_PATH_LEN];
    if (!m_is_mounted || (callback == nullptr) || !to_native(p_path, native, sizeof(native))) {
        return common::Status::ERR_PARAM;
    }
    DIR* const p_dir = opendir(native);
    if (p_dir == nullptr) {
        return common::Status::ERR_NOT_FOUND;
    }
    for (const struct dirent* p_ent = readdir(p_dir); p_ent != nullptr; p_ent = readdir(p_dir)) {
        if ((std::strcmp(p_ent->d_name, ".") == 0) || (std::strcmp(p_ent->d_name, "..") == 0) ||
            (std::strlen(p_ent->d_name) > hal::FS_NAME_MAX_LEN)) {
            continue;
        }
        hal::DirEntry entry{};
        (void)std::snprintf(entry.name, sizeof(entry.name), "%s", p_ent->d_name);
        entry.is_dir = (p_ent->d_type == DT_DIR);
        if (!callback(entry, p_ctx)) {
            break;
        }
    }
    (void)closedir(p_dir);
    return common::Status::OK;
}

common::Status Esp32PosixFileSystem::make_dir(const char* p_path)
{
    char native[NATIVE_PATH_LEN];
    if (!m_is_mounted || !to_native(p_path, native, sizeof(native))) {
        return common::Status::ERR_PARAM;
    }
    bool is_dir = false;
    if (exists(p_path, is_dir)) {
        return is_dir ? common::Status::OK : common::Status::ERR_STATE;
    }
    return (mkdir(native, DIR_MODE) == 0) ? common::Status::OK : common::Status::ERR_IO;
}

common::Status Esp32PosixFileSystem::remove(const char* p_path)
{
    char native[NATIVE_PATH_LEN];
    bool is_dir = false;
    if (!m_is_mounted || !to_native(p_path, native, sizeof(native))) {
        return common::Status::ERR_PARAM;
    }
    if (!exists(p_path, is_dir)) {
        return common::Status::OK;
    }
    const int result = is_dir ? rmdir(native) : unlink(native);
    return (result == 0) ? common::Status::OK : common::Status::ERR_IO;
}

common::Status Esp32PosixFileSystem::list_dir_detailed(const char* p_path, hal::DirCallback callback, void* p_ctx)
{
    char native[NATIVE_PATH_LEN];
    if (!m_is_mounted || (callback == nullptr) || !to_native(p_path, native, sizeof(native))) {
        return common::Status::ERR_PARAM;
    }
    DIR* const p_dir = opendir(native);
    if (p_dir == nullptr) {
        return common::Status::ERR_NOT_FOUND;
    }
    const size_t dir_len = std::strlen(native);
    char child[NATIVE_PATH_LEN + hal::FS_NAME_MAX_LEN + 2U];
    for (const struct dirent* p_ent = readdir(p_dir); p_ent != nullptr; p_ent = readdir(p_dir)) {
        if ((std::strcmp(p_ent->d_name, ".") == 0) || (std::strcmp(p_ent->d_name, "..") == 0) ||
            (std::strlen(p_ent->d_name) > hal::FS_NAME_MAX_LEN)) {
            continue;
        }
        hal::DirEntry entry{};
        (void)std::snprintf(entry.name, sizeof(entry.name), "%s", p_ent->d_name);
        entry.is_dir = (p_ent->d_type == DT_DIR);
        (void)std::snprintf(child, sizeof(child), "%.*s/%s", static_cast<int>(dir_len), native, p_ent->d_name);
        struct stat info {};
        if (::stat(child, &info) == 0) {
            fill_from_stat(info, entry);
        }
        if (!callback(entry, p_ctx)) {
            break;
        }
    }
    (void)closedir(p_dir);
    return common::Status::OK;
}

common::Status Esp32PosixFileSystem::stat(const char* p_path, hal::DirEntry& entry)
{
    entry = hal::DirEntry{};
    char native[NATIVE_PATH_LEN];
    if (!m_is_mounted || !to_native(p_path, native, sizeof(native))) {
        return common::Status::ERR_PARAM;
    }
    struct stat info {};
    if (::stat(native, &info) != 0) {
        return common::Status::ERR_NOT_FOUND;
    }
    const char* const p_slash = std::strrchr(p_path, '/');
    (void)std::snprintf(entry.name, sizeof(entry.name), "%s", (p_slash != nullptr) ? (p_slash + 1) : p_path);
    fill_from_stat(info, entry);
    return common::Status::OK;
}

common::Status Esp32PosixFileSystem::rename(const char* p_from, const char* p_to)
{
    char from[NATIVE_PATH_LEN];
    char to[NATIVE_PATH_LEN];
    if (!m_is_mounted || !to_native(p_from, from, sizeof(from)) || !to_native(p_to, to, sizeof(to))) {
        return common::Status::ERR_PARAM;
    }
    struct stat info {};
    if (::stat(to, &info) == 0) {
        return common::Status::ERR_STATE; // Không ghi đè.
    }
    return (std::rename(from, to) == 0) ? common::Status::OK : common::Status::ERR_IO;
}

common::Status Esp32PosixFileSystem::touch(const char* p_path)
{
    char native[NATIVE_PATH_LEN];
    if (!m_is_mounted || !to_native(p_path, native, sizeof(native))) {
        return common::Status::ERR_PARAM;
    }
    struct stat info {};
    if (::stat(native, &info) == 0) {
        return (utime(native, nullptr) == 0) ? common::Status::OK : common::Status::ERR_IO; // Ngày sửa = bây giờ.
    }
    FILE* const p_file = std::fopen(native, "ab");
    if (p_file == nullptr) {
        return common::Status::ERR_IO;
    }
    (void)std::fclose(p_file);
    return common::Status::OK;
}

} // namespace esp32_mcal
