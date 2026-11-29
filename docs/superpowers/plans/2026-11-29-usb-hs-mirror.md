# USB HS debug bridge + `gach mirror` Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Chuyển debug bridge `gach` sang cổng USB3 (USB 2.0 HS của ESP32-P4, CDC-ACM) và thêm phản chiếu màn hình + điều khiển kiểu scrcpy (`gach mirror`), screenshot nhanh, log giữ qua reboot.

**Architecture:** Board: `hal::IDebugPort` thứ hai (TinyUSB CDC) cạnh UART, bridge phục vụ cả hai, khung lớn 4 KiB trên USB; task `gach_mirror` (core 0) nén JPEG phần cứng thẳng framebuffer dọc khi `fw::frame_seq()` đổi, gửi khung `VIDEO`. PC: `gach server` (kiểu adb server) giữ cổng, ghép các client `gach` qua TCP; `gach mirror` là trang web cục bộ xoay ảnh và đổi chuột thành `input down/move/up`.

**Tech Stack:** C++17, ESP-IDF 6.1, LVGL 9.6, `espressif/esp_tinyusb`, `esp_driver_jpeg`; Python 3 thư viện chuẩn; HTML/JS thuần.

**Spec:** `docs/superpowers/specs/2026-11-29-usb-hs-mirror-design.md`

## Global Constraints

- Layer matrix không đổi; chỉ `platform/` include header SDK (`esp_*`, `driver/*`, `tinyusb`, `freertos/*`). Chạy `./build.sh check` sau mọi thay đổi `src/`/`platform/`.
- `src/`: không cấp phát động, không `std::vector/string/function`, không exception/RTTI; bộ đệm tĩnh. Bộ đệm lớn (JPEG) do `platform/` cấp một lần lúc init.
- Interface HAL: chỉ thêm hàm `virtual` có mặc định, không đổi nghĩa hàm cũ. Doxygen cho mọi API public. Naming theo `CLAUDE.md` §4. Không magic number.
- Build `./build.sh` 0 warning (`-Wall -Wextra -Werror -Wshadow -Wnon-virtual-dtor`).
- `tools/gach`: Python 3 thư viện chuẩn, Linux/macOS. Test: `python3 -m unittest tools/test_gach.py tools/test_layer_check.py`.
- Hằng giao thức: `PROTOCOL_VERSION = 2`; `max_data` UART = 256, USB = 4096; `TYPE_VIDEO = 0x87`; HELLO = `gach-bridge 2 <board> mtu=<n>`; server TCP `127.0.0.1:5039`; mirror mặc định fps 30, quality 80, HTTP port 8790.
- Không đổi gach SDK (Lua), không tăng `SDK_VERSION`.
- **Flash board thật cần Kỹ sư V cho phép** (hỏi một lần khi tới bước kiểm trên board đầu tiên). Commit theo Conventional Commits, **không** dòng Co-Authored-By/AI; chỉ commit khi Kỹ sư V yêu cầu (bước "Commit" = chuẩn bị commit, chờ lệnh).
- Mục tiêu đo (spec §2): mirror ≥ 25 fps khi chuyển động, 0 byte khi đứng yên, chuột→hình < 100 ms, `perf bench` tụt ≤ 10 %, screenshot < 1 s qua USB.

## Review Focus

1. **Rút/cắm cáp USB3 khi đang mirror/push** → board không treo task bridge/mirror (ghi USB có timeout), server báo mất kết nối rồi tự nối lại; UART vẫn dùng được. Test: Task 3 bước kiểm board + Task 1 test server khi cổng biến mất.
2. **Hai client cùng lúc** (AI chạy `gach screenshot` trong khi Kỹ sư V đang mirror và kéo chuột) → không lẫn RESP giữa client, input không bị chặn quá 1 giao dịch. Test: Task 1 `test_two_clients_serialized`.
3. **Màn đứng yên ngay sau khung bị xé** → khung sửa vẫn được gửi. Test: Task 7 bước kiểm board (mở app rồi dừng, so ảnh mirror với screenshot).
4. **Host không đọc kịp (trình duyệt tab ẩn/CPU chậm)** → board bỏ khung, không dồn, UI board không chậm. Test: Task 8 `test_video_backpressure_drops_old`, Task 7 kiểm `mirror stat` (dropped tăng, fps UI giữ).
5. **Client chết giữa giao dịch (Ctrl-C giữa push)** → server nhả khóa, client sau dùng được ngay. Test: Task 1 `test_lock_released_on_disconnect`.

---

### Task 1: `gach server` – ghép nhiều client trên một cổng (kiểu adb server)

Chạy được với firmware hiện tại qua UART (chưa cần USB).

