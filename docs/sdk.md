# gach SDK (v9): viết app cài thêm cho gach-os

App cài thêm là một **gói `.gapp`** chứa mã Lua 5.4, tương tự file `.jar` trên Nokia S60 hay `.apk` trên Android. Gói chạy trong máy ảo có sandbox, nên cùng một gói chạy được trên mọi board gach-os, bất kể chip hay kích thước màn hình.

## 1. Cấu trúc một app

```
my_app/
├── manifest.ini      # bắt buộc
├── main.lua          # entry (đổi được bằng khóa `entry`)
└── ...               # file khác (chỉ đọc bởi runtime ở bản SDK này)
```

### manifest.ini

```ini
id=org.example.hello      # bắt buộc. [a-z0-9._-], <= 31 ký tự. Duy nhất, cũng là tên thư mục cài.
name=Hello                # bắt buộc. <= 23 ký tự, hiển thị trên launcher.
version=1.0.0             # bắt buộc.
sdk=1                     # bắt buộc. Phiên bản SDK tối thiểu app cần.
entry=main.lua            # tùy chọn (mặc định main.lua).
icon=bell                 # tùy chọn. Xem bảng icon bên dưới.
color=#E3B341             # tùy chọn. Màu nền icon.
permissions=storage       # tùy chọn: storage, network (SDK v5). Cách nhau bằng dấu phẩy.
```

Icon hỗ trợ: `audio video list settings home image play bell gps file edit envelope call keyboard charge folder tint eye wifi shuffle loop`.

### main.lua

`main.lua` phải **trả về một table** chứa các hàm vòng đời. Hàm nào không cần thì bỏ qua.

```lua
local app = {}

function app.on_create(root)   -- root: handle vùng hiển thị của app (cột flex có padding)
  gach.ui.label(root, "Hello gach-os!")
end

function app.on_resume() end    -- app lên foreground
function app.on_pause() end     -- app bị che / sắp đóng (timer tự tạm dừng)
function app.on_destroy() end   -- app đóng
function app.on_back() return false end  -- true = tự xử lý nút Back

return app
```

## 2. API

Mọi widget được tham chiếu bằng **handle số nguyên**. Handle trở nên vô hiệu khi widget bị xóa; gọi API với handle đã vô hiệu sẽ gây lỗi rõ ràng, không làm crash máy.

### gach.ui

| Hàm | Mô tả |
| :--- | :--- |
| `label(parent, text) -> h` | Nhãn chữ |
| `button(parent, text, on_click?) -> h` | Nút bấm. `on_click()` |
| `column(parent) -> h` / `row(parent) -> h` | Container xếp dọc / ngang (tự xuống dòng) |
| `list(parent) -> h` | Danh sách cuộn, chiếm phần còn lại |
| `list_add(list, text, on_click?) -> h` | Thêm mục vào danh sách |
| `slider(parent, min, max, value?, on_change?) -> h` | Thanh trượt. `on_change(value)` |
| `set_text(h, text)` | Đổi chữ (label, nút, mục list) |
| `set_font(h, "small"\|"medium"\|"large")` | Cỡ chữ 14/20/28 px |
| `set_color(h, 0xRRGGBB)` | Màu chữ |
| `clear(h)` | Xóa mọi widget con |
| `delete(h)` | Xóa widget (không xóa được root) |

#### Bố cục & kiểu dáng (SDK v2, manifest `sdk=2`)

| Hàm | Mô tả |
| :--- | :--- |
| `box(parent) -> h` | Khối trống không nhận chạm: dùng làm hình trang trí (chấm, gạch, khung) |
| `set_size(h, w?, h?)` | Kích thước: số pixel, `"N%"` (theo cha) hoặc `"content"`; `nil` = giữ nguyên |
| `set_grow(h, n)` | Chiếm phần trống còn lại trong `row`/`column` theo tỷ lệ `n` |
| `set_bg(h, 0xRRGGBB)` | Màu nền (kiểu phẳng, không đổ bóng) |
| `set_radius(h, px\|"round")` | Bo góc; `"round"` = bo tròn tối đa (nút tròn / viên thuốc) |
| `set_align(h, "left"\|"center"\|"right")` | Căn lề chữ |
| `set_pad(h, px)` / `set_gap(h, px)` | Lề trong / khoảng cách giữa các phần tử con |
| `center(h)` | Căn giữa trong widget cha (VD: ký hiệu vẽ tay trong nút) |
| `SYMBOL.<TÊN>` | Ký hiệu có sẵn trong font: `PLUS MINUS CLOSE OK LEFT RIGHT UP DOWN HOME SETTINGS REFRESH PLAY PAUSE STOP BELL WIFI TRASH EDIT BACKSPACE WARNING` |

Font hệ thống chỉ có ASCII cùng các ký hiệu trong `SYMBOL`; ký tự khác (VD: `÷`, chữ có dấu) sẽ hiện ô trống. Ký hiệu thiếu có thể vẽ bằng `box` (xem nút chia trong app Calculator).

`column`/`row` chỉ dùng để bố cục, không nhận chạm (chạm rơi xuống widget chứa nó).

