/**
 * @file    vfs.hpp
 * @brief   VFS gọn (ý tưởng VFS của NuttX): một cây file từ nhiều volume.
 *
 * Gốc = volume chính (thẻ SD) – mọi đường dẫn hiện có giữ nguyên nghĩa. Volume khác gắn chồng dưới một tên (đoạn
 * đầu đường dẫn): "data/x" -> volume "data" với "x". Tên mount che thư mục cùng tên trên gốc.
 */
#ifndef DRIVERS_VFS_HPP
#define DRIVERS_VFS_HPP

#include <cstddef>
#include <cstdint>

#include "common/non_copyable.hpp"
#include "hal_api/filesystem.hpp"

namespace drivers {

/** @brief VFS: hiện thực IFileSystem (cho mọi người dùng hiện có) + IMountTable. Không thread-safe (như HAL). */
class Vfs final : public hal::IFileSystem, public hal::IMountTable, private common::NonCopyable {
public:
    static constexpr size_t MAX_MOUNTS = 4U;      /**< Volume gắn chồng tối đa (ngoài gốc). */
    static constexpr size_t NAME_MAX_LEN = 15U;
    static constexpr int32_t HANDLE_STRIDE = 64;  /**< Handle VFS = chỉ số volume * stride + handle bên trong. */

    Vfs();

    /** @brief Đặt volume gốc (NULL = không có, VD chưa cắm thẻ). */
    void set_root(hal::IFileSystem* p_root) { m_p_root = p_root; }

    common::Status mount(const char* p_name, hal::IFileSystem& fs) override;

    /** @return Số volume gắn chồng. */
    size_t mount_count() const override { return m_count; }
    /** @return Tên volume thứ index (NULL nếu ngoài dải). */
    const char* mount_name(size_t index) const override;
    /** @return Volume thứ index (NULL nếu ngoài dải). */
    hal::IFileSystem* mount_fs(size_t index) const override;
    /** @return Volume gốc (có thể NULL). */
    hal::IFileSystem* root() const override { return m_p_root; }

    bool is_mounted() const override;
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
    common::Status get_mount_info(hal::MountInfo& info) override;
    common::Status touch(const char* p_path) override;
    common::Status format() override;
    common::Status get_capacity(uint64_t& total_bytes, uint64_t& free_bytes) override;

private:
    /** @brief Kết quả định tuyến một đường dẫn. */
    struct Route {
        hal::IFileSystem* p_fs; /**< NULL = không có volume. */
        const char* p_sub;      /**< Đường dẫn bên trong volume. */
        int32_t index;          /**< 0 = gốc, 1.. = volume gắn chồng. */
        bool is_mount_point;    /**< Chính tên mount ("data"), không phải gốc của cây. */
        bool is_tree_root;      /**< "" hoặc "/": gốc của cây (liệt kê thêm tên mount). */
    };

    Route route(const char* p_path) const;
    hal::IFileSystem* fs_of(hal::FileHandle handle, hal::FileHandle& inner) const;
    common::Status list_root(hal::DirCallback callback, void* p_ctx, bool is_detailed);

    hal::IFileSystem* m_p_root;
    char m_names[MAX_MOUNTS][NAME_MAX_LEN + 1U];
    hal::IFileSystem* m_mounts[MAX_MOUNTS];
    size_t m_count;
};

} // namespace drivers

#endif /* DRIVERS_VFS_HPP */
