#pragma once
#include "dpf/core.hpp"
#include "dpf/ble_model.hpp"
#include "dpf/preferences.hpp"
#include "dpf/battery.hpp"
#include "dpf/audio.hpp"
#include "lvgl.h"
#include <array>
#include <optional>

namespace dpf {
enum class Screen : uint8_t { Dashboard, Regeneration, History, Details };
enum class DashboardLink : uint8_t { Hidden, BluetoothUnavailable, NoAdapter, Paused, Connecting, AdapterReady };

struct UiActions {
    void (*settings_changed)(const Settings&, void*) = nullptr;
    void (*scenario_changed)(Scenario, void*) = nullptr;
    void* context = nullptr;
    void (*ble_scan)(void*) = nullptr;
    void (*ble_inspect)(const BleDevice&, void*) = nullptr;
    void (*ble_disconnect)(void*) = nullptr;
    void (*preferences_changed)(const Preferences&, void*) = nullptr;
    void (*sound_test)(SoundCue, void*) = nullptr;
    void (*bench_test)(void*) = nullptr;
    void (*restart)(void*) = nullptr;
    void (*ecu_test)(void*) = nullptr;
    void (*live_test)(void*) = nullptr;
    void (*power_off)(void*) = nullptr;
    void (*regen_reference)(bool active, void*) = nullptr;
};

// All methods and callbacks must run under the board's LVGL lock.
class Ui {
public:
    Ui() = default;
    ~Ui();
    Ui(const Ui&) = delete;
    Ui& operator=(const Ui&) = delete;
    void create(lv_obj_t* parent, UiActions actions);
    void update(const Snapshot&, uint64_t now_ms, const char* storage_error = nullptr);
    void update_ble(const BleSnapshot&);
    void update_dashboard_link(DashboardLink);
    void update_preferences(const Preferences&);
    void update_audio(bool busy, const char* message);
    void update_bench(bool passed, const char* summary);
    void update_ecu(bool busy, bool complete, const char* summary);
    void update_live(const char* summary);
    void update_battery(const BatterySnapshot&);
    void update_power(const char* summary);
    void update_regen_raw(const char* summary);
    void show(Screen screen);
    void next_screen();
    void previous_screen();
    void toggle_settings_panel();
    Screen screen() const { return selected_; }
    lv_obj_t* root() const { return root_; }

private:
    UiActions actions_;
    lv_obj_t* root_ = nullptr;
    std::array<lv_obj_t*, 4> pages_{};
    struct Tile {
        Ui* owner = nullptr;
        size_t index = 0;
        Screen screen = Screen::Dashboard;
        lv_obj_t* object = nullptr;
        lv_obj_t* title = nullptr;
        lv_obj_t* value = nullptr;
        lv_obj_t* extrema = nullptr;
    };
    std::array<Tile, 6> tiles_{}, details_tiles_{};
    DashboardLink dashboard_link_ = DashboardLink::Hidden;
    lv_obj_t* dashboard_status_ = nullptr;
    lv_obj_t* dashboard_status_label_ = nullptr;
    lv_obj_t* chooser_ = nullptr;
    lv_obj_t* chooser_options_ = nullptr;
    size_t selected_tile_ = 0;
    Preferences preferences_;
    bool preferences_pending_ = false;
    lv_color_filter_dsc_t light_palette_{};
    DisplayTheme applied_theme_ = DisplayTheme::Dark;
    Snapshot snapshot_;
    uint64_t now_ms_ = 0;
    lv_obj_t* regen_icon_ = nullptr;
    uint32_t regen_icon_color_ = 0;
    uint8_t regen_icon_progress_ = 0;
    std::optional<uint64_t> regen_complete_at_ms_;
    lv_obj_t* regen_status_ = nullptr;
    lv_obj_t* regen_load_ = nullptr;
    lv_obj_t* duration_ = nullptr;
    lv_obj_t* regen_temperature_ = nullptr;
    lv_obj_t* soot_delta_ = nullptr;
    lv_obj_t* observation_ = nullptr;
    lv_obj_t* average_ = nullptr;
    lv_obj_t* record_count_ = nullptr;
    lv_obj_t* empty_ = nullptr;
    lv_obj_t* history_list_ = nullptr;
    lv_obj_t* history_extent_ = nullptr;
    static constexpr size_t visible_history_rows = 5;
    std::array<lv_obj_t*, visible_history_rows> rows_{};
    std::array<lv_obj_t*, visible_history_rows> row_titles_{};
    std::array<lv_obj_t*, visible_history_rows> row_values_{};
    std::array<lv_obj_t*, visible_history_rows> row_odometer_{};
    size_t first_history_index_ = kHistoryCapacity;
    bool history_dirty_ = true;
    lv_obj_t* settings_panel_ = nullptr;
    lv_obj_t* settings_status_ = nullptr;
    std::array<lv_obj_t*, 4> settings_tabs_{};
    std::array<lv_obj_t*, 4> settings_pages_{};
    char storage_message_[96]{};
    lv_obj_t* brightness_ = nullptr;
    BatterySnapshot battery_;
    lv_obj_t* battery_value_ = nullptr;
    lv_obj_t* battery_hint_ = nullptr;
    lv_obj_t* power_hint_ = nullptr;
    char power_message_[96] = "Checking power and vehicle data";
    lv_obj_t* power_off_ = nullptr;
    lv_obj_t* no_data_sleep_ = nullptr;
    lv_obj_t* brightness_value_ = nullptr;
    lv_obj_t* night_ = nullptr;
    std::array<lv_obj_t*, 2> theme_buttons_{};
    lv_obj_t* sound_enabled_ = nullptr;
    lv_obj_t* auto_rotate_ = nullptr;
    lv_obj_t* volume_ = nullptr;
    lv_obj_t* volume_value_ = nullptr;
    std::array<lv_obj_t*, 2> sound_styles_{};
    std::array<lv_obj_t*, 2> sound_previews_{};
    lv_obj_t* audio_status_ = nullptr;
    lv_obj_t* bench_test_ = nullptr;
    lv_obj_t* bench_status_ = nullptr;
    lv_obj_t* ecu_test_ = nullptr;
    lv_obj_t* ecu_status_ = nullptr;
    bool ecu_busy_ = false, ecu_complete_ = false;
    char ecu_message_[96] = "No saved ECU diagnostic report";
    lv_obj_t* live_test_ = nullptr;
    lv_obj_t* live_status_ = nullptr;
    bool live_requested_ = false;
    char live_message_[96] = "Waiting for ECU identification";
    lv_obj_t* regen_raw_status_ = nullptr;
    lv_obj_t* reference_active_ = nullptr;
    lv_obj_t* reference_inactive_ = nullptr;
    char regen_raw_message_[160] = "Raw status not read / meaning unverified";
    static void mark_regen_reference(lv_event_t*);
    lv_obj_t* restart_ = nullptr;
    bool restart_pending_ = false;
    bool audio_busy_ = false;
    bool bench_busy_ = false;
    bool bench_passed_ = false;
    char audio_message_[96] = "Preview the selected alert style";
    char bench_message_[160] = "Adapter has not been checked";
    Settings settings_;
    bool settings_pending_ = false;
    Screen selected_ = Screen::Dashboard;
    lv_obj_t* slide_outgoing_ = nullptr;
    int32_t slide_travel_ = 0;
    enum class BleRequest : uint8_t { None, Scan, Inspect, Disconnect };
    struct BleRow {
        Ui* owner = nullptr;
        BleDevice device{};
        lv_obj_t* object = nullptr;
        lv_obj_t* name = nullptr;
        lv_obj_t* address = nullptr;
        lv_obj_t* hint = nullptr;
        bool present = false;
        bool selectable = false;
    };
    lv_obj_t* ble_panel_ = nullptr;
    lv_obj_t* ble_status_ = nullptr;
    lv_obj_t* ble_message_ = nullptr;
    lv_obj_t* ble_scan_ = nullptr;
    lv_obj_t* ble_disconnect_ = nullptr;
    lv_obj_t* ble_heading_ = nullptr;
    lv_obj_t* ble_devices_ = nullptr;
    lv_obj_t* ble_attributes_ = nullptr;
    lv_obj_t* ble_empty_ = nullptr;
    lv_obj_t* ble_limits_ = nullptr;
    std::array<BleRow, kBleDeviceCapacity> ble_rows_{};
    std::array<lv_obj_t*, kBleAttributeCapacity> ble_attribute_rows_{};
    std::array<lv_obj_t*, kBleAttributeCapacity> ble_attribute_text_{};
    BlePhase ble_phase_ = BlePhase::Unavailable;
    BleRequest ble_request_ = BleRequest::None;
    uint32_t ble_revision_ = 0;
    uint32_t ble_request_revision_ = 0;
    bool ble_has_selection_ = false;
    void make_grid(std::array<Tile, 6>&, Screen);
    void make_regeneration();
    void make_history();
    void refresh_history();
    void refresh_history_rows();
    void make_settings();
    void select_settings_tab(size_t index);
    void make_ble();
    void make_ble_row(size_t);
    void make_attribute_row(size_t);
    void refresh_dashboard();
    void refresh_dashboard_link();
    void refresh_grid(std::array<Tile, 6>&, const std::array<DashboardMetric, 6>&);
    void refresh_regeneration(const Snapshot&, uint64_t now_ms);
    void refresh_preferences();
    void refresh_theme();
    void refresh_settings_controls();
    void refresh_settings_status();
    void notify_preferences();
    void refresh_ble_controls();
    void request_ble(BleRequest);
    void notify_settings();
    void close_overlays();
    void slide_to(Screen screen, int32_t travel);
    void settle_pages();
    static void slide_frame(void* context, int32_t offset);
    static void slide_complete(lv_anim_t* animation);
    static void draw_regeneration_icon(lv_event_t*);
    static void scroll_history(lv_event_t*);
    static void change_settings_tab(lv_event_t*);
    static void open_tile(lv_event_t*);
    static void swipe(lv_event_t*);
    static void choose_metric(lv_event_t*);
    static void cancel_metric(lv_event_t*);
    static void change_preferences(lv_event_t*);
    static void choose_theme(lv_event_t*);
    static void test_sound(lv_event_t*);
    static void test_bench(lv_event_t*);
    static void test_ecu(lv_event_t*);
    static void test_live(lv_event_t*);
    static void power_off(lv_event_t*);
    static void change_sleep_timer(lv_event_t*);
    static void restart(lv_event_t*);
    static void toggle_settings(lv_event_t*);
    static void change_settings(lv_event_t*);
    static void open_ble(lv_event_t*);
    static void close_ble(lv_event_t*);
    static void scan_ble(lv_event_t*);
    static void disconnect_ble(lv_event_t*);
    static void inspect_ble(lv_event_t*);
};
}  // namespace dpf