`row` / `column` mặc định **rộng 100 % cha**, và `row` tự xuống dòng khi hết chỗ. Một `row` lồng trong `row` (VD cụm
icon + nhãn trên thanh công cụ) phải đặt `style(h, {width = "content"})` hoặc chiều rộng cụ thể, không thì nó chiếm cả
hàng và rớt xuống dòng mới.

#### Co giãn theo màn hình (SDK v3, manifest `sdk=3`)

Gói app chạy được trên mọi kích thước màn hình. App khai báo `sdk=3` viết kích thước theo **dp**
(đơn vị thiết kế, bằng 1 pixel trên màn 320x240) và được hệ thống đổi sang pixel thật theo tỷ lệ màn hình (máy tính bảng 1280x800: 1.5x):

- Mọi số pixel truyền vào `set_size`, `set_pad`, `set_gap`, `set_radius` được hiểu là dp.
- `set_font("small"|"medium"|"large")` cho cỡ chữ co giãn tương ứng (14/20/28 dp).
- Root của app có lề chuẩn đã co giãn.

| Hàm | Mô tả |
| :--- | :--- |
| `screen_size() -> w, h` | Kích thước vùng nội dung của app (dp với `sdk=3`, pixel với `sdk<=2`): dùng để chọn bố cục (VD: thêm cột trên màn rộng) |
| `on_swipe(h, fn)` | Gọi `fn(dir)` với `dir` = `"up"`/`"down"`/`"left"`/`"right"` mỗi lần vuốt trên widget `h`. Widget được bật nhận chạm và tắt cuộn. Vuốt bắt đầu trên widget con không có callback (`box`, `label`, `row`, `column`) cũng được tính, nên thường gắn vào `root`. Mỗi widget chỉ có một callback: không dùng cho widget đã có `on_click`/`on_change` |

App `sdk<=2` **không đổi hành vi**: số pixel giữ nguyên nghĩa pixel thật, font đúng 14/20/28 px, nên trên màn lớn
sẽ hiển thị nhỏ nhưng bố cục không vỡ. Muốn co giãn, nâng manifest lên `sdk=3` (yêu cầu gach-os có SDK v3).

#### Widget số liệu (SDK v4, manifest `sdk=4`)

Widget chỉ để hiển thị (không nhận chạm), kiểu phẳng tối: rãnh `0x2C2C2E`, màu chỉ thị mặc định `0x0A84FF`.
Kích thước tính theo dp như SDK v3.

| Hàm | Mô tả |
| :--- | :--- |
| `bar(parent, min, max, value?) -> h` | Thanh ngang bo tròn, rộng 100%, cao 8 dp |
| `arc(parent, min, max, width?) -> h` | Cung tròn 270° (hở phía dưới), 120x120 dp, nét `width` dp (mặc định 10). Đặt `label` làm con rồi `center()` để hiện số ở giữa |
| `chart(parent, points, min, max) -> h` | Biểu đồ đường cuộn: `points` điểm (2..120), trục Y `min..max`, rộng 100% cao 120 dp, 3 đường lưới ngang |
| `chart_series(chart, 0xRRGGBB?) -> n` | Thêm một đường (tối đa 4), trả số thứ tự `n` (1, 2...) |
| `chart_push(chart, n, value)` | Thêm điểm mới vào bên phải đường `n`, các điểm cũ dịch sang trái. Chưa đủ điểm thì phần bên trái để trống |
| `set_value(h, value)` | Đổi giá trị `bar` / `arc` / `slider` |
| `set_accent(h, 0xRRGGBB)` | Màu phần chỉ thị của `bar` / `arc` / `slider` (VD: đổi sang đỏ khi vượt ngưỡng) |

#### Vị trí tuyệt đối (SDK v5, manifest `sdk=5`)

| Hàm | Mô tả |
| :--- | :--- |
| `set_pos(h, x, y)` | Đặt góc trên trái (dp) **trong một `box`** (box không tự bố cục). Trong `row`/`column` vị trí do bố cục quyết định, lệnh không có tác dụng. Dùng để ghép hình: VD icon đám mây = 3 `box` bo tròn chồng lên nhau (xem app Weather) |

#### Sự kiện, nút, nhập liệu, giao diện hệ thống, hiệu ứng (SDK v6, manifest `sdk=6`)

Mẫu sống: app [`appstore/apps/uikit`](../appstore/apps/uikit) trưng bày mọi API dưới đây.

**Sự kiện**: gắn nhiều loại sự kiện cho cùng một widget, mỗi loại một hàm (gọi lại `on` cùng loại = thay hàm).

| Hàm | Mô tả |
| :--- | :--- |
| `on(h, event, fn)` | `event`: `"click"`, `"long_press"`, `"press"`, `"release"` (widget tự bật nhận chạm, kể cả `box`/`column`/`label`); `"change"` → `fn(value)` (giá trị như `get_value`); `"focus"`, `"blur"`; `"submit"` → `fn(text)` khi nhấn OK trên bàn phím của `textfield`; `"swipe"` → `fn("up"\|"down"\|"left"\|"right")` |
| `off(h, event?)` | Bỏ hàm của một loại sự kiện (không truyền `event` = bỏ tất cả) |