**Files:**
- Modify: `tools/gach` (tách transport khỏi `Link`; thêm server, lệnh `server`, `kill-server`, auto-start)
- Test: `tools/test_gach.py`

**Interfaces:**
- Produces:
  - Loại khung chỉ-host (không bao giờ gửi xuống board): `TYPE_HOST_LOCK = 0x10`, `TYPE_HOST_UNLOCK = 0x11`, `TYPE_HOST_SUB_LOG = 0x12`, `TYPE_HOST_SUB_VIDEO = 0x13`, `TYPE_HOST_GRANTED = 0x90`, `TYPE_HOST_ERROR = 0x91` (data = chữ lỗi, VD `device lost`).
  - `class Server(port_path: str, listen: tuple[str,int] = ("127.0.0.1", 5039))` với `serve_forever()`; `class SerialPort` (mở cổng như `Link.__init__` hiện tại) và giao diện transport `read(n, timeout) -> bytes`, `write(bytes)`, `close()`.
  - `Link(transport)`: giữ API cũ `command/push/pull/connect/wait/new_id/send`, thêm context manager `with link.transaction():` (gửi LOCK, chờ GRANTED; thoát gửi UNLOCK). `command/push/pull` tự bọc transaction nếu chưa ở trong.
  - `link.subscribe_log(sink)` (gửi SUB_LOG), `link.subscribe_video()` (gửi SUB_VIDEO; khung VIDEO vào `link.frames`).
  - `ensure_server(port: str) -> tuple[str,int]`: thử kết nối TCP; không được → `subprocess.Popen([sys.executable, __file__, "-p", port, "server"], start_new_session=True)` rồi chờ tối đa 3 s.
  - `open_link(args)` trả `Link` qua TCP; `GACH_NO_SERVER=1` → mở serial trực tiếp như cũ.
- Hành vi server: một luồng đọc cổng; PING board mỗi 1 s khi có ≥ 1 client; cache chuỗi HELLO và tự trả HELLO cho PING của client; khung board `TEXT/RESP/DATA_OUT/ACK_OUT` → client đang giữ khóa; `LOG` và chữ thô → mọi client SUB_LOG; `VIDEO` → mọi client SUB_VIDEO; khóa FIFO; client ngắt → nhả khóa; cổng lỗi → gửi `TYPE_HOST_ERROR "device lost"` cho mọi client, thử mở lại mỗi 1 s.

- [ ] **Step 1: Viết test thất bại** (fake board = `pty.openpty()`, một luồng giả lập trả HELLO cho PING và `RESP ok "echo:<cmd>"` cho CMD, LOG mỗi 50 ms):

```python
class ServerTest(unittest.TestCase):
    def test_command_through_server(self):
        ok, msg = self.client().command("info")
        self.assertTrue(ok); self.assertEqual(msg, "echo:info")

    def test_two_clients_serialized(self):
        # 2 luồng, mỗi luồng 20 lệnh khác nhau: mọi RESP về đúng client gửi
        results = run_parallel(self.client(), self.client(), n=20)
        self.assertTrue(all(msg == f"echo:{cmd}" for cmd, (ok, msg) in results))

    def test_log_fanout(self):
        a, b = self.client(), self.client(); sa, sb = [], []
        a.subscribe_log(sa.append); b.subscribe_log(sb.append); time.sleep(0.3)
        self.assertTrue(sa and sb)

    def test_lock_released_on_disconnect(self):
        a = self.client(); a.send(gach.TYPE_HOST_LOCK, 0); a.close()
        ok, _ = self.client().command("info", timeout=2.0)
        self.assertTrue(ok)

    def test_host_frames_never_reach_board(self):
        self.client().command("info")
        self.assertFalse(any(t >= 0x10 and t < 0x20 for t in self.fake_board.received_types))

    def test_device_lost_reported(self):
        c = self.client(); self.fake_board.close()
        self.assertIsNotNone(c.wait(lambda f: f[0] == gach.TYPE_HOST_ERROR, 3.0))
```

- [ ] **Step 2: Chạy, phải FAIL**: `python3 -m unittest tools/test_gach.py -k Server` → `AttributeError: module 'gach' has no attribute 'Server'`.
- [ ] **Step 3: Hiện thực** như khối Interfaces. Server dùng `socketserver.ThreadingTCPServer`; trên TCP truyền cùng định dạng khung `encode_frame` (tách bằng byte 0). `Link` cũ đổi thành `Link(transport)` + hai transport `SerialPort`, `TcpPort`. Lệnh CLI `server` (chạy nền trước, in cổng nghe), `kill-server` (gửi khung `TYPE_HOST_ERROR "shutdown"` tới server → server thoát).
- [ ] **Step 4: Chạy test, PASS**: `python3 -m unittest tools/test_gach.py` → tất cả OK (kể cả test cũ).
- [ ] **Step 5: Kiểm với board (UART, firmware hiện tại)**: `tools/gach info`, chạy song song `tools/gach logcat` và `tools/gach ls apps` → cả hai đúng; `tools/gach kill-server` → tiến trình server biến mất.
- [ ] **Step 6: Commit**: `feat(gach): add adb-style server multiplexing clients over one port`

