/**
 * @file    shell.cpp
 * @brief   Hiện thực System UI kiểu Android: status bar + bảng truy cập nhanh + nav bar.
 */
#include "shell.hpp"

#include "framework/config.hpp"
#include "framework/theme.hpp"

namespace fw {

namespace {

// Kích thước theo dp (theme::px đổi sang pixel thật).
constexpr int32_t BAR_PAD_HOR = 10;
constexpr uint32_t NAV_PRESSED_COLOR = 0x1F2937U; /**< Nền nửa thanh nav đang bị nhấn. */
constexpr int32_t NAV_PRESSED_RADIUS = 12;

// ---- Vạch sóng Wi-Fi (kiểu Android) ----
constexpr int32_t WIFI_BAR_WIDTH = 3;
constexpr int32_t WIFI_BAR_GAP = 2;
constexpr int32_t WIFI_BAR_HEIGHTS[Shell::WIFI_BARS] = {4, 7, 10, 13};
constexpr int8_t WIFI_RSSI_LEVELS[Shell::WIFI_BARS - 1U] = {-78, -67, -55}; /**< Ngưỡng dBm cho 2 / 3 / 4 vạch. */
constexpr int8_t RSSI_UNKNOWN = -60;              /**< Chưa đọc được RSSI: hiện 3 vạch. */
constexpr uint32_t RSSI_REFRESH_TICKS = 5U;       /**< Hỏi RSSI mỗi 5 lượt refresh (~5 s). */
constexpr uint32_t COLOR_BAR_OFF = 0x30363DU;

// ---- Bảng truy cập nhanh ----
constexpr int32_t PANEL_MAX_WIDTH = 560;          /**< dp */
constexpr int32_t PANEL_PAD = 16;                 /**< dp */
constexpr int32_t PANEL_GAP = 14;                 /**< dp */
constexpr int32_t PANEL_RADIUS = 20;              /**< dp */
constexpr uint32_t PANEL_BG = 0x161B22U;
constexpr int32_t TILE_HEIGHT = 64;               /**< dp */
constexpr int32_t TILE_RADIUS = 16;               /**< dp */
constexpr int32_t TILE_PAD = 12;                  /**< dp */
constexpr int32_t TILE_GAP = 10;                  /**< dp */
constexpr uint32_t TILE_BG = 0x21262DU;
constexpr uint32_t TILE_ACTIVE_BG = 0x1F6FEBU;    /**< Ô Wi-Fi khi đã kết nối. */
constexpr int32_t HANDLE_WIDTH = 40;              /**< dp – vạch gợi ý vuốt lên để đóng. */
constexpr int32_t HANDLE_HEIGHT = 4;              /**< dp */
constexpr uint32_t HANDLE_COLOR = 0x484F58U;
constexpr int32_t BRIGHTNESS_MIN = 5;             /**< % – không cho tắt hẳn màn hình từ thanh trượt. */
constexpr int32_t BRIGHTNESS_MAX = 100;

const char* const WEEKDAYS[] = {"Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday"};
const char* const MONTHS[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
constexpr size_t WEEKDAY_COUNT = sizeof(WEEKDAYS) / sizeof(WEEKDAYS[0]);
constexpr size_t MONTH_COUNT = sizeof(MONTHS) / sizeof(MONTHS[0]);

lv_obj_t* create_bar(lv_obj_t* p_parent, int32_t height)
{
    lv_obj_t* const p_bar = lv_obj_create(p_parent);
    lv_obj_remove_style_all(p_bar);
    lv_obj_set_size(p_bar, LV_PCT(100), height);
    lv_obj_set_style_bg_color(p_bar, lv_color_hex(theme::COLOR_BAR_BG), 0);
    lv_obj_set_style_bg_opa(p_bar, LV_OPA_COVER, 0);
    lv_obj_set_style_pad_hor(p_bar, theme::px(BAR_PAD_HOR), 0);
    lv_obj_set_flex_flow(p_bar, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(p_bar, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_scrollable(p_bar, false);
    return p_bar;
}

lv_obj_t* plain_box(lv_obj_t* p_parent)
{
    lv_obj_t* const p_box = lv_obj_create(p_parent);
    lv_obj_remove_style_all(p_box);
    lv_obj_set_scrollable(p_box, false);
    lv_obj_set_clickable(p_box, false); // Chạm rơi xuống cha (ô / bảng) – nơi nào cần nhận chạm tự bật lại.
    return p_box;
}

lv_obj_t* text(lv_obj_t* p_parent, const lv_font_t* p_font, uint32_t color)
{
    lv_obj_t* const p_label = lv_label_create(p_parent);
    lv_obj_set_style_text_font(p_label, p_font, 0);
    lv_obj_set_style_text_color(p_label, lv_color_hex(color), 0);
    lv_label_set_text(p_label, "");
    return p_label;
}

/** @return Số vạch sóng (1..WIFI_BARS) theo RSSI. */
size_t bars_for(int8_t rssi)
{
    size_t bars = 1U;
    for (const int8_t level : WIFI_RSSI_LEVELS) {
        bars += (rssi >= level) ? 1U : 0U;
    }
    return bars;
}

} // namespace

Shell::Shell()
    : m_p_apps(nullptr), m_p_services(nullptr), m_p_status(nullptr), m_p_clock(nullptr), m_p_wifi(nullptr),
      m_wifi_bars{}, m_p_content(nullptr), m_p_backdrop(nullptr), m_p_panel_clock(nullptr), m_p_panel_date(nullptr),
      m_p_wifi_tile(nullptr), m_p_wifi_subtitle(nullptr), m_rssi(RSSI_UNKNOWN), m_rssi_tick(0U)
{
}

void Shell::create(AppManager& apps, Services& services)
{
    m_p_apps = &apps;
    m_p_services = &services;

    lv_obj_t* const p_screen = lv_screen_active();
    lv_obj_set_style_bg_color(p_screen, lv_color_hex(theme::COLOR_SCREEN_BG), 0);
    lv_obj_set_style_pad_all(p_screen, 0, 0);
    lv_obj_set_style_pad_gap(p_screen, 0, 0);
    lv_obj_set_flex_flow(p_screen, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_scrollable(p_screen, false);

    // Status bar kiểu Android: giờ (trái) | vạch sóng Wi-Fi (phải). Chạm / vuốt xuống: bảng truy cập nhanh.
    m_p_status = create_bar(p_screen, theme::px(config::STATUS_BAR_HEIGHT));
    lv_obj_set_clickable(m_p_status, true);
    lv_obj_set_gesture_bubble(m_p_status, false); // Tự nhận cử chỉ vuốt xuống (không đẩy lên màn hình).
    lv_obj_add_event_cb(m_p_status, &Shell::on_status_bar_event, LV_EVENT_ALL, this);
    m_p_clock = text(m_p_status, theme::font_small(), theme::COLOR_TEXT);
    create_wifi_bars(m_p_status);

    // Content area: chiếm toàn bộ phần còn lại.
    m_p_content = lv_obj_create(p_screen);
    lv_obj_remove_style_all(m_p_content);
    lv_obj_set_width(m_p_content, LV_PCT(100));
    lv_obj_set_flex_grow(m_p_content, 1);
    lv_obj_set_scrollable(m_p_content, false);

    // Nav bar: Back / Home (kiểu Android, tương đương soft-key của S60).
    // Mỗi nút phủ NỬA thanh và TOÀN BỘ chiều cao: cảm ứng báo tọa độ sát mép dưới chỉ tới y = H - 5, nút
    // nhỏ đặt giữa thanh làm phần lớn cú chạm ở mép (tư thế bấm tự nhiên) rơi ra ngoài nút.
    lv_obj_t* const p_nav = create_bar(p_screen, theme::px(config::NAV_BAR_HEIGHT));
    lv_obj_set_style_pad_all(p_nav, 0, 0);
    lv_obj_set_flex_align(p_nav, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    (void)create_nav_button(p_nav, LV_SYMBOL_LEFT, &Shell::on_back_clicked);
    (void)create_nav_button(p_nav, LV_SYMBOL_HOME, &Shell::on_home_clicked);

    (void)lv_timer_create(&Shell::on_status_timer, config::STATUS_REFRESH_MS, this);
    refresh_status();
}

void Shell::on_foreground_changed(const App& app)
{
    (void)app;
    close_panel(); // Mở app (kể cả từ bảng truy cập nhanh): bảng không che app mới.
}

void Shell::create_wifi_bars(lv_obj_t* p_parent)
{
    m_p_wifi = plain_box(p_parent);
    lv_obj_set_size(m_p_wifi, LV_SIZE_CONTENT, theme::px(WIFI_BAR_HEIGHTS[WIFI_BARS - 1U]));
    lv_obj_set_flex_flow(m_p_wifi, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(m_p_wifi, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_END);
    lv_obj_set_style_pad_column(m_p_wifi, theme::px(WIFI_BAR_GAP), 0);
    lv_obj_set_clickable(m_p_wifi, false);
    for (size_t index = 0U; index < WIFI_BARS; ++index) {
        lv_obj_t* const p_bar = plain_box(m_p_wifi);
        lv_obj_set_size(p_bar, theme::px(WIFI_BAR_WIDTH), theme::px(WIFI_BAR_HEIGHTS[index]));
        lv_obj_set_style_radius(p_bar, theme::px(1), 0);
        lv_obj_set_style_bg_opa(p_bar, LV_OPA_COVER, 0);
        lv_obj_set_clickable(p_bar, false);
        m_wifi_bars[index] = p_bar;
    }
}

lv_obj_t* Shell::create_nav_button(lv_obj_t* p_parent, const char* p_symbol, lv_event_cb_t cb)
{
    lv_obj_t* const p_btn = lv_button_create(p_parent);
    lv_obj_remove_style_all(p_btn);
    lv_obj_set_height(p_btn, LV_PCT(100));
    lv_obj_set_flex_grow(p_btn, 1); // Hai nút chia đôi chiều ngang thanh nav.
    lv_obj_set_style_radius(p_btn, theme::px(NAV_PRESSED_RADIUS), 0);
    lv_obj_set_style_bg_color(p_btn, lv_color_hex(NAV_PRESSED_COLOR), LV_STATE_PRESSED);
    lv_obj_set_style_bg_opa(p_btn, LV_OPA_COVER, LV_STATE_PRESSED);
    lv_obj_add_event_cb(p_btn, cb, LV_EVENT_CLICKED, this);

    lv_obj_t* const p_label = lv_label_create(p_btn);
    lv_label_set_text(p_label, p_symbol);
    lv_obj_set_style_text_color(p_label, lv_color_hex(theme::COLOR_TEXT), 0);
    lv_obj_set_style_text_font(p_label, theme::font_medium(), 0);
    lv_obj_center(p_label);
    return p_btn;
}

void Shell::on_back_clicked(lv_event_t* p_event)
{
    auto* const p_self = static_cast<Shell*>(lv_event_get_user_data(p_event));
    if (p_self->m_p_backdrop != nullptr) {
        p_self->close_panel(); // Back đóng bảng truy cập nhanh trước (như Android).
        return;
    }
    p_self->m_p_apps->back();
}

void Shell::on_home_clicked(lv_event_t* p_event)
{
    auto* const p_self = static_cast<Shell*>(lv_event_get_user_data(p_event));
    p_self->close_panel();
    p_self->m_p_apps->home();
}

void Shell::on_status_timer(lv_timer_t* p_timer)
{
    static_cast<Shell*>(lv_timer_get_user_data(p_timer))->refresh_status();
}

void Shell::refresh_status()
{
    DateTime now{};
    if (m_p_services->time().now(now)) {
        lv_label_set_text_fmt(m_p_clock, "%02u:%02u", static_cast<unsigned>(now.hour), static_cast<unsigned>(now.minute));
    } else {
        lv_label_set_text(m_p_clock, "--:--"); // Chưa đồng bộ NTP: không hiển thị giờ sai.
    }
    refresh_wifi_bars();
    if (m_p_backdrop != nullptr) {
        refresh_panel();
    }
}

void Shell::refresh_wifi_bars()
{
    const WifiService& wifi = m_p_services->wifi();
    const WifiStatus status = wifi.status();
    const bool show = (status == WifiStatus::CONNECTED) || (status == WifiStatus::CONNECTING);
    lv_obj_set_hidden(m_p_wifi, !show);
    if (!show) {
        m_rssi_tick = 0U;
        return;
    }
    if ((status == WifiStatus::CONNECTED) && ((m_rssi_tick++ % RSSI_REFRESH_TICKS) == 0U)) {
        int8_t rssi = RSSI_UNKNOWN;
        m_rssi = wifi.link_rssi(rssi) ? rssi : m_rssi;
    }
    // Đang kết nối: mọi vạch mờ; đã kết nối: số vạch sáng theo cường độ sóng.
    const size_t lit = (status == WifiStatus::CONNECTED) ? bars_for(m_rssi) : 0U;
    for (size_t index = 0U; index < WIFI_BARS; ++index) {
        const uint32_t color = (index < lit) ? theme::COLOR_TEXT : COLOR_BAR_OFF;
        lv_obj_set_style_bg_color(m_wifi_bars[index], lv_color_hex(color), 0);
    }
}

// ============================================================================
// Bảng truy cập nhanh
// ============================================================================
void Shell::on_status_bar_event(lv_event_t* p_event)
{
    auto* const p_self = static_cast<Shell*>(lv_event_get_user_data(p_event));
    const lv_event_code_t code = lv_event_get_code(p_event);
    const bool is_swipe_down = (code == LV_EVENT_GESTURE) && (lv_indev_get_gesture_dir(lv_indev_active()) == LV_DIR_BOTTOM);
    if ((code == LV_EVENT_CLICKED) || is_swipe_down) {
        p_self->open_panel();
    }
}

void Shell::on_backdrop_event(lv_event_t* p_event)
{
    auto* const p_self = static_cast<Shell*>(lv_event_get_user_data(p_event));
    const lv_event_code_t code = lv_event_get_code(p_event);
    const bool is_outside = (code == LV_EVENT_CLICKED) &&
                            (lv_event_get_target_obj(p_event) == p_self->m_p_backdrop); // Chạm vùng tối.
    const bool is_swipe_up = (code == LV_EVENT_GESTURE) && (lv_indev_get_gesture_dir(lv_indev_active()) == LV_DIR_TOP);
    if (is_outside || is_swipe_up) {
        p_self->close_panel();
    }
}

void Shell::open_panel()
{
    if (m_p_backdrop != nullptr) {
        return;
    }
    // Nền tối phủ toàn màn hình (top layer: trên mọi app), bảng ngay dưới status bar.
    m_p_backdrop = plain_box(lv_layer_top());
    lv_obj_set_size(m_p_backdrop, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_color(m_p_backdrop, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(m_p_backdrop, LV_OPA_50, 0);
    lv_obj_set_clickable(m_p_backdrop, true);
    lv_obj_set_gesture_bubble(m_p_backdrop, false); // Mặc định LVGL đẩy cử chỉ lên cha: ở đây backdrop tự xử lý.
    lv_obj_add_event_cb(m_p_backdrop, &Shell::on_backdrop_event, LV_EVENT_ALL, this);

    lv_obj_t* const p_panel = plain_box(m_p_backdrop);
    lv_obj_set_size(p_panel, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_style_max_width(p_panel, theme::px(PANEL_MAX_WIDTH), 0);
    lv_obj_align(p_panel, LV_ALIGN_TOP_MID, 0, theme::px(config::STATUS_BAR_HEIGHT));
    lv_obj_set_style_bg_color(p_panel, lv_color_hex(PANEL_BG), 0);
    lv_obj_set_style_bg_opa(p_panel, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(p_panel, theme::px(PANEL_RADIUS), 0);
    lv_obj_set_style_pad_all(p_panel, theme::px(PANEL_PAD), 0);
    lv_obj_set_style_pad_row(p_panel, theme::px(PANEL_GAP), 0);
    lv_obj_set_flex_flow(p_panel, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(p_panel, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_clickable(p_panel, true); // Chạm trong bảng không bị coi là chạm vùng tối.
    lv_obj_set_gesture_bubble(p_panel, true); // Vuốt lên trong bảng -> backdrop đóng bảng.

    // Giờ lớn + ngày.
    lv_obj_t* const p_head = plain_box(p_panel);
    lv_obj_set_size(p_head, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(p_head, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(p_head, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_END);
    lv_obj_set_event_bubble(p_head, true);
    m_p_panel_clock = text(p_head, theme::font_large(), theme::COLOR_TEXT);
    m_p_panel_date = text(p_head, theme::font_small(), theme::COLOR_TEXT_MUTED);

    // Ô truy cập nhanh.
    lv_obj_t* const p_tiles = plain_box(p_panel);
    lv_obj_set_size(p_tiles, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(p_tiles, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(p_tiles, theme::px(TILE_GAP), 0);
    m_p_wifi_tile = create_tile(p_tiles, LV_SYMBOL_WIFI, "Wi-Fi", "wifi", &m_p_wifi_subtitle);
    lv_obj_t* p_unused = nullptr;
    (void)create_tile(p_tiles, LV_SYMBOL_SETTINGS, "Settings", "settings", &p_unused);
    lv_label_set_text(p_unused, "System");
    (void)create_tile(p_tiles, LV_SYMBOL_DOWNLOAD, "Store", "store", &p_unused);
    lv_label_set_text(p_unused, "Apps");

    // Độ sáng.
    if (m_p_services->has_backlight()) {
        lv_obj_t* const p_row = plain_box(p_panel);
        lv_obj_set_size(p_row, LV_PCT(100), LV_SIZE_CONTENT);
        lv_obj_set_flex_flow(p_row, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(p_row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_column(p_row, theme::px(TILE_GAP), 0);
        lv_obj_t* const p_icon = text(p_row, theme::font_medium(), theme::COLOR_TEXT_MUTED);
        lv_label_set_text_static(p_icon, LV_SYMBOL_EYE_OPEN);
        lv_obj_t* const p_slider = lv_slider_create(p_row);
        lv_obj_set_flex_grow(p_slider, 1);
        lv_slider_set_range(p_slider, BRIGHTNESS_MIN, BRIGHTNESS_MAX);
        lv_slider_set_value(p_slider, m_p_services->brightness(), LV_ANIM_OFF);
        lv_obj_add_event_cb(p_slider, &Shell::on_brightness_changed, LV_EVENT_VALUE_CHANGED, this);
    }

    lv_obj_t* const p_handle = plain_box(p_panel);
    lv_obj_set_size(p_handle, theme::px(HANDLE_WIDTH), theme::px(HANDLE_HEIGHT));
    lv_obj_set_style_radius(p_handle, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(p_handle, lv_color_hex(HANDLE_COLOR), 0);
    lv_obj_set_style_bg_opa(p_handle, LV_OPA_COVER, 0);

    refresh_panel();
}

lv_obj_t* Shell::create_tile(lv_obj_t* p_parent, const char* p_symbol, const char* p_title, const char* p_app_id,
                             lv_obj_t** pp_subtitle)
{
    lv_obj_t* const p_tile = plain_box(p_parent);
    lv_obj_set_height(p_tile, theme::px(TILE_HEIGHT));
    lv_obj_set_flex_grow(p_tile, 1);
    lv_obj_set_style_radius(p_tile, theme::px(TILE_RADIUS), 0);
    lv_obj_set_style_bg_color(p_tile, lv_color_hex(TILE_BG), 0);
    lv_obj_set_style_bg_opa(p_tile, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_opa(p_tile, LV_OPA_70, LV_STATE_PRESSED);
    lv_obj_set_style_pad_all(p_tile, theme::px(TILE_PAD), 0);
    lv_obj_set_style_pad_column(p_tile, theme::px(TILE_PAD), 0);
    lv_obj_set_flex_flow(p_tile, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(p_tile, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_clickable(p_tile, true);
    lv_obj_set_user_data(p_tile, const_cast<char*>(p_app_id)); // Chuỗi hằng: sống suốt chương trình.
    lv_obj_add_event_cb(p_tile, &Shell::on_tile_clicked, LV_EVENT_CLICKED, this);

    lv_obj_t* const p_icon = text(p_tile, theme::font_medium(), theme::COLOR_TEXT);
    lv_label_set_text_static(p_icon, p_symbol);
    lv_obj_t* const p_texts = plain_box(p_tile);
    lv_obj_set_size(p_texts, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_flex_grow(p_texts, 1);
    lv_obj_set_flex_flow(p_texts, LV_FLEX_FLOW_COLUMN);
    lv_obj_t* const p_title_label = text(p_texts, theme::font_small(), theme::COLOR_TEXT);
    lv_label_set_text_static(p_title_label, p_title);
    *pp_subtitle = text(p_texts, theme::font_small(), theme::COLOR_TEXT_MUTED);
    lv_label_set_long_mode(*pp_subtitle, LV_LABEL_LONG_DOT);
    lv_obj_set_width(*pp_subtitle, LV_PCT(100));
    return p_tile;
}

void Shell::refresh_panel()
{
    DateTime now{};
    if (m_p_services->time().now(now)) {
        lv_label_set_text_fmt(m_p_panel_clock, "%02u:%02u", static_cast<unsigned>(now.hour),
                              static_cast<unsigned>(now.minute));
        const char* const p_weekday = (now.weekday < WEEKDAY_COUNT) ? WEEKDAYS[now.weekday] : "";
        const char* const p_month = ((now.month >= 1U) && (now.month <= MONTH_COUNT)) ? MONTHS[now.month - 1U] : "";
        lv_label_set_text_fmt(m_p_panel_date, "%s, %u %s", p_weekday, static_cast<unsigned>(now.day), p_month);
    } else {
        lv_label_set_text(m_p_panel_clock, "--:--");
        lv_label_set_text(m_p_panel_date, "Time not synced");
    }
    const WifiService& wifi = m_p_services->wifi();
    const WifiStatus status = wifi.status();
    const bool is_connected = (status == WifiStatus::CONNECTED);
    lv_obj_set_style_bg_color(m_p_wifi_tile, lv_color_hex(is_connected ? TILE_ACTIVE_BG : TILE_BG), 0);
    if (is_connected || (status == WifiStatus::CONNECTING)) {
        lv_label_set_text_fmt(m_p_wifi_subtitle, "%s%s", wifi.current_ssid(), is_connected ? "" : "...");
    } else {
        lv_label_set_text(m_p_wifi_subtitle, (status == WifiStatus::UNAVAILABLE) ? "Unavailable" : "Not connected");
    }
}

void Shell::close_panel()
{
    if (m_p_backdrop == nullptr) {
        return;
    }
    lv_obj_delete_async(m_p_backdrop); // Có thể đang ở trong sự kiện của chính bảng.
    m_p_backdrop = nullptr;
    m_p_panel_clock = nullptr;
    m_p_panel_date = nullptr;
    m_p_wifi_tile = nullptr;
    m_p_wifi_subtitle = nullptr;
}

void Shell::on_tile_clicked(lv_event_t* p_event)
{
    auto* const p_self = static_cast<Shell*>(lv_event_get_user_data(p_event));
    const auto* const p_app_id = static_cast<const char*>(lv_obj_get_user_data(lv_event_get_current_target_obj(p_event)));
    p_self->close_panel();
    if (p_app_id != nullptr) {
        (void)p_self->m_p_apps->launch(p_app_id);
    }
}

void Shell::on_brightness_changed(lv_event_t* p_event)
{
    auto* const p_self = static_cast<Shell*>(lv_event_get_user_data(p_event));
    const int32_t value = lv_slider_get_value(lv_event_get_target_obj(p_event));
    (void)p_self->m_p_services->set_brightness(static_cast<uint8_t>(value));
}

} // namespace fw