Callback cũ (`button(..., fn)`, `slider(..., fn)`, `on_swipe`) vẫn chạy như trước và độc lập với `on`.

**Nút nhiều kiểu**: `button(parent, opts, fn?)` với `opts` là bảng (truyền chuỗi = nút kiểu cũ):

| Khóa | Giá trị |
| :--- | :--- |
| `text`, `icon` | Chữ và/hoặc ký hiệu `SYMBOL.*` (icon đứng trước chữ) |
| `variant` | `"filled"` (mặc định), `"tinted"`, `"gray"`, `"outline"`, `"plain"`, `"destructive"` |
| `size` | `"sm"` (32 dp), `"md"` (40 dp, mặc định), `"lg"` (52 dp, chữ medium) |
| `color` | Màu nhấn thay cho xanh hệ thống |
| `shape` | `"pill"` = bo tròn hai đầu |

**Widget nhập liệu & trạng thái**

| Hàm | Mô tả |
| :--- | :--- |
| `textfield(parent, {placeholder=, text=, password=, max=, width=}) -> h` | Ô nhập một dòng. Chạm vào → bàn phím hệ thống trượt lên từ đáy; app tự đẩy lên nếu ô bị che. `change` mỗi lần gõ, `submit` khi nhấn OK |
| `switch(parent, on?) -> h` | Công tắc kiểu iOS, `change` → `fn(bool)` |
| `checkbox(parent, text, checked?) -> h` | `change` → `fn(bool)` |
| `segmented(parent, {"A","B",...}, index?) -> h` | Thanh chọn một mục, `change` → `fn(index)` (từ 1) |
| `dropdown(parent, {"A","B",...}, index?) -> h` | Danh sách thả xuống, `change` → `fn(index)` |
| `spinner(parent, size?) -> h` | Vòng xoay chờ (mặc định 32 dp) |
| `get_value(h)` | slider/bar/arc → số; switch/checkbox → bool; segmented/dropdown → chỉ số; textfield → chuỗi; khác → `nil` |
| `set_value(h, v)` | Mở rộng cho các widget trên (bool, chỉ số, chuỗi) |
| `get_text(h)` | Chữ của label / nút / mục list / textfield / checkbox |
| `set_enabled(h, bool)` | Vô hiệu hóa (mờ, không nhận chạm) |
| `set_visible(h, bool)` | Ẩn / hiện (ẩn thì không chiếm chỗ trong bố cục) |

**Giao diện hệ thống**

| Hàm | Mô tả |
| :--- | :--- |
| `alert{title=, message=, buttons={"Cancel","OK"}, destructive=, fn=}` | Hộp thoại kiểu iOS (tối đa 2 nút, nút cuối là hành động chính; `destructive=true` → nút cuối màu đỏ). `fn(i)`: `i` = số thứ tự nút (từ 1), `0` nếu đóng bằng Back |
| `toast(text, ms?)` | Thông báo nổi ở đáy màn hình, tự mờ dần (mặc định 2000 ms) |

Bàn phím, hộp thoại và toast tự đóng khi app vào nền hoặc thoát; nút Back đóng chúng trước khi tới `app.on_back`.

**Kiểu dáng gom một lệnh**: `style(h, {...})` (khóa lạ báo lỗi để bắt lỗi chính tả).

| Khóa | Ý nghĩa |
| :--- | :--- |
| `bg`, `bg_opa` (0-100), `opa` (0-100) | Màu nền, độ đậm nền, độ đậm cả widget |
| `radius` (dp \| `"round"`), `border` (dp), `border_color`, `shadow` (dp), `shadow_color`, `clip` | Bo góc, viền, bóng, cắt con theo góc bo |
| `pad`, `pad_x`, `pad_y`, `gap` | Lề trong, khoảng cách giữa con (dp) |
| `width`, `height` (dp \| `"N%"` \| `"content"`), `grow` | Kích thước |
| `justify`, `align` | Căn trục chính / trục phụ của `row`/`column`: `"start"`, `"center"`, `"end"`, `"between"`, `"around"`, `"evenly"` |
| `color`, `font` (`"small"`\|`"medium"`\|`"large"`), `text_align` | Chữ |
| `pressed_bg`, `pressed_opa` | Kiểu khi đang bị nhấn |
| `scroll` | Bật / tắt cuộn. Bật = vùng này nhận cú kéo ở bất kỳ đâu (kể cả nền, chữ, khoảng trống giữa các thẻ) |

**Hiệu ứng**: `animate(h, {x=, y=, w=, h=, opa=, ms=300, delay=0, ease="out", done=fn})`. Chạy từ giá trị hiện tại tới giá trị đích (dp; `opa` 0-100). `ease`: `"linear"`, `"in"`, `"out"`, `"in_out"`, `"overshoot"`, `"bounce"`. `x`/`y` chỉ có tác dụng với widget trong `box` (xem `set_pos`). `done` gọi một lần khi xong.