---

### Task 2: Giao thức v2 – khung lớn theo cổng (`max_data`)

**Files:**
- Modify: `src/hal_api/include/hal_api/debug_port.hpp` (thêm `max_data()`, `is_connected()`)
- Modify: `src/runtime/src/debug_bridge.cpp` (bộ đệm 4096, giới hạn theo cổng, HELLO v2, push/pull theo `max_data`)
- Modify: `src/runtime/src/bridge_sys.hpp` (export `size_t bridge_max_data()`)
- Modify: `tools/gach` (đọc `mtu=` từ HELLO; push/pull chia đoạn theo mtu), `tools/test_gach.py`
- Modify: `docs/debug_bridge.md` §3

**Interfaces:**
- Produces:
  - `virtual size_t hal::IDebugPort::max_data() const { return 256U; }` – dữ liệu tối đa mỗi khung trên cổng này.
  - `virtual bool hal::IDebugPort::is_connected() const { return true; }`.
  - `constexpr size_t MAX_DATA_LIMIT = 4096U;` trong `debug_bridge.cpp`; mọi bộ đệm (`s_tx_payload`, `s_tx_frame`, `s_rx_line`, `s_rx_payload`, dòng lệnh) cỡ theo `MAX_DATA_LIMIT`; kiểm tra độ dài theo `s_p_port->max_data()`.
  - `size_t runtime::bridge_max_data()` – giới hạn của cổng đang có phiên (dùng ở Task 5, 7).
  - `bool runtime::bridge_send(uint8_t type, uint8_t id, const uint8_t* p_data, size_t len, uint32_t lock_timeout_ms)` – export `send_frame` cho file bridge khác (Task 5, 7).
  - Python: `Link.mtu: int` (mặc định 256), `parse_hello(text) -> tuple[int, str, int]` (version, board, mtu).
- `PROTOCOL_VERSION = 2`; HELLO `gach-bridge 2 <board> mtu=<n>`.

- [ ] **Step 1: Test thất bại (Python)**:

```python
def test_parse_hello_v2(self):
    self.assertEqual(gach.parse_hello("gach-bridge 2 JC8012P4A1C mtu=4096"), (2, "JC8012P4A1C", 4096))
def test_parse_hello_v1_defaults_mtu(self):
    self.assertEqual(gach.parse_hello("gach-bridge 1 JC8012P4A1C"), (1, "JC8012P4A1C", 256))
def test_push_chunks_follow_mtu(self):
    # fake board mtu=4096, push 10000 B -> 3 khung DATA dài 4096, 4096, 1808
```
- [ ] **Step 2: Chạy, FAIL** (`parse_hello` chưa có).
- [ ] **Step 3: Hiện thực Python** (`parse_hello`, `Link.mtu` gán ở `connect()`, push chia theo `self.mtu`; server chuyển tiếp HELLO nguyên văn).
- [ ] **Step 4: Hiện thực board** theo Interfaces. Pull gửi đoạn `bridge_max_data()` byte; `bridge_log` chia theo `max_data()`. Bộ đệm nằm `.bss` runtime (PSRAM, `runtime_psram.lf`) – không đụng stack task.
- [ ] **Step 5: Kiểm**: `python3 -m unittest tools/test_gach.py` PASS; `./build.sh check` PASS; `./build.sh` 0 warning.
- [ ] **Step 6: Kiểm board (UART, cần phép flash)**: `tools/gach info` → HELLO `mtu=256`; `push`/`pull` file 20 KB → nội dung khớp `cmp`.
- [ ] **Step 7: Commit**: `feat(runtime): bridge protocol v2 with per-port frame size`

---

### Task 3: Cổng USB3 – TinyUSB CDC-ACM HS + bridge hai cổng

