#include "dpf/ui.hpp"
#include <array>
#include <cassert>
#include <cstdio>
#include <cstring>
#include <limits>
#include <string>

namespace {
std::array<uint16_t, 480 * 480> framebuffer{};
std::array<uint8_t, 480 * 40 * 2> draw_buffer{};
uint32_t ticks = 0;
unsigned settings_events = 0;
unsigned scenario_events = 0;
unsigned scan_events = 0;
unsigned inspect_events = 0;
unsigned disconnect_events = 0;
unsigned preferences_events = 0;
unsigned sound_events = 0;
dpf::SoundCue last_sound = dpf::SoundCue::None;
unsigned bench_events = 0;
unsigned ecu_events = 0;
unsigned live_events = 0;
unsigned reference_active_events=0,reference_inactive_events=0;
unsigned restart_events = 0;
std::string callback_order;
dpf::Preferences last_preferences;

size_t object_count(lv_obj_t* root) {
    size_t count = 1;
    for (uint32_t i = 0; i < lv_obj_get_child_count(root); ++i)
        count += object_count(lv_obj_get_child(root, i));
    return count;
}
int action_context = 0;
dpf::BleDevice last_peer;
dpf::Settings last_settings;

void flush(lv_display_t* display, const lv_area_t* area, uint8_t* pixels) {
    auto* source = reinterpret_cast<const uint16_t*>(pixels);
    for (int y = area->y1; y <= area->y2; ++y) {
        for (int x = area->x1; x <= area->x2; ++x) {
            assert(x >= 0 && x < 480 && y >= 0 && y < 480);
            framebuffer[static_cast<size_t>(y * 480 + x)] = *source++;
        }
    }
    lv_display_flush_ready(display);
}

lv_obj_t* find_label(lv_obj_t* root, const char* text, bool prefix = false) {
    if (lv_obj_check_type(root, &lv_label_class) &&
        (prefix ? std::strncmp(lv_label_get_text(root), text, std::strlen(text)) == 0
                : std::strcmp(lv_label_get_text(root), text) == 0)) return root;
    for (uint32_t i = 0; i < lv_obj_get_child_count(root); ++i) {
        if (auto* found = find_label(lv_obj_get_child(root, i), text, prefix)) return found;
    }
    return nullptr;
}

lv_obj_t* find_type(lv_obj_t* root, const lv_obj_class_t* type) {
    if (lv_obj_check_type(root, type)) return root;
    for (uint32_t i = 0; i < lv_obj_get_child_count(root); ++i) {
        if (auto* found = find_type(lv_obj_get_child(root, i), type)) return found;
    }
    return nullptr;
}

bool visible(lv_obj_t* object) {
    for (auto* ancestor = object; ancestor; ancestor = lv_obj_get_parent(ancestor))
        if (lv_obj_has_flag(ancestor, LV_OBJ_FLAG_HIDDEN)) return false;
    return object != nullptr;
}

void assert_field_labels(lv_obj_t* root) {
    if (lv_obj_check_type(root, &lv_label_class)) {
        const char* value = lv_label_get_text(root);
        for (const auto* banned : {"DEMO", "demo", "SIMULATED", "simulated", "10x", "PASSAT", "DPF MONITOR", " / TEST"})
            assert(!std::strstr(value, banned));
        for (const auto* banned : {"SET", "DASH", "REGEN", "HISTORY", "OFFLINE SELF-TEST"})
            assert(std::strcmp(value, banned) != 0);
    }
    for (uint32_t i = 0; i < lv_obj_get_child_count(root); ++i)
        assert_field_labels(lv_obj_get_child(root, i));
}

void assert_dashboard_layout(lv_obj_t* root, bool = false) {
    constexpr const char* titles[] = {"CALCULATED SOOT", "MEASURED SOOT", "DPF TEMPERATURE",
        "DIFF. PRESSURE", "SINCE LAST REGEN", "REGENERATION"};
    lv_obj_update_layout(root);
    for (size_t i = 0; i < 6; ++i) {
        auto* label = find_label(root, titles[i]);
        assert(label && visible(label));
        auto* tile = lv_obj_get_parent(label);
        lv_area_t bounds;
        lv_obj_get_coords(tile, &bounds);
        assert(bounds.x1 == 12 + static_cast<int>(i % 2) * 231);
        assert(bounds.y1 == 12 + static_cast<int>(i / 2) * 154);
        assert(lv_obj_get_width(tile) == 225 && lv_obj_get_height(tile) == 148);
        assert(lv_obj_get_style_radius(tile, 0) == 24);
        // Conservative60px rounded-screen envelope, not a claimed panel spec.
        // The tile's24px arc stays inside it with the12px outer margin.
        for (int x : {bounds.x1 + 7, bounds.x2 - 7}) for (int y : {bounds.y1 + 7, bounds.y2 - 7}) {
            const int dx = x < 60 ? 60-x : x > 419 ? x-419 : 0;
            const int dy = y < 60 ? 60-y : y > 419 ? y-419 : 0;
            assert(dx*dx + dy*dy <= 60*60);
        }
        assert(lv_obj_get_style_text_font(label, 0) == &lv_font_montserrat_20);
        assert(lv_obj_get_style_text_font(lv_obj_get_child(tile, 1), 0)->line_height >= 40);
    }
}

void assert_value_fits(lv_obj_t* label) {
    const char* value = lv_label_get_text(label);
    assert(lv_text_get_width(value, static_cast<uint32_t>(std::strlen(value)),
        lv_obj_get_style_text_font(label, 0), 0) <= lv_obj_get_width(label));
}

void assert_tile(lv_obj_t* root, const char* title, const char* value) {
    auto* label = find_label(root, title);
    assert(label);
    auto* field = lv_obj_get_child(lv_obj_get_parent(label), 1);
    assert(lv_obj_check_type(field, &lv_label_class));
    if (std::strcmp(lv_label_get_text(field), value) != 0)
        std::fprintf(stderr, "Tile %s: expected %s, got %s\n", title, value, lv_label_get_text(field));
    assert(std::strcmp(lv_label_get_text(field), value) == 0);
}

void click_label(lv_obj_t* root, const char* text) {
    auto* label = find_label(root, text);
    assert(label);
    lv_obj_send_event(lv_obj_get_parent(label), LV_EVENT_CLICKED, nullptr);
}

void capture(const std::string& directory, const char* name) {
    ticks += 260;
    lv_timer_handler();
    lv_refr_now(nullptr);
    const std::string path = directory + "/" + name + ".ppm";
    FILE* file = std::fopen(path.c_str(), "wb");
    assert(file);
    std::fprintf(file, "P6\n480 480\n255\n");
    for (auto pixel : framebuffer) {
        const uint8_t rgb[] = {
            static_cast<uint8_t>(((pixel >> 11) & 31) * 255 / 31),
            static_cast<uint8_t>(((pixel >> 5) & 63) * 255 / 63),
            static_cast<uint8_t>((pixel & 31) * 255 / 31)};
        assert(std::fwrite(rgb, 1, 3, file) == 3);
    }
    assert(std::fclose(file) == 0);
}

size_t icon_pixels(uint32_t hex, int left = 84, int right = 396) {
    const auto color = lv_color_to_u16(lv_color_hex(hex));
    size_t count = 0;
    for (int y = 130; y < 250; ++y) {
        for (int x = left; x < right; ++x) {
            if (framebuffer[static_cast<size_t>(y * 480 + x)] == color) ++count;
        }
    }
    return count;
}
}  // namespace