**Ký hiệu mới** trong `SYMBOL`: `EYE_OPEN EYE_CLOSE LIST IMAGE AUDIO VIDEO SAVE COPY CUT PASTE DOWNLOAD UPLOAD FILE FOLDER SD_CARD POWER CHARGE BATTERY BLUETOOTH GPS USB ENVELOPE CALL KEYBOARD VOLUME MUTE PREV NEXT SHUFFLE LOOP BARS DRIVE TINT`.

```lua
local name = ui.textfield(root, { placeholder = "Your name" })
ui.on(name, "submit", function(text) ui.toast("Hello, " .. text) end)
local del = ui.button(root, { text = "Delete", icon = ui.SYMBOL.TRASH, variant = "destructive" })
ui.on(del, "click", function()
  ui.alert { title = "Delete note?", buttons = { "Cancel", "Delete" }, destructive = true,
             fn = function(i) if i == 2 then ui.animate(del, { opa = 0, ms = 200 }) end end }
end)
```

#### Ảnh và canvas (SDK v8, manifest `sdk=8`)

Đặt file **PNG** trong thư mục app (VD `img/hero.png`). Lúc đóng gói, `gapp.sh pack` đổi mỗi PNG sang `.gimg`
(RGB565, thêm kênh alpha nếu ảnh có trong suốt): board vẽ thẳng, không giải mã. Trong Lua vẫn gọi bằng tên `.png`.
PNG hỗ trợ: 8-bit (xám, RGB, bảng màu kể cả `tRNS`, xám + alpha, RGBA), không interlace. Ảnh nạp lần đầu được giữ
trong kho ảnh của app (8 MiB) tới khi app đóng.

| Hàm | Mô tả |
| :--- | :--- |
| `image(parent, path, {w=, h=, fit=, opa=}) -> h` | Widget ảnh. Không có `w`/`h`: kích thước gốc theo dp (ảnh 96 px hiện 96 dp, phóng theo tỉ lệ màn hình). Có `w`/`h`: ảnh nằm trong khung, `fit` = `"contain"` (mặc định), `"cover"`, `"fill"`. `opa` 0-100 |
| `set_image(h, path)` | Đổi ảnh |
| `image_info(path) -> w, h` | Kích thước gốc (dp) |
| `canvas(parent, w, h) -> h` | Vùng vẽ tay RGB565 (dp, tối đa 2048), nền đen |
| `draw(h, {cmd, ...})` | Vẽ cả danh sách lệnh trong một lần gọi. Lệnh: `{"fill", color}`, `{"rect", x, y, w, h, color, radius}`, `{"line", x1, y1, x2, y2, color, width}`, `{"circle", cx, cy, r, color}`, `{"image", path, x, y}` (kích thước gốc theo pixel), `{"text", x, y, str, color, "small"\|"medium"\|"large"}`. Tọa độ dp, màu `0xRRGGBB` |

Lỗi: `image not found: <path>`, `bad image: <path>`, `asset memory full`, `unknown draw command: <tên>`.

Mẹo: lưu ảnh ở đúng kích thước sẽ hiển thị. Phóng to / thu nhỏ khi vẽ tốn CPU (màn JC8012P4A1C co giãn 150 %: ảnh
dùng nhiều nên lưu sẵn ở kích thước pixel cuối cùng và đặt bằng `{w=, h=}`).

### gach.game (SDK v8, manifest `sdk=8`)

Engine 2D chạy native: C++ giữ mọi sprite, tự di chuyển theo vận tốc, chạy animation khung, kiểm tra chạm giữa
các nhóm và **chỉ vẽ lại vùng có thay đổi**. Lua chỉ làm luật chơi trong `on_update` (mặc định 30 lần/giây). Một app
có một scene; widget `gach.ui` đặt cạnh / chồng lên scene làm HUD.

**Đơn vị trong gach.game là pixel của scene** (không phải dp): sprite vẽ 1:1, không tốn CPU phóng ảnh.