**Files:**
- Create: `platform/esp32/components/esp32_mcal/include/esp32_mcal/esp32_usb_cdc_debug_port.hpp`, `.../src/esp32_usb_cdc_debug_port.cpp`
- Modify: `platform/esp32/components/esp32_mcal/CMakeLists.txt`, `idf_component.yml` (thêm `espressif/esp_tinyusb`, rule `target in [esp32p4]`; khóa phiên bản chạy được với IDF 6.1)
- Modify: `platform/esp32/boards/jc8012p4a1c/sdkconfig.defaults` (TinyUSB HS, CDC count 1, chuỗi mô tả `gach-os` / `gach-bridge`)
- Modify: `src/hal_api/include/hal_api/board.hpp` (`IDebugPort* p_debug_port_alt; /**< Tùy chọn: cổng debug thứ hai (VD USB HS). */`)
- Modify: `platform/esp32/boards/jc8012p4a1c/board/src/board.cpp` (tạo cổng USB, gán `p_debug_port_alt`)
- Modify: `src/runtime/src/debug_bridge.cpp` (đọc luân phiên 2 cổng; phiên gắn cổng; `bool runtime::bridge_session_on_primary()` cho main)
- Modify: `platform/esp32/main/main.cpp` (`emit_line`: in thô ra UART trừ khi phiên đang ở cổng chính)
- Modify: `tools/gach` (tự chọn cổng), `tools/test_gach.py`

**Interfaces:**
- Consumes: `IDebugPort::max_data/is_connected` (Task 2).
- Produces:
  - `class esp32_mcal::Esp32UsbCdcDebugPort final : public hal::IDebugPort` – `init()` cài TinyUSB trên cổng HS + CDC-ACM 0; `read()` chờ byte đầu ≤ timeout rồi lấy phần đã có (như UART); `write()` nguyên khối dưới mutex, chờ không quá `USB_WRITE_TIMEOUT_MS = 100`, host chưa mở cổng → `ERR_STATE` ngay; `max_data()` = 4096; `is_connected()` = DTR.
  - `bool runtime::bridge_session_on_primary()` – true khi phiên đang ở `p_debug_port` (UART).
  - Python: `find_port(explicit: str | None) -> str`: `explicit`/`GACH_PORT` nếu có; không thì duyệt `/dev/ttyACM*` (Linux) và `/dev/cu.usbmodem*` (macOS) theo thứ tự, cổng nào trả HELLO `gach-bridge` trong 1 s thì chọn; cuối cùng `/dev/ttyUSB0`.
- Server (Task 1) khi mất cổng và không có `-p`/`GACH_PORT` → chạy lại `find_port()` mỗi lần thử nối lại (ACM có thể đổi số).
- Phiên: khung hợp lệ đầu tiên từ cổng X → phiên thuộc X (cổng kia thôi đóng khung log); log đóng khung chỉ đi cổng có phiên.

- [ ] **Step 1: Test thất bại (Python)**: `test_find_port_prefers_acm_with_hello` (giả lập 2 pty: một trả HELLO, một im lặng; liệt kê bằng hàm `list_candidate_ports()` có thể monkeypatch) → chọn pty trả HELLO; `test_find_port_explicit_wins`.
- [ ] **Step 2: Chạy, FAIL.**
- [ ] **Step 3: Hiện thực** Python + C++ theo Interfaces. Đọc luân phiên: mỗi vòng `read(..., READ_TIMEOUT_MS/2)` trên từng cổng có mặt; trạng thái tách khung (`s_rx_line/len/overflow`) **riêng cho mỗi cổng** (mảng 2 phần tử).
- [ ] **Step 4: Kiểm**: unittest PASS; `./build.sh check`; `./build.sh` 0 warning.
- [ ] **Step 5: Kiểm board (phép flash)**, cắm cả USB1 và USB3:
  - `lsusb` thấy thiết bị `gach-os`; `ls /dev/ttyACM*` có cổng mới.
  - `tools/gach info` (tự chọn ACM) → HELLO `mtu=4096`; `tools/gach -p /dev/ttyUSB0 info` → `mtu=256`.
  - `head -c 1048576 /dev/urandom > /tmp/r.bin; time tools/gach push /tmp/r.bin r.bin; tools/gach pull r.bin /tmp/r2.bin; cmp /tmp/r.bin /tmp/r2.bin` → khớp, ghi lại tốc độ (mục tiêu ≥ 50x 8 KB/s).
  - Trong lúc phiên USB: `idf.py monitor`/`cat /dev/ttyUSB0` thấy log chữ thô.
  - Rút USB3 giữa `push` → board vẫn chạy (`-p /dev/ttyUSB0 info` OK, UI không đứng); cắm lại → `tools/gach info` OK sau khi server tự nối lại.
- [ ] **Step 6: Commit**: `feat(jc8012p4a1c): serve gach bridge over USB HS CDC`

---

### Task 4: Chạm trực tiếp không chặn `input down/move/up`

**Files:**
- Modify: `src/runtime/src/bridge_input.cpp`, mục help trong `src/runtime/src/debug_bridge.cpp`
- Modify: `tools/gach` (usage), `docs/debug_bridge.md`

