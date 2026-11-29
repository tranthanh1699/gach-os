# Debug bridge (`tools/gach`)

Công cụ kiểu `adb` cho gach-os. Board JC8012P4A1C có hai đường:

| Cổng trên board | Máy tính thấy | Dùng cho |
| :--- | :--- | :--- |
| **USB3 "High speed USB"** (USB 2.0 HS của P4, TinyUSB CDC-ACM, product `gach-os`) | `/dev/ttyACM*` | `gach` mặc định: nhanh (khung 4 KiB), `gach mirror`, screenshot < 1 s |
| **USB1 "USB-TTL"** (CH340, UART0) | `/dev/ttyUSB0` | Nạp firmware, log chữ thô lúc boot/panic, `gach` dự phòng (115200, khung 256 B, không mirror) |

Cổng "Full Speed USB" (USB Serial/JTAG, `303a:1001`) **không** dùng cho `gach`. Không cần rút thẻ SD để cài app,
không cần mạng.

## 1. Dùng nhanh

```bash
tools/gach devices                              # kiểm tra kết nối
tools/gach install appstore/dist/*.gapp         # đẩy gói vào /install trên thẻ rồi cài ngay
tools/gach apps                                 # app đã cài (id, version, tên)
tools/gach uninstall org.gachos.g2048
tools/gach logcat                               # như adb: log từ lúc boot rồi theo dõi tiếp (Ctrl-C để thoát)
tools/gach logcat -f                            # chỉ log mới
tools/gach dmesg                                # 32 KiB log gần nhất, kể cả lúc khởi động (xem docs/logging.md)
tools/gach loglevel wifi d                      # đổi mức log lúc chạy (toàn cục: loglevel d; xem: loglevel)
tools/gach shell                                # shell tương tác, gõ help
tools/gach push notes.txt apps/foo/notes.txt    # chép lên thẻ (đường dẫn tương đối gốc thẻ)
tools/gach pull apps/foo/data.ini -             # lấy file về (- = in ra stdout)
tools/gach ls -l apps | cat <file> | grep -r <text> apps | tree -L 2 | df | info | mem | reboot
tools/gach launch settings | home | back      # điều khiển app từ xa (test tự động)
tools/gach perf bench                           # đo vẽ lại toàn màn 20 lần (fps, thời gian khung)
tools/gach help                                 # lệnh theo nhóm; help apps / help heap: chi tiết
tools/gach app list                             # mọi app + trạng thái; app inspect|stop|kill|disable <id>...
tools/gach health                               # chấm điểm OK/WARN/BAD: RAM, stack task, CPU, nhiệt độ, thẻ, Wi-Fi, reset
tools/gach top                                  # %CPU từng task, làm mới mỗi giây (Ctrl-C)
tools/gach diagnose                             # health + crash + sổ lỗi + lỗi gần đây; xem docs/diagnostics.md
tools/gach trace start; tools/gach trace export ui.json   # trace thời gian -> ui.perfetto.dev
tools/gach crash dump                           # core dump lần crash gần nhất + backtrace
tools/gach store list | store install <id>      # kho trực tuyến (GitHub Pages); store url <url|default> đổi kho
tools/gach screenshot [scale] [file.png]        # chụp màn hình PNG (scale 1-8, mặc định 4 = 320x200); USB < 1 s
tools/gach input tap 720 80                      # chạm giả (pixel màn 1280x800); press x y [ms] giữ lâu
tools/gach input swipe 900 400 300 400           # vuốt; drag x1 y1 x2 y2 [hold_ms] [ms] = giữ rồi kéo
tools/gach input down 640 600; tools/gach input move 640 300; tools/gach input up 640 300   # chạm trực tiếp, trả lời ngay
tools/gach mirror                                # xem + điều khiển màn hình trong trình duyệt (kiểu scrcpy, cần USB3)
tools/gach dmesg -p                              # log của lần chạy trước (trước reboot / panic / watchdog)
tools/gach ls / | cat proc/meminfo | ls data      # cây file: gốc = thẻ SD, data/ = flash (LittleFS), proc/ = trạng thái
tools/gach wifi | wifi saved                     # trạng thái Wi-Fi; mạng đã lưu (tối đa 8, mới dùng trước)
tools/gach wifi save <ssid> <pass>               # cài sẵn mạng từ máy tính (không cần chạm màn hình)
tools/gach wifi forget <ssid> | connect <ssid> [pass] | disconnect
tools/gach server | kill-server                  # gach server (tự chạy nền như adb server)
# trong gach shell: uidiag – trạng thái task UI không cần khóa (vòng lặp, phase, đứng bao lâu) khi nghi UI treo
```

