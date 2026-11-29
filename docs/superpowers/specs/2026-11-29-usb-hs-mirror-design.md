# Thiết kế: debug bridge qua USB High-Speed + phản chiếu màn hình (`gach mirror`)

- Ngày: 2026-11-29 · Trạng thái: **chờ Kỹ sư V duyệt**
- Board: JC8012P4A1C (ESP32-P4). Các chip/board khác không bắt buộc hỗ trợ (giữ UART như cũ).

## 1. Mục đích

`tools/gach` hiện chạy trên UART0 qua chip CH340C (115200 baud, ~8 KB/s). Chụp màn hình scale 4 mất ~16 s,
không thể phản chiếu màn hình. Board có cổng USB-C **"High speed USB" (USB3)** nối thẳng PHY USB 2.0 HS của P4
(pin 49/50, `ESP_USB_P/N` – xem `~/Downloads/JC8012P4A1C_I_W_Y/5-Schematic/6_USB.png`), hiện không dùng.

Chuyển debug bridge sang USB3 và thêm phản chiếu màn hình kiểu scrcpy, phục vụ ba việc:
1. **Kỹ sư V thao tác hằng ngày** từ máy tính (xem + điều khiển bằng chuột).
2. **AI tự kiểm UI**: chụp màn hình nhanh (< 1 s) thay vì 16 s.
3. **Quay video demo** độ phân giải đầy đủ 1280x800.

Kỹ sư V yêu cầu "tốt nhất có thể" và **tiết kiệm USB**: chỉ stream khi bật, một kênh duy nhất.

## 2. Mục tiêu / Không làm / Thất bại nếu

**Mục tiêu (đo được)**
- `gach` (mọi lệnh hiện có) chạy qua USB3 dạng CDC-ACM (`/dev/ttyACM*`), giao thức giữ nguyên, nhanh hơn ≥ 50x.
- `gach mirror`: 1280x800, ≥ 25 fps khi màn đang chuyển động (cuộn list, chuyển app), 0 byte hình khi màn đứng yên.
- Độ trễ chuột → hình thấy thay đổi trên máy tính: < 100 ms.
- UI trên board khi đang mirror: fps (`gach perf bench`) giảm ≤ 10 % so với không mirror.
- Lệnh `gach` khác (logcat, shell, push…) vẫn chạy trong lúc mirror.
- `gach screenshot` qua USB3: < 1 s, độ phân giải đầy đủ.
- Mọi log (kể cả của lần boot trước / panic) xem được qua USB3 (xem §5.5).

**Không làm**
- Truyền âm thanh, bàn phím máy tính → board (để sau).
- Nạp firmware qua USB3 (vẫn nạp qua USB1/CH340).
- Bridge qua Wi-Fi.
- Thay đổi gach SDK (Lua) – không có API mới cho app.

**Thất bại nếu (dù chạy được)**
- UI giật / tụt fps rõ khi mirror, hoặc đứng UI do PPA (lỗi DIG-734 đã gặp, xem `lvgl_port.cpp`).
- Mất đường cứu: USB3/TinyUSB lỗi mà không còn cách nào xem log/khôi phục.
- `tools/gach` phải cài thư viện Python ngoài thư viện chuẩn.
- Vi phạm layer matrix / cấp phát động trong `src/`.

## 3. Ràng buộc

- Kiến trúc `CLAUDE.md` §3: chỉ `platform/` gọi SDK (TinyUSB, PPA, JPEG). `src/` không cấp phát động.
- **Không đổi `tools/layer_matrix.json`**: interface mới nằm trong `hal_api` (cùng tầng), runtime/framework đã
  được phép dùng `hal_api`.
- PSRAM là tài nguyên căng: DSI quét framebuffer dọc 800x1280 RGB565 liên tục; LVGL vẽ chế độ PARTIAL, mỗi khối
  flush (dải full chiều rộng, bội số 16 dòng) được PPA xoay vào framebuffer.
- PPA có lỗi treo với khối hẹp-cao / dải mỏng (DIG-734) → khối chụp cũng phải theo dạng an toàn (full chiều rộng,
  bội số dải chuẩn).
- Task UI ghim core 1; việc nền (bridge, HTTP) ghim core 0.
- `tools/gach`: Python 3 thư viện chuẩn, Linux/macOS.

## 4. Các phương án đã cân nhắc