**Interfaces:**
- Produces lệnh board: `input down <x> <y>` → `fw::input_inject(true, x, y, true)`; `input move <x> <y>` → như down; `input up [x y]` → `input_inject(true, x, y, false)` và đặt `s_release_deadline_ms = now + RELEASE_MS` (không `delay_ms`); khi quá hạn mà không có `down` mới → `input_inject(false, 0, 0, false)` (trả quyền cảm ứng thật). Trả RESP ngay (không `delay_ms`). Tọa độ ngoài màn → kẹp vào [0, w-1]×[0, h-1].
  - `void runtime::bridge_input_poll()` – gọi trong vòng lặp `bridge_task` mỗi lượt.

- [ ] **Step 1: Hiện thực** theo Interfaces.
- [ ] **Step 2: Kiểm**: `./build.sh check`; `./build.sh` 0 warning.
- [ ] **Step 3: Kiểm board**: `tools/gach launch settings; tools/gach input down 640 600; for y in 560 500 440 380 320; do tools/gach input move 640 $y; done; tools/gach input up` → `screenshot` cho thấy danh sách đã cuộn; chạm tay thật vẫn hoạt động sau đó.
- [ ] **Step 4: Commit**: `feat(runtime): non-blocking input down/move/up for live control`

---

### Task 5: Screenshot gửi thẳng (không qua thẻ SD) + PNG nhanh

**Files:**
- Modify: `src/runtime/src/bridge_diag.cpp` (`cmd_screenshot`)
- Modify: `tools/gach` (`do_screenshot`, thay `gshot_to_png` bằng `rgb565_to_png(w, h, data)`), `tools/test_gach.py`

**Interfaces:**
- Consumes: `bridge_send`, `bridge_max_data` (Task 2); `read_frame` cơ chế ACK của pull (export `bool runtime::bridge_wait_ack(uint8_t id, uint32_t timeout_ms)` từ `debug_bridge.cpp`).
- Produces: lệnh board `screenshot [scale]` → `RESP ok "<w>x<h>"` rồi các khung `DATA_OUT` (đoạn ≤ `bridge_max_data()`, mỗi đoạn chờ ACK như pull, đoạn rỗng = hết), nội dung = các hàng RGB565 little-endian theo hướng logic (dùng `IDisplay::read_row_scaled` như hiện nay). Không cần thẻ SD.
  - Python `rgb565_to_png(width: int, height: int, data: bytes) -> bytes` – dùng bảng tra 65536 phần tử `bytes` 3 byte (tạo một lần) + `zlib` mức 6.

- [ ] **Step 1: Test thất bại**:

```python
def test_rgb565_to_png_pixels(self):
    data = struct.pack("<4H", 0xF800, 0x07E0, 0x001F, 0xFFFF)  # 2x2: đỏ, lục, lam, trắng
    png = gach.rgb565_to_png(2, 2, data)
    self.assertEqual(png[:8], b"\x89PNG\r\n\x1a\n")
    self.assertEqual(decode_png_rgb(png), [(255,0,0),(0,255,0),(0,0,255),(255,255,255)])
def test_rgb565_to_png_fast(self):
    t = time.monotonic(); gach.rgb565_to_png(1280, 800, bytes(1280*800*2)); self.assertLess(time.monotonic()-t, 1.0)
def test_rgb565_to_png_rejects_short_data(self):
    with self.assertRaises(ValueError): gach.rgb565_to_png(4, 4, bytes(10))
```
(`decode_png_rgb` là helper trong test dùng `zlib.decompress`, filter 0.)
- [ ] **Step 2: Chạy, FAIL.** Xóa test `test_gshot_to_png` cũ cùng lúc.
- [ ] **Step 3: Hiện thực** board + tool. Tốc độ ACK: với USB 4096 B/đoạn, 640x400 ≈ 125 đoạn.
- [ ] **Step 4: Kiểm**: unittest PASS; `./build.sh check`; build 0 warning.
- [ ] **Step 5: Kiểm board**: `time tools/gach screenshot 2 /tmp/s.png` qua USB < 1 s; `time tools/gach screenshot 1 /tmp/f.png` (1280x800); qua `-p /dev/ttyUSB0 screenshot 4` vẫn chạy (chậm như cũ). Đọc ảnh xác nhận đúng bố cục/màu.
- [ ] **Step 6: Commit**: `feat(runtime): stream screenshots directly without SD card`

---

### Task 6: Log qua reboot + stdout + dòng boot

