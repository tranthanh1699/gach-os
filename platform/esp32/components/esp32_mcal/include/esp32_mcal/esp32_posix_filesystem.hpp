/**
 * @file    esp32_posix_filesystem.hpp
 * @brief   Cơ sở chung cho filesystem trên VFS của ESP-IDF: đường dẫn tương đối -> "<mount point>/<path>",
 *          thao tác POSIX (fopen/opendir/stat...). Lớp con lo mount, dung lượng, thông tin, format.
 */
#ifndef ESP32_MCAL_ESP32_POSIX_FILESYSTEM_HPP
#define ESP32_MCAL_ESP32_POSIX_FILESYSTEM_HPP

#include <cstddef>
#include <cstdio>

#include "common/non_copyable.hpp"
#include "hal_api/filesystem.hpp"

namespace esp32_mcal {

/** @brief IFileSystem trên một mount point của VFS ESP-IDF. */
class Esp32PosixFileSystem : public hal::IFileSystem, private common::NonCopyable {
public:
    static constexpr size_t MAX_OPEN_FILES = 4U;

    bool is_mounted() const override { return m_is_mounted; }
    common::Status open(const char* p_path, hal::OpenMode mode, hal::FileHandle& handle) override;
    common::Status read(hal::FileHandle handle, uint8_t* p_buf, size_t len, size_t& read_len) override;
    common::Status write(hal::FileHandle handle, const uint8_t* p_data, size_t len) override;
    void close(hal::FileHandle handle) override;
    bool exists(const char* p_path, bool& is_dir) override;
    common::Status list_dir(const char* p_path, hal::DirCallback callback, void* p_ctx) override;
    common::Status make_dir(const char* p_path) override;
    common::Status remove(const char* p_path) override;
    common::Status list_dir_detailed(const char* p_path, hal::DirCallback callback, void* p_ctx) override;
    common::Status stat(const char* p_path, hal::DirEntry& entry) override;
    common::Status rename(const char* p_from, const char* p_to) override;
    common::Status touch(const char* p_path) override;

protected:
    /** @param[in] p_mount_point Chuỗi hằng, VD "/sd", "/data". */
    explicit Esp32PosixFileSystem(const char* p_mount_point);

    /** @brief Đóng mọi file đang mở (trước khi format / unmount). */
    void close_all();

    const char* m_p_mount_point;
    FILE* m_files[MAX_OPEN_FILES];
    bool m_is_mounted;

private:
    bool to_native(const char* p_path, char* p_out, size_t out_len) const;
    FILE* file_of(hal::FileHandle handle) const;
};

} // namespace esp32_mcal

#endif /* ESP32_MCAL_ESP32_POSIX_FILESYSTEM_HPP */
