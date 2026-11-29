/**
 * @file    shell.hpp
 * @brief   [Private] System UI kiểu Android: status bar (giờ trái, Wi-Fi phải; chạm / vuốt xuống mở bảng truy cập
 *          nhanh) + content area + nav bar Back/Home.
 */
#ifndef FRAMEWORK_SHELL_HPP
#define FRAMEWORK_SHELL_HPP

#include <cstddef>
#include <cstdint>

#include "common/non_copyable.hpp"
#include "framework/app_manager.hpp"
#include "framework/services.hpp"
#include "lvgl.h"

namespace fw {

/** @brief System UI. Chỉ dùng trong UI task. */
class Shell final : public IAppListener, private common::NonCopyable {
public:
    static constexpr size_t WIFI_BARS = 4U; /**< Số vạch sóng Wi-Fi. */

    Shell();

    /**
     * @brief Dựng status bar, content area, nav bar trên màn hình hiện tại.
     * @param[in] apps     App manager (Back/Home, mở app từ bảng truy cập nhanh).
     * @param[in] services Dịch vụ hệ thống (giờ, Wi-Fi, độ sáng).
     */
    void create(AppManager& apps, Services& services);

    /** @return Container vùng nội dung dành cho app. */
    lv_obj_t* content() const { return m_p_content; }

    void on_foreground_changed(const App& app) override;

private:
    static void on_back_clicked(lv_event_t* p_event);
    static void on_home_clicked(lv_event_t* p_event);
    static void on_status_timer(lv_timer_t* p_timer);
    static void on_status_bar_event(lv_event_t* p_event);
    static void on_backdrop_event(lv_event_t* p_event);
    static void on_tile_clicked(lv_event_t* p_event);
    static void on_brightness_changed(lv_event_t* p_event);

    lv_obj_t* create_nav_button(lv_obj_t* p_parent, const char* p_symbol, lv_event_cb_t cb);
    void create_wifi_bars(lv_obj_t* p_parent);
    void refresh_status();
    void refresh_wifi_bars();
    void open_panel();
    void close_panel();
    void refresh_panel();
    lv_obj_t* create_tile(lv_obj_t* p_parent, const char* p_symbol, const char* p_title, const char* p_app_id,
                          lv_obj_t** pp_subtitle);

    AppManager* m_p_apps;
    Services* m_p_services;
    lv_obj_t* m_p_status;
    lv_obj_t* m_p_clock;
    lv_obj_t* m_p_wifi;                   /**< Nhóm vạch sóng. */
    lv_obj_t* m_wifi_bars[WIFI_BARS];
    lv_obj_t* m_p_content;
    // ---- Bảng truy cập nhanh (top layer, dựng khi mở, xóa khi đóng) ----
    lv_obj_t* m_p_backdrop;
    lv_obj_t* m_p_panel_clock;
    lv_obj_t* m_p_panel_date;
    lv_obj_t* m_p_wifi_tile;
    lv_obj_t* m_p_wifi_subtitle;
    int8_t m_rssi;                        /**< Cường độ sóng gần nhất (dBm). */
    uint32_t m_rssi_tick;                 /**< Đếm lượt refresh: hỏi RSSI thưa (RPC tới chip Wi-Fi phụ). */
};

} // namespace fw

#endif /* FRAMEWORK_SHELL_HPP */