**Files:**
- Modify: `src/runtime/src/log_history.hpp/.cpp` (thêm vùng "previous")
- Create: `platform/esp32/main/log_persist.cpp` (vùng noinit + chép lúc boot; chỉ platform được dùng attribute IDF)
- Modify: `src/runtime/include/runtime/runtime.hpp` (API mới), `platform/esp32/main/main.cpp` (stdout hook, dòng boot), `src/runtime/src/debug_bridge.cpp` (`dmesg -p`), `platform/esp32/boards/jc8012p4a1c/sdkconfig.defaults` (`CONFIG_SPIRAM_ALLOW_NOINIT_SEG_EXTERNAL_MEMORY=y` nếu dùng PSRAM noinit)
- Modify: `tools/gach` (`dmesg -p`), `docs/logging.md`

**Interfaces:**
- Produces:
  - `void runtime::log_history_set_persist(char* p_buf, size_t capacity)` – platform đưa vùng noinit cho ring "đang chạy" bản sao; `log_history::append` ghi đồng thời vào vùng này (ring, header `{magic 'GLOG', total u32, crc u32}`, CRC header cập nhật mỗi lần ghi).
  - `size_t runtime::log_history_previous(uint32_t& pos, char* p_out, size_t max_len)` – đọc log lần boot trước (đã chép ra lúc boot).
  - Platform `log_persist_boot()` gọi đầu `app_main`: nếu header hợp lệ → chép sang bộ đệm "previous" (PSRAM .bss) → reset header. Kích thước: thử `EXT_RAM_NOINIT_ATTR char[32 KiB]`; nếu Step 5 cho thấy PSRAM không giữ qua panic → đổi sang `__NOINIT_ATTR char[8 KiB]` (RAM nội) và ghi lý do trong `docs/logging.md`.
  - Dòng `I (t) boot: reset=<esp_reset_reason tên> part=<label> ver=<app version>` qua `LOGI`.
  - stdout: `printf`/`puts` đi qua `emit_line` (VFS stdout riêng hoặc `funopen`/`fwopen` – chọn cách IDF 6.1 hỗ trợ, ở `platform/`), giữ thứ tự với ESP_LOG.
  - Lệnh board `dmesg -p` → các dòng TEXT của log lần trước, `RESP ok` (rỗng → `RESP ok "no previous log"`).

- [ ] **Step 1: Hiện thực** theo Interfaces.
- [ ] **Step 2: Kiểm**: `./build.sh check`; build 0 warning.
- [ ] **Step 3: Kiểm board**: `tools/gach reboot`; `tools/gach dmesg -p` có log trước reboot, kết thúc bằng lệnh reboot.
- [ ] **Step 4: Kiểm panic**: `tools/gach crash test --yes`; sau boot `tools/gach dmesg -p` có log trước crash (và output panic nếu bắt được); `tools/gach dmesg | grep "boot: reset="` thấy `reset=PANIC`.
- [ ] **Step 5: Kiểm printf**: tìm một `printf` có sẵn chạy lúc boot (`grep -rn "printf(" platform/esp32/boards/jc8012p4a1c/vendor/esp_lcd_touch_gsl3680`); xác nhận dòng đó có trong `tools/gach dmesg`. Ghi kết quả PSRAM-noinit (giữ/không giữ qua panic) vào `docs/logging.md`.
- [ ] **Step 6: Commit**: `feat(runtime): keep previous boot log and capture stdout`

---

### Task 7: Mirror phía board – `frame_seq`, `scanout`, JPEG HW, task `gach_mirror`

**Files:**
- Modify: `src/framework/include/framework/system.hpp`, `src/framework/src/lvgl_port.cpp` (`frame_seq`, `is_flush_idle`)
- Modify: `src/hal_api/include/hal_api/display.hpp` (`ScanoutView`, `scanout`)
- Create: `src/hal_api/include/hal_api/image_encoder.hpp`
- Modify: `src/hal_api/include/hal_api/board.hpp` (`IImageEncoder* p_image_encoder`)
- Create: `platform/esp32/components/esp32_mcal/include/esp32_mcal/esp32_jpeg_encoder.hpp`, `.../src/esp32_jpeg_encoder.cpp` (+ CMake `esp_driver_jpeg`)
- Modify: `platform/esp32/boards/jc8012p4a1c/board/src/jd9365_display.hpp/.cpp` (`scanout`), `board.cpp` (tạo encoder)
- Create: `src/runtime/src/bridge_mirror.cpp`; Modify: `bridge_sys.hpp` (khai báo), `debug_bridge.cpp` (định tuyến lệnh `mirror`, help, dừng mirror khi mất phiên)

