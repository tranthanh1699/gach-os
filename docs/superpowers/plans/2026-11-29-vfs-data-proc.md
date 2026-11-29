# VFS + /data + /proc Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Một cây file: gốc = thẻ SD, `data/` = LittleFS trên flash trống, `proc/` = trạng thái hệ thống chỉ đọc.

**Architecture:** `drivers::Vfs` (portable) hiện thực `hal::IFileSystem` + `hal::IMountTable`, định tuyến theo đoạn đầu
đường dẫn; board đặt `Devices::p_fs = &vfs`. Platform tách lớp POSIX dùng chung cho SD và LittleFS. Runtime cung cấp
`ProcFs`; `main` gắn nó vào `proc`.

**Tech Stack:** C++17, ESP-IDF 6.1, `joltwallet/littlefs`, LVGL không liên quan.

**Spec:** `docs/superpowers/specs/2026-11-29-vfs-data-proc-design.md`

## Global Constraints
- Đường dẫn hiện có giữ nguyên nghĩa (gốc = thẻ SD); không đổi SDK Lua, không tăng `SDK_VERSION`.
- Không cấp phát động trong `src/` (bộ đệm tĩnh); 0 warning; `./build.sh check` PASS; layer matrix: `drivers` chỉ dùng
  `common/hal_api/osal/mcal` (đã cho phép), runtime đã được dùng `hal_api`.
- Phân vùng mới `data, data, littlefs, 0x830000, 0x7D0000`; không đổi offset `nvs`, `phy_init`, `factory`, `coredump`.
- Hằng: mount chồng tối đa `VFS_MAX_MOUNTS = 4`; `HANDLE_STRIDE = 64`; ProcFs `PROC_MAX_OPEN = 2`, `PROC_BUF_LEN = 4096`.
- Flash lên board: đã được Kỹ sư V cho phép trong phiên này; commit chỉ khi được yêu cầu.

## Review Focus
1. Không có thẻ SD: `ls /` vẫn thấy `data`, `proc`; mọi thao tác trên `data/` chạy; thao tác trên gốc báo lỗi rõ, không crash.
2. Thẻ SD có sẵn thư mục `data`/`proc`: bị mount che, `ls /` không hiện trùng tên.
3. Đọc `proc/*` khi đang giữ `UiLock` (app Lua / UI task) không deadlock (UiLock đệ quy).
4. `push` file lớn (1 MiB) vào `data/` và đọc lại khớp; dữ liệu còn sau reboot.
5. Ghi / xóa / đổi tên trong `proc/` và `rename` khác volume báo lỗi, không làm hỏng gì.

---

### Task 1: `hal::IMountTable` + `drivers::Vfs`
**Files:** Modify `src/hal_api/include/hal_api/filesystem.hpp`, `src/hal_api/include/hal_api/board.hpp`
(`IMountTable* p_mounts = nullptr;`); Create `src/drivers/include/drivers/vfs.hpp`, `src/drivers/src/vfs.cpp`; Modify
`src/drivers/CMakeLists.txt`.

**Interfaces – Produces:**
- `class hal::IMountTable { virtual common::Status mount(const char* p_name, IFileSystem& fs) = 0; };`
  (tên một đoạn, không '/', ≤ 15 ký tự; ERR_FULL / ERR_PARAM).
- `class drivers::Vfs final : public hal::IFileSystem, public hal::IMountTable` – `void set_root(hal::IFileSystem* p_root)`;
  mọi hàm `IFileSystem` định tuyến như spec; `size_t mount_count() const; const char* mount_name(size_t) const;`
  `hal::IFileSystem* mount_fs(size_t) const;` (cho `proc/mounts`).

- [ ] Hiện thực; `./build.sh check` PASS; build 0 warning (chưa dùng ở đâu).

### Task 2: Platform – `Esp32PosixFileSystem`, `Esp32LittleFs`, phân vùng, board
**Files:** Create `platform/esp32/components/esp32_mcal/include/esp32_mcal/esp32_posix_filesystem.hpp`,
`.../src/esp32_posix_filesystem.cpp`, `.../esp32_littlefs.hpp`, `.../src/esp32_littlefs.cpp`; Modify
`esp32_sd_filesystem.{hpp,cpp}` (kế thừa, chỉ còn mount / capacity / mount_info / format), CMake +
`idf_component.yml` (`joltwallet/littlefs`), `boards/jc8012p4a1c/partitions.csv`, `board.cpp` (Vfs gốc SD + mount
`data`).

**Interfaces – Consumes:** Task 1. **Produces:** `Esp32LittleFs::mount(const char* p_partition_label)` (tự format
nếu chưa có FS), mount point native `/data`.

- [ ] Build 0 warning; flash; `gach ls /` có `data`, `proc` chưa có; `push`/`pull` 1 MiB vào `data/` khớp; `ls apps`
  (đường dẫn cũ) vẫn đúng; `gach wifi saved` vẫn còn mạng (NVS giữ); reboot → file trong `data/` còn.

### Task 3: `runtime::ProcFs` + gắn `proc`
**Files:** Create `src/runtime/src/proc_fs.{hpp,cpp}`; Modify `src/runtime/include/runtime/runtime.hpp`
(`hal::IFileSystem& proc_fs();`), `src/runtime/src/runtime.cpp` (bind devices), `CMakeLists.txt`,
`platform/esp32/main/main.cpp` (`devices.p_mounts->mount("proc", runtime::proc_fs())` sau `runtime::init`).

**Interfaces – Produces:** file `version, uptime, meminfo, cpu, tasks, wifi, apps, mounts` (chữ, mỗi dòng `khóa giá-trị`
hoặc bảng); `list_dir("")` liệt kê chúng (size 0); ghi/xóa → `ERR_NOT_SUPPORTED`.

- [ ] Build 0 warning; flash; `gach ls proc`, `gach cat proc/<từng file>` đúng số liệu (so với `gach mem`, `ps`,
  `wifi`, `apps`); thử Review Focus 1, 2, 5.

### Task 4: Tài liệu + kiểm tổng
- [ ] `docs/debug_bridge.md` / `docs/sdk.md` (đường dẫn `data/`, `proc/` cho app có quyền `storage`), mục kết quả
  trong spec; unittest Python + layer check; review toàn bộ.