- Chọn cổng: `-p <cổng>` > biến `GACH_PORT` > cổng ACM có product `gach-os` (đọc sysfs, không mở thử cổng lạ) >
  `/dev/ttyUSB0`. macOS không tự nhận cổng USB3: dùng `-p /dev/cu.usbmodem*`.
- **gach server** (như adb server): lệnh `gach` đầu tiên tự chạy nền một server giữ cổng, nghe `127.0.0.1:5039`;
  mọi lệnh `gach` khác (logcat, shell, push, screenshot, mirror...) chạy **song song** qua server. Kênh lệnh của board
  được chia lần lượt từng giao dịch; log và hình phát cho mọi client đăng ký. `gach kill-server` nhả cổng
  (`./build.sh flash|monitor` tự gọi). `GACH_NO_SERVER=1`: mở cổng trực tiếp như cũ.
- Server giữ cổng chọn lúc kết nối (`-p` của lệnh khởi động server, không có thì tự tìm); mất cổng (rút cáp, reset) thì
  tự tìm lại mỗi giây. Đang dùng UART mà vừa cắm USB3 → `gach kill-server` để chuyển sang USB3.
- Chỉ cần Python 3 (thư viện chuẩn, Linux/macOS). User cần thuộc group `dialout`.
- Mở cổng UART **không reset board**: tool không đụng DTR/RTS (mạch auto-reset không bị kích).
- Không chạy đồng thời với `idf.py monitor`/`./build.sh flash` trên cùng cổng (hai chương trình sẽ tranh dữ liệu).
- Tốc độ UART ~8 KB/s (115200 baud): gói 20 KB cài trong ~2,5 s. USB3: xem §6.

## 1b. `gach mirror`

```bash
tools/gach mirror                       # mở http://127.0.0.1:8790/ trong trình duyệt
tools/gach mirror --fps 60 --quality 90 --no-browser
```

- Click = chạm, kéo = cuộn/vuốt (theo thời gian thực), giữ = nhấn lâu; Esc/Backspace = back, Home = home.
- **Record** ghi `.webm` (canvas của trang), **Screenshot** lưu PNG. Dòng trạng thái: fps, KB/s.
- Board chỉ nén khi LVGL vẽ khung mới: màn đứng yên = 0 byte. Máy tính đọc chậm → board bỏ khung, UI không chậm.
- Lệnh khác (`logcat`, `screenshot`...) chạy song song qua gach server. Ctrl-C → `mirror stop`.
- Trong `gach shell`: gõ `mirror` hoặc `mirror start [fps] [quality]` (Ctrl-C quay lại `gach>`). `mirror
  stop|key|stat` là lệnh của board, gửi nguyên văn.

## 2. Hành vi log

| Trạng thái | Log trên cổng serial |
| :--- | :--- |
| Không có máy tính kết nối | UART0: chữ thô như bình thường – `idf.py monitor` đọc được |
| `gach` kết nối qua USB3 (PING mỗi 1 s) | USB3: log đóng khung (kênh LOG); **UART0 vẫn in chữ thô** (đường cứu) |
| `gach` kết nối qua UART0 | UART0: đóng khung (kênh LOG), không in thô (tránh in hai lần) |
| `gach` thoát, im lặng > 5 s | Board tự quay về chữ thô; mirror tự dừng |

Log còn giữ qua reset mềm: `gach dmesg -p` (xem [`logging.md`](logging.md)).

Log trước khi bridge khởi động (ROM, bootloader, đầu app) và `printf` trực tiếp luôn ra dạng thô;
`gach logcat` hiển thị cả hai loại.

