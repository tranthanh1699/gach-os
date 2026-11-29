/**
 * @file    launcher_app.hpp
 * @brief   [Private] Màn hình chính: lưới icon chia trang, vuốt ngang để chuyển trang.
 *
 * Tiết kiệm RAM LVGL (launcher luôn nằm đáy back-stack):
 *  - Đứng yên chỉ giữ icon trang đang xem; khi vuốt mới dựng thêm trang đích (đỉnh = 2 trang).
 *  - Khi bị app khác che: giải phóng toàn bộ icon, dựng lại khi quay về.
 *  - Style dùng chung cho mọi icon (mỗi icon chỉ giữ riêng màu nền).
 * Lưới co giãn: số cột/hàng mỗi trang tính từ diện tích màn hình (màn nhỏ 4x2, máy tính bảng nhiều hơn).
 */
#ifndef APPS_LAUNCHER_APP_HPP
#define APPS_LAUNCHER_APP_HPP

#include <cstddef>
#include <cstdint>

#include "framework/app.hpp"
#include "framework/config.hpp"

namespace apps {

/** @brief Home screen dạng nhiều trang (kiểu điện thoại). */
class LauncherApp final : public fw::App {
public:
    static constexpr size_t MIN_TILES_PER_PAGE = 8U; /**< Sàn số icon/trang (4x2) -> chặn trên số trang. */
    static constexpr size_t MAX_PAGES = (fw::config::MAX_APPS + MIN_TILES_PER_PAGE - 1U) / MIN_TILES_PER_PAGE;
    static constexpr size_t MAX_GRID_COLUMNS = 8U; /**< Màn rất rộng: giữ khoảng thở giữa icon thay vì nhồi cột. */
    static constexpr size_t MAX_GRID_ROWS = 4U;
    static constexpr size_t DOCK_MAX = 6U; /**< App ghim ở dock (đáy home, mọi trang). */

    LauncherApp();
    void on_create(lv_obj_t* p_root) override;
    void on_resume() override;
    void on_pause() override;
    bool on_back() override;

private:
    void build_pages();
    size_t compute_tiles_per_page(); /**< Đặt m_columns / m_rows theo vùng hiển thị. */
    void show_page(size_t page);
    void populate(size_t page);
    void update_indicator();
    void refresh_if_changed();
    void create_tile(lv_obj_t* p_parent, fw::App& target, size_t slot);
    // ---- Dock: app hay dùng ghim ở đáy mọi trang (không lặp lại trên lưới) ----
    void load_dock();
    void save_dock();
    void build_dock();
    void add_pin_badge(lv_obj_t* p_tile, fw::App& target, bool is_pinned);
    void set_pinned(fw::App& target, bool is_pinned);
    static void on_pin_clicked(lv_event_t* p_event);
    static void on_dock_event(lv_event_t* p_event);
    static void rebuild_all(void* p_arg);
    static void rebuild_dock(void* p_arg);

    // ---- Chế độ sửa (giữ lâu icon): rung, xóa (×), kéo thả sắp xếp ----
    void enter_edit();
    void exit_edit();
    void decorate(lv_obj_t* p_tile, fw::App& target);
    void apply_saved_order();
    void save_order();
    void begin_drag(lv_obj_t* p_tile);
    void finish_drag();
    void ask_delete(fw::App& target);
    void close_dialog();

    static void on_tile_event(lv_event_t* p_event);
    static void on_badge_clicked(lv_event_t* p_event);
    static void on_done_clicked(lv_event_t* p_event);
    static void on_page_clicked(lv_event_t* p_event);
    static void on_delete_confirm(lv_event_t* p_event);
    static void on_dialog_cancel(lv_event_t* p_event);
    static void rebuild_active(void* p_arg);
    static void on_tile_clicked(lv_event_t* p_event);
    static void on_page_changed(lv_event_t* p_event);
    static void on_scroll_begin(lv_event_t* p_event);
    static void on_timer(lv_timer_t* p_timer);
    static void release_all(void* p_arg);

    lv_obj_t* m_p_tileview;
    lv_obj_t* m_p_indicator;
    lv_obj_t* m_p_dock;
    fw::App* m_dock[DOCK_MAX];
    size_t m_dock_count;
    lv_obj_t* m_pages[MAX_PAGES];
    fw::App* m_visible[fw::config::MAX_APPS];
    size_t m_visible_count;
    size_t m_tiles_per_page;
    size_t m_columns; /**< Cột của lưới icon (mọi trang cùng lưới: icon thẳng hàng giữa các hàng). */
    size_t m_rows;
    int32_t m_col_dsc[MAX_GRID_COLUMNS + 1U]; /**< Mô tả lưới LVGL (giữ con trỏ: phải sống cùng launcher). */
    int32_t m_row_dsc[MAX_GRID_ROWS + 1U];
    size_t m_page_count;
    size_t m_active_page;
    lv_timer_t* m_p_timer;
    uint32_t m_built_generation;
    bool m_is_paused;
    bool m_is_editing;
    lv_obj_t* m_p_done;         /**< Nút "Done" (chỉ hiện khi đang sửa). */
    lv_obj_t* m_p_drag;         /**< Icon đang kéo (NULL = không kéo). */
    lv_obj_t* m_p_dialog;
    lv_point_t m_press_point;   /**< Điểm nhấn (màn hình) của icon đang giữ. */
    lv_point_t m_drag_offset;   /**< Ngón tay so với góc icon khi bắt đầu kéo. */
    size_t m_drag_from;         /**< Vị trí (trong m_visible) của icon đang kéo. */
    fw::App* m_p_delete;        /**< App chờ xác nhận xóa. */
};

} // namespace apps

#endif /* APPS_LAUNCHER_APP_HPP */