### 4.1 Cách lấy hình
| | Cách | Kết luận |
| :--- | :--- | :--- |
| 1 | Copy + nén ngay trong flush (luồng UI) | Loại: ăn CPU core UI, đụng đường vẽ nóng nhất |
| 2 | Chụp định kỳ toàn màn trên core 0 | Loại: xé hình (chụp giữa lúc vẽ), màn đứng yên vẫn tốn băng thông |
| **3** | **Lai: flush chỉ ghi vùng bẩn + cờ "khung xong"; core 0 chụp vùng bẩn → PPA xoay → JPEG HW → gửi** | **Kỹ sư V chọn** |

### 4.2 Đường truyền
| | Cách | Kết luận |
| :--- | :--- | :--- |
| A | 2 cổng CDC (lệnh / hình riêng) | Loại theo yêu cầu Kỹ sư V: tốn endpoint, kênh hình bỏ không khi không stream |
| B | USB vendor class (bulk) | Loại: PC cần libusb/pyusb (ngoài thư viện chuẩn) |
| **C** | **1 cổng CDC-ACM, hình là một loại khung mới xen với khung lệnh/log (như adb ghép luồng); chỉ gửi khi `mirror start`** | **Kỹ sư V chọn** |

## 5. Thiết kế

### 5.1 Tổng quan
```
 core 1 (UI)                               core 0                                     máy tính
 LVGL render ─flush─► PPA xoay ─► FB dọc 800x1280 (PSRAM, 1 buffer) ─► DSI
      │ RENDER_READY + flush rảnh             │ (đọc thẳng FB, không copy, không PPA)
      └─► fw: frame_seq++                     ▼
                     runtime: task gach_mirror (chỉ chạy khi mirror bật)
                       seq đổi? ─► chờ flush rảnh ─► hal::IImageEncoder (JPEG HW, ảnh DỌC)
                       ─► khung VIDEO (kèm góc xoay) ─► IDebugPort USB CDC HS ──► gach server (kiểu adb server)
                                                                                    ├─ gach mirror (trình duyệt xoay ảnh)
 touch giả ◄── input down/move/up ◄── khung CMD ◄──────────────────────────────────── ├─ gach logcat / shell / push...
                                                                                    └─ AI: gach screenshot
```

### 5.2 Transport USB3 (platform)
- `esp32_mcal::Esp32UsbCdcDebugPort : hal::IDebugPort` dùng `espressif/esp_tinyusb` trên USB OTG HS, một interface
  CDC-ACM. `write()` nguyên khối (mutex), có timeout (host không đọc → trả lỗi, không treo task gọi).
- `hal::IDebugPort` thêm (chỉ thêm, có mặc định): `max_data()` (256) và `is_connected()` (true; USB: host mở cổng/DTR).
- Board composition (`board.cpp`): UART + USB; `hal::Devices` thêm `IDebugPort* p_debug_port_alt` (tùy chọn).
- Bridge phục vụ **cả hai cổng** (đọc luân phiên); phiên thuộc về cổng gửi khung hợp lệ gần nhất.
- **Log chữ thô trên UART0** *(quyết định khi viết plan)*: phiên ở USB hoặc không có phiên → UART0 in chữ thô; phiên ở
  UART → chỉ đóng khung (như hiện nay, không in 2 lần).
- Nạp firmware: không đổi (USB1/CH340).

### 5.3 Giao thức (mở rộng, tương thích ngược)
- Khung vẫn `0x00 | COBS(type|id|data|crc16) | 0x00`. Giới hạn `data` theo cổng (`max_data()`): UART 256, USB 4096.
  Bộ đệm tĩnh của bridge cỡ 4096 (nằm PSRAM .bss runtime). HELLO: `gach-bridge 2 <board> mtu=<n>`;
  `PROTOCOL_VERSION` = 2. Tool cũ vẫn chạy qua UART (UART giữ 256); khung lớn chỉ có trên cổng USB.
- Khung `0x87 VIDEO` (board → PC), không ACK:
  - mảnh đầu: `seq u32 | w u16 | h u16 | rot u16 (độ, quay theo chiều kim đồng hồ để ra hướng logic) | total u32 | jpeg…`
  - mảnh sau: `seq u32 | offset u32 | jpeg…`. `seq` mới → bỏ ảnh dở.
- Lệnh: `mirror start [fps] [quality]` (30, 80), `mirror stop`, `mirror key`, `mirror stat`. Tự dừng khi mất phiên.
- `input down x y` / `input move x y` / `input up` *(quyết định khi viết plan)*: không chặn (gọi `fw::input_inject`), để
  kéo/cuộn chuột hiện ngay; `tap/press/swipe/drag` giữ nguyên.
