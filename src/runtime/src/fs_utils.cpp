/**
 * @file    fs_utils.cpp
 * @brief   Hiện thực tiện ích filesystem.
 */
#include "fs_utils.hpp"

#include <cstdio>
#include <cstring>

#include "common/string_utils.hpp"

namespace runtime {

namespace {

/** @brief Lấy mục đầu tiên của một thư mục (dừng liệt kê ngay). */
struct FirstEntry {
    hal::DirEntry entry;
    bool is_found;
};

bool take_first(const hal::DirEntry& entry, void* p_ctx)
{
    auto* const p_first = static_cast<FirstEntry*>(p_ctx);
    p_first->entry = entry;
    p_first->is_found = true;
    return false;
}

} // namespace

bool join_path(char* p_out, size_t out_len, const char* p_dir, const char* p_name)
{
    const int written = std::snprintf(p_out, out_len, "%s/%s", p_dir, p_name);
    return (written > 0) && (static_cast<size_t>(written) < out_len);
}

common::Status make_dirs(hal::IFileSystem& fs, const char* p_path)
{
    char partial[PATH_BUF_LEN];
    if (common::copy_string(partial, sizeof(partial), p_path) != std::strlen(p_path)) {
        return common::Status::ERR_PARAM;
    }
    for (size_t index = 1U; partial[index] != '\0'; ++index) {
        if (partial[index] == '/') {
            partial[index] = '\0';
            const common::Status status = fs.make_dir(partial);
            partial[index] = '/';
            if (!common::is_ok(status)) {
                return status;
            }
        }
    }
    return fs.make_dir(partial);
}

common::Status remove_tree(hal::IFileSystem& fs, const char* p_path)
{
    bool is_dir = false;
    if ((p_path == nullptr) || !fs.exists(p_path, is_dir)) {
        return common::Status::OK;
    }
    if (!is_dir) {
        return fs.remove(p_path);
    }
    // Không đệ quy (stack cố định – gọi được từ task stack nhỏ, cây sâu tùy ý): đi xuống mục đầu tiên cho tới
    // khi gặp file hoặc thư mục rỗng, xóa nó, lùi lên cha; lặp tới khi chính p_path rỗng.
    const size_t root_len = std::strlen(p_path);
    char path[PATH_BUF_LEN];
    if (root_len >= sizeof(path)) {
        return common::Status::ERR_PARAM;
    }
    (void)std::memcpy(path, p_path, root_len + 1U);
    for (;;) {
        FirstEntry first{};
        common::Status status = fs.list_dir(path, &take_first, &first);
        if (!common::is_ok(status)) {
            return status;
        }
        if (!first.is_found) { // Thư mục rỗng: xóa rồi lùi lên.
            status = fs.remove(path);
            if (!common::is_ok(status) || (std::strlen(path) <= root_len)) {
                return status;
            }
            char* const p_slash = std::strrchr(path, '/');
            *p_slash = '\0'; // path dài hơn gốc nên chắc chắn có '/'.
            continue;
        }
        const size_t len = std::strlen(path);
        if (!join_path(&path[len], sizeof(path) - len, "", first.entry.name)) {
            return common::Status::ERR_PARAM;
        }
        if (!first.entry.is_dir) {
            status = fs.remove(path);
            path[len] = '\0'; // Về thư mục đang duyệt.
            if (!common::is_ok(status)) {
                return status;
            }
        }
        // Thư mục con: path đã trỏ vào nó, vòng sau duyệt tiếp.
    }
}


common::Status read_small_file(hal::IFileSystem& fs, const char* p_path, char* p_buf, size_t buf_len, size_t& out_len)
{
    out_len = 0U;
    hal::FileHandle handle = hal::INVALID_FILE;
    common::Status status = fs.open(p_path, hal::OpenMode::READ, handle);
    if (!common::is_ok(status)) {
        return status;
    }
    for (;;) {
        size_t chunk = 0U;
        if (out_len >= buf_len) {
            uint8_t probe = 0U;
            status = fs.read(handle, &probe, 1U, chunk);
            status = (common::is_ok(status) && (chunk > 0U)) ? common::Status::ERR_NO_MEM : status;
            break;
        }
        status = fs.read(handle, reinterpret_cast<uint8_t*>(&p_buf[out_len]), buf_len - out_len, chunk);
        if (!common::is_ok(status) || (chunk == 0U)) {
            break;
        }
        out_len += chunk;
    }
    fs.close(handle);
    return status;
}

} // namespace runtime