| Hàm | Mô tả |
| :--- | :--- |
| `scene(parent, w, h, {bg=, fps=30}) -> h, w_px, h_px` | Tạo vùng chơi kích thước `w` x `h` dp; trả kích thước thật (px). `bg` = màu `0xRRGGBB` hoặc đường dẫn ảnh (lát kín). `fps` = nhịp `on_update` (10-60) |
| `sheet(path, frame_w, frame_h) -> sheet` | Ảnh chia lưới khung (đánh số trái -> phải, trên -> dưới, từ 0). Tối đa 64 sheet |
| `sprite({sheet=, frame=, x=, y=, w=, h=, color=, layer=, group=, vx=, vy=, opa=, visible=}) -> id` | Tạo sprite. Không có `sheet`: hình chữ nhật màu `color` kích thước `w` x `h`. `layer` 0-7 (cao vẽ sau; cùng lớp: y lớn vẽ sau). `group` 0-15 (chạm / chọn). `vx`, `vy` px/giây. `opa` 0-100 |
| `set(id, {...}) -> bool` | Đổi nhiều thuộc tính một lần (cùng khóa như `sprite`); `false` nếu sprite không còn |
| `get(id) -> x, y, frame, vx, vy` | Trạng thái hiện tại (`nil` nếu đã bị xóa) |
| `alive(id) -> bool` | Sprite còn tồn tại |
| `play(id, {from=, to=, fps=10, loop=true, done=fn})` | Animation khung native; `done(id)` khi chạy hết (chỉ khi `loop=false`) |
| `move_to(id, x, y, ms, done)` | Đi thẳng tới điểm trong `ms`; `done(id)` khi tới |
| `life(id, ms)` | Tự xóa sau `ms` (đạn, hiệu ứng) |
| `remove(id)` / `clear()` | Xóa một / mọi sprite |
| `on_overlap(group_a, group_b, fn)` | `fn(id_a, id_b)` khi một sprite nhóm a **bắt đầu** chạm sprite nhóm b (hình chữ nhật). `nil` = bỏ theo dõi. Tối đa 64 lần gọi mỗi tick (dư: tick sau) |
| `on_touch(fn)` | `fn(phase, x, y)`: `phase` = `"down"`, `"move"`, `"up"`; tọa độ trong scene (px) |
| `pick(x, y, group?) -> id \| nil` | Sprite trên cùng tại điểm (lọc theo nhóm) |
| `on_update(fn)` | `fn(dt_ms)` mỗi nhịp logic |
| `pause(bool)` | Dừng / chạy tiếp (app vào nền thì tự dừng) |
| `stats() -> {sprites=, fps=, tick_us=, update_us=, draw_us=}` | Số đo: số sprite, khung hình/giây, thời gian một tick native, một lần `on_update`, một lần dựng lệnh vẽ |

```lua
local game = gach.game
local _, W, H = game.scene(root, 800, 400, { bg = 0x101018 })
local sheet = game.sheet("img/hero.png", 64, 64)      -- Ảnh 256x64: 4 khung
local hero = game.sprite({ sheet = sheet, x = 20, y = H // 2, vx = 120, group = 1 })
game.play(hero, { from = 0, to = 3, fps = 8 })
game.on_update(function(dt)
  local x, _, _, vx = game.get(hero)
  if x > W - 64 or x < 0 then game.set(hero, { vx = -vx }) end
end)
```

Lật hình: vẽ sẵn khung lật trong sheet (engine không lật ảnh khi vẽ). Hiệu năng trên JC8012P4A1C (`spritebench`):
tick native 0,6 ms với 500 sprite; khung hình bị giới hạn bởi diện tích phải vẽ lại (~30 fps khi 100 sprite rải khắp
màn, cao hơn khi chỉ một phần màn thay đổi).

### gach.timer

| Hàm | Mô tả |
| :--- | :--- |
| `every(ms, fn) -> id` | Gọi `fn()` định kỳ (>= 10 ms). Tối đa 8 timer |
| `cancel(id)` | Hủy timer |

Timer tự **tạm dừng khi app ở nền** và bị hủy khi app đóng.

### gach.sys

| Hàm | Mô tả |
| :--- | :--- |
| `uptime_ms() -> int` | Thời gian từ khi máy khởi động |
| `stats() -> table` | Chỉ số vận hành (SDK v4), xem bảng dưới. Gọi khoảng 1 lần/giây |
| `time() -> table\|nil` | `{year, month, day, hour, min, sec, wday, utc_offset}`: giờ địa phương theo múi giờ chọn trong Settings. Trả `nil` nếu chưa đồng bộ NTP (chưa có Wi-Fi). `wday`: 0 = Chủ nhật. `utc_offset`: số phút lệch so với UTC |

`stats()` trả về bảng sau. Trường nào board không hỗ trợ thì **là `nil`**, nên luôn kiểm tra trước khi dùng.
Kích thước tính bằng byte; số vượt 2^31 (VD: dung lượng thẻ SD) là số thực.

| Trường | Nội dung |
| :--- | :--- |
| `chip`, `board` | Tên chip (VD `"esp32p4"`), tên board |
| `uptime_ms` | Thời gian từ khi khởi động |
| `cpu` | `{cores, mhz, tasks?, load?}`. `load[i]` = % tải core `i` (1 = core 0) tính trên khoảng giữa hai lần gọi `stats()` (lần đầu: trung bình từ lúc khởi động). `tasks` = số task RTOS |
| `ram` | Heap RAM nội: `{total, free, min, largest}`. `min` = thấp nhất từng ghi nhận, `largest` = khối liền lớn nhất còn cấp được |
| `psram` | `{total, free, min}`; `nil` nếu board không có PSRAM |
| `lvgl` | Heap giao diện: `{total, free, used_pct, frag_pct}` |
| `flash` | `{total, app_size, app_used}`: chip flash, phân vùng firmware, kích thước firmware |
| `sd` | Thẻ nhớ `{total, free}`; `nil` nếu không có thẻ. Lần gọi đầu có thể chậm (FAT đếm cụm trống), không tính vào giới hạn 500 ms |
| `temp` | Nhiệt độ chip (°C, số thực) |
| `fps` | Số lần màn hình vẽ lại mỗi giây kể từ lần gọi trước (màn hình đứng yên thì gần 0) |
| `wifi` | `{connected, ssid, ip?, rssi?}` (`rssi` dBm); `nil` nếu board không có Wi-Fi |

