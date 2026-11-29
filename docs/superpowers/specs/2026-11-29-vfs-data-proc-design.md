# Thiết kế: VFS gọn + `/data` (LittleFS trên flash) + `/proc` – 2026-11-29

Trạng thái: **đã duyệt (hướng A)** – lấy cảm hứng từ VFS / procfs của NuttX, giữ interface có kiểu của gach-os.

## Mục đích
- Có chỗ lưu file **không cần thẻ SD**: 7,8 MB flash trống sau `coredump` (`0x830000`–`0x1000000`).
- Trạng thái hệ thống đọc được **như file** (`proc/meminfo`, `proc/tasks`…) cho `gach cat` và code C++ – một nguồn
  thay vì mỗi nơi tự viết. (App Lua: `gach.storage` chỉ là key-value, chưa có API đọc file – cần thêm SDK sau.)

## Không làm (lần này) / Thất bại nếu
- Không chuyển `apps/` (gói đã cài) sang flash; không đổi SDK Lua.
- Thất bại nếu: bất kỳ đường dẫn hiện có nào (`apps/…`, `install/…`, `java/…`) đổi nghĩa; NVS / core dump bị xóa khi
  flash; cấp phát động trong `src/`.

## Cách tiếp cận (đã chọn A)
| | Cây thư mục | Kết luận |
| :--- | :--- | :--- |
| **A** | Gốc = thẻ SD; `data/`, `proc/` gắn chồng lên (mount point) | **Chọn**: 0 thay đổi đường dẫn / SDK. Thư mục `data`, `proc` sẵn có trên thẻ bị che |
| B | `/sd`, `/data`, `/proc` kiểu Unix | Loại: phá hợp đồng SDK + mọi đường dẫn hiện có |

## Thiết kế
- **`drivers::Vfs`** (`src/drivers`, portable): hiện thực `hal::IFileSystem` **và** `hal::IMountTable` (interface mới
  ở `hal_api/filesystem.hpp`: `mount(name, IFileSystem&)`). Gốc + tối đa 4 mount chồng.
  - Định tuyến theo **đoạn đầu** của đường dẫn (`data`, `data/x` → mount `data` với `""`, `x`); còn lại → gốc.
  - Handle = `chỉ số mount * 64 + handle bên trong` (0 = gốc).
  - `list_dir("")` = mục của gốc (bỏ tên trùng mount) + các mount như thư mục; `exists/stat` của tên mount = thư mục.
  - `rename` khác volume, `make_dir/remove` tên mount → lỗi. `is_mounted` = gốc hoặc bất kỳ mount nào.
  - `get_capacity / get_mount_info / format` → gốc (giữ nguyên `df`, `mount`, `format` cho thẻ SD).
- **`hal::Devices::p_mounts`** (tùy chọn): bảng mount để composition root gắn thêm (`proc`).
- **Platform**: tách phần POSIX của `Esp32SdFileSystem` thành `Esp32PosixFileSystem` (đường dẫn native =
  `mount_point + "/" + path`); `Esp32SdFileSystem` và **`Esp32LittleFs`** (mới, `joltwallet/littlefs`, phân vùng
  `data` 0x7D0000 B tại `0x830000`, tự format lần đầu) kế thừa. Board: `Vfs` gốc = SD, mount `data` = LittleFS,
  `Devices::p_fs = &vfs`, `p_mounts = &vfs`.
- **`runtime::ProcFs`** (chỉ đọc, sinh nội dung lúc `open`, 2 file mở đồng thời, bộ đệm tĩnh 4 KiB/file):
  `version`, `uptime`, `meminfo`, `cpu`, `tasks`, `wifi`, `apps`, `mounts`. Kích thước báo 0 (như `/proc` Linux),
  đọc tới hết. `runtime::proc_fs()` public; `main` gắn `proc` sau `runtime::init`.

## Kiểm chứng
`./build.sh check`, build 0 warning; trên board: `gach ls /` có `data`, `proc`; `push/pull/cat` trên `data/` và trên
thẻ (đường dẫn cũ) đúng; `cat proc/*` đúng số liệu; dữ liệu `data/` còn sau reboot; Wi-Fi đã lưu (NVS) còn sau flash
partition table mới; app Lua + Store vẫn chạy.

## Kết quả trên board (2026-11-29)
- `ls /` = mục của thẻ + `data/`, `proc/`; đường dẫn cũ (`apps/…`) đúng; Wi-Fi trong NVS còn sau khi flash bảng phân vùng mới.
- `data/`: lần đầu tự format; push 1 MiB 13 s (~80 KB/s, giới hạn ghi flash), pull 0,47 s, khớp; còn sau reboot.
- `proc/`: 8 file đúng số liệu (so với `gach mem/ps/wifi`); `proc/mounts` hiện SD FAT32, `/data` 8000 KB, `/proc`.
- Lỗi đúng: ghi / xóa / mkdir trong `proc/`, xóa điểm mount, `mv` khác volume (nguồn giữ nguyên).
- Chưa kiểm: không cắm thẻ SD; thẻ có sẵn thư mục `data`/`proc` (logic che tên có trong `Vfs::list_root`).