**Interfaces:**
- Consumes: `bridge_send`, `bridge_max_data` (Task 2); USB port (Task 3).
- Produces:
  - `uint32_t fw::frame_seq();` – tăng ở `LV_EVENT_RENDER_READY` (đọc từ task khác, `volatile`/atomic).
  - `bool fw::is_flush_idle();` – `!s_flush_pending`.
  - `struct hal::ScanoutView { const uint16_t* p_pixels; uint16_t width; uint16_t height; uint16_t rotate_cw_deg; };` và `virtual common::Status hal::IDisplay::scanout(ScanoutView& out) const { (void)out; return common::Status::ERR_NOT_SUPPORTED; }`. `rotate_cw_deg`: xoay ảnh vật lý theo chiều kim đồng hồ bao nhiêu độ để ra hướng logic (Jd9365: suy từ `m_cfg.rotation`; kiểm bằng ảnh).
  - `class hal::IImageEncoder { virtual common::Status encode_rgb565(const uint16_t* p_pixels, uint16_t width, uint16_t height, uint8_t quality, const uint8_t*& p_jpeg, size_t& len) = 0; };` – `p_jpeg` trỏ bộ đệm của encoder, hợp lệ tới lần gọi sau; không gọi đồng thời.
  - `class esp32_mcal::Esp32JpegEncoder final : public hal::IImageEncoder` – `init(uint16_t max_w, uint16_t max_h)` cấp bộ đệm ra bằng `jpeg_alloc_encoder_mem` (cỡ `max_w*max_h` byte đủ cho q ≤ 95), YUV420, input `JPEG_ENCODE_IN_FORMAT_RGB565`; nếu màu bị đảo byte → sửa ở đây (spec §8).
  - `bool runtime::bridge_mirror_command(uint8_t id, size_t argc, char* const p_args[], const hal::Devices& devices);` và `void runtime::bridge_mirror_stop();`
  - Khung VIDEO (`0x87`, id = 0): mảnh đầu `seq u32 | w u16 | h u16 | rot u16 | total u32 | jpeg…`, mảnh sau `seq u32 | offset u32 | jpeg…`, little-endian, mỗi khung ≤ `bridge_max_data()`.
  - Lệnh: `mirror start [fps 1..60] [quality 10..95]` → `RESP ok "<w>x<h> rot=<deg>"` (cổng UART → `RESP err "mirror needs USB"`; thiếu encoder/scanout → `"not supported"`); `mirror stop`; `mirror key` (gửi ảnh ở chu kỳ tới dù seq không đổi); `mirror stat` → `frames=<n> dropped=<n> bytes=<n> avg_encode_us=<n> last_kb=<n>`.
- Vòng task (core 0, ưu tiên 1, stack 4 KiB): chu kỳ `1000/fps` ms; `seq = frame_seq()`; nếu `seq == last && !need_key` → ngủ; chờ `is_flush_idle()` tối đa 1 chu kỳ (bước 2 ms); `encode_rgb565(scanout)`; nếu `frame_seq() != seq` sau khi nén → `need_key = true`; gửi từng mảnh với `lock_timeout_ms = 0`/ghi timeout của cổng – lỗi ở mảnh nào → bỏ phần còn lại, `dropped++`, `need_key = true`.

- [ ] **Step 1: Hiện thực** framework + hal_api + platform + runtime theo Interfaces.
- [ ] **Step 2: Kiểm**: `./build.sh check`; build 0 warning.
- [ ] **Step 3: Kiểm board bằng script tạm** (scratchpad, không commit): mở `Link`, `mirror start 30 80`, thu khung VIDEO 5 s, ráp lại, ghi `/tmp/m.jpg` ảnh cuối; `mirror stop`. Mở ảnh: đúng nội dung, đúng màu (so với `screenshot 1`), cùng ghi `rot`.
- [ ] **Step 4: Đo** (ghi số vào báo cáo task):
  - Đứng yên 5 s: số khung VIDEO = 1 (ảnh khóa) ± 0.
  - `tools/gach perf bench` khi không mirror vs đang mirror 30 fps → chênh ≤ 10 %.
  - Cuộn liên tục (`input down/move` vòng lặp): `mirror stat` fps ≥ 25, `avg_encode_us`, `last_kb`.
  - Mở app rồi đứng yên: ảnh cuối nhận được khớp `screenshot 1` (không xé).
- [ ] **Step 5: Commit**: `feat(runtime): stream screen as hardware JPEG over USB (mirror)`

---

### Task 8: `gach mirror` – trang web xem/điều khiển/quay

**Files:**
- Modify: `tools/gach` (lệnh `mirror`, ráp VIDEO, HTTP), Create: `tools/gach_mirror.html` (trang, đọc bằng đường dẫn cạnh `tools/gach`)
- Modify: `tools/test_gach.py`