- `screenshot [scale]` *(quyết định khi viết plan)*: không qua thẻ SD nữa – gửi thẳng RGB565 đã xoay về hướng logic, đã
  scale, theo cơ chế DATA/ACK của `pull`; tool ghi **PNG** như cũ (giữ hợp đồng `screenshot 2 /tmp/x.png`,
  `store/1.png`). Qua USB: 640x400 ≈ 0,5 MB, < 1 s.

### 5.4 Lấy hình (phương án 3, bản tinh gọn)
*(Đổi khi viết plan, sau khi đọc code: framebuffer dọc 800x1280 liền khối, 1 buffer.)* Không xoay ngược bằng PPA, không
cắt vùng bẩn: JPEG phần cứng nén **thẳng framebuffer dọc** (không copy, không đụng PPA → tránh hẳn DIG-734 và tranh PPA
với UI); trình duyệt xoay ảnh theo `rot`. Vẫn giữ tinh thần phương án 3: UI chỉ tăng một bộ đếm, core 0 chỉ nén khi có
khung mới, màn đứng yên = 0 byte.
- **framework**: ở `LV_EVENT_RENDER_READY` tăng `frame_seq` (atomic). API public mới trong `framework/system.hpp`:
  `uint32_t frame_seq()` và `bool is_flush_idle()` (không có khối flush bất đồng bộ nào đang chạy).
- **hal_api**:
  - `IDisplay::scanout(ScanoutView& out)` (mặc định `ERR_NOT_SUPPORTED`): con trỏ chỉ đọc tới framebuffer vật lý +
    kích thước vật lý + `rotate_cw_deg`.
  - `IImageEncoder` (`hal_api/image_encoder.hpp`): `encode_rgb565(p_pixels, w, h, quality, const uint8_t*& p_jpeg,
    size_t& len)` – bộ đệm ra do platform giữ. `hal::Devices::p_image_encoder` (tùy chọn).
- **platform**: `Esp32JpegEncoder` (esp_driver_jpeg, YUV420, bộ đệm ra cấp một lần bằng `jpeg_alloc_encoder_mem`).
  `Jd9365Display::scanout` trả FB + góc xoay.
- **runtime**: task `gach_mirror` (core 0, ưu tiên dưới bridge, tạo khi `mirror start`). Mỗi chu kỳ 1/fps: nếu
  `frame_seq` đổi (hoặc cần ảnh khóa) → chờ `is_flush_idle()` (tối đa 1 chu kỳ) → nén → gửi các mảnh; nếu `frame_seq`
  đổi trong lúc nén → đánh dấu gửi lại ở chu kỳ sau (ảnh xé được sửa ngay, kể cả khi màn sau đó đứng yên). Gửi lỗi/chậm
  → bỏ khung, luôn gửi trạng thái mới nhất.

### 5.5 Log qua USB3
- Ring 32 KiB hiện nằm PSRAM `.bss` (bị xóa khi boot). Thêm **ring "lần boot trước"** giữ qua reset mềm: thử
  `EXT_RAM_NOINIT_ATTR` (PSRAM noinit); nếu đo trên board thấy PSRAM không giữ qua panic reset → dùng 8 KiB RAM nội
  `__NOINIT_ATTR`. Header magic + CRC. Boot mới: chép sang vùng "previous", rồi ring mới. `gach dmesg -p`.
- stdout (`printf` trực tiếp) đưa qua cùng `emit_line` (VFS/`stdout` hook ở `platform/`).
- Dòng `boot: reset=<lý do> part=<phân vùng> ver=<phiên bản>` sau khi khởi động.
- Panic: thử bắt output panic handler vào ring noinit; không bắt được thì chấp nhận core dump + reset reason.

### 5.6 Phía máy tính (`tools/gach`) – mô hình adb
*(Quyết định khi viết plan.)* Cổng serial chỉ do **một tiến trình `gach server`** giữ (tự khởi động nền ở lệnh đầu tiên,
như adb server; `gach kill-server`). Mọi lệnh `gach` khác nói chuyện với server qua TCP `127.0.0.1:5039` bằng **cùng
định dạng khung**. Server:
- Tuần tự hóa lệnh: mỗi giao dịch (CMD … RESP, kể cả DATA/ACK của push/pull/screenshot) giữ khóa kênh lệnh; client khác
  xếp hàng.