int main(int argc, char** argv) {
    assert(argc == 2);
    lv_init();
    lv_tick_set_cb([]() -> uint32_t { return ticks; });
    auto* display = lv_display_create(480, 480);
    assert(display);
    lv_display_set_color_format(display, LV_COLOR_FORMAT_RGB565);
    lv_display_set_buffers(display, draw_buffer.data(), nullptr, draw_buffer.size(),
                           LV_DISPLAY_RENDER_MODE_PARTIAL);
    lv_display_set_flush_cb(display, flush);
    {
        dpf::Ui ui;
        ui.create(lv_screen_active(), {});
        auto* dashboard = lv_obj_get_child(ui.root(), 0);
        auto* second_dashboard = lv_obj_get_child(ui.root(), static_cast<int32_t>(dpf::Screen::Details));
        ui.next_screen();
        assert(ui.screen() == dpf::Screen::Details);
        lv_obj_update_layout(ui.root());
        assert(visible(dashboard) && visible(second_dashboard) && lv_obj_get_x(second_dashboard) > 12);
        ticks += 110;
        lv_timer_handler();
        lv_obj_update_layout(ui.root());
        assert(lv_obj_get_x(dashboard) < 12 && lv_obj_get_x(second_dashboard) > 12);
        ticks += 250;
        lv_timer_handler();
        lv_obj_update_layout(ui.root());
        assert(!visible(dashboard) && visible(second_dashboard) && lv_obj_get_x(second_dashboard) == 12);
        ui.previous_screen();
        lv_obj_update_layout(ui.root());
        assert(visible(dashboard) && visible(second_dashboard) && lv_obj_get_x(dashboard) < 12);
        ui.toggle_settings_panel();
        assert(visible(find_label(ui.root(), "Brightness")) && !visible(find_label(ui.root(), "Battery")));
        click_label(ui.root(), "Power");
        assert(visible(find_label(ui.root(), "Battery")) && !visible(find_label(ui.root(), "Brightness")));
        click_label(ui.root(), "Sound");
        auto* play = find_label(ui.root(), "PLAY START");
        assert(visible(find_label(ui.root(), "VOICE")) && visible(find_label(ui.root(), "CHIME")));
        lv_obj_update_layout(ui.root());
        assert(visible(play) && lv_obj_get_height(lv_obj_get_parent(play)) >= 54);
        click_label(ui.root(), "OBD");
        assert(visible(find_label(ui.root(), "CONNECT TO VGATE")) && !visible(play));
    }
    {
        dpf::Ui ui;
        const dpf::UiActions legacy{nullptr, nullptr, nullptr, nullptr, nullptr, nullptr};
        assert(!legacy.preferences_changed && !legacy.sound_test && !legacy.bench_test && !legacy.restart);
        dpf::UiActions actions;
        actions.settings_changed = [](const dpf::Settings& s, void*) {
            ++settings_events; last_settings = s; callback_order += 'S';
        };
        actions.scenario_changed = [](dpf::Scenario, void*) {
            ++scenario_events;
        };
        actions.context = &action_context;
        actions.ble_scan = [](void* context) {
            assert(context == &action_context); ++scan_events;
        };
        actions.ble_inspect = [](const dpf::BleDevice& peer, void* context) {
            assert(context == &action_context); ++inspect_events; last_peer = peer;
        };
        actions.ble_disconnect = [](void* context) {
            assert(context == &action_context); ++disconnect_events;
        };
        actions.preferences_changed = [](const dpf::Preferences& p, void* context) {
            assert(context == &action_context); ++preferences_events; last_preferences = p; callback_order += 'P';
        };
        actions.sound_test = [](dpf::SoundCue cue, void* context) {
            assert(context == &action_context); ++sound_events; last_sound = cue;
        };
        actions.bench_test = [](void* context) { assert(context == &action_context); ++bench_events; };
        actions.ecu_test = [](void* context) { assert(context == &action_context); ++ecu_events; };
        actions.live_test = [](void* context) { assert(context == &action_context); ++live_events; };
        actions.regen_reference=[](bool active,void* context){assert(context==&action_context);if(active)++reference_active_events;else ++reference_inactive_events;};
        actions.restart = [](void* context) { assert(context == &action_context); ++restart_events; callback_order += 'R'; };
        ui.create(lv_screen_active(), actions);
        ui.update({}, 0);
        ui.update_battery({dpf::BatteryState::Ready, 73, true, true});
        ui.update_power("On battery / sleep in 300 s");
        assert(!find_label(ui.root(), "Battery")); // Settings has not been created.
        assert_field_labels(ui.root());
        assert_dashboard_layout(ui.root());
        assert(lv_obj_get_child_count(ui.root()) == 5); // Four pages and hidden diagnostics, no chrome.
        for (const auto* title : {"CALCULATED SOOT", "MEASURED SOOT", "DPF TEMPERATURE",
            "DIFF. PRESSURE", "SINCE LAST REGEN", "REGENERATION"}) assert_tile(ui.root(), title, "--");
        capture(argv[1], "dashboard-empty");
        ui.update_dashboard_link(dpf::DashboardLink::Connecting);
        auto* connecting = find_label(ui.root(), "CONNECTING TO VGATE");
        assert(visible(connecting));
        auto* status_strip = lv_obj_get_parent(connecting);
        lv_obj_update_layout(ui.root());
        lv_area_t status_bounds{};
        lv_obj_get_coords(status_strip, &status_bounds);
        assert(status_bounds.y1 == 438 && status_bounds.y2 == 465);
        assert(!lv_obj_has_flag(status_strip, LV_OBJ_FLAG_CLICKABLE));
        assert_dashboard_layout(ui.root());
        ui.show(dpf::Screen::Details);
        assert(!visible(connecting));
        ui.show(dpf::Screen::Dashboard);
        ui.update_dashboard_link(dpf::DashboardLink::AdapterReady);
        assert(visible(find_label(ui.root(), "WAITING FOR VEHICLE DATA")));
        dpf::Snapshot live_fixture;
        live_fixture.sample.experimental = true;
        live_fixture.sample.connected = true;
        live_fixture.sample.soot_calculated_g = dpf::Metric::reading(24.0, 100);
        live_fixture.sample.soot_measured_g = dpf::Metric::reading(-2.0, 100);
        live_fixture.sample.temperature_c = dpf::Metric::reading(600.0, 100);
        live_fixture.sample.differential_pressure_mbar = dpf::Metric::reading(20.0, 100);
        live_fixture.sample.distance_since_regen_km = dpf::Metric::reading(100.0, 100);
        ui.update(live_fixture, 100);
        assert_tile(ui.root(), "CALCULATED SOOT", "24.0 g");
        assert_tile(ui.root(), "MEASURED SOOT", "-2.0 g");
        assert_tile(ui.root(), "DPF TEMPERATURE", "600 °C");
        assert_tile(ui.root(), "DIFF. PRESSURE", "20 mbar");
        assert_tile(ui.root(), "SINCE LAST REGEN", "100 km");
        assert_tile(ui.root(), "REGENERATION", "--");
        assert_dashboard_layout(ui.root(), true);
        assert(lv_obj_has_flag(status_strip, LV_OBJ_FLAG_HIDDEN));
        capture(argv[1], "dashboard-live-test-fixture");
        ui.update(live_fixture, 5101);
        assert(visible(find_label(ui.root(), "VEHICLE DATA NOT UPDATING")));
        ui.update(live_fixture, 100);
        assert(lv_obj_has_flag(status_strip, LV_OBJ_FLAG_HIDDEN));
        ui.update(live_fixture, 5101);
        assert_tile(ui.root(), "CALCULATED SOOT", "--");
        ui.update_dashboard_link(dpf::DashboardLink::Connecting);
        live_fixture.sample.connected = false;
        ui.update(live_fixture, 101);
        assert(visible(find_label(ui.root(), "CONNECTING TO VGATE")));
        ui.update_dashboard_link(dpf::DashboardLink::Hidden);
        assert_tile(ui.root(), "DPF TEMPERATURE", "--");
        ui.update({}, 0);
        dpf::Snapshot unconfirmed;
        unconfirmed.sample.connected = true; // A link alone proves no DPF reading.
        ui.update(unconfirmed, 0);
        assert_tile(ui.root(), "REGENERATION", "--");
        assert(!find_label(ui.root(), "INACTIVE"));
        dpf::Monitor monitor;
        dpf::DemoSource source;
        source.set_scenario(dpf::Scenario::Normal, 0);
        monitor.ingest(source.sample(0));
        ui.update(monitor.snapshot(0), 0);
        assert(!find_label(ui.root(), "DEMO / 10x"));
        assert(ui.screen() == dpf::Screen::Dashboard);
        capture(argv[1], "dashboard-filled");
        // Hidden BLE catalog rows must not consume scarce internal RAM at boot.
        const auto boot_objects = object_count(ui.root());
        assert(boot_objects < 180);
        std::printf("Boot UI objects: %zu (BLE catalog and settings deferred)\n", boot_objects);
        click_label(ui.root(), "CALCULATED SOOT");
        assert(find_label(ui.root(), "CHOOSE TILE 1"));
        capture(argv[1], "tile-chooser");
        ui.next_screen();
        assert(ui.screen() == dpf::Screen::Details);
        auto* regen_page = lv_obj_get_child(ui.root(), 1);
        assert(lv_obj_get_style_width(regen_page, 0) == 456 && lv_obj_get_style_height(regen_page, 0) == 456);
        assert(!find_label(ui.root(), "CHOOSE TILE 1") && preferences_events == 0);
        ui.previous_screen();
        assert(ui.screen() == dpf::Screen::Dashboard);
        click_label(ui.root(), "CALCULATED SOOT");
        auto* chooser = lv_obj_get_parent(find_label(ui.root(), "CHOOSE TILE 1"));
        click_label(chooser, "SOOT CHANGE");
        assert(preferences_events == 1 && last_preferences.dashboard[0] == dpf::DashboardMetric::SootDelta);
        ui.update_preferences({}); // A stale model frame must preserve the optimistic edit.
        click_label(ui.root(), "SOOT CHANGE");
        assert(find_label(ui.root(), "CHOOSE TILE 1"));
        click_label(lv_obj_get_parent(find_label(ui.root(), "CHOOSE TILE 1")), "CANCEL");
        ui.update_preferences(last_preferences); // Acknowledge, then accept future external updates.
        ui.update_preferences({});
        assert(find_label(ui.root(), "CALCULATED SOOT"));
        auto derived = dpf::Preferences{};
        derived.dashboard = {dpf::DashboardMetric::Duration, dpf::DashboardMetric::AverageInterval,
            dpf::DashboardMetric::SootDelta, dpf::DashboardMetric::Regeneration,
            dpf::DashboardMetric::Temperature, dpf::DashboardMetric::CalculatedSoot};
        ui.update_preferences(derived);
        dpf::Snapshot fixture;
        fixture.sample.connected = true;
        fixture.sample.regeneration_timestamp_ms = 100;
        fixture.regeneration = dpf::RegenStatus::Active;
        fixture.pending = true;
        fixture.duration_ms = 65000;
        fixture.average_interval_km = 321;
        fixture.soot_delta_g = -2.5;
        fixture.sample.temperature_c = dpf::Metric::reading(std::numeric_limits<double>::quiet_NaN(), 100);
        fixture.sample.soot_calculated_g = dpf::Metric::reading(100000, 100);
        ui.update(fixture, 100);
        assert_tile(ui.root(), "OBSERVED DURATION", "01:05");
        assert_tile(ui.root(), "AVG. INTERVAL", "321 km");
        assert_tile(ui.root(), "SOOT CHANGE", "-2.5 g");
        assert_tile(ui.root(), "REGENERATION", "ACTIVE");
        assert_tile(ui.root(), "DPF TEMPERATURE", "--");
        assert_tile(ui.root(), "CALCULATED SOOT", "--");
        ui.update(fixture, 6100);
        assert_tile(ui.root(), "OBSERVED DURATION", "--");
        assert_tile(ui.root(), "AVG. INTERVAL", "--");
        assert_tile(ui.root(), "SOOT CHANGE", "--");
        assert_tile(ui.root(), "REGENERATION", "--");
        fixture.regeneration = dpf::RegenStatus::Unknown;
        ui.update(fixture, 100);
        assert_tile(ui.root(), "OBSERVED DURATION", "--");
        ui.update_preferences({});
        fixture.sample.differential_pressure_mbar = dpf::Metric::reading(99999, 100);
        ui.update(fixture, 100);
        auto* pressure_label = find_label(ui.root(), "DIFF. PRESSURE");
        assert_value_fits(lv_obj_get_child(lv_obj_get_parent(pressure_label), 1));
        ui.update(monitor.snapshot(0), 0);

        ui.next_screen(); // One step from the main dashboard opens the second dashboard.
        assert(ui.screen() == dpf::Screen::Details);
        auto detail_sample = monitor.snapshot(0);
        detail_sample.sample.connected = true;
        detail_sample.sample.soot_calculated_g = dpf::Metric::reading(16.8, 0);
        detail_sample.sample.soot_rate_g_per_min = dpf::Metric::reading(-1.07, 0);
        detail_sample.sample.mean_response_ms = dpf::Metric::reading(226.53, 0);
        detail_sample.sample.detail(dpf::DetailMetric::OutletTemperature) = dpf::Metric::reading(517.8, 0);
        detail_sample.sample.detail(dpf::DetailMetric::TimeSinceRegen) = dpf::Metric::reading(343.01, 0);
        detail_sample.sample.detail(dpf::DetailMetric::OilAsh) = dpf::Metric::reading(48.4481, 0);
        detail_sample.sample.detail_ranges[static_cast<size_t>(dpf::DetailMetric::OutletTemperature)].observe(435.8);
        detail_sample.sample.detail_ranges[static_cast<size_t>(dpf::DetailMetric::OutletTemperature)].observe(518.3);
        ui.update(detail_sample, 0);
        auto* details_page = lv_obj_get_child(ui.root(), 3);
        assert(lv_obj_get_child_count(details_page) == 6);
        assert_tile(details_page, "SOOT LOAD", "~70%");
        assert_tile(details_page, "SOOT RATE", "-1.07 g/min");
        assert_tile(details_page, "AVG. ECU RESPONSE", "226.5 ms");
        assert_tile(details_page, "DPF OUTLET TEMP", "517.8 °C");
        assert_tile(details_page, "TIME SINCE REGEN", "343.01 min");
        assert(find_label(details_page, "MIN 435.8  MAX 518.3"));
        assert_tile(details_page, "OIL ASH", "~48.45 g");
        capture(argv[1], "details-filled");
        ui.update(detail_sample, 60000);
        assert_tile(details_page, "OIL ASH", "~48.45 g");
        ui.update(detail_sample, dpf::kOilAshMaxAgeMs + 1);
        assert_tile(details_page, "OIL ASH", "--");
        const auto first_grid = dpf::Preferences{}.dashboard;
        click_label(details_page, "OIL ASH");
        auto* second_grid_chooser = lv_obj_get_parent(find_label(ui.root(), "CHOOSE TILE 5"));
        auto* post_injection = lv_obj_get_parent(find_label(second_grid_chooser, "POST INJECTION 1"));
        lv_obj_update_layout(second_grid_chooser);
        assert(lv_obj_get_scroll_bottom(lv_obj_get_parent(post_injection)) > 0);
        lv_obj_scroll_to_view(post_injection, LV_ANIM_OFF);
        click_label(second_grid_chooser, "POST INJECTION 1");
        assert(last_preferences.details[4] == dpf::DashboardMetric::PostInjection1);
        assert(last_preferences.dashboard == first_grid);
        ui.update_preferences(last_preferences);
        ui.update(monitor.snapshot(0), 0);
        ui.previous_screen();
        ui.previous_screen(); // Reverse wraps from the main dashboard to History.
        assert(ui.screen() == dpf::Screen::History);
        assert(find_label(ui.root(), "No cycles yet"));
        auto* history_page = lv_obj_get_child(ui.root(), 2);
        assert(lv_obj_get_style_width(history_page, 0) == 456 && lv_obj_get_style_height(history_page, 0) == 456);
        capture(argv[1], "history-empty");

        ui.previous_screen();
        assert(ui.screen() == dpf::Screen::Regeneration);
        ui.update({}, 0);
        assert(find_label(ui.root(), "UNKNOWN"));
        assert(visible(find_label(ui.root(), "UNKNOWN")) && !visible(find_label(ui.root(), "INACTIVE")));
        capture(argv[1], "regeneration-empty");
        assert(icon_pixels(0x8B9DAF) > 300);
        assert(icon_pixels(0xF4BA63) == 0 && icon_pixels(0x75C9B0) == 0);
        source.set_scenario(dpf::Scenario::Regeneration, 1000);
        for (uint64_t now = 1000; now <= 90000; now += 1000)
            monitor.ingest(source.sample(now));
        ui.update(monitor.snapshot(90000), 90000);
        assert(find_label(ui.root(), "ACTIVE"));
        capture(argv[1], "regeneration-filled");
        assert(icon_pixels(0xF4BA63) > 300 && icon_pixels(0x75C9B0) == 0);
        assert(!visible(find_label(regen_page, "ESTIMATED PROGRESS")));
        auto stale_regeneration = monitor.snapshot(90000);
        auto progressing = stale_regeneration;
        progressing.sample.regeneration_progress_percent = dpf::Metric::reading(60, 90000);
        ui.update(progressing, 90000);
        assert(visible(find_label(regen_page, "ESTIMATED PROGRESS")));
        capture(argv[1], "regeneration-progress");
        assert(icon_pixels(0x75C9B0, 153, 254) > 1000);
        assert(icon_pixels(0x75C9B0, 267, 387) == 0);
        assert(icon_pixels(0xF4BA63, 267, 387) > 600);
        for (const auto& invalid_progress : {dpf::Metric::reading(60, 80000),
                 dpf::Metric::reading(108, 90000),
                 dpf::Metric::reading(std::numeric_limits<double>::quiet_NaN(), 90000)}) {
            progressing.sample.regeneration_progress_percent = invalid_progress;
            ui.update(progressing, 90000);
            assert(!find_label(regen_page, "ESTIMATED PROGRESS"));
        }
        ui.update(stale_regeneration, 96000);
        assert(visible(find_label(ui.root(), "UNKNOWN")));
        assert(visible(find_label(ui.root(), "--:--")));
        ui.update(stale_regeneration, 90000);

        source.set_scenario(dpf::Scenario::Disconnected, 91000);
        monitor.ingest(source.sample(91000));
        ui.update(monitor.snapshot(91000), 91000);
        assert(find_label(ui.root(), "UNKNOWN"));
        assert_field_labels(ui.root());
        capture(argv[1], "disconnected");

        auto complete = stale_regeneration;
        complete.regeneration = dpf::RegenStatus::Inactive;
        complete.pending = false;
        complete.sample.regeneration_timestamp_ms = 91000;
        complete.history.count = 1;
        complete.history.records[0] = {1, dpf::Outcome::Complete, 91000, {}, {}};
        ui.update(complete, 91000); // A saved result on its own must not replay COMPLETE.
        assert(visible(find_label(regen_page, "INACTIVE")));
        capture(argv[1], "regeneration-inactive");
        assert(icon_pixels(0x65ADFF) > 300 && icon_pixels(0x75C9B0) == 0);
        ui.update(stale_regeneration, 90000);
        ui.update(complete, 91000);
        assert(visible(find_label(regen_page, "COMPLETE")));
        capture(argv[1], "regeneration-complete");
        assert(icon_pixels(0x75C9B0) > 300);
        complete.sample.regeneration_timestamp_ms = 98000;
        ui.update(complete, 98000);
        assert(visible(find_label(regen_page, "INACTIVE")));

        auto uncertain = complete;
        uncertain.history.records[0] = {2, dpf::Outcome::Uncertain, 91000, {}, {}};
        ui.update(stale_regeneration, 90000);
        ui.update(uncertain, 98000);
        assert(visible(find_label(regen_page, "INACTIVE")));

        // Generate tracker events by actually running the demo clock; no seeded
        // production history. This includes both complete and uncertain cycles.
        dpf::Monitor history_monitor;
        dpf::DemoSource automatic;
        constexpr uint64_t history_time = 36000000;
        for (uint64_t now = 0; now <= history_time; now += 1000)
            history_monitor.ingest(automatic.sample(now));
        monitor = history_monitor;
        auto history_preview = monitor.snapshot(history_time);
        auto& latest_cycle = history_preview.history.records.front();
        latest_cycle.distance_at_end_km.reset();
        latest_cycle.interval_km = 195.8;
        latest_cycle.candidate_odometer_km = 159971;
        ui.update(history_preview, history_time);
        ui.next_screen();
        assert(monitor.snapshot(history_time).history.count == dpf::kHistoryCapacity);
        assert(find_label(ui.root(), "50 / 50"));
        assert(find_label(ui.root(), "ODOMETER ~159971 km"));
        capture(argv[1], "history-50");
        auto* full_list = lv_obj_get_child(history_page, 1);
        lv_obj_update_layout(ui.root());
        lv_obj_scroll_to_y(full_list, lv_obj_get_scroll_bottom(full_list), LV_ANIM_OFF);
        lv_obj_update_layout(ui.root());
        char oldest[32];
        std::snprintf(oldest, sizeof(oldest), "#%lu /", static_cast<unsigned long>(history_preview.history.records.back().id));
        auto* final_record = find_label(full_list, oldest, true);
        assert(final_record && visible(final_record));
        assert(lv_obj_get_child_count(full_list) <= 6);
        lv_obj_scroll_to_y(full_list, 0, LV_ANIM_OFF);
        ui.update(monitor.snapshot(history_time), history_time);
        capture(argv[1], "history");

        ui.toggle_settings_panel();
        click_label(ui.root(), "Power");
        auto* battery_label = find_label(ui.root(), "Battery");
        assert(battery_label && visible(battery_label));
        auto* battery_body = lv_obj_get_parent(battery_label);
        auto* power_hint = find_label(battery_body, "On battery / sleep in 300 s");
        assert(power_hint && visible(power_hint));
        auto* battery_value = find_label(battery_body, "73%");
        assert(battery_value && visible(battery_value));
        const auto battery_object_count = object_count(ui.root());
        for (auto state : {dpf::BatteryState::Unavailable, dpf::BatteryState::NoBattery,
                           dpf::BatteryState::GaugeDisabled, dpf::BatteryState::Invalid}) {
            ui.update_battery({state, 73, true, false});
            assert(std::strcmp(lv_label_get_text(battery_value), "--") == 0);
        }
        ui.update_battery({dpf::BatteryState::Ready, 255, true, false});
        assert(std::strcmp(lv_label_get_text(battery_value), "--") == 0);
        ui.update_battery({dpf::BatteryState::Ready, 0, false, false});
        assert(std::strcmp(lv_label_get_text(battery_value), "0%") == 0);
        ui.update_battery({dpf::BatteryState::Ready, 100, true, false});
        assert(std::strcmp(lv_label_get_text(battery_value), "100%") == 0);
        ui.update_battery({dpf::BatteryState::Ready, 73, true, true});
        assert(object_count(ui.root()) == battery_object_count);
        for (auto screen : {dpf::Screen::Dashboard, dpf::Screen::Regeneration, dpf::Screen::History}) {
            ui.show(screen);
            assert(!visible(battery_label) && !visible(battery_value));
            assert(!visible(power_hint));
        }
        ui.toggle_settings_panel();
        assert(visible(battery_label));
        click_label(ui.root(), "Display");
        // Settings is the sole entry into the separate BLE diagnostics overlay.
        assert(find_label(ui.root(), "BLE DIAGNOSTICS"));
        auto* slider = find_type(ui.root(), &lv_slider_class);
        auto* night = find_type(ui.root(), &lv_switch_class);
        assert(slider && night && !find_type(ui.root(), &lv_dropdown_class));
        assert(find_label(ui.root(), "Adapter has not been checked"));
        assert_field_labels(ui.root());
        lv_slider_set_value(slider, 55, LV_ANIM_OFF);
        lv_obj_send_event(slider, LV_EVENT_VALUE_CHANGED, nullptr);
        assert(settings_events == 1 && last_settings.brightness == 55);
        // A telemetry frame can have been captured before the queued UI edit.
        // It must not revert that edit before the model acknowledges it.
        ui.update(monitor.snapshot(history_time), history_time);
        assert(lv_slider_get_value(slider) == 55);
        lv_obj_add_state(night, LV_STATE_CHECKED);
        lv_obj_send_event(night, LV_EVENT_VALUE_CHANGED, nullptr);
        assert(settings_events == 2 && last_settings.night_mode && last_settings.brightness == 55);
        assert(scenario_events == 0);
        capture(argv[1], "settings");
        const auto screen_before_theme_preview = ui.screen();
        auto* light_theme = find_label(ui.root(), "Light");
        auto* dark_theme = find_label(ui.root(), "Dark");
        assert(light_theme && dark_theme && visible(light_theme) && visible(dark_theme));
        click_label(ui.root(), "Light");
        assert(last_preferences.display_theme == dpf::DisplayTheme::Light);
        ui.update_preferences({}); // Stale acknowledgment cannot revert the new theme.
        const auto color_rgb = [](lv_color_t color) { return lv_color_to_u32(color) & 0xFFFFFFu; };
        assert(color_rgb(lv_obj_get_style_bg_color_filtered(ui.root(), LV_PART_MAIN)) == 0xE9EEF4);
        auto* light_background = lv_obj_get_parent(light_theme);
        assert(color_rgb(lv_obj_get_style_bg_color_filtered(light_background, LV_PART_MAIN)) == 0xDCEBFB);
        capture(argv[1], "settings-light");
        click_label(ui.root(), "DONE");
        ui.show(dpf::Screen::Dashboard);
        assert(color_rgb(lv_obj_get_style_text_color_filtered(find_label(ui.root(), "MEASURED SOOT"), LV_PART_MAIN)) == 0x52667C);
        capture(argv[1], "dashboard-light");
        ui.show(dpf::Screen::Regeneration);
        auto light_regeneration = stale_regeneration;
        light_regeneration.sample.regeneration_progress_percent = dpf::Metric::reading(60, 90000);
        ui.update(light_regeneration, 90000);
        capture(argv[1], "regeneration-light");
        assert(icon_pixels(0x95500B) > 300 && icon_pixels(0x126951) > 300);
        ui.update(monitor.snapshot(history_time), history_time);
        ui.show(screen_before_theme_preview);
        ui.toggle_settings_panel();
        click_label(ui.root(), "Dark");
        assert(last_preferences.display_theme == dpf::DisplayTheme::Dark);
        assert(color_rgb(lv_obj_get_style_bg_color_filtered(ui.root(), LV_PART_MAIN)) == 0x000000);
        ui.update_preferences(last_preferences);
        const auto preference_events_before_sound = preferences_events;
        click_label(ui.root(), "Sound");
        auto* sound_label = find_label(ui.root(), "Regen alerts");
        assert(sound_label);
        auto* sound_body = lv_obj_get_parent(sound_label);
        auto* sound_switch = find_type(sound_body, &lv_switch_class);
        auto* volume_slider = find_type(sound_body, &lv_slider_class);
        assert(sound_switch && volume_slider);
        assert(!lv_obj_has_state(sound_switch, LV_STATE_CHECKED));
        assert(lv_slider_get_min_value(volume_slider) == 0 && lv_slider_get_max_value(volume_slider) == 100);
        assert(lv_slider_get_value(volume_slider) == 20);
        lv_obj_add_state(sound_switch, LV_STATE_CHECKED);
        lv_obj_send_event(sound_switch, LV_EVENT_VALUE_CHANGED, nullptr);
        lv_slider_set_value(volume_slider, 35, LV_ANIM_OFF);
        lv_obj_send_event(volume_slider, LV_EVENT_VALUE_CHANGED, nullptr);
        assert(preferences_events == preference_events_before_sound + 2 &&
            last_preferences.regeneration_sound && last_preferences.sound_volume == 35);
        ui.update_preferences({});
        assert(lv_slider_get_value(volume_slider) == 35 && lv_obj_has_state(sound_switch, LV_STATE_CHECKED));
        ui.update_preferences(last_preferences);
        auto acknowledged = last_preferences;
        acknowledged.sound_volume = 15;
        ui.update_preferences(acknowledged);
        assert(lv_slider_get_value(volume_slider) == 15);
        auto* rotate_label = find_label(ui.root(), "Auto rotate");
        assert(rotate_label);
        auto* rotate_switch = lv_obj_get_child(lv_obj_get_parent(rotate_label), lv_obj_get_index(rotate_label) + 1);
        assert(lv_obj_check_type(rotate_switch, &lv_switch_class) && lv_obj_has_state(rotate_switch, LV_STATE_CHECKED));
        lv_obj_remove_state(rotate_switch, LV_STATE_CHECKED);
        lv_obj_send_event(rotate_switch, LV_EVENT_VALUE_CHANGED, nullptr);
        assert(!last_preferences.auto_rotate && last_preferences.regeneration_sound);
        ui.update_preferences(last_preferences);
        click_label(sound_body, "PLAY START");
        assert(sound_events == 1 && last_sound == dpf::SoundCue::RegenStart);
        ui.update_audio(true, "Short test playing");
        click_label(sound_body, "PLAY END");
        assert(sound_events == 1);
        ui.update_audio(false, "Sound preview complete");
        assert(find_label(sound_body, "Sound preview complete"));
        click_label(sound_body, "PLAY END");
        assert(sound_events == 2 && last_sound == dpf::SoundCue::RegenComplete);
        ui.update_audio(false, "Playback complete");
        click_label(sound_body, "CHIME");
        assert(last_preferences.sound_style == dpf::SoundStyle::Chime);
        auto* chime_control = lv_obj_get_parent(find_label(sound_body, "CHIME"));
        assert(lv_obj_has_state(chime_control, LV_STATE_CHECKED));
        ui.update_preferences(last_preferences);
        capture(argv[1], "settings-sound");
        click_label(ui.root(), "OBD");
        auto* settings_body = lv_obj_get_parent(lv_obj_get_parent(find_label(ui.root(), "CHECK ADAPTER")));
        capture(argv[1], "settings-obd");
        click_label(settings_body, "CHECK ADAPTER");
        assert(bench_events == 1 && find_label(settings_body, "CHECK ADAPTER REQUESTED"));
        click_label(settings_body, "CHECK ADAPTER");
        assert(bench_events == 1);
        ui.update_bench(false, "ELM recovery failed");
        assert(find_label(settings_body, "ELM recovery failed"));
        click_label(settings_body, "CHECK ADAPTER");
        assert(bench_events == 2);
        ui.update_bench(true, "Adapter identity and voltage received");
        click_label(settings_body, "ECU DIAGNOSTICS");
        assert(ecu_events == 1 && find_label(settings_body, "ECU DIAGNOSTICS REQUESTED"));
        click_label(settings_body, "ECU DIAGNOSTICS");
        click_label(settings_body, "CHECK ADAPTER");
        assert(ecu_events == 1 && bench_events == 2);
        click_label(settings_body, "CONNECT TO VGATE");
        assert(live_events == 0); // Do not interrupt an explicit manual capture.
        ui.update_ecu(false, true, "ECU REPORT SAVED");
        assert(find_label(settings_body, "ECU REPORT SAVED"));
        click_label(settings_body, "CONNECT TO VGATE");
        assert(live_events == 1);
        ui.update_live("Monitoring / candidate formulas unverified");
        assert(find_label(settings_body, "Monitoring / candidate formulas unverified"));
        assert(find_label(settings_body,"REGEN RAW LOG"));
        click_label(settings_body,"MARK INACTIVE");click_label(settings_body,"MARK ACTIVE");
        assert(reference_inactive_events==1 && reference_active_events==1);
        ui.update_regen_raw("1AD4 0000 / 1AD3 00\nLOG 4/96 / saved / overwritten 0");
        lv_obj_scroll_to_y(settings_body, 500, LV_ANIM_OFF);capture(argv[1],"regen-raw-log");
        lv_obj_scroll_to_y(settings_body, 280, LV_ANIM_OFF);
        capture(argv[1], "settings-ecu");
        lv_obj_scroll_to_y(settings_body, LV_COORD_MAX, LV_ANIM_OFF);
        capture(argv[1], "adapter-test");
        // The model queue may already have been drained this iteration. Restart
        // must republish the latest complete optimistic edits before its flag.
        lv_slider_set_value(slider, 57, LV_ANIM_OFF);
        lv_obj_send_event(slider, LV_EVENT_VALUE_CHANGED, nullptr);
        lv_slider_set_value(volume_slider, 100, LV_ANIM_OFF);
        lv_obj_send_event(volume_slider, LV_EVENT_VALUE_CHANGED, nullptr);
        ui.update(monitor.snapshot(history_time), history_time);
        ui.update_preferences({});
        callback_order.clear();
        click_label(settings_body, "SAVE & RESTART");
        assert(restart_events == 1 && callback_order == "SPR");
        assert(last_settings.brightness == 57 && last_settings.night_mode);
        assert(last_preferences.sound_volume == 100 && last_preferences.regeneration_sound);
        assert(last_preferences.sound_style == dpf::SoundStyle::Chime);
        assert(find_label(ui.root(), "SAVING / RESTART REQUESTED"));
        assert(lv_obj_has_state(slider, LV_STATE_DISABLED));
        assert(lv_obj_has_state(volume_slider, LV_STATE_DISABLED));
        ui.next_screen();
        ui.previous_screen();
        ui.toggle_settings_panel();
        assert(ui.screen() == dpf::Screen::History);
        assert(visible(find_label(ui.root(), "SETTINGS")));
        click_label(settings_body, "SAVE & RESTART");
        lv_slider_set_value(slider, 99, LV_ANIM_OFF);
        lv_obj_send_event(slider, LV_EVENT_VALUE_CHANGED, nullptr);
        lv_slider_set_value(volume_slider, 49, LV_ANIM_OFF);
        lv_obj_send_event(volume_slider, LV_EVENT_VALUE_CHANGED, nullptr);
        assert(restart_events == 1 && callback_order == "SPR");
        assert(lv_slider_get_value(slider) == 57 && lv_slider_get_value(volume_slider) == 100);
        ui.update(monitor.snapshot(history_time), history_time);
        assert(find_label(ui.root(), "SAVING / RESTART REQUESTED"));
        capture(argv[1], "restart-requested");
        ui.update_bench(false, "Restart storage failure");
        assert(!lv_obj_has_state(slider, LV_STATE_DISABLED));
        assert(!lv_obj_has_state(volume_slider, LV_STATE_DISABLED));
        callback_order.clear();
        click_label(settings_body, "SAVE & RESTART");
        assert(restart_events == 2 && callback_order == "SPR");
        ui.update(monitor.snapshot(history_time), history_time, "PREFERENCES NOT SAVED");
        auto* visible_settings = lv_obj_get_parent(find_label(ui.root(), "SETTINGS"));
        assert(find_label(visible_settings, "PREFERENCES NOT SAVED"));
        assert(!lv_obj_has_state(slider, LV_STATE_DISABLED));
        assert(!lv_obj_has_state(volume_slider, LV_STATE_DISABLED));
        capture(argv[1], "restart-save-error");
        ui.update(monitor.snapshot(history_time), history_time);
        lv_obj_scroll_to_y(settings_body, 0, LV_ANIM_OFF);
        assert(monitor.set_settings(last_settings));
        ui.update(monitor.snapshot(history_time), history_time);
        assert(lv_slider_get_value(slider) == 57);
        // Acknowledgement must release the optimistic state for later changes.
        assert(monitor.set_settings({45, false}));
        ui.update(monitor.snapshot(history_time), history_time);
        assert(lv_slider_get_value(slider) == 45);
        assert(!lv_obj_has_state(night, LV_STATE_CHECKED));

        // Fixtures are explicitly synthetic. Opening must never start a scan.
        static dpf::BleSnapshot ble;
        ble.phase = dpf::BlePhase::Idle;
        ble.revision = 1;
        std::snprintf(ble.message, sizeof(ble.message), "Choose SCAN to inspect nearby devices.");
        ui.update_ble(ble);
        click_label(ui.root(), "BLE DIAGNOSTICS");
        auto* overlay = lv_obj_get_parent(find_label(ui.root(), "BLE / GATT INSPECTION"));
        assert(!lv_obj_has_flag(overlay, LV_OBJ_FLAG_HIDDEN));
        assert(scan_events == 0 && inspect_events == 0);
        assert(find_label(overlay, "Adapter discovery / DPF mapping unverified"));
        assert(ui.screen() == dpf::Screen::History);
        capture(argv[1], "ble-idle");
        ui.next_screen();
        assert(ui.screen() == dpf::Screen::Dashboard && !visible(overlay));
        assert(!visible(find_label(ui.root(), "SETTINGS")) && disconnect_events == 0);
        ui.previous_screen();
        ui.toggle_settings_panel();
        click_label(ui.root(), "BLE DIAGNOSTICS");
        assert(visible(overlay) && scan_events == 0);

        click_label(overlay, "SCAN (15s)");
        assert(scan_events == 1);
        click_label(overlay, "SCAN (15s)");
        assert(scan_events == 1); // One request while awaiting acknowledgement.
        ble.phase = dpf::BlePhase::Scanning;
        ++ble.revision;
        ble.device_count = 2;
        ble.devices[0].address = {0xA1, 0xA2, 0xA3, 0xA4, 0xA5, 0xA6};
        ble.devices[0].address_type = 1;
        ble.devices[0].rssi = -42;
        ble.devices[0].connectable = true;
        std::snprintf(ble.devices[0].name, sizeof(ble.devices[0].name), "TEST DEVICE ONE");
        ble.devices[1].address = {0xB1, 0xB2, 0xB3, 0xB4, 0xB5, 0xB6};
        ble.devices[1].rssi = -73;
        std::snprintf(ble.devices[1].name, sizeof(ble.devices[1].name), "TEST DEVICE TWO");
        std::snprintf(ble.message, sizeof(ble.message), "Synthetic TEST DEVICE scan fixture.");
        ui.update_ble(ble);
        auto* first_row = lv_obj_get_parent(find_label(overlay, "TEST DEVICE ONE"));
        auto* second_row = lv_obj_get_parent(find_label(overlay, "TEST DEVICE TWO"));
        assert(find_label(overlay, "A6:A5:A4:A3:A2:A1 / type 1 / -42 dBm"));
        assert(lv_obj_has_state(first_row, LV_STATE_DISABLED));
        lv_obj_send_event(first_row, LV_EVENT_CLICKED, nullptr);
        assert(inspect_events == 0);
        capture(argv[1], "ble-scanning");
        ui.next_screen(); // Hiding diagnostics must preserve an active transport.
        assert(ui.screen() == dpf::Screen::Dashboard && !visible(overlay) && disconnect_events == 0);
        ui.previous_screen();
        ui.toggle_settings_panel();
        click_label(ui.root(), "BLE DIAGNOSTICS");
        assert(visible(overlay) && scan_events == 1 && disconnect_events == 0);

        ble.phase = dpf::BlePhase::Idle;
        ++ble.revision;
        std::snprintf(ble.message, sizeof(ble.message), "Scan complete. Select a connectable device.");
        ui.update_ble(ble);
        assert(first_row == lv_obj_get_parent(find_label(overlay, "TEST DEVICE ONE")));
        assert(!lv_obj_has_state(first_row, LV_STATE_DISABLED));
        assert(lv_obj_has_state(second_row, LV_STATE_DISABLED));
        lv_obj_send_event(second_row, LV_EVENT_CLICKED, nullptr);
        assert(inspect_events == 0);
        capture(argv[1], "ble-results");

        ble.device_count = dpf::kBleDeviceCapacity;
        ble.devices_truncated = true;
        for (size_t i = 2; i < ble.devices.size(); ++i) {
            ble.devices[i] = ble.devices[0];
            ble.devices[i].address[0] = static_cast<uint8_t>(i);
            std::snprintf(ble.devices[i].name, sizeof(ble.devices[i].name),
                          "TEST DEVICE %02u", static_cast<unsigned>(i + 1));
        }
        ++ble.revision;
        ui.update_ble(ble);
        auto* devices = lv_obj_get_parent(first_row);
        assert(find_label(overlay, "TEST DEVICE 24"));
        assert(find_label(overlay, "DEVICE LIMIT 24 / additional devices omitted"));
        lv_obj_update_layout(overlay);
        assert(lv_obj_get_scroll_bottom(devices) > 0);
        lv_obj_scroll_to_y(devices, LV_COORD_MAX, LV_ANIM_OFF);
        capture(argv[1], "ble-devices-overflow");
        lv_obj_scroll_to_y(devices, 0, LV_ANIM_OFF);
        ble.device_count = 2;
        ble.devices_truncated = false;
        ++ble.revision;
        ui.update_ble(ble);

        // A new scan disables old rows before the queued command is processed.
        click_label(overlay, "SCAN (15s)");
        assert(scan_events == 2 && lv_obj_has_state(first_row, LV_STATE_DISABLED));
        ui.update_ble(ble); // Deliberately stale completed scan snapshot.
        assert(lv_obj_has_state(first_row, LV_STATE_DISABLED));
        lv_obj_send_event(first_row, LV_EVENT_CLICKED, nullptr);
        assert(inspect_events == 0);
        ble.phase = dpf::BlePhase::Scanning;
        ++ble.revision;
        ui.update_ble(ble);
        ble.phase = dpf::BlePhase::Idle;
        ++ble.revision;
        ui.update_ble(ble);
        // Each row owns a copy; mutating the caller's snapshot cannot change it.
        const auto expected_peer = ble.devices[0];
        ble.devices[0].address = {1, 2, 3, 4, 5, 6};
        std::snprintf(ble.devices[0].name, sizeof(ble.devices[0].name), "TEST MUTATED CALLER");
        lv_obj_send_event(first_row, LV_EVENT_CLICKED, nullptr);
        assert(inspect_events == 1 && last_peer.address == expected_peer.address);
        assert(std::strcmp(last_peer.name, "TEST DEVICE ONE") == 0);
        lv_obj_send_event(first_row, LV_EVENT_CLICKED, nullptr);
        assert(inspect_events == 1); // Connect is explicit and cannot be doubled.

        ble.devices[0] = expected_peer;
        ble.selected_index = 0;
        ble.phase = dpf::BlePhase::Discovering;
        ++ble.revision;
        ui.update_ble(ble);
        ble.phase = dpf::BlePhase::Ready;
        ++ble.revision;
        ble.attribute_count = 3;
        ble.attributes[0].kind = dpf::BleAttributeKind::Service;
        ble.attributes[0].start_handle = 1;
        ble.attributes[0].end_handle = 9;
        std::snprintf(ble.attributes[0].uuid, sizeof(ble.attributes[0].uuid), "1800");
        ble.attributes[1].kind = dpf::BleAttributeKind::Characteristic;
        ble.attributes[1].start_handle = 2;
        ble.attributes[1].value_handle = 3;
        ble.attributes[1].properties = 0x1A;
        std::snprintf(ble.attributes[1].uuid, sizeof(ble.attributes[1].uuid),
                      "12345678-1234-5678-9abc-123456789abc");
        ble.attributes[2] = ble.attributes[1];
        ble.attributes[2].start_handle = 4;
        ble.attributes[2].value_handle = 5;
        ble.attributes[2].properties = 0xFF;
        std::snprintf(ble.message, sizeof(ble.message), "Synthetic TEST DEVICE GATT fixture.");
        ui.update_ble(ble);
        assert(find_label(overlay, "TEST DEVICE ONE / GATT"));
        assert(find_label(overlay, "SERVICE 1800\nhandles 0x0001 - 0x0009"));
        assert(find_label(overlay,
            "CHARACTERISTIC\n12345678-1234-5678-9abc-123456789abc\ndecl 0x0002 / value 0x0003\nprops 0x1A / READ WRITE NOTIFY"));
        auto* attributes = lv_obj_get_parent(lv_obj_get_parent(find_label(overlay,
            "SERVICE 1800\nhandles 0x0001 - 0x0009")));
        lv_obj_update_layout(overlay);
        assert(lv_obj_get_scroll_bottom(attributes) > 0);
        capture(argv[1], "ble-gatt");

        ble.attributes_truncated = true;
        ble.devices_truncated = true;
        ble.attribute_count = dpf::kBleAttributeCapacity;
        for (size_t i = 3; i < ble.attributes.size(); ++i) ble.attributes[i] = ble.attributes[2];
        ++ble.revision;
        ui.update_ble(ble);
        assert(find_label(overlay, "DEVICE LIMIT 24 / ATTRIBUTE LIMIT 64"));
        lv_obj_scroll_to_y(attributes, LV_COORD_MAX, LV_ANIM_OFF);
        capture(argv[1], "ble-gatt-overflow");

        click_label(overlay, "DISCONNECT");
        assert(disconnect_events == 1);
        click_label(overlay, "DISCONNECT");
        assert(disconnect_events == 1); // Avoid duplicate stop requests.
        ble.phase = dpf::BlePhase::Error;
        ++ble.revision;
        std::snprintf(ble.message, sizeof(ble.message), "Authentication required. Automatic pairing is disabled.");
        ui.update_ble(ble);
        assert(find_label(overlay, "Authentication required. Automatic pairing is disabled."));
        capture(argv[1], "ble-error");
        click_label(overlay, "CLOSE");
        assert(disconnect_events == 2 && lv_obj_has_flag(overlay, LV_OBJ_FLAG_HIDDEN));
        auto* settings_panel = lv_obj_get_parent(find_label(ui.root(), "SETTINGS"));
        assert(!lv_obj_has_flag(settings_panel, LV_OBJ_FLAG_HIDDEN));
        assert(ui.screen() == dpf::Screen::History);
        // Closing a scan requests cancellation as well as closing a connection.
        ble.phase = dpf::BlePhase::Idle;
        ++ble.revision;
        ble.selected_index = -1;
        ui.update_ble(ble);
        click_label(ui.root(), "BLE DIAGNOSTICS");
        click_label(overlay, "SCAN (15s)");
        assert(scan_events == 3);
        click_label(overlay, "CLOSE");
        assert(disconnect_events == 3 && lv_obj_has_flag(overlay, LV_OBJ_FLAG_HIDDEN));
        // A configured adapter may reconnect without a catalog selection.
        ble.phase = dpf::BlePhase::Error;
        ble.device_count = 0;
        ble.attribute_count = 0;
        ++ble.revision;
        ui.update_ble(ble); // Acknowledge the preceding scan cancellation.
        ble.phase = dpf::BlePhase::Starting;
        ++ble.revision;
        ui.update_ble(ble);
        click_label(ui.root(), "BLE DIAGNOSTICS");
        auto* disconnect = lv_obj_get_parent(find_label(overlay, "DISCONNECT"));
        assert(!lv_obj_has_state(disconnect, LV_STATE_DISABLED));
        click_label(overlay, "DISCONNECT");
        assert(disconnect_events == 4 && lv_obj_has_state(disconnect, LV_STATE_DISABLED));
        ++ble.revision;
        ui.update_ble(ble); // An in-flight reconnect must not acknowledge stop.
        click_label(overlay, "DISCONNECT");
        assert(disconnect_events == 4 && lv_obj_has_state(disconnect, LV_STATE_DISABLED));
        ui.toggle_settings_panel();
        click_label(ui.root(), "DONE");
        ui.next_screen();
        assert(ui.screen() == dpf::Screen::Dashboard);
        ui.update(monitor.snapshot(history_time), history_time, "HISTORY NOT SAVED");
        assert(!visible(find_label(ui.root(), "HISTORY NOT SAVED")));
        capture(argv[1], "dashboard-storage-error");
        ui.toggle_settings_panel();
        assert(visible(find_label(ui.root(), "HISTORY NOT SAVED")));
        capture(argv[1], "settings-storage-error");
        // A saved minimum brightness must survive opening settings and changing
        // only night mode. The core contract accepts the complete 1–100 range.
        assert(monitor.set_settings({1, false}));
        ui.update(monitor.snapshot(history_time), history_time);
        assert(lv_slider_get_min_value(slider) == 1);
        assert(lv_slider_get_value(slider) == 1);
        lv_obj_add_state(night, LV_STATE_CHECKED);
        lv_obj_send_event(night, LV_EVENT_VALUE_CHANGED, nullptr);
        assert(last_settings.brightness == 1 && last_settings.night_mode);
        ui.next_screen();
        assert(ui.screen() == dpf::Screen::Details && !visible(settings_panel));
        ui.toggle_settings_panel();
        assert(visible(settings_panel));
        assert(lv_slider_get_value(slider) == 1 && lv_obj_has_state(night, LV_STATE_CHECKED));
        click_label(ui.root(), "Power");
        assert(!find_label(battery_body, "Sleep on battery"));
        assert(find_label(battery_body, "Same timer on USB and battery"));
        assert(find_label(battery_body, "PARK NOW"));
        auto* no_data_timer = lv_obj_get_parent(find_label(battery_body, "3 min"));
        for (const char* value : {"3 min", "4 min", "5 min", "10 min", "15 min", "30 min", "1 h"}) {
            click_label(no_data_timer, value);
            assert(last_preferences.battery_sleep_seconds == 30);
        }
        assert(find_label(no_data_timer, "2 h") && last_preferences.no_data_sleep_minutes == 120);
        const auto saved_timers = dpf::encode_preferences(last_preferences);
        dpf::Preferences restored_timers;
        assert(dpf::decode_preferences(saved_timers.data(), saved_timers.size(), restored_timers));
        assert(restored_timers == last_preferences);
        lv_obj_scroll_to_y(battery_body, 0, LV_ANIM_OFF);
        capture(argv[1], "settings-power");
        click_label(no_data_timer, "2 h");
        click_label(no_data_timer, "2 min");
        assert(find_label(no_data_timer, "3 min") && last_preferences.battery_sleep_seconds == 30);
        ui.toggle_settings_panel();
        assert(!visible(settings_panel));
        assert_field_labels(ui.root());
    }
    {
        dpf::Ui ui;
        ui.create(lv_screen_active(), {});
        ui.update({}, 0);
        struct Pointer { lv_point_t point{}; lv_indev_state_t state = LV_INDEV_STATE_RELEASED; } pointer;
        auto* input = lv_indev_create();
        lv_indev_set_type(input, LV_INDEV_TYPE_POINTER);
        lv_indev_set_display(input, display);
        lv_indev_set_mode(input, LV_INDEV_MODE_EVENT);
        lv_indev_set_user_data(input, &pointer);
        lv_indev_set_read_cb(input, [](lv_indev_t* dev, lv_indev_data_t* data) {
            const auto& p = *static_cast<Pointer*>(lv_indev_get_user_data(dev));
            data->point = p.point; data->state = p.state;
        });
        const auto point = [&](int x, int y, bool down) {
            pointer.point = {x,y}; pointer.state = down ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
            ticks += 20; lv_indev_read(input); lv_timer_handler();
        };
        const auto swipe = [&](bool left, int y) {
            lv_obj_update_layout(ui.root());
            const int x = left ? 360 : 100, step = left ? -35 : 35;
            point(x, y, true);
            for (int i=1; i<=6; ++i) point(x + step*i, y, true);
            point(x + step*6, y, false);
        };
        swipe(true, 90);
        assert(ui.screen() == dpf::Screen::Details);
        swipe(true, 310);
        assert(ui.screen() == dpf::Screen::Regeneration);
        swipe(true, 310);
        assert(ui.screen() == dpf::Screen::History);
        swipe(true, 310);
        assert(ui.screen() == dpf::Screen::Dashboard);
        swipe(false, 90);
        assert(ui.screen() == dpf::Screen::History);
        ui.show(dpf::Screen::Dashboard);
        // A swipe beginning on a tile must consume the eventual click.
        swipe(true, 90); ui.show(dpf::Screen::Dashboard);
        assert(!find_label(ui.root(), "CHOOSE TILE 1") && !find_label(ui.root(), "CHOOSE TILE 2"));
        ui.toggle_settings_panel();
        swipe(true, 130);
        assert(ui.screen() == dpf::Screen::Dashboard && visible(find_label(ui.root(), "SETTINGS")));
        click_label(ui.root(), "OBD");
        click_label(ui.root(), "BLE DIAGNOSTICS");
        swipe(true, 130);
        assert(ui.screen() == dpf::Screen::Dashboard);
        // The BLE overlay has its own close path and cannot navigate pages.
        assert(visible(find_label(ui.root(), "SCAN (15s)")));
        click_label(ui.root(), "CLOSE");
        ui.toggle_settings_panel();
        point(100, 90, true); point(100,90,false);
        assert(visible(find_label(ui.root(), "CHOOSE TILE 1")));
        swipe(true, 130);
        assert(ui.screen() == dpf::Screen::Dashboard && visible(find_label(ui.root(), "CHOOSE TILE 1")));
        click_label(ui.root(), "CANCEL");
        point(100,300,true); point(100,260,true); point(100,220,true); point(100,180,false);
        assert(ui.screen() == dpf::Screen::Dashboard); // Vertical gesture is not navigation.
        dpf::Monitor history;
        dpf::DemoSource source;
        for (uint64_t now=0; now<=7200000; now+=1000) history.ingest(source.sample(now));
        ui.update(history.snapshot(7200000), 7200000);
        ui.show(dpf::Screen::History);
        lv_obj_update_layout(ui.root());
        auto* history_page = lv_obj_get_parent(lv_obj_get_parent(find_label(ui.root(), "AVG. COMPLETE INTERVAL")));
        auto* list = lv_obj_get_child(history_page, 1);
        point(200,380,true); point(200,340,true); point(200,300,true); point(200,260,true); point(200,220,false);
        assert(ui.screen() == dpf::Screen::History && lv_obj_get_scroll_y(list)>0);
        swipe(true, 250);
        assert(ui.screen() == dpf::Screen::Dashboard); // Also works over populated history rows.
        // Feed physical positions of a left swipe and a tile tap in each turn.
        for (const auto rotation : {LV_DISPLAY_ROTATION_90, LV_DISPLAY_ROTATION_180, LV_DISPLAY_ROTATION_270}) {
            lv_display_set_rotation(display, rotation);
            const auto rotated_point = [&](int x, int y, bool down) {
                switch (rotation) {
                case LV_DISPLAY_ROTATION_90: point(y, 479 - x, down); break;
                case LV_DISPLAY_ROTATION_180: point(479 - x, 479 - y, down); break;
                case LV_DISPLAY_ROTATION_270: point(479 - y, x, down); break;
                default: break;
                }
            };
            lv_obj_update_layout(ui.root());
            for (int i = 0; i <= 6; ++i) rotated_point(360 - 35 * i, 90, true);
            rotated_point(150, 90, false);
            assert(ui.screen() == dpf::Screen::Details);
            ui.show(dpf::Screen::Dashboard);
            lv_obj_update_layout(ui.root());
            rotated_point(100, 90, true);
            rotated_point(100, 90, false);
            assert(visible(find_label(ui.root(), "CHOOSE TILE 1")));
            click_label(ui.root(), "CANCEL");
        }
        lv_display_set_rotation(display, LV_DISPLAY_ROTATION_0);
        lv_indev_delete(input);
    }
    lv_display_delete(display);
    lv_deinit();
    std::puts("PASS: fullscreen field UI, hardware navigation, settings, BLE callbacks, stale selection, GATT, errors, preferences, sound, adapter test, lazy rows and rendering");
}