## 3. Giao thức

Khung trên dây: `0x00 | COBS(type | id | data | crc16_le) | 0x00`

- COBS đảm bảo trong khung không có byte `0x00` → byte `0x00` là ranh giới. Byte `0x00` ở **đầu** khung tách
  khung khỏi log thô đứng trước nó.
- CRC-16/CCITT-FALSE (poly `0x1021`, init `0xFFFF`) trên `type | id | data`. Sai CRC → bỏ khung.
- `data` tối đa theo cổng (giao thức v2): UART 256 byte, USB HS 4096 byte. Board báo trong HELLO (`mtu=`).

| type | Hướng | Ý nghĩa | data |
| :--- | :--- | :--- | :--- |
| `0x01` CMD | PC → board | Dòng lệnh | chữ, VD `ls apps` |
| `0x02` DATA | PC → board | Một đoạn file khi `push` | ≤ 256 byte |
| `0x03` ACK | PC → board | Xác nhận đoạn khi `pull` (id = id đoạn) | — |
| `0x04` PING | PC → board | Giữ phiên; board trả HELLO | — |
| `0x81` RESP | board → PC | Kết thúc một lệnh (id = id lệnh) | `status` (0 = OK) + chữ |
| `0x82` DATA | board → PC | Một đoạn file khi `pull`; đoạn rỗng = hết file | ≤ 256 byte |
| `0x83` ACK | board → PC | Xác nhận đoạn khi `push` | `status` |
| `0x84` LOG | board → PC | Đoạn log | chữ |
| `0x85` HELLO | board → PC | Trả lời PING | `gach-bridge <version> <board> mtu=<n>` (v1 không có mtu = 256) |
| `0x86` TEXT | board → PC | Một dòng kết quả của lệnh (trước RESP) | chữ |
| `0x87` VIDEO | board → PC | Mảnh ảnh JPEG khi `mirror start` (không ACK). id 0 = mảnh đầu, 1 = mảnh tiếp | đầu: `seq u32, w u16, h u16, rot u16, total u32, jpeg…`; tiếp: `seq u32, offset u32, jpeg…` |

`w x h` là ảnh **vật lý** của panel (JC8012P4A1C: 800x1280 dọc); máy tính xoay theo chiều kim đồng hồ `rot` độ để ra
hướng logic 1280x800. Số nguyên little-endian.

Khung chỉ dùng giữa `tools/gach` và gach server (TCP, cùng định dạng, **không bao giờ xuống board**):
`0x10` LOCK (xin kênh lệnh) / `0x90` GRANTED, `0x11` UNLOCK, `0x12` đăng ký LOG, `0x13` đăng ký VIDEO,
`0x91` ERROR (chữ: `device lost`, `no device`, `shutdown`).

Truyền file theo kiểu **dừng-và-chờ**: mỗi đoạn phải được ACK mới gửi đoạn sau (UART không mất dữ liệu âm thầm).

```
push:  PC  CMD "push install/a.gapp 20480"  →  board  RESP ok "ready"
       PC  DATA(id=n) 256 B                 →  board  ACK(id=n) ok        (lặp)
                                               board  RESP ok "done"      (đủ kích thước)
pull:  PC  CMD "pull apps/x/main.lua"       →  board  RESP ok "sending"
       board DATA(id=k)                     →  PC     ACK(id=k)           (lặp tới DATA rỗng)
screenshot: PC CMD "screenshot 2"           →  board  RESP ok "640x400"
       board DATA(id=k) hàng RGB565         →  PC     ACK(id=k)           (như pull; tool ghi PNG)
mirror: PC CMD "mirror start 30 80"         →  board  RESP ok "800x1280 rot=90 fps=30 quality=80"
       board VIDEO (id 0, 1, 1, ...)        →  PC     (không ACK; lặp khi màn đổi tới `mirror stop`)
```

## 4. Kiến trúc