### gach.net (SDK v5, cần `permissions=network`)

| Hàm | Mô tả |
| :--- | :--- |
| `get(url, fn) -> true \| nil, lý do` | Gửi HTTP(S) GET **không chặn**. Khi xong, `fn(code, body, truncated)` chạy trên UI: `code` = mã HTTP (VD 200), `body` = nội dung (chuỗi); lỗi mạng/TLS/timeout thì `code = 0` và `body` = lý do. Lý do không gửi được: `"offline"` (chưa có Wi-Fi), `"busy"` (đang có yêu cầu khác), `"not supported"` (board không có mạng) |

- Mỗi lúc **một** yêu cầu: gửi yêu cầu tiếp theo trong callback của yêu cầu trước.
- HTTPS kiểm tra chứng chỉ máy chủ bằng bộ CA dựng sẵn; timeout 15 s; tự theo tối đa 3 lần chuyển hướng.
- Phản hồi tối đa 64 KiB (board JC8012P4A1C); dài hơn thì `truncated = true` và `body` chỉ là phần đầu.
- URL tối đa 511 ký tự. Đóng app khi yêu cầu đang chạy: callback bị bỏ, không lỗi.

### gach.json (SDK v5)

| Hàm | Mô tả |
| :--- | :--- |
| `decode(text) -> value \| nil, lỗi` | JSON -> Lua: object -> table khóa chuỗi, array -> table 1..n, `null` -> `nil`, số nguyên vừa 32 bit -> integer, còn lại -> số thực. Độ sâu tối đa 32. Lỗi cú pháp trả `nil, "<lỗi> at offset <n>"` |

```lua
gach.net.get("https://api.open-meteo.com/v1/forecast?latitude=21.03&longitude=105.85&current=temperature_2m",
  function(code, body)
    if code ~= 200 then print("lỗi", code, body) return end
    local data = gach.json.decode(body)
    print(data.current.temperature_2m)
  end)
```

### gach.log (SDK v7)

| Hàm | Mô tả |
| :--- | :--- |
| `e(...)`, `w(...)`, `i(...)`, `d(...)`, `v(...)` | Ghi log mức ERROR / WARN / INFO / DEBUG / VERBOSE, tag = id của app; tham số nối bằng dấu cách như `print` |

Mặc định chỉ hiện từ INFO trở lên; bật chi tiết cho riêng app: `tools/gach loglevel <app_id> d`. Định dạng và cách xem:
[logging.md](logging.md).

```lua
gach.log.d("GET", url)          -- chỉ hiện khi bật mức debug cho app
gach.log.w("retry", attempt)
```

### gach.storage (cần `permissions=storage`)

| Hàm | Mô tả |
| :--- | :--- |
| `get(key) -> string\|nil` | Đọc giá trị |
| `set(key, value)` | Ghi chuỗi (key `[A-Za-z0-9_]` <= 24 ký tự, value <= 128 byte, tổng <= 1 KiB) |

Dữ liệu lưu trong `apps/<id>/data.ini` trên thẻ SD và **được giữ lại khi nâng cấp** app. Gỡ app thì dữ liệu bị xóa theo.

### gach.fs (SDK v9, manifest `sdk=9`)

File cho app, trong sandbox. App chỉ thấy hai vùng:

| Đường dẫn | Là | Quyền |
| :--- | :--- | :--- |
| `proc/...` (`version`, `uptime`, `meminfo`, `cpu`, `tasks`, `wifi`, `apps`, `mounts`) | Trạng thái hệ thống, **chỉ đọc**, sinh lúc đọc | Không cần |
| Mọi đường dẫn khác, VD `"notes/a.txt"` | Thư mục riêng của app trên **flash** (`data/apps/<id>/`), đọc / ghi | `permissions=storage` |

