# Thiết kế: `gach.fs` – API file cho app Lua (SDK v9) – 2026-11-29

Trạng thái: **đã duyệt (hướng A)**.

## Mục đích
App Lua đọc được trạng thái hệ thống (`proc/`) và có chỗ lưu file riêng trên flash (`data/`), thay cho giới hạn
key-value 1 KiB của `gach.storage` – an toàn cho app tải từ kho.

## Phạm vi (A) – vì sao
| Vùng | Quyền | Ghi chú |
| :--- | :--- | :--- |
| `proc/...` | Không cần quyền | Chỉ đọc |
| Đường dẫn khác → `data/apps/<id>/...` (thư mục riêng, flash) | `storage` | Đọc / ghi; app khác không thấy; gỡ app = xóa |
Loại: B (đọc cả cây khi có quyền `files`), C (đọc/ghi cả cây) – app từ kho đọc / xóa được dữ liệu của app khác.

## Thất bại nếu
- App thoát ra ngoài thư mục riêng (`..`, `/apps/...`, `data/apps/<id khác>`) hoặc ghi được vào `proc/`.
- Một lần gọi làm treo UI / bị "script timeout" oan; cấp phát động trong `src/`.
- Đổi nghĩa API cũ (SDK chỉ thêm).

## API (bảng `gach.fs`, chỉ có khi manifest `sdk >= 9`)
- `read(path [, offset [, max]]) -> string | nil, err` – tối đa `max` (mặc định = trần) byte từ `offset`; trần
  **16 KiB / lần gọi** (đọc file lớn theo từng khúc bằng `offset`).
- `write(path, data) -> true | nil, err` – ghi đè cả file (≤ 16 KiB), tự tạo thư mục cha trong thư mục riêng.
- `list([path]) -> { {name=, dir=, size=}, ... }` (tối đa 128 mục) | `nil, err`.
- `exists(path) -> bool, is_dir`; `stat(path) -> {size=, dir=, mtime=} | nil`.
- `mkdir(path) -> true | nil, err`; `remove(path) -> true | nil, err` (thư mục phải rỗng).
- Đường dẫn: `/` đầu bị bỏ; `proc` / `proc/x` = procfs; còn lại tương đối với thư mục riêng (`""`/`"."` = gốc riêng).
  `..`, `\` → lỗi Lua. Thiếu quyền `storage` → lỗi Lua. Lỗi I/O (không có file, đầy, không có `/data`) → `nil, err`.
- Thời gian I/O được cộng bù vào hạn chạy của script (như `gach.storage`).

## Khác
- `runtime::uninstall` xóa thêm `data/apps/<id>`. `SDK_VERSION = 9`; `docs/sdk.md` thêm mục `gach.fs`.
- Kiểm: app thử (cài qua `gach install`) chạy mọi hàm + các ca lỗi, đọc kết quả qua `logcat`; gỡ app → thư mục riêng mất.

## Bổ sung: hạn mức (2026-11-29)
- 1 MiB / app, mỗi file / thư mục con tính tròn khối 4 KiB (gốc thư mục riêng không tính). Bộ đếm tính lười ở lần
  gọi `gach.fs` đầu tiên của mỗi lần mở app (duyệt BFS, hàng đợi tĩnh 64 thư mục – vượt thì coi như đầy), sau đó cập
  nhật theo write / mkdir / remove. `gach.fs.usage() -> used, quota`.
- Kiểm trên board: dừng đúng ở 63 file 16 KiB (4 KiB thư mục + 63 x 16 KiB = 1 036 288 B); ghi đè cùng cỡ được; xóa
  giải phóng; mở lại app tính lại khớp.