| Tầng | Thành phần |
| :--- | :--- |
| HAL | `hal::IDebugPort` (đọc/ghi byte, `max_data()`, `is_connected()`) – `Devices::p_debug_port` (UART) + `p_debug_port_alt` (USB); `IDisplay::scanout()` + `hal::IImageEncoder` (`Devices::p_image_encoder`) cho mirror |
| Platform | `Esp32UartDebugPort` (UART console); `Esp32UsbCdcDebugPort` (`esp_tinyusb`, cổng HS, ghi tối đa 50 ms rồi bỏ); `Esp32JpegEncoder` (`esp_driver_jpeg`, YUV420) |
| Framework | `fw::frame_seq()` (tăng ở `LV_EVENT_RENDER_READY`), `fw::is_flush_idle()` |
| Runtime | task `gach_bridge` (core 0, ưu tiên dưới UI) đọc luân phiên hai cổng, phiên theo cổng gửi khung gần nhất; task `gach_mirror` (core 0, ưu tiên 1) chỉ chạy khi `mirror start`: thấy `frame_seq` đổi → chờ flush rảnh → JPEG HW nén thẳng framebuffer (không copy, không PPA) → VIDEO; ảnh có thể xé → gửi lại chu kỳ sau |
| main | Hook `esp_log_set_vprintf` → `runtime::bridge_log()`; UART0 in thô trừ khi phiên ở UART |
| PC | `tools/gach` (Python, thư viện chuẩn): `Server` (giữ cổng), `Link` (serial/TCP), `Mirror` + `tools/gach_mirror.html` – test: `python3 -m unittest tools/test_gach.py` |

## 6. Hiệu năng (JC8012P4A1C, đo 2026-11-29)

| Phép đo | UART (USB1) | USB HS (USB3) |
| :--- | :--- | :--- |
| push 1 MiB | ~8 KB/s | 0,85 s (~1,2 MB/s) |
| pull 1 MiB | ~8 KB/s | 0,44 s (~2,4 MB/s) |
| `screenshot 4` (320x200) | 13,5 s | 0,16 s |
| `screenshot 2` (640x400) | ~55 s | 0,42 s |
| `screenshot 1` (1280x800) | — | 1,5 s |
| Lệnh ngắn (`info`, `input move`) | — | ~0,3 ms |
| `mirror`: JPEG 800x1280 q80 | — | ~62–80 KB/ảnh, nén ~17 ms, gửi ~11 ms |
| `mirror` fps | — | = fps vẽ của LVGL (bench toàn màn 21 fps → 21 ảnh; cuộn list 16 fps → 16 ảnh); không bỏ khung |
| `perf bench` không / có mirror | — | 21,8 / 21,2–21,5 fps (≤ 3 %) |
| Máy tính ngừng đọc 5 s | — | UI board không ảnh hưởng; mirror bỏ khung, tự hồi phục khi đọc lại |

Giới hạn fps của mirror là tốc độ vẽ của chính board (render toàn màn 1280x800 mất ~46–55 ms), không phải USB/JPEG
(~28 ms/ảnh, đủ cho ~35 fps).

## 7. Cây file (VFS)

| Đường dẫn | Volume | Ghi chú |
| :--- | :--- | :--- |
| `/` (`apps/`, `install/`…) | Thẻ SD (FAT) | Như trước; không có thẻ thì chỉ còn `data/`, `proc/` |
| `data/` | LittleFS trên flash (phân vùng `data`, 8000 KB) | Còn khi rút thẻ / reboot; ghi chậm (~80 KB/s), đọc nhanh |
| `proc/` | procfs (chỉ đọc) | `version uptime meminfo cpu tasks wifi apps mounts` – sinh lúc đọc, kích thước báo 0 |

- Tên `data`, `proc` che thư mục cùng tên trên thẻ. `df` / `mount` / `format` vẫn áp lên thẻ SD; dung lượng mọi volume:
  `gach cat proc/mounts`.
- `mv` giữa hai volume (VD `data/x` → `x`) bị từ chối (chép rồi xóa). Ghi / xóa trong `proc/` bị từ chối.
- Code: `drivers::Vfs` (định tuyến), `hal::IMountTable` (`Devices::p_mounts`), `esp32_mcal::Esp32LittleFs`,
  `runtime::proc_fs()` – thiết kế: `docs/superpowers/specs/2026-11-29-vfs-data-proc-design.md`.