Thư mục riêng: app khác không thấy, **giữ lại khi cập nhật** app, **xóa khi gỡ** app; còn khi rút thẻ SD. `..` và `\`
bị từ chối (lỗi Lua); `/` ở đầu bị bỏ qua.

| Hàm | Mô tả |
| :--- | :--- |
| `read(path [, offset [, max]]) -> string \| nil, err` | Đọc tối đa `max` byte (mặc định và trần: 16384) từ `offset`. Qua cuối file: `""`. File lớn: đọc từng khúc bằng `offset` |
| `write(path, data) -> true \| nil, err` | Ghi đè cả file (≤ 16384 byte / lần), tự tạo thư mục cha |
| `list([path]) -> { {name=, dir=, size=}, ... } \| nil, err` | Liệt kê (tối đa 128 mục); `list()` = gốc thư mục riêng, `list("proc")` |
| `exists(path) -> bool, is_dir` | Có tồn tại không |
| `stat(path) -> {size=, dir=, mtime=} \| nil, err` | Thông tin (file trong `proc/` báo size 0: đọc tới hết) |
| `mkdir(path) -> true \| nil, err` | Tạo thư mục (cả cha) |
| `remove(path) -> true \| nil, err` | Xóa file hoặc thư mục rỗng (không xóa được gốc thư mục riêng) |
| `usage() -> used, quota` | Byte đã dùng / hạn mức của thư mục riêng (cần `storage`) |

**Hạn mức 1 MiB / app**: mỗi file và thư mục con tính tròn lên khối 4 KiB (tối thiểu một khối). Vượt hạn mức thì
`write` / `mkdir` trả `nil, "storage quota exceeded (1 MiB per app)"`; xóa file để giải phóng.

Lỗi dùng sai (thiếu quyền, đường dẫn thoát sandbox, ghi vào `proc/`, dữ liệu quá 16 KiB) là lỗi Lua; lỗi I/O (không có
file, flash đầy) trả `nil, err`. Ghi flash chậm (~80 KB/s): ghi file lớn nên chia nhỏ hoặc tránh ghi liên tục.

```lua
local mem = gach.fs.read("proc/meminfo")              -- "internal_free_kb 100\n..."
gach.fs.write("save/slot1.json", state_json)          -- cần permissions=storage
for _, e in ipairs(gach.fs.list("save") or {}) do print(e.name, e.size) end
```

### gach.app, gach.sdk_version, print

| Hàm | Mô tả |
| :--- | :--- |
| `gach.app.exit()` | Đóng app (về màn hình trước) |
| `gach.sdk_version` | Số phiên bản SDK của máy |
| `print(...)` | Ghi log mức INFO, tag = id của app (xem bằng `gach logcat` / `gach dmesg`) |

Thư viện Lua có sẵn: `string`, `table`, `math`, `utf8`, `coroutine` và các hàm cơ bản. Sandbox **không có** `io`, `os`, `require`, `load`, `dofile`.

## 3. Giới hạn (board JC8012P4A1C)

| Tài nguyên | Giới hạn | Khi vượt |
| :--- | :--- | :--- |
| RAM máy ảo | 1 MiB/app trong PSRAM (gồm cả runtime Lua) | Lỗi `not enough memory`, app hiện màn hình lỗi |
| Thời gian mỗi lần gọi (callback, vòng đời) | 500 ms | Lỗi `script timeout` |
| Widget | 1024 / app (256 với firmware SDK <= 7; heap giao diện ~128 KiB chung: màn hình rất nhiều widget có thể hết trước) | Lỗi `too many UI objects` |
| Sự kiện `ui.on` | 1024 cặp (widget, loại) / app | Lỗi `too many event handlers` |
| Timer | 32 / app | Lỗi `too many timers` |
| Ảnh / canvas (SDK v8) | 256 ảnh, tổng 8 MiB / app (gồm bộ đệm canvas) | Lỗi `asset memory full` |
| Sprite `gach.game` (SDK v8) | 1024; 64 sheet; 16 nhóm; 8 lớp | Lỗi `too many sprites` |
| `gach.fs` (SDK v9) | Thư mục riêng 1 MiB / app (khối 4 KiB); 16 KiB / lần read hoặc write; 128 mục / list | `nil, "storage quota exceeded..."` / lỗi Lua |
| App cài đồng thời | 128 | Báo lỗi `too many apps installed`, gói được giữ lại trong `/install` |
| App script mở cùng lúc | 1 (mở app khác sẽ đóng app trước) | |

Khi app gặp lỗi, chỉ app đó hiện màn hình **App error** kèm thông báo; OS và các app khác vẫn chạy bình thường. Nhấn Back để thoát.

Số nguyên là **32 bit** (phép toán số nguyên tràn sẽ quay vòng: muốn tính số lớn, đổi sang số thực bằng `x * 1.0`). Số thực là **double** (~15 chữ số có nghĩa).

## 4. Đóng gói và cài đặt

```bash
./appstore/gapp.sh new my_app --name "My App"     # tạo app mới trong appstore/apps/my_app
./appstore/gapp.sh pack my_app                       # -> appstore/dist/<id>.gapp
./appstore/gapp.sh install /media/$USER/SDCARD my_app  # đóng gói + chép vào <SD>/install/
```

Công cụ kiểm tra manifest, file entry, và cú pháp Lua (nếu máy có `luac`). Chi tiết quy trình: [appstore/README.md](../appstore/README.md). Gói là file tar ustar không nén, nên có thể kiểm tra bằng `tar tvf`.

Cài lên máy:

1. Thẻ microSD định dạng **FAT32**. Chép file `.gapp` vào thư mục **`/install`** trên thẻ (tạo thư mục nếu chưa có).
2. Cắm thẻ vào board, rồi một trong hai cách:
   - Khởi động lại: gói được cài tự động lúc boot.
   - Mở app **Apps**, nhấn nút thẻ SD.
3. App mới xuất hiện trên launcher. Cài thành công thì file `.gapp` bị xóa khỏi `/install`.

Nâng cấp: chép bản mới (cùng `id`) vào `/install` rồi cài như trên; dữ liệu `gach.storage` được giữ. Gỡ cài đặt: app **Apps**, chạm vào app, chọn **Uninstall**.

## 5. Ví dụ

- [`appstore/apps/counter`](../appstore/apps/counter): UI, sự kiện, timer, `gach.storage`.
- [`appstore/apps/world_clock`](../appstore/apps/world_clock): danh sách, `gach.sys.time()`, `gach.app.exit()`.
- [`appstore/apps/game2048`](../appstore/apps/game2048) (SDK v3): game 2048 với `on_swipe`, bàn cờ vuông co giãn theo màn hình, lưu ván đang chơi và điểm cao nhất.
- [`appstore/apps/pet`](../appstore/apps/pet) (SDK v6): Virtual Pet. 4 loài, trứng nở và lớn dần theo thời gian thật (tính bù cả lúc app đóng theo giờ NTP), tâm trạng thể hiện qua mắt / miệng / má, chạm & vuốt để tương tác. Nhân vật vẽ bằng `box` + `set_pos`, chuyển động bằng `animate` (nhịp thở, chớp mắt, nhảy, tim bay, Zzz), lưu trạng thái trong một khóa `gach.storage`.
- [`appstore/apps/uikit`](../appstore/apps/uikit) (SDK v8): UI Kit, trưng bày nút nhiều kiểu, nhập liệu, sự kiện, alert/toast, hiệu ứng, ảnh và canvas (trang Images); dòng cuối hiện sự kiện vừa xảy ra.
- [`appstore/apps/weather`](../appstore/apps/weather) (SDK v5): thời tiết qua Wi-Fi (Open-Meteo): nhiệt độ, cảm giác như, độ ẩm, gió, UV, xác suất mưa, dự báo theo giờ / 7 ngày, mặt trời mọc/lặn. Dùng `net.get`, `json.decode`, icon vẽ bằng `box` + `set_pos`.
- [`appstore/apps/sysmon`](../appstore/apps/sysmon) (SDK v4): System Monitor. Dashboard tải CPU từng core, RAM/PSRAM/heap LVGL, firmware/thẻ SD, nhiệt độ, Wi-Fi, cập nhật mỗi giây bằng `gach.sys.stats()` cùng `arc`, `bar`, `chart`.
- [`appstore/apps/coreguard`](../appstore/apps/coreguard) (SDK v8): Core Guard, game thủ thành theo làn. Robot đặt trên lưới 5x9 giữ lõi năng lượng trước đàn slime / bọ máy; 5 màn, lưu màn đã mở. Dùng `gach.game` (sprite sheet, animation, `on_overlap`, `pick`, `move_to`, `life`) và `ui.image` cho HUD. Đồ họa nguyên bản sinh bằng `tools/make_art.py` (thư mục `tools/` không đóng vào gói).
- [`appstore/apps/spritebench`](../appstore/apps/spritebench) (SDK v8): đo engine – sprite nảy trong scene, tự tăng 100 -> 1000, ghi số đo vào log (`gach log filter bench`).
- [`appstore/apps/calculator`](../appstore/apps/calculator) (SDK v3): máy tính kiểu điện thoại / máy tính bảng. Dùng `screen_size()` để chọn bố cục (màn rộng có thêm phím khoa học và lịch sử), lưu lịch sử bằng `gach.storage` dạng bộ đệm vòng, và vẽ ký hiệu `÷` bằng `box`.

## 6. Tương thích

| SDK | Thêm mới |
| :--- | :--- |
| 1 | `gach.ui` cơ bản, `timer`, `sys`, `storage`, `app` |
| 2 | Bố cục & kiểu dáng: `box`, `set_size`, `set_grow`, `set_bg`, `set_radius`, `set_align`, `set_pad`, `set_gap`, `center`, `SYMBOL` |
| 3 | Co giãn theo màn hình: app `sdk=3` dùng dp và font co giãn; `screen_size`, `on_swipe` (vuốt) |
| 4 | `sys.stats()` (CPU, bộ nhớ, lưu trữ, nhiệt độ, Wi-Fi); widget `bar`, `arc`, `chart` + `chart_series`/`chart_push`, `set_value`, `set_accent` |
| 5 | `net.get` (HTTP/HTTPS, quyền `network`), `json.decode`, `ui.set_pos` |
| 6 | `ui.on`/`off` (đa sự kiện), nút `variant`/`size`/`icon`/`shape`, `textfield` + bàn phím hệ thống, `switch`, `checkbox`, `segmented`, `dropdown`, `spinner`, `get_value`/`get_text`, `set_enabled`/`set_visible`, `alert`, `toast`, `style`, `animate`, thêm `SYMBOL`; giới hạn 256 widget |
| 7 | `gach.log.e/w/i/d/v` (log theo mức, tag = id app); `print` đi qua cùng bộ log |
| 8 | Ảnh PNG trong gói (`ui.image`, `set_image`, `image_info`), `ui.canvas` + `ui.draw`, engine 2D `gach.game`; giới hạn 1024 widget / 1024 sự kiện / 32 timer (áp dụng cho mọi app) |

- Runtime từ chối gói có `sdk` lớn hơn `gach.sdk_version` của máy.
- API đã phát hành **không bao giờ bị xóa hay đổi nghĩa**; SDK mới chỉ thêm API. App viết cho `sdk=1` chạy được trên mọi bản gach-os về sau.