**Interfaces:**
- Consumes: `link.subscribe_video()` (Task 1), lệnh `mirror …` (Task 7), `input down/move/up`, `back`, `home` (Task 4).
- Produces:
  - `class VideoAssembler` với `feed(data: bytes) -> tuple[int,int,int,bytes] | None` (trả `(w, h, rot, jpeg)` khi đủ ảnh; seq mới bỏ ảnh dở; mảnh lệch offset → bỏ ảnh đó và trả `None`, đánh dấu `need_key`).
  - `class LatestFrame` – chỉ giữ ảnh mới nhất (backpressure: client HTTP chậm chỉ nhận ảnh mới nhất).
  - HTTP (`http.server.ThreadingHTTPServer`, `127.0.0.1:<--http>`): `GET /` → trang; `GET /stream` → `multipart/x-mixed-replace` hoặc chunked: mỗi phần = header `X-Rot`, `X-W`, `X-H` + JPEG (chọn một, ghi trong code); `POST /input` body `down x y|move x y|up x y|back|home|key` → gửi lệnh tương ứng qua link (lệnh input không chờ hàng đợi quá 1 giao dịch); `GET /stat` → chữ `mirror stat`.
  - Trang: `<canvas>` 1280x800 logic, vẽ `createImageBitmap(jpeg)` với `ctx.rotate(rot)`; chuột/cảm ứng: pointerdown→down, pointermove (khi nhấn, ≤ 1 lần/16 ms)→move, pointerup→up, tọa độ = vị trí trên canvas quy đổi sang 1280x800; phím Esc/Backspace→back, Home→home; nút Record (`canvas.captureStream(30)` + `MediaRecorder` → tải `.webm`), Screenshot (`canvas.toBlob` PNG), dòng trạng thái fps/KB/s.
  - CLI: `gach mirror [--fps 30] [--quality 80] [--http 8790] [--no-browser]`; Ctrl-C → `mirror stop`.

- [ ] **Step 1: Test thất bại**:

```python
def test_video_assembler_single_and_multi(self):
    a = gach.VideoAssembler(); jpeg = bytes(range(256)) * 40
    parts = split_video(seq=1, w=800, h=1280, rot=270, jpeg=jpeg, mtu=4096)
    out = [a.feed(p) for p in parts]
    self.assertEqual(out[-1], (800, 1280, 270, jpeg)); self.assertTrue(all(o is None for o in out[:-1]))
def test_video_assembler_new_seq_drops_partial(self): ...  # mảnh đầu seq 1, rồi trọn seq 2 -> chỉ ra seq 2
def test_video_assembler_gap_drops_frame(self): ...         # thiếu mảnh giữa -> None, need_key True
def test_video_backpressure_drops_old(self):
    f = gach.LatestFrame(); f.put(b"a"); f.put(b"b"); self.assertEqual(f.get(timeout=0.1), b"b")
def test_input_mapping(self):
    self.assertEqual(gach.mirror_input_line("down 10 20"), "input down 10 20")
    self.assertIsNone(gach.mirror_input_line("rm -r /"))     # chỉ cho phép down/move/up/back/home/key
```
(`split_video` là helper test, đóng gói đúng định dạng khung VIDEO của Task 7.)
- [ ] **Step 2: Chạy, FAIL.**
- [ ] **Step 3: Hiện thực** theo Interfaces.
- [ ] **Step 4: Unittest PASS.**
- [ ] **Step 5: Kiểm board**: `tools/gach mirror` → trình duyệt hiện màn đúng hướng; click mở app; kéo cuộn danh sách thấy cuộn theo thời gian thực; Esc → back; Record 10 s → file `.webm` phát được; đồng thời ở terminal khác `tools/gach logcat` và `tools/gach screenshot 2 /tmp/x.png` chạy bình thường; ẩn tab 30 s rồi mở lại → hình hiện tại ngay, UI board không chậm (`perf`).
- [ ] **Step 6: Commit**: `feat(gach): add mirror web viewer with live control and recording`

---

### Task 9: Tài liệu + kiểm tổng trên board

**Files:**
- Modify: `docs/debug_bridge.md` (cổng USB3, server, bảng khung v2 + VIDEO + host types, lệnh mới, đo tốc độ), `docs/logging.md`, `docs/dev_workflow.md`, `CLAUDE.md` §2 (dòng `gach mirror`, cổng mặc định ACM, screenshot nhanh), `tools/gach` docstring.

- [ ] **Step 1: Cập nhật tài liệu** theo các lệnh/khung đã làm ở Task 1–8 (số đo thực tế từ Task 3, 5, 7).
- [ ] **Step 2: Kiểm tổng**: `python3 -m unittest tools/test_gach.py tools/test_layer_check.py`; `./build.sh check`; `./build.sh` 0 warning.
- [ ] **Step 3: Chạy lại checklist spec §6** trên board, ghi kết quả (đạt/không + số đo) vào cuối spec mục "Kết quả".
- [ ] **Step 4: Commit**: `docs: document USB HS bridge, gach server and mirror`