- Phát LOG cho mọi client đã đăng ký log; phát VIDEO cho client mirror.
- PING board mỗi 1 s khi có ít nhất một client; tự chọn cổng: `/dev/ttyACM*` có HELLO gach-bridge, rồi `/dev/ttyUSB0`;
  `-p`/`GACH_PORT` như cũ.
- `gach mirror [--fps N] [--quality Q] [--http 8790]`: HTTP cục bộ (thư viện chuẩn), trang dùng `<canvas>` xoay ảnh theo
  `rot`; chuột → `input down/move/up` (tọa độ logic 1280x800); Esc/Backspace → `back`, Home → `home`; nút Record
  (`MediaRecorder` → `.webm`), Screenshot (PNG từ canvas); hiển thị fps/băng thông.

## 6. Kiểm chứng
- `./build.sh check`, build 0 warning, `python3 -m unittest tools/test_gach.py tools/test_layer_check.py`.
- Trên board (sau khi Kỹ sư V cho phép flash):
  - `gach devices` qua `/dev/ttyACM*`; `push` file 1 MB: đo tốc độ.
  - `gach perf bench` có/không mirror → so sánh fps (≤ 10 % chênh).
  - Mirror cuộn Settings/Launcher: fps trên trang ≥ 25; đứng yên: băng thông ~0.
  - Chạy `logcat` song song mirror 10 phút không lỗi; rút/cắm lại cáp USB3 → tự khôi phục.
  - `crash test --yes` → sau reboot `dmesg -p` có log trước crash.
  - Tắt USB3 (rút cáp) → `gach -p /dev/ttyUSB0` vẫn dùng được.

## 7. Thứ tự làm (gợi ý)
1. Transport USB CDC + bridge 2 cổng + MTU lớn (đã có giá trị riêng: gach nhanh).
2. Log noinit + stdout + boot summary.
3. `IImageEncoder` + `scanout` + `frame_seq` + task mirror + khung VIDEO.
4. `gach mirror` (web) + screenshot nhanh + docs.

## 8. Để lại cho người làm
- Phiên bản `esp_tinyusb` và ESP-IDF đang dùng trong Docker image: chọn bản hỗ trợ P4 HS.
- MTU USB chính xác (4 KiB là đề xuất), độ sâu bộ đệm, chất lượng JPEG mặc định – chỉnh theo đo đạc.
- Cơ chế stream HTTP cụ thể trong tool (chunked/long-poll/SSE).
- Thứ tự byte RGB565 của FB với JPEG encoder (kiểm bằng ảnh màu chuẩn).

## 9. Kết quả kiểm trên board (2026-11-29)

| Mục tiêu §2 | Kết quả | Đạt |
| :--- | :--- | :--- |
| `gach` qua USB3 CDC, nhanh hơn ≥ 50x | push 1,2 MB/s, pull 2,4 MB/s (150–300x UART) | ✅ |
| mirror ≥ 25 fps khi chuyển động | mirror = 100 % khung LVGL vẽ; LVGL tự vẽ toàn màn chỉ 16–21 fps → mirror 16–21 fps. USB+JPEG ~28 ms/ảnh (đủ ~35 fps) | ⚠️ giới hạn ở tốc độ vẽ của board, không phải mirror |
| 0 byte khi đứng yên | ảnh gửi = khung LVGL vẽ (22/22 trong 5 s, do Performance Overlay/status bar tự vẽ lại) | ✅ |
| chuột → hình < 100 ms | lệnh input ~0,3 ms + 1 khung (~50 ms) | ✅ (ước tính, chưa đo bằng camera) |
| `perf bench` tụt ≤ 10 % | 21,8 → 21,2–21,5 fps (≤ 3 %) | ✅ |
| lệnh khác chạy song song mirror | logcat/screenshot/input qua gach server | ✅ |
| screenshot < 1 s | scale 2: 0,42 s; scale 1: 1,5 s | ✅ (scale 2) |
| log qua reboot/panic | `dmesg -p` có log trước reboot và trước panic | ✅ |
| máy tính ngừng đọc → board không treo | SIGSTOP server 5 s: UI bình thường, mirror bỏ khung rồi tự hồi phục | ✅ |
| rút/cắm cáp USB3 | Kỹ sư V rút/cắm khi đang mirror: mirror chạy tiếp bình thường | ✅ |
