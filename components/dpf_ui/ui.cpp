#include "dpf/ui.hpp"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace dpf {
namespace {
constexpr uint32_t bg = 0x000000;
constexpr uint32_t panel = 0x111820;
constexpr uint32_t line = 0x25313E;
constexpr uint32_t white = 0xECF3FA;
constexpr uint32_t muted = 0x8B9DAF;
constexpr uint32_t blue = 0x65ADFF;
constexpr uint32_t amber = 0xF4BA63;
constexpr uint32_t mint = 0x75C9B0;
constexpr uint32_t selection = 0x1E4262;
constexpr const char* metric_titles[] = {
    "CALCULATED SOOT", "MEASURED SOOT", "DPF TEMPERATURE", "DIFF. PRESSURE",
    "SINCE LAST REGEN", "REGENERATION", "OBSERVED DURATION", "AVG. INTERVAL",
    "SOOT CHANGE", "SOOT LOAD", "DPF OUTLET TEMP", "TIME SINCE REGEN", "OIL ASH",
    "LOW PRESSURE EGR", "POST INJECTION 1", "POST INJECTION 2", "POST INJECTION 3",
    "ODOMETER", "SOOT RATE", "AVG. ECU RESPONSE"};
static_assert(std::size(metric_titles) == static_cast<size_t>(DashboardMetric::Count));

struct ReadingStyle {
    const char* format;
    const char* unavailable = "";
};
constexpr ReadingStyle reading_styles[] = {
    {"%.1f g"}, {"%.1f g"}, {"%.0f °C"}, {"%.0f mbar"}, {"%.0f km"},
    {"%.1f °C"}, {"%.2f min"}, {"~%.2f g"}, {"%.2f%%", "SOURCE NEEDED"},
    {"%.2f mg/str", "ECU CHECK NEEDED"}, {"%.2f mg/str", "ECU CHECK NEEDED"},
    {"%.2f mg/str", "ECU CHECK NEEDED"}, {"~%.0f km", "ECU CHECK NEEDED"},
};
static_assert(std::size(reading_styles) == kDetailCount);
static_assert(static_cast<size_t>(DashboardMetric::Distance) + 1 == kPrimaryDetails);

std::optional<size_t> reading_index(DashboardMetric metric) {
    if (metric <= DashboardMetric::Distance) return static_cast<size_t>(metric);
    if (metric >= DashboardMetric::OutletTemperature && metric <= DashboardMetric::Odometer)
        return kPrimaryDetails + static_cast<size_t>(metric) - static_cast<size_t>(DashboardMetric::OutletTemperature);
    return std::nullopt;
}

constexpr int32_t page_inset = 12;
constexpr int32_t screen_width = 480;
constexpr uint32_t slide_duration_ms = 220;
constexpr int history_row_height = 102;
constexpr int history_row_stride = 108;
constexpr int history_view_height = 338;
// Navigation order is independent of page storage and USB status screen IDs.
constexpr std::array navigation_order{Screen::Dashboard, Screen::Details, Screen::Regeneration, Screen::History};

Screen adjacent_screen(Screen screen, size_t offset) {
    const auto current = std::find(navigation_order.begin(), navigation_order.end(), screen);
    const auto index = static_cast<size_t>(current - navigation_order.begin());
    return navigation_order[(index + offset) % navigation_order.size()];
}

bool same_history_record(const Record& a, const Record& b) {
    return a.id == b.id && a.outcome == b.outcome && a.duration_ms == b.duration_ms &&
        a.distance_at_end_km == b.distance_at_end_km && a.interval_km == b.interval_km &&
        a.candidate_odometer_km == b.candidate_odometer_km;
}

// Color roles are shared by the pages and overlays. LVGL inherits the filter
// from the root, so it also applies to rows created after a theme change.
lv_color_t light_color(const lv_color_filter_dsc_t*, lv_color_t color, lv_opa_t) {
    switch (lv_color_to_u32(color) & 0xFFFFFFu) {
    case bg: return lv_color_hex(0xE9EEF4);
    case panel: return lv_color_hex(0xFFFFFF);
    case line: return lv_color_hex(0xC8D4E1);
    case white: return lv_color_hex(0x13263A);
    case muted: return lv_color_hex(0x52667C);
    case blue: return lv_color_hex(0x12579C);
    case amber: return lv_color_hex(0x95500B);
    case mint: return lv_color_hex(0x126951);
    case selection: return lv_color_hex(0xDCEBFB);
    default: return color;
    }
}

void base(lv_obj_t* obj, int x, int y, int w, int h, uint32_t color) {
    lv_obj_remove_style_all(obj);
    lv_obj_set_pos(obj, x, y);
    lv_obj_set_size(obj, w, h);
    lv_obj_set_style_bg_color(obj, lv_color_hex(color), 0);
    lv_obj_set_style_bg_opa(obj, LV_OPA_COVER, 0);
    lv_obj_set_style_text_color(obj, lv_color_hex(white), 0);
    lv_obj_set_style_text_font(obj, &lv_font_montserrat_14, 0);
    lv_obj_remove_flag(obj, LV_OBJ_FLAG_SCROLLABLE);
}

lv_obj_t* card(lv_obj_t* parent, int x, int y, int w, int h) {
    auto* obj = lv_obj_create(parent);
    base(obj, x, y, w, h, panel);
    lv_obj_set_style_radius(obj, 12, 0);
    lv_obj_set_style_border_width(obj, 1, 0);
    lv_obj_set_style_border_color(obj, lv_color_hex(line), 0);
    return obj;
}

lv_obj_t* text(lv_obj_t* parent, const char* value, int x, int y, int w,
               const lv_font_t* font, uint32_t color = white) {
    auto* label = lv_label_create(parent);
    lv_label_set_text(label, value);
    lv_obj_set_pos(label, x, y);
    lv_obj_set_width(label, w);
    lv_label_set_long_mode(label, LV_LABEL_LONG_CLIP);
    lv_obj_set_style_text_font(label, font, 0);
    lv_obj_set_style_text_color(label, lv_color_hex(color), 0);
    return label;
}

lv_obj_t* button(lv_obj_t* parent, const char* value, int x, int y, int w, int h,
                 const lv_font_t* font = &lv_font_montserrat_14, uint32_t color = muted) {
    auto* obj = lv_button_create(parent);
    base(obj, x, y, w, h, panel);
    lv_obj_set_style_radius(obj, 8, 0);
    lv_obj_set_style_bg_color(obj, lv_color_hex(line), LV_STATE_PRESSED);
    auto* label = text(obj, value, 0, 0, w, font, color);
    lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(label, LV_ALIGN_CENTER, 0, 0);
    return obj;
}

void metric_text(lv_obj_t* label, const Metric& metric, uint64_t now, bool connected,
                 const char* format, uint64_t max_age = kMaxAgeMs, double max_magnitude = 99999) {
    if (!connected || metric.quality(now, max_age) != Quality::Valid || std::abs(metric.value) > max_magnitude) {
        lv_label_set_text(label, "--");
        lv_obj_set_style_text_color(label, lv_color_hex(muted), 0);
        return;
    }
    char buffer[32];
    std::snprintf(buffer, sizeof(buffer), format, metric.value);
    lv_label_set_text(label, buffer);
    lv_obj_set_style_text_color(label, lv_color_hex(white), 0);
}

void fit_value(lv_obj_t* label) {
    const char* value = lv_label_get_text(label);
    const auto length = static_cast<uint32_t>(std::strlen(value));
    for (const auto* font : {&lv_font_montserrat_48, &lv_font_montserrat_40, &lv_font_montserrat_32,
                             &lv_font_montserrat_28}) {
        if (lv_text_get_width(value, length, font, 0) <= lv_obj_get_style_width(label, 0)) {
            lv_obj_set_style_text_font(label, font, 0);
            return;
        }
    }
    lv_obj_set_style_text_font(label, &lv_font_montserrat_24, 0);
}

const char* outcome_text(Outcome outcome) {
    switch (outcome) {
    case Outcome::Complete: return "COMPLETE";
    case Outcome::Partial: return "PARTIAL START";
    case Outcome::Uncertain: return "DATA GAP";
    case Outcome::Interrupted: return "INTERRUPTED";
    }
    return "UNKNOWN";
}

void time_text(char* buffer, size_t size, uint64_t milliseconds) {
    const auto seconds = milliseconds / 1000;
    if (seconds > 599999) std::snprintf(buffer, size, ">9999 min");
    else std::snprintf(buffer, size, "%02llu:%02llu",
                       static_cast<unsigned long long>(seconds / 60),
                       static_cast<unsigned long long>(seconds % 60));
}

const char* ble_phase_text(BlePhase phase) {
    switch (phase) {
    case BlePhase::Unavailable: return "BLE UNAVAILABLE";
    case BlePhase::Starting: return "BLE STARTING";
    case BlePhase::Idle: return "BLE IDLE";
    case BlePhase::Scanning: return "SCANNING / 15 SECONDS";
    case BlePhase::Connecting: return "CONNECTING / 10 SECOND TIMEOUT";
    case BlePhase::Discovering: return "DISCOVERING GATT PROFILE";
    case BlePhase::Ready: return "GATT DISCOVERY COMPLETE";
    case BlePhase::Error: return "BLE ERROR";
    }
    return "BLE UNKNOWN";
}

void enabled(lv_obj_t* object, bool enable) {
    if (enable) lv_obj_remove_state(object, LV_STATE_DISABLED);
    else lv_obj_add_state(object, LV_STATE_DISABLED);
    lv_obj_set_style_opa(object, enable ? LV_OPA_COVER : LV_OPA_50, 0);
}

void scroll_view(lv_obj_t* object) {
    base(object, 20, 232, 440, 206, bg);
    lv_obj_add_flag(object, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(object, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(object, LV_SCROLLBAR_MODE_AUTO);
    lv_obj_set_style_width(object, 3, LV_PART_SCROLLBAR);
    lv_obj_set_style_bg_color(object, lv_color_hex(blue), LV_PART_SCROLLBAR);
}

void ble_properties(char* buffer, size_t size, uint8_t properties) {
    const char* names[] = {"BCAST", "READ", "WRITE_NR", "WRITE", "NOTIFY", "INDICATE", "SIGNED", "EXT"};
    size_t used = 0;
    buffer[0] = '\0';
    for (unsigned bit = 0; bit < 8; ++bit) {
        if (!(properties & (1u << bit))) continue;
        const int written = std::snprintf(buffer + used, size - used, "%s%s", used ? " " : "", names[bit]);
        if (written < 0 || static_cast<size_t>(written) >= size - used) break;
        used += static_cast<size_t>(written);
    }
    if (!properties) std::snprintf(buffer, size, "NONE");
}
}  // namespace

Ui::~Ui() {
    if (!root_) return;
    lv_anim_delete(this, slide_frame);
    lv_obj_delete(root_);
}

void Ui::create(lv_obj_t* parent, UiActions actions) {
    actions_ = actions;
    lv_color_filter_dsc_init(&light_palette_, light_color);
    root_ = lv_obj_create(parent);
    base(root_, 0, 0, 480, 480, bg);
    lv_obj_remove_flag(root_, LV_OBJ_FLAG_GESTURE_BUBBLE);
    lv_obj_add_event_cb(root_, swipe, LV_EVENT_GESTURE, this);
    for (auto& page : pages_) {
        page = lv_obj_create(root_);
        base(page, page_inset, page_inset, screen_width - 2 * page_inset, 456, bg);
    }
    make_grid(tiles_, Screen::Dashboard);
    auto* dashboard = pages_[static_cast<size_t>(Screen::Dashboard)];
    dashboard_status_ = card(dashboard, 76, 426, 304, 28);
    lv_obj_remove_flag(dashboard_status_, LV_OBJ_FLAG_CLICKABLE);
    dashboard_status_label_ = text(dashboard_status_, "", 0, 0, 300, &lv_font_montserrat_16);
    lv_obj_remove_flag(dashboard_status_label_, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_text_align(dashboard_status_label_, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(dashboard_status_label_, LV_ALIGN_CENTER, 0, 0);
    lv_obj_add_flag(dashboard_status_, LV_OBJ_FLAG_HIDDEN);
    make_regeneration();
    make_history();
    make_ble();
    refresh_theme();
    show(Screen::Dashboard);
}

void Ui::make_grid(std::array<Tile, 6>& grid, Screen screen) {
    auto* page = pages_[static_cast<size_t>(screen)];
    const bool secondary = screen == Screen::Details;
    for (size_t i = 0; i < grid.size(); ++i) {
        auto& tile = grid[i];
        tile.owner = this;
        tile.index = i;
        tile.screen = screen;
        tile.object = card(page, static_cast<int>(i % 2) * 231,
                           static_cast<int>(i / 2) * 154, 225, 148);
        lv_obj_set_style_radius(tile.object, 24, 0);
        lv_obj_add_flag(tile.object, LV_OBJ_FLAG_CLICKABLE);
        tile.title = text(tile.object, metric_titles[i], 16, 16, 193, &lv_font_montserrat_20, muted);
        lv_label_set_long_mode(tile.title, LV_LABEL_LONG_WRAP);
        lv_obj_set_height(tile.title, 52);
        tile.value = text(tile.object, "--", 16, secondary ? 64 : 74, 193, &lv_font_montserrat_48);
        if (secondary) tile.extrema = text(tile.object, "", 16, 124, 193, &lv_font_montserrat_14, muted);
        lv_obj_add_event_cb(tile.object, open_tile, LV_EVENT_CLICKED, &tile);
    }
}

void Ui::update_dashboard_link(DashboardLink link) {
    if (dashboard_link_ == link) return;
    dashboard_link_ = link;
    refresh_dashboard_link();
}

void Ui::refresh_dashboard_link() {
    if (!dashboard_status_) return;
    const auto& sample = snapshot_.sample;
    bool fresh = false, stale = false;
    if (sample.connected) {
        for (size_t i = 0; i < kPrimaryDetails; ++i) {
            const auto quality = sample.detail(static_cast<DetailMetric>(i)).quality(now_ms_);
            fresh |= quality == Quality::Valid;
            stale |= quality == Quality::Stale;
        }
    }
    const char* message = nullptr;
    if (!fresh) {
        switch (dashboard_link_) {
        case DashboardLink::Hidden: break;
        case DashboardLink::BluetoothUnavailable: message = "BLUETOOTH UNAVAILABLE"; break;
        case DashboardLink::NoAdapter: message = "SELECT VGATE IN SETTINGS"; break;
        case DashboardLink::Paused: message = "VEHICLE MONITORING PAUSED"; break;
        case DashboardLink::Connecting: message = "CONNECTING TO VGATE"; break;
        case DashboardLink::AdapterReady:
            message = stale ? "VEHICLE DATA NOT UPDATING" : "WAITING FOR VEHICLE DATA";
            break;
        }
    }
    if (!message) {
        if (!lv_obj_has_flag(dashboard_status_, LV_OBJ_FLAG_HIDDEN))
            lv_obj_add_flag(dashboard_status_, LV_OBJ_FLAG_HIDDEN);
        return;
    }
    if (std::strcmp(lv_label_get_text(dashboard_status_label_), message) != 0)
        lv_label_set_text_static(dashboard_status_label_, message);
    if (lv_obj_has_flag(dashboard_status_, LV_OBJ_FLAG_HIDDEN))
        lv_obj_remove_flag(dashboard_status_, LV_OBJ_FLAG_HIDDEN);
}

void Ui::refresh_dashboard() {
    refresh_grid(tiles_, preferences_.dashboard);
    if (details_tiles_.front().object) refresh_grid(details_tiles_, preferences_.details);
}

void Ui::refresh_grid(std::array<Tile, 6>& grid, const std::array<DashboardMetric, 6>& selection) {
    const auto& s = snapshot_;
    const auto& sample = s.sample;
    const bool fresh = s.regeneration != RegenStatus::Unknown && sample.regeneration_fresh(now_ms_);
    for (size_t i = 0; i < grid.size(); ++i) {
        auto& tile = grid[i];
        const auto metric = selection[i];
        auto* value = tile.value;
        lv_label_set_text(tile.title, metric_titles[static_cast<size_t>(metric)]);
        lv_label_set_text(value, "--");
        lv_obj_set_style_text_color(value, lv_color_hex(muted), 0);
        if (tile.extrema) lv_label_set_text(tile.extrema, "");
        if (const auto index = reading_index(metric)) {
            const auto& reading = sample.detail(static_cast<DetailMetric>(*index));
            const auto& style = reading_styles[*index];
            const auto age = metric == DashboardMetric::OilAsh ? kOilAshMaxAgeMs :
                *index >= kPrimaryDetails ? kAdditionalMetricMaxAgeMs : kMaxAgeMs;
            const auto max_magnitude = metric == DashboardMetric::Odometer ? 9999999 : 99999;
            metric_text(value, reading, now_ms_, sample.connected, style.format, age, max_magnitude);
            if (tile.extrema) {
                const auto& bounds = sample.detail_ranges[*index];
                if (!sample.connected || reading.quality(now_ms_, age) != Quality::Valid)
                    lv_label_set_text(tile.extrema, style.unavailable);
                else if (metric != DashboardMetric::Odometer && bounds.available)
                    lv_label_set_text_fmt(tile.extrema, "MIN %.1f  MAX %.1f", bounds.minimum, bounds.maximum);
            }
            fit_value(value);
            continue;
        }
        switch (metric) {
        case DashboardMetric::Regeneration:
            if (fresh) {
                lv_label_set_text(value, s.regeneration == RegenStatus::Active ? "ACTIVE" : "INACTIVE");
                lv_obj_set_style_text_color(value, lv_color_hex(s.regeneration == RegenStatus::Active ? amber : mint), 0);
            }
            break;
        case DashboardMetric::Duration:
            if (fresh && s.pending) {
                char duration[24]; time_text(duration, sizeof(duration), s.duration_ms);
                lv_label_set_text(value, duration);
                lv_obj_set_style_text_color(value, lv_color_hex(white), 0);
            }
            break;
        case DashboardMetric::AverageInterval:
            if (fresh && s.average_interval_km && std::isfinite(*s.average_interval_km) &&
                *s.average_interval_km >= 0 && *s.average_interval_km <= 99999) {
                lv_label_set_text_fmt(value, s.sample.experimental ? "~%.0f km" : "%.0f km", *s.average_interval_km);
                lv_obj_set_style_text_color(value, lv_color_hex(white), 0);
            }
            break;
        case DashboardMetric::SootDelta:
            if (fresh && s.regeneration == RegenStatus::Active && s.soot_delta_g &&
                std::isfinite(*s.soot_delta_g) && std::abs(*s.soot_delta_g) <= 99999) {
                lv_label_set_text_fmt(value, "%+.1f g", *s.soot_delta_g);
                lv_obj_set_style_text_color(value, lv_color_hex(white), 0);
            }
            break;
        case DashboardMetric::SootLoad:
            metric_text(value, s.sample.soot_load(now_ms_), now_ms_, s.sample.connected, "~%.0f%%");
            break;
        case DashboardMetric::SootRate:
            metric_text(value, sample.soot_rate_g_per_min, now_ms_, sample.connected, "%+.2f g/min");
            break;
        case DashboardMetric::ResponseLatency:
            metric_text(value, sample.mean_response_ms, now_ms_, sample.connected, "%.1f ms");
            break;
        default: break;
        }
        fit_value(value);
    }
}

void Ui::make_regeneration() {
    auto* page = pages_[1];
    auto* hero = card(page, 0, 0, 456, 324);
    lv_obj_set_style_radius(hero, 24, 0);
    auto* title = text(hero, "DPF REGENERATION", 12, 31, 430, &lv_font_montserrat_20, muted);
    lv_obj_set_style_text_align(title, LV_TEXT_ALIGN_CENTER, 0);
    regen_load_ = text(hero, "SOOT LOAD  --", 12, 66, 430, &lv_font_montserrat_24, blue);
    lv_obj_set_style_text_align(regen_load_, LV_TEXT_ALIGN_CENTER, 0);
    regen_icon_ = lv_obj_create(hero);
    regen_icon_color_ = muted;
    base(regen_icon_, 83, 107, 288, 112, panel);
    lv_obj_set_style_bg_opa(regen_icon_, LV_OPA_TRANSP, 0);
    lv_obj_remove_flag(regen_icon_, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(regen_icon_, draw_regeneration_icon, LV_EVENT_DRAW_MAIN, this);
    regen_status_ = text(hero, "UNKNOWN", 12, 245, 430, &lv_font_montserrat_40, muted);
    lv_obj_set_style_text_align(regen_status_, LV_TEXT_ALIGN_CENTER, 0);
    observation_ = text(hero, "WAITING FOR ECU", 12, 298, 430, &lv_font_montserrat_16, muted);
    lv_obj_set_style_text_align(observation_, LV_TEXT_ALIGN_CENTER, 0);

    const auto metric = [page](int x, const char* title, const char* empty) {
        auto* tile = card(page, x, 334, 148, 122);
        lv_obj_set_style_radius(tile, 24, 0);
        auto* name = text(tile, title, 4, 20, 138, &lv_font_montserrat_16, muted);
        auto* value = text(tile, empty, 4, 53, 138, &lv_font_montserrat_32);
        lv_obj_set_style_text_align(name, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_set_style_text_align(value, LV_TEXT_ALIGN_CENTER, 0);
        return value;
    };
    duration_ = metric(0, "ELAPSED", "--:--");
    regen_temperature_ = metric(154, "DPF TEMP", "--");
    soot_delta_ = metric(308, "SOOT CHANGE", "--");
}

void Ui::draw_regeneration_icon(lv_event_t* event) {
    auto& ui = *static_cast<Ui*>(lv_event_get_user_data(event));
    auto* layer = lv_event_get_layer(event);
    lv_area_t area;
    lv_obj_get_coords(ui.regen_icon_, &area);
    const auto color = [&](uint32_t value) {
        lv_style_value_t input{};
        input.color = lv_color_hex(value);
        return lv_obj_style_apply_color_filter(ui.regen_icon_, LV_PART_MAIN, input).color;
    };
    const auto accent = color(ui.regen_icon_color_);
    const auto draw = [&](int x, int y, int width, int height, int radius, lv_color_t fill, bool outline) {
        lv_draw_rect_dsc_t rect;
        lv_draw_rect_dsc_init(&rect);
        rect.bg_color = fill;
        rect.radius = radius;
        rect.border_width = outline ? 3 : 0;
        rect.border_color = accent;
        const lv_area_t bounds{area.x1 + x, area.y1 + y, area.x1 + x + width - 1, area.y1 + y + height - 1};
        lv_draw_rect(layer, &rect, &bounds);
    };
    const auto body = lv_color_mix(accent, color(panel), LV_OPA_10);
    draw(0, 37, 288, 38, 4, body, true);
    draw(35, 6, 218, 100, 24, body, true);
    for (int column = 0; column < 10; ++column) {
        const auto cell = column < ui.regen_icon_progress_ ? color(mint) : accent;
        for (int row = 0; row < 3; ++row)
            draw(62 + 17 * column, 26 + 22 * row, 12, 16, 3, cell, false);
    }
}

void Ui::make_history() {
    auto* page = pages_[2];
    auto* summary = card(page, 0, 0, 456, 112);
    lv_obj_set_style_radius(summary, 24, 0);
    text(summary, "AVG. COMPLETE INTERVAL", 18, 18, 420, &lv_font_montserrat_16, muted);
    average_ = text(summary, "-- km", 18, 52, 300, &lv_font_montserrat_40);
    record_count_ = text(summary, "", 326, 62, 112, &lv_font_montserrat_28, blue);
    lv_label_set_text_fmt(record_count_, "0 / %u", static_cast<unsigned>(kHistoryCapacity));
    lv_obj_set_style_text_align(record_count_, LV_TEXT_ALIGN_RIGHT, 0);
    history_list_ = lv_obj_create(page);
    base(history_list_, 0, 118, 456, history_view_height, bg);
    lv_obj_add_flag(history_list_, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(history_list_, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(history_list_, LV_SCROLLBAR_MODE_AUTO);
    lv_obj_set_style_width(history_list_, 3, LV_PART_SCROLLBAR);
    lv_obj_set_style_bg_color(history_list_, lv_color_hex(blue), LV_PART_SCROLLBAR);
    history_extent_ = lv_obj_create(history_list_);
    base(history_extent_, 0, 0, 1, 1, bg);
    lv_obj_set_style_bg_opa(history_extent_, LV_OPA_TRANSP, 0);
    lv_obj_remove_flag(history_extent_, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(history_list_, scroll_history, LV_EVENT_SCROLL, this);
    empty_ = lv_obj_create(page);
    base(empty_, 0, 118, 456, 338, bg);
    auto* title = text(empty_, "No cycles yet", 0, 112, 456, &lv_font_montserrat_28);
    lv_obj_set_style_text_align(title, LV_TEXT_ALIGN_CENTER, 0);
    auto* hint = text(empty_, "Observed cycles appear here.", 0, 166, 456,
                      &lv_font_montserrat_16, muted);
    lv_obj_set_style_text_align(hint, LV_TEXT_ALIGN_CENTER, 0);
}

void Ui::refresh_history() {
    const auto& s = snapshot_;
    if (s.average_interval_km && std::isfinite(*s.average_interval_km) &&
        *s.average_interval_km >= 0 && *s.average_interval_km <= 99999) {
        lv_label_set_text_fmt(average_, s.sample.experimental ? "~%.0f km" : "%.0f km", *s.average_interval_km);
    } else lv_label_set_text(average_, "-- km");
    lv_label_set_text_fmt(record_count_, "%u / %u", static_cast<unsigned>(s.history.count),
        static_cast<unsigned>(kHistoryCapacity));
    if (s.history.count) lv_obj_add_flag(empty_, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_remove_flag(empty_, LV_OBJ_FLAG_HIDDEN);
    const int extent = static_cast<int>(s.history.count) * history_row_stride;
    lv_obj_set_height(history_extent_, std::max(extent, 1));
    const int bottom = std::max(0, extent - history_view_height);
    if (lv_obj_get_scroll_y(history_list_) > bottom) lv_obj_scroll_to_y(history_list_, bottom, LV_ANIM_OFF);
    first_history_index_ = kHistoryCapacity;
    refresh_history_rows();
    history_dirty_ = false;
}

void Ui::refresh_history_rows() {
    const auto& history = snapshot_.history;
    const auto scroll = std::max<int32_t>(0, lv_obj_get_scroll_y(history_list_));
    const auto first = std::min(static_cast<size_t>(scroll / history_row_stride),
        history.count ? history.count - 1 : 0);
    if (first == first_history_index_) return;
    first_history_index_ = first;
    for (size_t i = 0; i < rows_.size(); ++i) {
        const auto index = first + i;
        if (index >= history.count) {
            if (rows_[i]) lv_obj_add_flag(rows_[i], LV_OBJ_FLAG_HIDDEN);
            continue;
        }
        const auto y = static_cast<int>(index) * history_row_stride;
        if (!rows_[i]) {
            rows_[i] = card(history_list_, 0, y, 448, history_row_height);
            lv_obj_set_style_radius(rows_[i], 24, 0);
            row_titles_[i] = text(rows_[i], "", 16, 11, 416, &lv_font_montserrat_16, muted);
            row_values_[i] = text(rows_[i], "", 16, 37, 416, &lv_font_montserrat_20);
            row_odometer_[i] = text(rows_[i], "", 16, 70, 416, &lv_font_montserrat_20);
        } else lv_obj_set_y(rows_[i], y);
        lv_obj_remove_flag(rows_[i], LV_OBJ_FLAG_HIDDEN);
        const auto& record = history.records[index];
        lv_label_set_text_fmt(row_titles_[i], "#%lu / %s",
            static_cast<unsigned long>(record.id), outcome_text(record.outcome));
        lv_obj_set_style_text_color(row_titles_[i], lv_color_hex(record.outcome == Outcome::Complete ? muted : amber), 0);
        char duration[24];
        time_text(duration, sizeof(duration), record.duration_ms);
        if (record.interval_km && std::isfinite(*record.interval_km) &&
            *record.interval_km >= 0 && *record.interval_km <= 99999) {
            lv_label_set_text_fmt(row_values_[i], record.distance_at_end_km ? "%s  /  INTERVAL %.1f km" : "%s  /  INTERVAL ~%.1f km",
                duration, *record.interval_km);
        } else lv_label_set_text_fmt(row_values_[i], "%s  /  INTERVAL --", duration);
        if (record.distance_at_end_km && std::isfinite(*record.distance_at_end_km) &&
            *record.distance_at_end_km >= 0 && *record.distance_at_end_km <= kMaxOdometerKm) {
            lv_label_set_text_fmt(row_odometer_[i], "ODOMETER %.0f km", *record.distance_at_end_km);
        } else if (record.candidate_odometer_km) {
            lv_label_set_text_fmt(row_odometer_[i], "ODOMETER ~%lu km", static_cast<unsigned long>(*record.candidate_odometer_km));
        } else lv_label_set_text(row_odometer_[i], "ODOMETER --");
    }
}

void Ui::scroll_history(lv_event_t* event) {
    static_cast<Ui*>(lv_event_get_user_data(event))->refresh_history_rows();
}

void Ui::make_settings() {
    settings_panel_ = card(root_, 12, 12, 456, 456);
    lv_obj_set_style_radius(settings_panel_, 28, 0);
    lv_obj_set_style_border_color(settings_panel_, lv_color_hex(blue), 0);
    text(settings_panel_, "SETTINGS", 22, 18, 280, &lv_font_montserrat_28);
    auto* close = button(settings_panel_, "DONE", 328, 8, 108, 52, &lv_font_montserrat_20, white);
    lv_obj_add_event_cb(close, toggle_settings, LV_EVENT_CLICKED, this);
    settings_status_ = text(settings_panel_, "", 20, 125, 416, &lv_font_montserrat_16);
    lv_label_set_long_mode(settings_status_, LV_LABEL_LONG_WRAP);
    lv_obj_set_height(settings_status_, 40);

    constexpr const char* tabs[]{"Display", "Power", "Sound", "OBD"};
    for (size_t i = 0; i < settings_pages_.size(); ++i) {
        auto* tab = button(settings_panel_, tabs[i], 12 + static_cast<int>(i) * 110, 68, 102, 52,
                           &lv_font_montserrat_18, white);
        lv_obj_set_style_bg_color(tab, lv_color_hex(selection), LV_STATE_CHECKED);
        lv_obj_set_style_border_width(tab, 2, LV_STATE_CHECKED);
        lv_obj_set_style_border_color(tab, lv_color_hex(blue), LV_STATE_CHECKED);
        lv_obj_add_event_cb(tab, change_settings_tab, LV_EVENT_CLICKED, this);
        settings_tabs_[i] = tab;
        settings_pages_[i] = lv_obj_create(settings_panel_);
        base(settings_pages_[i], 8, 130, 440, 314, bg);
        lv_obj_add_flag(settings_pages_[i], LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_set_scroll_dir(settings_pages_[i], LV_DIR_VER);
        lv_obj_set_scrollbar_mode(settings_pages_[i], LV_SCROLLBAR_MODE_AUTO);
        lv_obj_set_style_width(settings_pages_[i], 4, LV_PART_SCROLLBAR);
        lv_obj_set_style_bg_color(settings_pages_[i], lv_color_hex(blue), LV_PART_SCROLLBAR);
    }
    const auto toggle = [&](lv_obj_t* body, const char* label, int y, lv_event_cb_t callback) {
        text(body, label, 18, y + 13, 296, &lv_font_montserrat_24);
        auto* control = lv_switch_create(body);
        lv_obj_set_pos(control, 334, y);
        lv_obj_set_size(control, 84, 54);
        lv_obj_add_event_cb(control, callback, LV_EVENT_VALUE_CHANGED, this);
        return control;
    };
    const auto slider = [&](lv_obj_t* body, int y, int minimum, int maximum, lv_event_cb_t callback) {
        auto* control = lv_slider_create(body);
        lv_obj_set_pos(control, 28, y);
        lv_obj_set_size(control, 384, 24);
        lv_obj_set_style_pad_all(control, 8, LV_PART_KNOB);
        lv_obj_set_ext_click_area(control, 12);
        lv_slider_set_range(control, minimum, maximum);
        lv_obj_add_event_cb(control, callback, LV_EVENT_VALUE_CHANGED, this);
        return control;
    };
    const auto detail = [](lv_obj_t* body, const char* value, int y, int height) {
        auto* label = text(body, value, 18, y, 400, &lv_font_montserrat_16, muted);
        lv_label_set_long_mode(label, LV_LABEL_LONG_WRAP);
        lv_obj_set_height(label, height);
        return label;
    };
    const auto action = [&](lv_obj_t* body, const char* label, int y, lv_event_cb_t callback) {
        auto* control = button(body, label, 18, y, 400, 56, &lv_font_montserrat_20, white);
        lv_obj_add_event_cb(control, callback, LV_EVENT_CLICKED, this);
        return control;
    };

    auto* display = settings_pages_[0];
    text(display, "Brightness", 18, 18, 260, &lv_font_montserrat_24);
    brightness_value_ = text(display, "", 318, 18, 100, &lv_font_montserrat_24, blue);
    lv_obj_set_style_text_align(brightness_value_, LV_TEXT_ALIGN_RIGHT, 0);
    brightness_ = slider(display, 78, 1, 100, change_settings);
    lv_slider_set_value(brightness_, settings_.brightness, LV_ANIM_OFF);
    text(display, "Theme", 18, 123, 194, &lv_font_montserrat_24);
    theme_buttons_[0] = button(display, "Dark", 224, 110, 94, 52, &lv_font_montserrat_20, white);
    theme_buttons_[1] = button(display, "Light", 324, 110, 94, 52, &lv_font_montserrat_20, white);
    for (auto* option : theme_buttons_) {
        lv_obj_set_style_bg_color(option, lv_color_hex(selection), LV_STATE_CHECKED);
        lv_obj_set_style_border_width(option, 2, LV_STATE_CHECKED);
        lv_obj_set_style_border_color(option, lv_color_hex(blue), LV_STATE_CHECKED);
        lv_obj_add_event_cb(option, choose_theme, LV_EVENT_CLICKED, this);
    }
    night_ = toggle(display, "Night mode", 180, change_settings);
    auto_rotate_ = toggle(display, "Auto rotate", 248, change_preferences);
    detail(display, "KEY3: next / double: back / hold: settings", 320, 44);

    auto* power = settings_pages_[1];
    text(power, "Battery", 18, 17, 260, &lv_font_montserrat_24);
    battery_value_ = text(power, "--", 302, 10, 116, &lv_font_montserrat_32, blue);
    lv_obj_set_style_text_align(battery_value_, LV_TEXT_ALIGN_RIGHT, 0);
    battery_hint_ = detail(power, "", 57, 24);
    power_hint_ = detail(power, power_message_, 84, 43);
    auto* no_data_label = text(power, "Sleep without OBD data", 18, 146, 250, &lv_font_montserrat_20);
    lv_label_set_long_mode(no_data_label, LV_LABEL_LONG_WRAP);
    lv_obj_set_height(no_data_label, 52);
    no_data_sleep_ = button(power, "3 min", 296, 134, 122, 56, &lv_font_montserrat_24, blue);
    lv_obj_add_event_cb(no_data_sleep_, change_sleep_timer, LV_EVENT_CLICKED, this);
    detail(power, "Same timer on USB and battery", 205, 30);
    power_off_ = button(power, "PARK NOW", 18, 234, 400, 56, &lv_font_montserrat_20, white);
    lv_obj_add_event_cb(power_off_, power_off, LV_EVENT_CLICKED, this);
    detail(power, "Wake: KEY3 or new USB power", 295, 30);

    auto* sound = settings_pages_[2];
    sound_enabled_ = toggle(sound, "Regen alerts", 8, change_preferences);
    text(sound, "Alert style", 18, 81, 195, &lv_font_montserrat_24);
    sound_styles_[0] = button(sound, "VOICE", 224, 67, 94, 52, &lv_font_montserrat_18, white);
    sound_styles_[1] = button(sound, "CHIME", 324, 67, 94, 52, &lv_font_montserrat_18, white);
    for (auto* style : sound_styles_) {
        lv_obj_set_style_bg_color(style, lv_color_hex(selection), LV_STATE_CHECKED);
        lv_obj_set_style_border_width(style, 2, LV_STATE_CHECKED);
        lv_obj_set_style_border_color(style, lv_color_hex(blue), LV_STATE_CHECKED);
        lv_obj_add_event_cb(style, change_preferences, LV_EVENT_CLICKED, this);
    }
    text(sound, "Speaker volume", 18, 132, 286, &lv_font_montserrat_24);
    volume_value_ = text(sound, "", 318, 132, 100, &lv_font_montserrat_24, blue);
    lv_obj_set_style_text_align(volume_value_, LV_TEXT_ALIGN_RIGHT, 0);
    volume_ = slider(sound, 176, 0, kMaxSoundVolumePercent, change_preferences);
    sound_previews_[0] = button(sound, "PLAY START", 18, 220, 194, 56, &lv_font_montserrat_20, white);
    sound_previews_[1] = button(sound, "PLAY END", 224, 220, 194, 56, &lv_font_montserrat_20, white);
    for (auto* preview : sound_previews_) lv_obj_add_event_cb(preview, test_sound, LV_EVENT_CLICKED, this);
    audio_status_ = detail(sound, audio_message_, 289, 40);

    auto* obd = settings_pages_[3];
    live_test_ = action(obd, "CONNECT TO VGATE", 8, test_live);
    live_status_ = detail(obd, live_message_, 74, 62);
    bench_test_ = action(obd, "CHECK ADAPTER", 148, test_bench);
    bench_status_ = detail(obd, bench_message_, 214, 62);
    ecu_test_ = action(obd, "ECU DIAGNOSTICS", 288, test_ecu);
    ecu_status_ = detail(obd, ecu_message_, 354, 62);
    action(obd, "BLE DIAGNOSTICS", 428, open_ble);
    text(obd, "REGEN RAW LOG", 18, 506, 400, &lv_font_montserrat_20, blue);
    regen_raw_status_ = detail(obd, regen_raw_message_, 540, 86);
    detail(obd, "Observed in DPF Monitor (USER reference):", 634, 48);
    reference_inactive_ = button(obd, "MARK INACTIVE", 18, 687, 194, 56, &lv_font_montserrat_18, white);
    reference_active_ = button(obd, "MARK ACTIVE", 224, 687, 194, 56, &lv_font_montserrat_18, white);
    lv_obj_add_event_cb(reference_inactive_, mark_regen_reference, LV_EVENT_CLICKED, this);
    lv_obj_add_event_cb(reference_active_, mark_regen_reference, LV_EVENT_CLICKED, this);
    restart_ = action(obd, "SAVE & RESTART", 764, restart);

    lv_label_set_text_fmt(brightness_value_, "%u%%", static_cast<unsigned>(settings_.brightness));
    if (settings_.night_mode) lv_obj_add_state(night_, LV_STATE_CHECKED);
    refresh_preferences();
    update_battery(battery_);
    update_audio(audio_busy_, audio_message_);
    update_bench(bench_passed_, bench_message_);
    update_ecu(ecu_busy_, ecu_complete_, ecu_message_);
    update_live(live_message_);
    select_settings_tab(0);
    refresh_settings_status();
    refresh_settings_controls();
    lv_obj_add_flag(settings_panel_, LV_OBJ_FLAG_HIDDEN);
}

void Ui::select_settings_tab(size_t index) {
    for (size_t i = 0; i < settings_tabs_.size(); ++i) {
        if (i == index) {
            lv_obj_add_state(settings_tabs_[i], LV_STATE_CHECKED);
            lv_obj_remove_flag(settings_pages_[i], LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_remove_state(settings_tabs_[i], LV_STATE_CHECKED);
            lv_obj_add_flag(settings_pages_[i], LV_OBJ_FLAG_HIDDEN);
        }
    }
}

void Ui::change_settings_tab(lv_event_t* event) {
    auto* self = static_cast<Ui*>(lv_event_get_user_data(event));
    if (self->restart_pending_) return;
    const auto selected = std::find(self->settings_tabs_.begin(), self->settings_tabs_.end(),
                                    lv_event_get_target_obj(event));
    if (selected != self->settings_tabs_.end())
        self->select_settings_tab(static_cast<size_t>(selected - self->settings_tabs_.begin()));
}

void Ui::update_battery(const BatterySnapshot& battery) {
    battery_ = battery;
    if (!battery_value_) return; // Cache until the settings panel is first opened.
    const bool available = battery_.state == BatteryState::Ready && battery_.percent <= 100;
    if (available) lv_label_set_text_fmt(battery_value_, "%u%%", static_cast<unsigned>(battery_.percent));
    else lv_label_set_text(battery_value_, "--");
    const char* hint = "Battery reading unavailable";
    if (available) hint = battery_.usb ? battery_.charging ? "PMU estimate / USB / charging" :
        "PMU estimate / USB" : "PMU estimate / on battery";
    else if (battery_.state == BatteryState::NoBattery) hint = "Battery not detected";
    else if (battery_.state == BatteryState::GaugeDisabled) hint = "Battery gauge disabled";
    else if (battery_.state == BatteryState::Invalid || battery_.state == BatteryState::Ready) hint = "Invalid battery reading";
    lv_label_set_text(battery_hint_, hint);
}

void Ui::update_power(const char* summary) {
    if (!summary || summary == power_message_ || std::strcmp(summary, power_message_) == 0) return;
    std::snprintf(power_message_, sizeof(power_message_), "%s", summary);
    if (power_hint_) lv_label_set_text(power_hint_, power_message_);
}

void Ui::make_ble() {
    ble_panel_ = lv_obj_create(root_);
    base(ble_panel_, 0, 0, 480, 480, bg);
    text(ble_panel_, "BLE / GATT INSPECTION", 20, 18, 350, &lv_font_montserrat_20);
    text(ble_panel_, "Adapter discovery / DPF mapping unverified", 20, 48, 440, &lv_font_montserrat_12, blue);
    auto* close = button(ble_panel_, "CLOSE", 366, 12, 94, 52, &lv_font_montserrat_18, white);
    lv_obj_add_event_cb(close, close_ble, LV_EVENT_CLICKED, this);
    ble_status_ = text(ble_panel_, "BLE UNAVAILABLE", 20, 78, 440, &lv_font_montserrat_16, amber);
    ble_message_ = text(ble_panel_, "", 20, 104, 440, &lv_font_montserrat_12, muted);
    lv_label_set_long_mode(ble_message_, LV_LABEL_LONG_WRAP);
    lv_obj_set_height(ble_message_, 36);
    ble_scan_ = button(ble_panel_, "SCAN (15s)", 20, 146, 214, 54, &lv_font_montserrat_20, white);
    lv_obj_add_event_cb(ble_scan_, scan_ble, LV_EVENT_CLICKED, this);
    ble_disconnect_ = button(ble_panel_, "DISCONNECT", 246, 146, 214, 54, &lv_font_montserrat_20, white);
    lv_obj_add_event_cb(ble_disconnect_, disconnect_ble, LV_EVENT_CLICKED, this);
    ble_heading_ = text(ble_panel_, "DEVICES / 0", 20, 207, 440, &lv_font_montserrat_18, blue);
    ble_devices_ = lv_obj_create(ble_panel_);
    scroll_view(ble_devices_);
    ble_empty_ = text(ble_devices_, "No devices. Choose SCAN to begin.", 12, 32, 408,
                      &lv_font_montserrat_14, muted);
    ble_attributes_ = lv_obj_create(ble_panel_);
    scroll_view(ble_attributes_);
    lv_obj_add_flag(ble_attributes_, LV_OBJ_FLAG_HIDDEN);
    ble_limits_ = text(ble_panel_, "Read-only GATT inspection / no ECU commands", 32, 448, 416,
                       &lv_font_montserrat_12, muted);
    refresh_ble_controls();
    lv_obj_add_flag(ble_panel_, LV_OBJ_FLAG_HIDDEN);
}

void Ui::make_ble_row(size_t i) {
    auto& row = ble_rows_[i];
    if (row.object) return;
    row.owner = this;
    row.object = card(ble_devices_, 0, static_cast<int>(i) * 80, 432, 72);
    lv_obj_add_flag(row.object, LV_OBJ_FLAG_CLICKABLE);
    row.name = text(row.object, "", 12, 8, 408, &lv_font_montserrat_16);
    row.address = text(row.object, "", 12, 31, 408, &lv_font_montserrat_12, muted);
    row.hint = text(row.object, "", 12, 51, 408, &lv_font_montserrat_12, blue);
    lv_obj_add_event_cb(row.object, inspect_ble, LV_EVENT_CLICKED, &row);
}

void Ui::make_attribute_row(size_t i) {
    if (ble_attribute_rows_[i]) return;
    ble_attribute_rows_[i] = card(ble_attributes_, 0, 0, 432, 108);
    ble_attribute_text_[i] = text(ble_attribute_rows_[i], "", 12, 10, 404, &lv_font_montserrat_12);
    lv_label_set_long_mode(ble_attribute_text_[i], LV_LABEL_LONG_WRAP);
}

void Ui::refresh_ble_controls() {
    const bool pending = ble_request_ != BleRequest::None;
    const bool idle = ble_phase_ == BlePhase::Idle;
    const bool can_scan = idle || ble_phase_ == BlePhase::Ready || ble_phase_ == BlePhase::Error;
    enabled(ble_scan_, !pending && can_scan && actions_.ble_scan);
    enabled(ble_disconnect_, actions_.ble_disconnect && ble_request_ != BleRequest::Disconnect &&
        (pending || ble_has_selection_ || ble_phase_ == BlePhase::Starting || ble_phase_ == BlePhase::Scanning ||
         ble_phase_ == BlePhase::Connecting || ble_phase_ == BlePhase::Discovering ||
         ble_phase_ == BlePhase::Ready));
    for (auto& row : ble_rows_) {
        if (!row.object) continue;
        row.selectable = row.present && row.device.connectable && idle && !pending && actions_.ble_inspect;
        enabled(row.object, row.selectable);
        lv_label_set_text(row.hint, !row.device.connectable ? "NOT CONNECTABLE" :
            row.selectable ? "TAP TO INSPECT GATT" : "WAIT FOR SCAN / ACTION TO COMPLETE");
    }
}

void Ui::update_ble(const BleSnapshot& snapshot) {
    if (!ble_panel_) return;
    // A queued request must retain its immediate disabled state until the model
    // publishes a later revision acknowledging that kind of action.
    if (ble_request_ != BleRequest::None && snapshot.revision != ble_request_revision_) {
        const auto phase = snapshot.phase;
        const bool stopped = phase == BlePhase::Idle || phase == BlePhase::Error;
        if (stopped || (ble_request_ == BleRequest::Scan && phase == BlePhase::Scanning) ||
            (ble_request_ == BleRequest::Inspect && (phase == BlePhase::Connecting ||
             phase == BlePhase::Discovering || phase == BlePhase::Ready)))
            ble_request_ = BleRequest::None;
    }
    ble_phase_ = snapshot.phase;
    ble_revision_ = snapshot.revision;
    const size_t devices = std::min(snapshot.device_count, ble_rows_.size());
    const size_t attributes = std::min(snapshot.attribute_count, ble_attribute_rows_.size());
    ble_has_selection_ = snapshot.selected_index >= 0 && static_cast<size_t>(snapshot.selected_index) < devices;
    const bool show_gatt = ble_has_selection_ && (attributes || ble_phase_ == BlePhase::Connecting ||
        ble_phase_ == BlePhase::Discovering || ble_phase_ == BlePhase::Ready);
    lv_label_set_text(ble_status_, ble_request_ == BleRequest::Scan ? "SCAN REQUESTED" :
        ble_request_ == BleRequest::Inspect ? "CONNECT REQUESTED" :
        ble_request_ == BleRequest::Disconnect ? "STOP REQUESTED" : ble_phase_text(ble_phase_));
    lv_obj_set_style_text_color(ble_status_, lv_color_hex(ble_phase_ == BlePhase::Error ? amber : blue), 0);
    lv_label_set_text_fmt(ble_message_, "%.*s", static_cast<int>(sizeof(snapshot.message)), snapshot.message);
    for (size_t i = 0; i < ble_rows_.size(); ++i) {
        auto& row = ble_rows_[i];
        row.present = i < devices;
        if (!row.present) {
            if (row.object) lv_obj_delete(row.object);
            row.object = row.name = row.address = row.hint = nullptr;
            row.selectable = false;
            continue;
        }
        make_ble_row(i);
        row.device = snapshot.devices[i];
        row.device.name[sizeof(row.device.name) - 1] = '\0';
        lv_label_set_text(row.name, row.device.name[0] ? row.device.name : "(unnamed device)");
        const auto& a = row.device.address;
        lv_label_set_text_fmt(row.address, "%02X:%02X:%02X:%02X:%02X:%02X / type %u / %d dBm",
            a[5], a[4], a[3], a[2], a[1], a[0], row.device.address_type, row.device.rssi);
        lv_obj_remove_flag(row.object, LV_OBJ_FLAG_HIDDEN);
    }
    if (devices) lv_obj_add_flag(ble_empty_, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_remove_flag(ble_empty_, LV_OBJ_FLAG_HIDDEN);
    lv_label_set_text(ble_empty_, ble_phase_ == BlePhase::Scanning ? "Scanning for advertised BLE devices..." :
        "No devices. Choose SCAN to begin.");
    if (show_gatt) {
        lv_obj_add_flag(ble_devices_, LV_OBJ_FLAG_HIDDEN);
        lv_obj_remove_flag(ble_attributes_, LV_OBJ_FLAG_HIDDEN);
        const auto& peer = ble_rows_[static_cast<size_t>(snapshot.selected_index)].device;
        lv_label_set_text_fmt(ble_heading_, "%s / GATT", peer.name[0] ? peer.name : "(unnamed device)");
    } else {
        lv_obj_remove_flag(ble_devices_, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(ble_attributes_, LV_OBJ_FLAG_HIDDEN);
        lv_label_set_text_fmt(ble_heading_, "DEVICES / %u", static_cast<unsigned>(devices));
    }
    int top = 0;
    for (size_t i = 0; i < ble_attribute_rows_.size(); ++i) {
        if (i >= attributes) {
            if (ble_attribute_rows_[i]) lv_obj_delete(ble_attribute_rows_[i]);
            ble_attribute_rows_[i] = ble_attribute_text_[i] = nullptr;
            continue;
        }
        make_attribute_row(i);
        auto* row = ble_attribute_rows_[i];
        const auto& attribute = snapshot.attributes[i];
        const bool service = attribute.kind == BleAttributeKind::Service;
        if (service) {
            lv_label_set_text_fmt(ble_attribute_text_[i], "SERVICE %.*s\nhandles 0x%04X - 0x%04X",
                static_cast<int>(sizeof(attribute.uuid)), attribute.uuid,
                attribute.start_handle, attribute.end_handle);
        } else {
            char properties[80];
            ble_properties(properties, sizeof(properties), attribute.properties);
            lv_label_set_text_fmt(ble_attribute_text_[i],
                "CHARACTERISTIC\n%.*s\ndecl 0x%04X / value 0x%04X\nprops 0x%02X / %s",
                static_cast<int>(sizeof(attribute.uuid)), attribute.uuid,
                attribute.start_handle, attribute.value_handle, attribute.properties, properties);
        }
        const int height = service ? 62 : 108;
        lv_obj_set_y(row, top);
        lv_obj_set_height(row, height);
        lv_obj_set_style_border_color(row, lv_color_hex(service ? blue : line), 0);
        top += height + 8;
        lv_obj_remove_flag(row, LV_OBJ_FLAG_HIDDEN);
    }
    const bool device_limit = snapshot.devices_truncated || snapshot.device_count > ble_rows_.size();
    const bool attribute_limit = snapshot.attributes_truncated || snapshot.attribute_count > ble_attribute_rows_.size();
    lv_label_set_text(ble_limits_, device_limit && attribute_limit ? "DEVICE LIMIT 24 / ATTRIBUTE LIMIT 64" :
        device_limit ? "DEVICE LIMIT 24 / additional devices omitted" :
        attribute_limit ? "ATTRIBUTE LIMIT 64 / GATT profile incomplete" :
        "Read-only GATT inspection / no ECU commands");
    lv_obj_set_style_text_color(ble_limits_, lv_color_hex(device_limit || attribute_limit ? amber : muted), 0);
    refresh_ble_controls();
}

void Ui::request_ble(BleRequest request) {
    ble_request_ = request;
    ble_request_revision_ = ble_revision_;
    lv_label_set_text(ble_status_, request == BleRequest::Scan ? "SCAN REQUESTED" :
        request == BleRequest::Inspect ? "CONNECT REQUESTED" : "STOP REQUESTED");
    refresh_ble_controls();
}

void Ui::show(Screen screen) {
    const size_t selected = static_cast<size_t>(screen);
    if (selected >= pages_.size() || restart_pending_) return;
    close_overlays();
    lv_anim_delete(this, slide_frame);
    selected_ = screen;
    if (screen == Screen::Details && !details_tiles_.front().object) {
        make_grid(details_tiles_, Screen::Details);
        refresh_grid(details_tiles_, preferences_.details);
    }
    if (screen == Screen::History && history_dirty_) refresh_history();
    settle_pages();
}

void Ui::settle_pages() {
    slide_outgoing_ = nullptr;
    for (size_t i = 0; i < pages_.size(); ++i) {
        lv_obj_set_x(pages_[i], page_inset);
        if (i == static_cast<size_t>(selected_)) lv_obj_remove_flag(pages_[i], LV_OBJ_FLAG_HIDDEN);
        else lv_obj_add_flag(pages_[i], LV_OBJ_FLAG_HIDDEN);
    }
}

void Ui::slide_to(Screen screen, int32_t travel) {
    if (restart_pending_ || screen == selected_) return;
    auto* outgoing = pages_[static_cast<size_t>(selected_)];
    show(screen);
    slide_outgoing_ = outgoing;
    slide_travel_ = travel;
    lv_obj_remove_flag(outgoing, LV_OBJ_FLAG_HIDDEN);
    lv_anim_t slide;
    lv_anim_init(&slide);
    lv_anim_set_var(&slide, this);
    lv_anim_set_exec_cb(&slide, slide_frame);
    lv_anim_set_values(&slide, travel, 0);
    lv_anim_set_duration(&slide, slide_duration_ms);
    lv_anim_set_path_cb(&slide, lv_anim_path_ease_out);
    lv_anim_set_completed_cb(&slide, slide_complete);
    if (!lv_anim_start(&slide)) settle_pages();
}

void Ui::slide_frame(void* context, int32_t offset) {
    auto& ui = *static_cast<Ui*>(context);
    lv_obj_set_x(ui.pages_[static_cast<size_t>(ui.selected_)], page_inset + offset);
    lv_obj_set_x(ui.slide_outgoing_, page_inset + offset - ui.slide_travel_);
}

void Ui::slide_complete(lv_anim_t* animation) {
    auto* ui = static_cast<Ui*>(animation->var);
    ui->settle_pages();
}

void Ui::close_overlays() {
    if (chooser_) lv_obj_delete(chooser_);
    chooser_ = chooser_options_ = nullptr;
    if (settings_panel_) lv_obj_add_flag(settings_panel_, LV_OBJ_FLAG_HIDDEN);
    if (ble_panel_) lv_obj_add_flag(ble_panel_, LV_OBJ_FLAG_HIDDEN);
}

void Ui::next_screen() {
    slide_to(adjacent_screen(selected_, 1), screen_width);
}

void Ui::swipe(lv_event_t* event) {
    auto* self = static_cast<Ui*>(lv_event_get_user_data(event));
    if (self->restart_pending_ || self->chooser_ ||
        (self->settings_panel_ && !lv_obj_has_flag(self->settings_panel_, LV_OBJ_FLAG_HIDDEN)) ||
        (self->ble_panel_ && !lv_obj_has_flag(self->ble_panel_, LV_OBJ_FLAG_HIDDEN))) return;
    auto* input = static_cast<lv_indev_t*>(lv_event_get_param(event));
    if (!input) return;
    const auto direction = lv_indev_get_gesture_dir(input);
    if (direction != LV_DIR_LEFT && direction != LV_DIR_RIGHT) return;
    // Consume this touch until release: the originating tile must not click.
    lv_indev_wait_release(input);
    if (direction == LV_DIR_LEFT) self->next_screen();
    else self->previous_screen();
}

void Ui::previous_screen() {
    slide_to(adjacent_screen(selected_, navigation_order.size() - 1), -screen_width);
}

void Ui::toggle_settings_panel() {
    if (restart_pending_ || !root_) return;
    const bool was_open = settings_panel_ && !lv_obj_has_flag(settings_panel_, LV_OBJ_FLAG_HIDDEN);
    close_overlays();
    if (was_open) return;
    lv_anim_delete(this, slide_frame);
    settle_pages();
    if (!settings_panel_) make_settings();
    lv_obj_remove_flag(settings_panel_, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(settings_panel_);
}

void Ui::refresh_regeneration(const Snapshot& s, uint64_t now) {
    const auto load = s.sample.soot_load(now);
    if (load.available) lv_label_set_text_fmt(regen_load_, "SOOT LOAD  ~%.0f%%", load.value);
    else lv_label_set_text(regen_load_, "SOOT LOAD  --");
    metric_text(regen_temperature_, s.sample.temperature_c, now, s.sample.connected, "%.0f °C");
    const bool fresh = s.regeneration != RegenStatus::Unknown && s.sample.regeneration_fresh(now);
    const bool active = fresh && s.regeneration == RegenStatus::Active;
    if (!fresh || active) {
        regen_complete_at_ms_.reset();
    } else if (snapshot_.regeneration == RegenStatus::Active && snapshot_.pending &&
               !s.pending && s.history.count && s.history.records[0].outcome == Outcome::Complete &&
               (!snapshot_.history.count || s.history.records[0].id != snapshot_.history.records[0].id)) {
        regen_complete_at_ms_ = now;
    }
    constexpr uint64_t complete_display_ms = 6000;
    const bool complete = s.history.count && regen_complete_at_ms_ && now >= *regen_complete_at_ms_ &&
        now - *regen_complete_at_ms_ < complete_display_ms;
    const char* status = !fresh ? "UNKNOWN" : active ? "ACTIVE" : complete ? "COMPLETE" : "INACTIVE";
    const uint32_t status_color = !fresh ? muted : active ? amber : complete ? mint : blue;
    lv_label_set_text(regen_status_, status);
    lv_obj_set_style_text_color(regen_status_, lv_color_hex(status_color), 0);

    const auto& progress = s.sample.regeneration_progress_percent;
    const bool show_progress = active && !s.uncertain && !s.partial &&
        progress.quality(now) == Quality::Valid && progress.value >= 0 && progress.value <= 100;
    const uint8_t segments = show_progress ? static_cast<uint8_t>(progress.value / 10) : 0;
    if (regen_icon_color_ != status_color || regen_icon_progress_ != segments) {
        regen_icon_color_ = status_color;
        regen_icon_progress_ = segments;
        lv_obj_invalidate(regen_icon_);
    }
    char duration[24];
    time_text(duration, sizeof(duration), complete ? s.history.records[0].duration_ms : s.duration_ms);
    lv_label_set_text(duration_, (active && s.pending) || complete ? duration : "--:--");
    if (active && s.soot_delta_g && std::isfinite(*s.soot_delta_g) &&
        std::abs(*s.soot_delta_g) <= 99999)
        lv_label_set_text_fmt(soot_delta_, "%+.1f g", *s.soot_delta_g);
    else lv_label_set_text(soot_delta_, "--");
    fit_value(duration_);
    fit_value(regen_temperature_);
    fit_value(soot_delta_);
    lv_label_set_text(observation_, !fresh ? (s.sample.connected ? "STATUS UNCONFIRMED" : "WAITING FOR ECU") :
        show_progress ? "ESTIMATED PROGRESS" :
        active && s.uncertain ? "DATA GAP / OBSERVED TIME ONLY" :
        active && s.partial ? "PARTIAL START / OBSERVED TIME ONLY" : "");
}

void Ui::update(const Snapshot& s, uint64_t now, const char* storage_error) {
    if (restart_pending_ && storage_error && storage_error[0]) {
        restart_pending_ = false;
        refresh_settings_controls();
    }
    std::snprintf(storage_message_, sizeof(storage_message_), "%s", storage_error ? storage_error : "");
    refresh_settings_status();
    refresh_regeneration(s, now);
    history_dirty_ = history_dirty_ || s.history.count != snapshot_.history.count ||
        s.average_interval_km != snapshot_.average_interval_km || s.sample.experimental != snapshot_.sample.experimental ||
        !std::equal(s.history.records.begin(), s.history.records.begin() + s.history.count,
            snapshot_.history.records.begin(), same_history_record);
    snapshot_ = s;
    now_ms_ = now;
    refresh_dashboard();
    refresh_dashboard_link();
    if (selected_ == Screen::History && history_dirty_) refresh_history();
    // Telemetry may have been snapshotted before a queued edit. Keep optimistic
    // widget values until the model acknowledges the latest complete settings.
    if (settings_pending_ && s.settings.brightness == settings_.brightness &&
        s.settings.night_mode == settings_.night_mode) settings_pending_ = false;
    if (!settings_pending_ && (!brightness_ || !lv_obj_has_state(brightness_, LV_STATE_PRESSED))) {
        settings_ = s.settings;
        if (!brightness_) return;
        lv_slider_set_value(brightness_, s.settings.brightness, LV_ANIM_OFF);
        lv_label_set_text_fmt(brightness_value_, "%u%%", static_cast<unsigned>(s.settings.brightness));
        if (s.settings.night_mode) lv_obj_add_state(night_, LV_STATE_CHECKED);
        else lv_obj_remove_state(night_, LV_STATE_CHECKED);
    }
}

void Ui::refresh_theme() {
    if (applied_theme_ == preferences_.display_theme) return;
    applied_theme_ = preferences_.display_theme;
    const bool light = applied_theme_ == DisplayTheme::Light;
    lv_obj_set_style_color_filter_dsc(root_, light ? &light_palette_ : nullptr, LV_PART_MAIN);
    lv_obj_set_style_color_filter_opa(root_, light ? LV_OPA_COVER : LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_invalidate(root_);
}

void Ui::refresh_preferences() {
    refresh_theme();
    if (!volume_) return;
    const auto update_timer = [](lv_obj_t* button, unsigned seconds) {
        char value_text[16];
        if (seconds % 3600 == 0)
            std::snprintf(value_text, sizeof(value_text), "%u h", seconds / 3600);
        else if (seconds % 60 == 0)
            std::snprintf(value_text, sizeof(value_text), "%u min", seconds / 60);
        else
            std::snprintf(value_text, sizeof(value_text), "%u s", seconds);
        auto* label = lv_obj_get_child(button, 0);
        if (std::strcmp(value_text, lv_label_get_text(label)) != 0) lv_label_set_text(label, value_text);
    };
    update_timer(no_data_sleep_, preferences_.no_data_sleep_minutes * 60u);
    if (!lv_obj_has_state(volume_, LV_STATE_PRESSED))
        lv_slider_set_value(volume_, preferences_.sound_volume, LV_ANIM_OFF);
    lv_label_set_text_fmt(volume_value_, "%u%%", static_cast<unsigned>(preferences_.sound_volume));
    for (size_t i = 0; i < sound_styles_.size(); ++i) {
        if (i == static_cast<size_t>(preferences_.sound_style)) lv_obj_add_state(sound_styles_[i], LV_STATE_CHECKED);
        else lv_obj_remove_state(sound_styles_[i], LV_STATE_CHECKED);
    }
    for (size_t i = 0; i < theme_buttons_.size(); ++i) {
        if (i == static_cast<size_t>(preferences_.display_theme)) lv_obj_add_state(theme_buttons_[i], LV_STATE_CHECKED);
        else lv_obj_remove_state(theme_buttons_[i], LV_STATE_CHECKED);
    }
    if (preferences_.regeneration_sound) lv_obj_add_state(sound_enabled_, LV_STATE_CHECKED);
    else lv_obj_remove_state(sound_enabled_, LV_STATE_CHECKED);
    if (preferences_.auto_rotate) lv_obj_add_state(auto_rotate_, LV_STATE_CHECKED);
    else lv_obj_remove_state(auto_rotate_, LV_STATE_CHECKED);
}

void Ui::update_preferences(const Preferences& preferences) {
    if (!valid_preferences(preferences)) return;
    if (preferences_pending_) {
        if (!(preferences == preferences_)) return;
        preferences_pending_ = false;
    }
    preferences_ = preferences;
    if (root_) { refresh_dashboard(); refresh_preferences(); }
}

void Ui::notify_preferences() {
    preferences_pending_ = true;
    refresh_dashboard();
    refresh_preferences();
    if (actions_.preferences_changed) actions_.preferences_changed(preferences_, actions_.context);
}

void Ui::refresh_settings_controls() {
    if (!brightness_) return;
    for (auto* control : {brightness_, night_, auto_rotate_, sound_enabled_, volume_, no_data_sleep_})
        enabled(control, !restart_pending_);
    for (auto* tab : settings_tabs_) enabled(tab, !restart_pending_);
    for (auto* option : theme_buttons_) enabled(option, !restart_pending_ && actions_.preferences_changed);
    for (auto* style : sound_styles_) enabled(style, !restart_pending_);
    for (auto* preview : sound_previews_)
        enabled(preview, !restart_pending_ && !audio_busy_ && actions_.sound_test);
    enabled(bench_test_, !restart_pending_ && !bench_busy_ && !ecu_busy_ && actions_.bench_test);
    enabled(ecu_test_, !restart_pending_ && !bench_busy_ && !ecu_busy_ && actions_.ecu_test);
    enabled(live_test_, !restart_pending_ && !bench_busy_ && !ecu_busy_ && !live_requested_ && actions_.live_test);
    enabled(power_off_, !restart_pending_ && actions_.power_off);
    enabled(restart_, !restart_pending_ && !ecu_busy_ && actions_.restart);
    enabled(reference_active_,!restart_pending_ && actions_.regen_reference);
    enabled(reference_inactive_,!restart_pending_ && actions_.regen_reference);
}

void Ui::power_off(lv_event_t* event) {
    auto* self=static_cast<Ui*>(lv_event_get_user_data(event));
    if (!self->restart_pending_ && self->actions_.power_off) self->actions_.power_off(self->actions_.context);
}
void Ui::change_sleep_timer(lv_event_t* event) {
    auto* self = static_cast<Ui*>(lv_event_get_user_data(event));
    if (self->restart_pending_ || !self->actions_.preferences_changed) return;
    auto& preferences = self->preferences_;
    const auto advance = [](const auto& options, auto& value) {
        const auto next = std::upper_bound(options.begin(), options.end(), value);
        value = next == options.end() ? options.front() : *next;
    };
    advance(kNoDataSleepMinutes, preferences.no_data_sleep_minutes);
    self->notify_preferences();
}

void Ui::choose_theme(lv_event_t* event) {
    auto* self = static_cast<Ui*>(lv_event_get_user_data(event));
    if (self->restart_pending_ || !self->actions_.preferences_changed) return;
    const auto theme = lv_event_get_target_obj(event) == self->theme_buttons_[1] ? DisplayTheme::Light : DisplayTheme::Dark;
    if (theme == self->preferences_.display_theme) return;
    self->preferences_.display_theme = theme;
    self->notify_preferences();
}

void Ui::update_regen_raw(const char* summary) {
    if(summary && std::strcmp(summary,regen_raw_message_)==0)return;
    std::snprintf(regen_raw_message_,sizeof(regen_raw_message_),"%s",summary?summary:"Raw status unavailable");
    if(regen_raw_status_)lv_label_set_text(regen_raw_status_,regen_raw_message_);
}
void Ui::mark_regen_reference(lv_event_t* event) {
    auto* self=static_cast<Ui*>(lv_event_get_user_data(event));
    if(!self->restart_pending_ && self->actions_.regen_reference)
        self->actions_.regen_reference(lv_event_get_target_obj(event)==self->reference_active_,self->actions_.context);
}

void Ui::refresh_settings_status() {
    if (!settings_status_) return;
    lv_label_set_text(settings_status_, restart_pending_ ? "SAVING / RESTART REQUESTED" : storage_message_);
    lv_obj_set_style_text_color(settings_status_,
        lv_color_hex(restart_pending_ ? blue : storage_message_[0] ? amber : muted), 0);
    const bool show_status = restart_pending_ || storage_message_[0];
    if (show_status) lv_obj_remove_flag(settings_status_, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_add_flag(settings_status_, LV_OBJ_FLAG_HIDDEN);
    const int top = show_status ? 170 : 130;
    for (auto* body : settings_pages_) {
        lv_obj_set_y(body, top);
        lv_obj_set_height(body, 444 - top);
    }
}

void Ui::update_audio(bool busy, const char* message) {
    audio_busy_ = busy;
    if (message != audio_message_)
        std::snprintf(audio_message_, sizeof(audio_message_), "%s", message ? message : "");
    if (audio_status_) lv_label_set_text(audio_status_, audio_message_);
    refresh_settings_controls();
}

void Ui::update_bench(bool passed, const char* summary) {
    bench_busy_ = false;
    bench_passed_ = passed;
    if (summary != bench_message_)
        std::snprintf(bench_message_, sizeof(bench_message_), "%s", summary ? summary : "");
    if (bench_status_) {
        lv_label_set_text(bench_status_, bench_message_);
        lv_obj_set_style_text_color(bench_status_, lv_color_hex(passed ? mint : amber), 0);
    }
    if (restart_pending_ && !passed) {
        restart_pending_ = false;
        std::snprintf(storage_message_, sizeof(storage_message_), "%.*s",
            static_cast<int>(sizeof(storage_message_) - 1), bench_message_);
        refresh_settings_status();
    }
    refresh_settings_controls();
}

void Ui::open_tile(lv_event_t* event) {
    auto* tile = static_cast<Tile*>(lv_event_get_user_data(event));
    auto* self = tile->owner;
    if (self->chooser_ || self->restart_pending_ || self->selected_ != tile->screen) return;
    self->selected_tile_ = tile->index;
    self->chooser_ = card(self->root_, 12, 64, 456, 404);
    lv_obj_set_style_radius(self->chooser_, 24, 0);
    lv_obj_set_style_border_color(self->chooser_, lv_color_hex(blue), 0);
    auto* heading = text(self->chooser_, "", 16, 18, 308, &lv_font_montserrat_20);
    lv_label_set_text_fmt(heading, "CHOOSE TILE %u", static_cast<unsigned>(tile->index + 1));
    auto* cancel = button(self->chooser_, "CANCEL", 340, 8, 100, 52, &lv_font_montserrat_18, white);
    lv_obj_add_event_cb(cancel, cancel_metric, LV_EVENT_CLICKED, self);
    text(self->chooser_, "Select a dashboard metric", 16, 53, 420, &lv_font_montserrat_14, muted);
    self->chooser_options_ = lv_obj_create(self->chooser_);
    base(self->chooser_options_, 14, 82, 428, 308, bg);
    lv_obj_add_flag(self->chooser_options_, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(self->chooser_options_, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(self->chooser_options_, LV_SCROLLBAR_MODE_AUTO);
    const auto& selection = tile->screen == Screen::Details ? self->preferences_.details : self->preferences_.dashboard;
    for (size_t i = 0; i < static_cast<size_t>(DashboardMetric::Count); ++i) {
        auto* option = button(self->chooser_options_, metric_titles[i], static_cast<int>(i % 3) * 144,
                              static_cast<int>(i / 3) * 77, 138, 69, &lv_font_montserrat_16, white);
        auto* label = lv_obj_get_child(option, 0);
        lv_label_set_long_mode(label, LV_LABEL_LONG_WRAP);
        lv_obj_set_width(label, 118);
        lv_obj_align(label, LV_ALIGN_CENTER, 0, 0);
        if (static_cast<size_t>(selection[tile->index]) == i) {
            lv_obj_set_style_border_color(option, lv_color_hex(blue), 0);
            lv_obj_set_style_border_width(option, 1, 0);
            lv_obj_set_style_text_color(label, lv_color_hex(blue), 0);
        }
        lv_obj_add_event_cb(option, choose_metric, LV_EVENT_CLICKED, self);
    }
    lv_obj_move_foreground(self->chooser_);
}

void Ui::choose_metric(lv_event_t* event) {
    auto* self = static_cast<Ui*>(lv_event_get_user_data(event));
    const auto* target = lv_event_get_target_obj(event);
    for (size_t i = 0; i < static_cast<size_t>(DashboardMetric::Count); ++i) {
        if (lv_obj_get_child(self->chooser_options_, static_cast<int32_t>(i)) != target) continue;
        auto& selection = self->selected_ == Screen::Details ? self->preferences_.details : self->preferences_.dashboard;
        selection[self->selected_tile_] = static_cast<DashboardMetric>(i);
        self->notify_preferences();
        break;
    }
    lv_obj_delete(self->chooser_);
    self->chooser_ = self->chooser_options_ = nullptr;
}

void Ui::cancel_metric(lv_event_t* event) {
    auto* self = static_cast<Ui*>(lv_event_get_user_data(event));
    lv_obj_delete(self->chooser_);
    self->chooser_ = self->chooser_options_ = nullptr;
}

void Ui::change_preferences(lv_event_t* event) {
    auto* self = static_cast<Ui*>(lv_event_get_user_data(event));
    if (self->restart_pending_) {
        lv_slider_set_value(self->volume_, self->preferences_.sound_volume, LV_ANIM_OFF);
        self->refresh_preferences();
        return;
    }
    self->preferences_.sound_volume = static_cast<uint8_t>(lv_slider_get_value(self->volume_));
    self->preferences_.regeneration_sound = lv_obj_has_state(self->sound_enabled_, LV_STATE_CHECKED);
    self->preferences_.auto_rotate = lv_obj_has_state(self->auto_rotate_, LV_STATE_CHECKED);
    auto* target = lv_event_get_current_target_obj(event);
    if (target == self->sound_styles_[0]) self->preferences_.sound_style = SoundStyle::Voice;
    else if (target == self->sound_styles_[1]) self->preferences_.sound_style = SoundStyle::Chime;
    self->notify_preferences();
}

void Ui::test_sound(lv_event_t* event) {
    auto* self = static_cast<Ui*>(lv_event_get_user_data(event));
    auto* target = lv_event_get_target_obj(event);
    if (self->restart_pending_ || !self->actions_.sound_test || self->audio_busy_ ||
        lv_obj_has_state(target, LV_STATE_DISABLED)) return;
    self->update_audio(true, "SOUND REQUESTED");
    self->actions_.sound_test(target == self->sound_previews_[1] ? SoundCue::RegenComplete : SoundCue::RegenStart,
                              self->actions_.context);
}

void Ui::test_bench(lv_event_t* event) {
    auto* self = static_cast<Ui*>(lv_event_get_user_data(event));
    if (self->restart_pending_ || !self->actions_.bench_test || self->bench_busy_ || self->ecu_busy_) return;
    self->bench_busy_ = true;
    lv_label_set_text(self->bench_status_, "CHECK ADAPTER REQUESTED");
    lv_obj_set_style_text_color(self->bench_status_, lv_color_hex(blue), 0);
    enabled(self->bench_test_, false);
    self->actions_.bench_test(self->actions_.context);
}

void Ui::update_ecu(bool busy, bool complete, const char* summary) {
    ecu_busy_ = busy; ecu_complete_ = complete;
    if (summary != ecu_message_)
        std::snprintf(ecu_message_, sizeof(ecu_message_), "%s", summary ? summary : "");
    if (ecu_status_) {
        lv_label_set_text(ecu_status_, ecu_message_);
        lv_obj_set_style_text_color(ecu_status_, lv_color_hex(busy ? blue : complete ? mint : amber), 0);
    }
    refresh_settings_controls();
}
void Ui::test_ecu(lv_event_t* event) {
    auto* self = static_cast<Ui*>(lv_event_get_user_data(event));
    if (self->restart_pending_ || self->ecu_busy_ || self->bench_busy_ || !self->actions_.ecu_test) return;
    self->update_ecu(true, false, "ECU DIAGNOSTICS REQUESTED");
    self->actions_.ecu_test(self->actions_.context);
}

void Ui::update_live(const char* summary) {
    live_requested_ = false;
    if (summary != live_message_)
        std::snprintf(live_message_, sizeof(live_message_), "%s", summary ? summary : "");
    if (live_status_) lv_label_set_text(live_status_, live_message_);
    refresh_settings_controls();
}
void Ui::test_live(lv_event_t* event) {
    auto* self = static_cast<Ui*>(lv_event_get_user_data(event));
    if (self->restart_pending_ || self->ecu_busy_ || self->bench_busy_ || self->live_requested_ || !self->actions_.live_test) return;
    self->live_requested_ = true; self->refresh_settings_controls();
    if (self->live_status_) lv_label_set_text(self->live_status_, "Connection requested / confirming ECU...");
    self->actions_.live_test(self->actions_.context);
}

void Ui::restart(lv_event_t* event) {
    auto* self = static_cast<Ui*>(lv_event_get_user_data(event));
    if (!self->actions_.restart || self->restart_pending_ || self->ecu_busy_) return;
    self->restart_pending_ = true;
    self->refresh_settings_status();
    self->refresh_settings_controls();
    // Main may already have drained edits for this iteration. Publish both
    // complete optimistic values immediately before queuing the restart flag.
    self->settings_pending_ = true;
    self->preferences_pending_ = true;
    if (self->actions_.settings_changed)
        self->actions_.settings_changed(self->settings_, self->actions_.context);
    if (self->actions_.preferences_changed)
        self->actions_.preferences_changed(self->preferences_, self->actions_.context);
    self->actions_.restart(self->actions_.context);
}

void Ui::toggle_settings(lv_event_t* event) {
    auto* self = static_cast<Ui*>(lv_event_get_user_data(event));
    self->toggle_settings_panel();
}

void Ui::notify_settings() {
    settings_.brightness = static_cast<uint8_t>(lv_slider_get_value(brightness_));
    settings_.night_mode = lv_obj_has_state(night_, LV_STATE_CHECKED);
    settings_pending_ = true;
    lv_label_set_text_fmt(brightness_value_, "%u%%", static_cast<unsigned>(settings_.brightness));
    if (actions_.settings_changed) actions_.settings_changed(settings_, actions_.context);
}
void Ui::change_settings(lv_event_t* event) {
    auto* self = static_cast<Ui*>(lv_event_get_user_data(event));
    if (self->restart_pending_) {
        lv_slider_set_value(self->brightness_, self->settings_.brightness, LV_ANIM_OFF);
        if (self->settings_.night_mode) lv_obj_add_state(self->night_, LV_STATE_CHECKED);
        else lv_obj_remove_state(self->night_, LV_STATE_CHECKED);
        return;
    }
    self->notify_settings();
}
void Ui::open_ble(lv_event_t* event) {
    auto* self = static_cast<Ui*>(lv_event_get_user_data(event));
    if (self->restart_pending_) return;
    lv_obj_add_flag(self->settings_panel_, LV_OBJ_FLAG_HIDDEN);
    lv_obj_remove_flag(self->ble_panel_, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(self->ble_panel_);
}

void Ui::close_ble(lv_event_t* event) {
    auto* self = static_cast<Ui*>(lv_event_get_user_data(event));
    self->request_ble(BleRequest::Disconnect);
    if (self->actions_.ble_disconnect) self->actions_.ble_disconnect(self->actions_.context);
    lv_obj_add_flag(self->ble_panel_, LV_OBJ_FLAG_HIDDEN);
    lv_obj_remove_flag(self->settings_panel_, LV_OBJ_FLAG_HIDDEN);
}

void Ui::scan_ble(lv_event_t* event) {
    auto* self = static_cast<Ui*>(lv_event_get_user_data(event));
    if (lv_obj_has_flag(self->ble_panel_, LV_OBJ_FLAG_HIDDEN) ||
        lv_obj_has_state(self->ble_scan_, LV_STATE_DISABLED) || !self->actions_.ble_scan) return;
    self->request_ble(BleRequest::Scan);
    self->actions_.ble_scan(self->actions_.context);
}

void Ui::disconnect_ble(lv_event_t* event) {
    auto* self = static_cast<Ui*>(lv_event_get_user_data(event));
    if (lv_obj_has_flag(self->ble_panel_, LV_OBJ_FLAG_HIDDEN) ||
        lv_obj_has_state(self->ble_disconnect_, LV_STATE_DISABLED) || !self->actions_.ble_disconnect) return;
    self->request_ble(BleRequest::Disconnect);
    self->actions_.ble_disconnect(self->actions_.context);
}

void Ui::inspect_ble(lv_event_t* event) {
    auto* row = static_cast<BleRow*>(lv_event_get_user_data(event));
    auto* self = row->owner;
    if (!row->selectable || lv_obj_has_flag(self->ble_panel_, LV_OBJ_FLAG_HIDDEN) ||
        !self->actions_.ble_inspect) return;
    self->request_ble(BleRequest::Inspect);
    self->actions_.ble_inspect(row->device, self->actions_.context);
}
}  // namespace dpf
