#include "history_store.hpp"
#include "field_state.hpp"
#include "adapter_store.hpp"
#include "ecu_store.hpp"
#include "regen_raw_store.hpp"
#include "adapter_result_schedule.hpp"
#include "ble_report_store.hpp"
#include "preferences_store.hpp"
#include "bench_console.hpp"
#include "board_orientation.hpp"
#include "display_lock.hpp"
#include "display_start.hpp"
#include "save_schedule.hpp"
#include "sleep_control.hpp"
#include "power_log.hpp"
#include "dpf/ble.hpp"
#include "dpf/ble_elm.hpp"
#include "dpf/live_reader.hpp"
#include "dpf/keys.hpp"
#include "dpf/ui.hpp"
#include "dpf/audio.hpp"
#include "dpf/sound_policy.hpp"
#include "dpf/power.hpp"
#include "dpf/power_policy.hpp"
#include "bsp/esp-bsp.h"
#include "bsp/display.h"
#include "esp_log.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "esp_system.h"
#include "esp_random.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cmath>
#include <memory>
#include <new>
#include <optional>

namespace {
constexpr char tag[] = "dpf_field";
enum class BleAction : uint8_t { Scan, Inspect, Disconnect };
struct BleCommand { BleAction action; dpf::BleDevice peer{}; };
struct Controls {
    QueueHandle_t settings = nullptr;
    QueueHandle_t ble = nullptr;
    QueueHandle_t preferences = nullptr;
    QueueHandle_t navigation = nullptr;
    QueueHandle_t references = nullptr;
    std::atomic<bool> reference_queue_error{false};
    std::atomic<bool> ble_queue_error{false};
    std::atomic<dpf::SoundCue> sound_requested{dpf::SoundCue::None};
    std::atomic<bool> adapter_requested{false};
    std::atomic<bool> ecu_requested{false};
    std::atomic<bool> live_requested{false};
    std::atomic<bool> restart_requested{false};
    std::atomic<bool> sleep_requested{false};
    std::atomic<bool> power_off_requested{false};
};
struct MonitorRuntime {
    dpf::Monitor monitor;
    dpf::Snapshot state;
    dpf::Ui ui;
};
uint64_t uptime_ms() { return static_cast<uint64_t>(esp_timer_get_time()) / 1000; }
void log_memory() {
    ESP_LOGI(tag, "Memory internal=%u DMA_largest=%u PSRAM=%u",
        static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT)),
        static_cast<unsigned>(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA)),
        static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_SPIRAM)));
}
std::optional<uint64_t> latest_live_reading(const dpf::ecu::LiveSnapshot& live, uint64_t now) {
    if (!live.active || !live.sample.connected) return std::nullopt;
    const auto& sample = live.sample;
    std::optional<uint64_t> latest;
    for (const auto* metric : {&sample.soot_calculated_g, &sample.soot_measured_g, &sample.temperature_c,
                               &sample.differential_pressure_mbar, &sample.distance_since_regen_km}) {
        if (metric->quality(now) == dpf::Quality::Valid && (!latest || metric->timestamp_ms > *latest))
            latest = metric->timestamp_ms;
    }
    return latest;
}
void delete_controls(Controls& c) {
    for (const auto queue : {c.settings, c.ble, c.preferences, c.navigation, c.references}) if (queue) vQueueDelete(queue);
}
void settings_changed(const dpf::Settings& value, void* context) {
    xQueueOverwrite(static_cast<Controls*>(context)->settings, &value);
}
void preferences_changed(const dpf::Preferences& value, void* context) {
    xQueueOverwrite(static_cast<Controls*>(context)->preferences, &value);
}
void sound_test(dpf::SoundCue cue, void* context) { static_cast<Controls*>(context)->sound_requested = cue; }
void adapter_test(void* context) { static_cast<Controls*>(context)->adapter_requested = true; }
void ecu_test(void* context) { static_cast<Controls*>(context)->ecu_requested = true; }
void live_test(void* context) { auto& c=*static_cast<Controls*>(context);c.power_off_requested=false;c.live_requested=true; }
void regen_reference(bool active,void* context) {
    auto& c=*static_cast<Controls*>(context);const uint8_t value=active?2:1;
    if(xQueueSend(c.references,&value,0)!=pdTRUE)c.reference_queue_error=true;
}
void power_off(void* context) { static_cast<Controls*>(context)->power_off_requested = true; }
void restart(void* context) { static_cast<Controls*>(context)->restart_requested = true; }
void queue_ble(Controls& controls, const BleCommand& command) {
    if (xQueueSend(controls.ble, &command, 0) != pdTRUE) controls.ble_queue_error = true;
}
void ble_scan(void* context) { queue_ble(*static_cast<Controls*>(context), {BleAction::Scan, {}}); }
void ble_inspect(const dpf::BleDevice& peer, void* context) { queue_ble(*static_cast<Controls*>(context), {BleAction::Inspect, peer}); }
void ble_disconnect(void* context) { queue_ble(*static_cast<Controls*>(context), {BleAction::Disconnect, {}}); }
}

extern "C" void app_main() {
    ESP_LOGI(tag, "DPF Monitor 0.9.22 MONITOR / release candidate");
    const auto wake_trace = monitor_sleep_trace();
    const bool retained_park = monitor_was_parked();
    ESP_LOGI("field", "SLEEP_TRACE phase=%u cycles=%u elapsed_ms=%u cause=%u usb=%u reason=%u",
        static_cast<unsigned>(wake_trace.phase), static_cast<unsigned>(wake_trace.cycles),
        static_cast<unsigned>(wake_trace.elapsed_ms), static_cast<unsigned>(wake_trace.cause),
        static_cast<unsigned>(wake_trace.usb), static_cast<unsigned>(wake_trace.reason));
    // Keep the 50-record buffers in PSRAM so display and BLE have internal RAM.
    void* memory = heap_caps_malloc(sizeof(MonitorRuntime), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!memory) {
        ESP_LOGE(tag, "Monitor allocation failed");
        return;
    }
    const auto release_runtime = [](MonitorRuntime* value) {
        value->~MonitorRuntime();
        heap_caps_free(value);
    };
    const std::unique_ptr<MonitorRuntime, decltype(release_runtime)> runtime(new (memory) MonitorRuntime, release_runtime);
    auto& [monitor, state, ui] = *runtime;
    HistoryStore store;
    static BleReportStore ble_store;
    PreferencesStore preferences_store;
    AdapterStore adapter_store;
    static EcuStore ecu_store;
    static RegenRawStore regen_raw;
    const uint32_t boot_id=esp_random();
    bool trace_requested=false;
    static PowerLog power_log;
    dpf::Preferences preferences;
    static dpf::BleSerialProfile adapter_profile;
    SaveSchedule saves, preference_saves;
    if (store.open()) {
        const auto result = store.load(monitor);
        if (result == dpf::RestoreResult::RestoredInterrupted || store.initial_settings_imported()) {
            saves.event(); saves.attempted(store.save(monitor), uptime_ms());
        }
    }
    ble_store.open();
    preferences_store.open(preferences);
    adapter_store.open();
    ecu_store.open();
    regen_raw.open();
    power_log.open();
    bool adapter_configured = adapter_store.load(adapter_profile);
    bool user_paused = monitor_automation_paused();
    bool screen_dark = retained_park;
    bool parked = retained_park;
    bool parked_boot = retained_park;
    Controls controls;
    controls.settings = xQueueCreate(1, sizeof(dpf::Settings));
    controls.ble = xQueueCreate(4, sizeof(BleCommand));
    controls.preferences = xQueueCreate(1, sizeof(dpf::Preferences));
    controls.references = xQueueCreate(8,sizeof(uint8_t));
    controls.navigation = xQueueCreate(8, sizeof(dpf::KeyAction));
    if (!controls.settings || !controls.ble || !controls.preferences || !controls.navigation || !controls.references) {
        ESP_LOGE(tag, "Control allocation failed"); delete_controls(controls); return;
    }
    auto* display = start_monitor_display();
    if (!display) { ESP_LOGE(tag, "Display/touch initialization failed"); delete_controls(controls); return; }
    BoardOrientation orientation;
    static dpf::BleSnapshot ble_snapshot;
    static dpf::BleElmSnapshot elm_snapshot;
    static dpf::ecu::Snapshot ecu_snapshot;
    static dpf::ecu::LiveSnapshot live_snapshot;
    static dpf::AudioSnapshot audio_snapshot;
    auto flush_raw_trace = [&] {
        dpf::ble_live_snapshot(live_snapshot);
        const auto current=uptime_ms();uint8_t reference=0;
        while(xQueueReceive(controls.references,&reference,0)==pdTRUE)
            regen_raw.observe(live_snapshot,boot_id,current,static_cast<dpf::ecu::Reference>(reference));
        if (!parked || latest_live_reading(live_snapshot, current))
            regen_raw.observe(live_snapshot, boot_id, current);
        regen_raw.cancel_export();return regen_raw.flush(current,true);
    };
    dpf::SoundPolicy sound_policy;
    auto logged_regeneration = dpf::RegenStatus::Unknown;
    monitor.snapshot(uptime_ms(), state);
    uint32_t logged_cycle_id = state.history.records.front().id;
    BenchConsole console;
    {
        DisplayLock lock(1000);
        if (!lock.acquired()) { ESP_LOGE(tag, "LVGL startup lock failed"); delete_controls(controls); return; }
        dpf::UiActions actions;
        actions.settings_changed = settings_changed; actions.context = &controls;
        actions.ble_scan = ble_scan; actions.ble_inspect = ble_inspect; actions.ble_disconnect = ble_disconnect;
        actions.preferences_changed = preferences_changed; actions.sound_test = sound_test;
        actions.bench_test = adapter_test; actions.restart = restart;
        actions.ecu_test = ecu_test;
        actions.power_off = power_off;
        actions.live_test = live_test;
        actions.regen_reference = regen_reference;
        ui.create(lv_display_get_screen_active(display), actions);
        ui.update_preferences(preferences);
        state.sample.experimental = true;
        ui.update(state, uptime_ms(), store.error());
        ui.update_dashboard_link(adapter_configured ? dpf::DashboardLink::Connecting : dpf::DashboardLink::NoAdapter);
    }
    ESP_LOGI(tag, "Field dashboard created; dpf_live history only");
    const auto startup_settings = state.settings;
    const unsigned startup_brightness = startup_settings.night_mode ? std::min<unsigned>(startup_settings.brightness, 20) : startup_settings.brightness;
    if (!retained_park && !reveal_monitor_display(startup_brightness)) {
        ESP_LOGE(tag, "First-frame reveal failed / restarting dark");
        vTaskDelay(pdMS_TO_TICKS(1000)); esp_restart();
    }
    dpf::ble_allow_vehicle_radio(!parked && !user_paused);
    bool ble_started = !parked && dpf::ble_diagnostics_start();
    if (!parked && !ble_started) ESP_LOGE(tag, "BLE unavailable");
    dpf::audio_start();
    const bool keys_started = dpf::board_keys_start();
    if (!keys_started) ESP_LOGE(tag, "KEY3 input unavailable; USB navigation remains available");
    console.open();
    bool automatic_monitoring = adapter_configured && !user_paused && !parked;
    bool start_accepted = automatic_monitoring && ble_started && dpf::ble_live_start(adapter_profile);
    uint64_t start_attempt_at = uptime_ms();
    uint64_t diagnostic_until = 0, diagnostic_started=0;
    unsigned diagnostic_kind=0;
    dpf::CommunicationWindow communication;
    if(automatic_monitoring)communication.resume(uptime_ms());
    if (!retained_park) {
        power_log.add({static_cast<uint32_t>(PowerEvent::Boot),boot_id,static_cast<uint32_t>(uptime_ms()),0,UINT32_MAX,0,static_cast<uint32_t>(esp_reset_reason()),1});
        power_log.flush();
    }
    const auto probe_started_at = uptime_ms();
    if (retained_park) ESP_LOGI("field", "PARK_RETAINED screen=dark");
    log_memory();
    uint64_t brightness_attempt = 0, report_attempt = 0;
    int applied_brightness = static_cast<int>(startup_brightness);
    const char* display_error = nullptr;
    const char* action_error = nullptr;
    char adapter_error[96]{};
    bool adapter_view_dirty = true, report_saved = false, report_attempted = false;
    uint32_t applied_audio_revision = UINT32_MAX, applied_elm_revision = UINT32_MAX;
    uint32_t backend_revision = UINT32_MAX, ble_view_revision = 0, applied_ble_revision = UINT32_MAX;
    uint32_t missed_locks = 0;
    auto previous_ble_phase = dpf::BlePhase::Unavailable;
    auto previous_elm_phase = dpf::BleElmPhase::Unconfigured;
    AdapterResultSchedule result_saves;
    uint32_t ecu_saved_revision = UINT32_MAX, ecu_view_revision = UINT32_MAX, ecu_start_revision = 0;
    uint64_t ecu_save_attempt = 0;
    bool ecu_save_attempted = false, ecu_request_pending = false, ecu_view_dirty = true;
    char ecu_error[96]{};
    uint32_t live_view_revision = UINT32_MAX, live_elm_revision = UINT32_MAX;
    bool live_view_dirty = true;
    char live_error[96]{};
    dpf::BatterySnapshot battery;
    uint64_t battery_read_at = 0;
    bool battery_read = false, battery_dirty = false;
    dpf::PowerPolicy power_policy;
    char power_error[96]{};
    dpf::FreshConfirmation fresh_confirmation;
    dpf::LowBatteryPolicy low_battery;
    uint64_t service_until = 0, dark_since = 0, log_flush_at = 0, persistence_retry_at=0;
    uint32_t confirmation_link = 0;
    bool recovery_requested=false;
    std::optional<uint64_t> last_obd_data;
    dpf::WakePolicy parked_wake(parked_boot?static_cast<dpf::UsbPower>(wake_trace.usb):dpf::UsbPower::Unknown);
    uint64_t blank_failed_since=0, quiet_requested_at=0;
    bool quiet_confirmed=parked_boot;

    auto event = [&](PowerEvent kind, unsigned detail=0) {
        const auto now=uptime_ms(); const auto fresh=last_obd_data;
        power_log.add({static_cast<uint32_t>(kind),boot_id,static_cast<uint32_t>(now),
            static_cast<uint32_t>(dpf::usb_power(battery)),fresh?static_cast<uint32_t>(now-*fresh):UINT32_MAX,
            static_cast<uint32_t>(elm_snapshot.phase),detail,1});
        ESP_LOGI("powerlog","EVENT=%u boot=%u uptime=%llu error=%.70s",static_cast<unsigned>(kind),boot_id,static_cast<unsigned long long>(now),elm_snapshot.message);
    };

    while (true) {
        auto now = uptime_ms();
        if (!battery_read || now - battery_read_at >= 1000) {
            battery = dpf::board_battery_read(); // Outside LVGL lock; bounded I2C reads only.
            battery_read_at = uptime_ms(); battery_read = true; battery_dirty = true;
            now = battery_read_at;
        }
        if(parked && !user_paused && parked_wake.update(dpf::usb_power(battery),false,now)==dpf::WakeAction::Resume) {
            controls.power_off_requested=false;controls.live_requested=true;
        }
        console.poll([&](BenchCommand input) {
            auto action = dpf::KeyAction::None;
            switch (input) {
            case BenchCommand::Status: {
                monitor.snapshot(now, state);
                ESP_LOGI("field","REGEN_LOG records=%u overwritten=%llu",static_cast<unsigned>(regen_raw.journal().size()),static_cast<unsigned long long>(regen_raw.journal().overwritten()));
                const auto& sample = state.sample;
                dpf::PmuBootStatus power_status{};
                if (dpf::board_pmu_boot_status(power_status)) {
                    ESP_LOGI("field", "PMU_BOOT on=0x%02x off=0x%02x",
                        static_cast<unsigned>(power_status.power_on), static_cast<unsigned>(power_status.power_off));
                }
                ESP_LOGI("field", "LIVE_VALUES test=%u connected=%u calc_q=%u calc_g=%.2f meas_q=%u meas_g=%.2f temp_q=%u temp_c=%.1f pressure_q=%u pressure_mbar=%.0f distance_q=%u distance_km=%.1f regen=%u",
                    static_cast<unsigned>(sample.experimental), static_cast<unsigned>(sample.connected),
                    static_cast<unsigned>(sample.soot_calculated_g.quality(now)), sample.soot_calculated_g.value,
                    static_cast<unsigned>(sample.soot_measured_g.quality(now)), sample.soot_measured_g.value,
                    static_cast<unsigned>(sample.temperature_c.quality(now)), sample.temperature_c.value,
                    static_cast<unsigned>(sample.differential_pressure_mbar.quality(now)), sample.differential_pressure_mbar.value,
                    static_cast<unsigned>(sample.distance_since_regen_km.quality(now)), sample.distance_since_regen_km.value,
                    static_cast<unsigned>(state.regeneration));
                const auto load = sample.soot_load(now);
                const auto& outlet = sample.detail(dpf::DetailMetric::OutletTemperature);
                const auto& since_regen = sample.detail(dpf::DetailMetric::TimeSinceRegen);
                const auto& odometer = sample.detail(dpf::DetailMetric::Odometer);
                ESP_LOGI("field", "DPF_DETAILS load_q=%u load_pct=%.1f rate_q=%u rate_g_min=%.2f rtt_q=%u rtt_ms=%.1f outlet_q=%u outlet_c=%.1f time_q=%u time_min=%.2f odo_q=%u odo_km=%.0f",
                    static_cast<unsigned>(load.quality(now)), load.value,
                    static_cast<unsigned>(sample.soot_rate_g_per_min.quality(now)), sample.soot_rate_g_per_min.value,
                    static_cast<unsigned>(sample.mean_response_ms.quality(now)), sample.mean_response_ms.value,
                    static_cast<unsigned>(outlet.quality(now, dpf::kAdditionalMetricMaxAgeMs)), outlet.value,
                    static_cast<unsigned>(since_regen.quality(now, dpf::kAdditionalMetricMaxAgeMs)), since_regen.value,
                    static_cast<unsigned>(odometer.quality(now, dpf::kAdditionalMetricMaxAgeMs)), odometer.value);
                const auto& oil_ash = sample.detail(dpf::DetailMetric::OilAsh);
                ESP_LOGI("field", "OIL_ASH quality=%u estimate_g=%.2f",
                    static_cast<unsigned>(oil_ash.quality(now, dpf::kOilAshMaxAgeMs)), oil_ash.value);
                ESP_LOGI("field", "POWER_TIMERS legacy_battery_s=%u no_data_min=%u probe=%u",
                    static_cast<unsigned>(preferences.battery_sleep_seconds),
                    static_cast<unsigned>(preferences.no_data_sleep_minutes), 0u);
                const auto trace = monitor_sleep_trace();
                ESP_LOGI("field", "STANDBY_TRACE phase=%u cycles=%u cause=%u usb=%u reason=%u", static_cast<unsigned>(trace.phase),
                    static_cast<unsigned>(trace.cycles), static_cast<unsigned>(trace.cause),
                    static_cast<unsigned>(trace.usb), static_cast<unsigned>(trace.reason));
                ESP_LOGI("field", "STATUS version=0.9.22 mode=MONITOR history=%u pending=%u brightness=%u night=%u sound=%u volume=%u screen=%u profile=%u elm=%u voltage_available=%u voltage=%.2f tiles=%u,%u,%u,%u,%u,%u ecu=%u ecu_identity=%u ecu_records=%u ecu_saved=%u live=%u test=%u battery_state=%u battery_available=%u battery_percent=%u usb=%u charging=%u usb_valid=%u sleep_in=%u sound_style=%u theme=%u",
                    static_cast<unsigned>(state.history.count), static_cast<unsigned>(state.pending),
                    static_cast<unsigned>(state.settings.brightness), static_cast<unsigned>(state.settings.night_mode),
                    static_cast<unsigned>(preferences.regeneration_sound), static_cast<unsigned>(preferences.sound_volume),
                    static_cast<unsigned>(ui.screen()), static_cast<unsigned>(adapter_configured),
                    static_cast<unsigned>(elm_snapshot.phase), static_cast<unsigned>(elm_snapshot.voltage_available),
                    elm_snapshot.voltage_available ? elm_snapshot.voltage_v : 0.0,
                    static_cast<unsigned>(preferences.dashboard[0]), static_cast<unsigned>(preferences.dashboard[1]),
                    static_cast<unsigned>(preferences.dashboard[2]), static_cast<unsigned>(preferences.dashboard[3]),
                    static_cast<unsigned>(preferences.dashboard[4]), static_cast<unsigned>(preferences.dashboard[5]),
                    static_cast<unsigned>(ecu_snapshot.phase), static_cast<unsigned>(ecu_snapshot.identity_matched),
                    static_cast<unsigned>(ecu_snapshot.record_count), static_cast<unsigned>(ecu_store.has_report()),
                    static_cast<unsigned>(live_snapshot.active), static_cast<unsigned>(state.sample.experimental),
                    static_cast<unsigned>(battery.state), static_cast<unsigned>(battery.state == dpf::BatteryState::Ready),
                    static_cast<unsigned>(battery.percent), static_cast<unsigned>(battery.usb), static_cast<unsigned>(battery.charging),
                    static_cast<unsigned>(battery.usb_valid), power_policy.remaining_seconds(now),
                    static_cast<unsigned>(preferences.sound_style), static_cast<unsigned>(preferences.display_theme));
                ESP_LOGI("field","PARK_STATE parked=%u auto=%u window=%u last_data_age_ms=%llu",parked,automatic_monitoring,
                    communication.allowed(now),last_obd_data?static_cast<unsigned long long>(now-*last_obd_data):UINT64_MAX);
                log_memory(); break;
            }
            case BenchCommand::Adapter: controls.adapter_requested = true; break;
            case BenchCommand::Ecu: controls.ecu_requested = true; break;
            case BenchCommand::Live: controls.power_off_requested=false;controls.live_requested = true; break;
            case BenchCommand::Report: ecu_store.dump(); break;
            case BenchCommand::Trace: trace_requested=true; break;
            case BenchCommand::ReferenceActive: regen_reference(true,&controls);break;
            case BenchCommand::ReferenceInactive: regen_reference(false,&controls);break;
            case BenchCommand::Bind: {
                const bool bound = adapter_store.bind_observed_report(ble_store.saved_report(), adapter_profile);
                if (bound) adapter_configured = true;
                std::snprintf(adapter_error, sizeof(adapter_error), "%s", bound ? "" : adapter_store.error());
                adapter_view_dirty = true;
                ESP_LOGI("field", "ADAPTER_BIND %s", bound ? "SAVED" : "FAILED"); break;
            }
            case BenchCommand::PowerLog: power_log.dump(); break;
            case BenchCommand::PowerOff: controls.power_off_requested=true; break;
            case BenchCommand::Disconnect:
                dpf::ble_allow_vehicle_radio(false);
                if (dpf::ble_diagnostics_disconnect()) {
                    automatic_monitoring=false;user_paused=true;communication.park();set_monitor_automation_paused(true);event(PowerEvent::Paused);
                }
                break;
            case BenchCommand::Sound: controls.sound_requested = dpf::SoundCue::RegenStart; break;
            case BenchCommand::Restart: controls.restart_requested = true; break;
            case BenchCommand::Sleep: controls.sleep_requested = true; break;
            case BenchCommand::SleepProbe:
                controls.power_off_requested=true; // Legacy command now means PARK; no timer probes.
                break;
            case BenchCommand::Next: action = dpf::KeyAction::Next; break;
            case BenchCommand::Previous: action = dpf::KeyAction::Previous; break;
            case BenchCommand::Settings: action = dpf::KeyAction::Settings; break;
            default: ESP_LOGI("field", "Commands: status live adapter ecu report trace ref_active ref_inactive bind disconnect sound restart sleep sleep_probe powerlog park next prev settings"); break;
            }
            if (action != dpf::KeyAction::None && xQueueSend(controls.navigation, &action, 0) != pdTRUE)
                ESP_LOGW(tag, "Navigation queue full");
        });
        dpf::Settings settings;
        if (xQueueReceive(controls.settings, &settings, 0) == pdTRUE && monitor.set_settings(settings)) saves.settings_edited(now);
        dpf::Preferences preference_edit;
        if (xQueueReceive(controls.preferences, &preference_edit, 0) == pdTRUE &&
            dpf::valid_preferences(preference_edit) && !(preference_edit == preferences)) {
            preferences = preference_edit; preference_saves.settings_edited(now);
        }
        const bool ecu_requested = controls.ecu_requested.exchange(false);
        const bool adapter_requested = controls.adapter_requested.exchange(false);
        const bool live_requested = controls.live_requested.exchange(false);
        if ((adapter_requested || ecu_requested || live_requested) && !controls.power_off_requested.load()) {
            result_saves.reset();
            if (!adapter_configured) adapter_configured = adapter_store.bind_observed_report(ble_store.saved_report(), adapter_profile);
            if (adapter_configured && !ble_started) ble_started=dpf::ble_diagnostics_start();
            if (ble_started && adapter_configured) dpf::ble_allow_vehicle_radio(true);
            const bool accepted = ble_started && adapter_configured && (ecu_requested ? dpf::ble_ecu_start(adapter_profile) :
                live_requested ? dpf::ble_live_start(adapter_profile) : dpf::ble_elm_start(adapter_profile));
            if (accepted) {
                parked=false;parked_boot=false;set_monitor_parked(false,dpf::usb_power(battery));
                controls.power_off_requested=false;service_until=now+120000;
                if(screen_dark) { reveal_monitor_display(static_cast<unsigned>(applied_brightness));screen_dark=false; }
                automatic_monitoring = live_requested && !ecu_requested;
                if (automatic_monitoring) {
                    user_paused=false;set_monitor_automation_paused(false);diagnostic_until=0;
                    start_accepted=true;communication.resume(now);event(PowerEvent::AutoResumed);
                } else { diagnostic_until=now+120000;diagnostic_started=now;diagnostic_kind=ecu_requested?1:2; }
            }
            if (!accepted && (parked || user_paused)) dpf::ble_allow_vehicle_radio(false);
            std::snprintf(adapter_error, sizeof(adapter_error), "%s", accepted ? "" :
                adapter_store.error() ? adapter_store.error() : "ADAPTER START NOT ACCEPTED");
            adapter_view_dirty = true;
            if (live_requested) {
                live_view_dirty = true;
                std::snprintf(live_error, sizeof(live_error), "%s", accepted ? "" : adapter_error);
            }
            if (ecu_requested) {
                ecu_request_pending = accepted; ecu_start_revision = ecu_snapshot.revision;
                ecu_view_dirty = true; ecu_save_attempted = false;
                std::snprintf(ecu_error, sizeof(ecu_error), "%s", accepted ? "" : adapter_error);
            }
        }
        const auto preview = controls.sound_requested.exchange(dpf::SoundCue::None);
        if (preview != dpf::SoundCue::None) dpf::audio_play(preview, preferences.sound_style, preferences.sound_volume);
        bool command_failed = false;
        BleCommand command;
        while (xQueueReceive(controls.ble, &command, 0) == pdTRUE) {
            if (controls.power_off_requested.load()) continue;
            if (command.action!=BleAction::Disconnect) {
                if (!ble_started) ble_started=dpf::ble_diagnostics_start();
                if (ble_started) dpf::ble_allow_vehicle_radio(true);
            } else dpf::ble_allow_vehicle_radio(false);
            bool accepted = false;
            switch (command.action) {
            case BleAction::Scan: accepted = dpf::ble_diagnostics_scan(); break;
            case BleAction::Inspect: accepted = dpf::ble_diagnostics_inspect(command.peer); break;
            case BleAction::Disconnect: accepted = dpf::ble_diagnostics_disconnect(); break;
            }
            if (accepted) {
                automatic_monitoring=false;
                if(command.action==BleAction::Disconnect) {
                    user_paused=true;communication.park();set_monitor_automation_paused(true);diagnostic_until=0;event(PowerEvent::Paused);
                } else {
                    parked=false;parked_boot=false;set_monitor_parked(false,dpf::usb_power(battery));
                    diagnostic_until=now+120000;diagnostic_started=now;diagnostic_kind=3;service_until=diagnostic_until;
                }
            }
            if(!accepted && (parked || user_paused))dpf::ble_allow_vehicle_radio(false);
            action_error = accepted ? nullptr : "BLE COMMAND NOT ACCEPTED"; command_failed |= !accepted;
        }
        if (controls.ble_queue_error.exchange(false)) { action_error = "BLE QUEUE FULL"; command_failed = true; }
        dpf::ble_diagnostics_snapshot(ble_snapshot);
        const bool report_ready = ble_snapshot.phase == dpf::BlePhase::Ready && ble_snapshot.selected_index >= 0 &&
            static_cast<size_t>(ble_snapshot.selected_index) < ble_snapshot.device_count;
        if (!report_ready) { report_saved = report_attempted = false; }
        else if (!report_saved && (!report_attempted || now - report_attempt >= 2000)) {
            report_attempted = true; report_attempt = now; report_saved = ble_store.save(ble_snapshot);
        }
        if (previous_ble_phase != ble_snapshot.phase) {
            ESP_LOGI(tag, "BLE phase=%u: %s", static_cast<unsigned>(ble_snapshot.phase), ble_snapshot.message);
            previous_ble_phase = ble_snapshot.phase;
        }
        if (backend_revision != ble_snapshot.revision || command_failed) {
            backend_revision = ble_snapshot.revision; ++ble_view_revision;
        }
        ble_snapshot.revision = ble_view_revision;
        if (action_error && ble_snapshot.phase != dpf::BlePhase::Error) {
            ble_snapshot.phase = dpf::BlePhase::Error;
            std::snprintf(ble_snapshot.message, sizeof(ble_snapshot.message), "%s", action_error);
        } else if (report_saved) {
            std::snprintf(ble_snapshot.message, sizeof(ble_snapshot.message), "GATT report saved / adapter check available in settings");
        }
        dpf::ble_elm_snapshot(elm_snapshot);
        dpf::ble_ecu_snapshot(ecu_snapshot);
        dpf::ble_live_snapshot(live_snapshot);
        // A BLE reply may arrive while controls/NVS were handled above. Capture
        // the render time after the snapshot so fresh metrics are never future
        // dated relative to this frame's earlier loop-start timestamp.
        now = uptime_ms();
        const auto sleep_reason = [&](dpf::UsbPower usb, uint64_t time) {
            const auto fresh = latest_live_reading(live_snapshot, time);
            return power_policy.update(usb, time, fresh,
                0, preferences.no_data_sleep_minutes * 60000ULL);
        };
        auto due = sleep_reason(dpf::usb_power(battery), now);
        const auto fresh=latest_live_reading(live_snapshot,now);
        if(fresh && (!last_obd_data || *fresh>*last_obd_data))last_obd_data=fresh;
        if(automatic_monitoring)communication.observe(fresh,now);
        if (confirmation_link!=live_snapshot.connection_id) { fresh_confirmation={};confirmation_link=live_snapshot.connection_id; }
        const bool confirmed_data=fresh_confirmation.update(fresh,now);
        dpf::BleHealthSnapshot health;dpf::ble_health_snapshot(health);
        const uint32_t clock32=static_cast<uint32_t>(now);
        if(automatic_monitoring && now-probe_started_at>15000 &&
            (health.recovery_required || !ble_started || !health.host_running ||
             clock32-health.heartbeat_ms>10000 ||
             (health.command_pending && clock32-health.pending_since_ms>15000))) {
            if(!recovery_requested) event(PowerEvent::Recovery,2);
            recovery_requested=true;
        }
        const bool diagnostic_done = now-diagnostic_started>2000 &&
            ((diagnostic_kind==1 && !ecu_request_pending && ecu_report_ready(ecu_snapshot)) ||
             (diagnostic_kind==2 && (elm_snapshot.phase==dpf::BleElmPhase::Ready || elm_snapshot.phase==dpf::BleElmPhase::Error)) ||
             (diagnostic_kind==3 && (ble_snapshot.phase==dpf::BlePhase::Ready || ble_snapshot.phase==dpf::BlePhase::Error)));
        const bool diagnostic_expired=diagnostic_until && now>=diagnostic_until;
        if(diagnostic_until && (diagnostic_expired || diagnostic_done)) {
            const auto deadline=diagnostic_until;
            diagnostic_until=0;diagnostic_kind=0;service_until=0;
            if(!diagnostic_expired && !user_paused && !controls.power_off_requested.load() && !recovery_requested) {
                automatic_monitoring=adapter_configured;
                communication.resume(now,std::min<uint64_t>(60000,deadline-now));
                start_accepted=automatic_monitoring && dpf::ble_live_start(adapter_profile);
                start_attempt_at=now;
            }
        }
        if(diagnostic_until && !controls.power_off_requested.load())due=dpf::SleepReason::None;
        if (automatic_monitoring && !start_accepted && ble_started && now-start_attempt_at>=2000 && communication.allowed(now)) {
            start_attempt_at=now;start_accepted=dpf::ble_live_start(adapter_profile);
        }
        if(!parked && (controls.power_off_requested.load() || recovery_requested || diagnostic_expired ||
           (automatic_monitoring && !communication.allowed(now)))) {
            parked=true;automatic_monitoring=false;communication.park();diagnostic_until=0;
            set_monitor_parked(true,dpf::usb_power(battery));
            parked_wake=dpf::WakePolicy(dpf::usb_power(battery));
            event(PowerEvent::Paused,controls.power_off_requested.load()?1:2);
            // Stop commands first, even when persistence/display subsequently fail.
            dpf::ble_allow_vehicle_radio(false);
            quiet_requested_at=now;quiet_confirmed=!ble_started;
            if (ble_started && !dpf::ble_diagnostics_disconnect()) recovery_requested=true;
        }
        if(parked && !quiet_confirmed && now>quiet_requested_at) {
            quiet_confirmed=!health.monitoring_requested && !health.command_pending && !health.recovery_required &&
                ble_snapshot.phase==dpf::BlePhase::Idle;
            if(!quiet_confirmed && now-quiet_requested_at>=2000) recovery_requested=true;
        }
        if (now-log_flush_at>=15000) { power_log.flush();log_flush_at=now; }

        if (ecu_request_pending && ecu_snapshot.revision != ecu_start_revision) ecu_request_pending = false;
        if (!ecu_request_pending && ecu_report_ready(ecu_snapshot) &&
            ecu_snapshot.revision != ecu_saved_revision && (!ecu_save_attempted || now - ecu_save_attempt >= 2000)) {
            ecu_save_attempted = true; ecu_save_attempt = now;
            if (ecu_store.save(ecu_snapshot, now)) ecu_saved_revision = ecu_snapshot.revision;
            ecu_view_dirty = true;
        }
        if (result_saves.due(elm_snapshot.phase, elm_snapshot.voltage_available, now))
            result_saves.attempted(adapter_store.save_result(elm_snapshot, now), now);
        if (elm_snapshot.phase != previous_elm_phase) {
            ESP_LOGI(tag, "ELM phase=%u identity=%.*s: %s", static_cast<unsigned>(elm_snapshot.phase), 48,
                elm_snapshot.identity, elm_snapshot.message);
            previous_elm_phase = elm_snapshot.phase;
        }
        // An unsuccessful dark reconnect must not fill the trip journal while parked.
        uint8_t reference=0;
        if (!parked || latest_live_reading(live_snapshot, now))
            regen_raw.observe(live_snapshot, boot_id, now);
        while(xQueueReceive(controls.references,&reference,0)==pdTRUE)
            regen_raw.observe(live_snapshot,boot_id,now,static_cast<dpf::ecu::Reference>(reference));
        if(controls.reference_queue_error.exchange(false))ESP_LOGE("regen_raw","Reference queue full / marker not recorded");
        regen_raw.flush(now);
        if(trace_requested){regen_raw.start_export(now);trace_requested=false;}
        regen_raw.pump_export();
        auto telemetry = live_snapshot.sample;
        telemetry.timestamp_ms = now;
        telemetry.experimental = true;
        telemetry.connected = !parked && live_snapshot.active && telemetry.connected;
        telemetry.total_distance_km = {};
        if (monitor.ingest(telemetry)) saves.event();
        monitor.snapshot(now, state);
        if (state.regeneration != logged_regeneration) {
            ESP_LOGI("regen", "state=%u link=%u pending=%u partial=%u uncertain=%u",
                static_cast<unsigned>(state.regeneration), static_cast<unsigned>(live_snapshot.connection_id),
                state.pending, state.partial, state.uncertain);
            logged_regeneration = state.regeneration;
        }
        if (state.history.count && state.history.records.front().id != logged_cycle_id) {
            const auto& cycle = state.history.records.front();
            ESP_LOGI("regen", "cycle=%u outcome=%u duration_ms=%llu estimated_interval_km=%.1f odometer_candidate_km=%u",
                static_cast<unsigned>(cycle.id), static_cast<unsigned>(cycle.outcome),
                static_cast<unsigned long long>(cycle.duration_ms), cycle.interval_km.value_or(-1),
                static_cast<unsigned>(cycle.candidate_odometer_km.value_or(0)));
            logged_cycle_id = cycle.id;
        }
        const auto cue = sound_policy.update(state, preferences.regeneration_sound);
        if (cue != dpf::SoundCue::None) dpf::audio_play(cue, preferences.sound_style, preferences.sound_volume);
        dpf::audio_snapshot(audio_snapshot);
        if (store.writable() && saves.due(now, state.pending)) saves.attempted(store.save(monitor), now);
        if (preferences_store.writable() && preference_saves.due(now, false)) preference_saves.attempted(preferences_store.save(preferences), now);
        const int brightness = state.settings.night_mode ? std::min<int>(state.settings.brightness, 20) : state.settings.brightness;
        bool reveal_probe = screen_dark && confirmed_data && !parked && !controls.power_off_requested.load();
        const auto turn = orientation.update(preferences.auto_rotate && (!screen_dark || reveal_probe), now);
        {
            DisplayLock lock(20);
            if (lock.acquired()) {
                const unsigned visible_brightness = screen_dark ? 0 :
                    static_cast<unsigned>(applied_brightness > 0 ? applied_brightness : brightness);
                if (turn && !set_monitor_rotation(*turn, visible_brightness) && !screen_dark)
                    applied_brightness = -1;
                char raw_status[160];regen_raw.status(raw_status,sizeof(raw_status));ui.update_regen_raw(raw_status);
                if (!screen_dark && brightness != applied_brightness && (!display_error || now - brightness_attempt >= 5000)) {
                    brightness_attempt = now;
                    if (set_monitor_brightness(brightness)) { applied_brightness = brightness; display_error = nullptr; }
                    else display_error = "BRIGHTNESS CONTROL ERROR";
                }
                const char* error = store.error() ? store.error() : preferences_store.error() ? preferences_store.error() :
                    ble_store.error() ? ble_store.error() : adapter_store.error() ? adapter_store.error() :
                    ecu_store.error() ? ecu_store.error() : display_error;
                ui.update(state, now, error); ui.update_preferences(preferences);
                ui.update_dashboard_link(parked || user_paused ? dpf::DashboardLink::Paused :
                    !ble_started ? dpf::DashboardLink::BluetoothUnavailable :
                    !adapter_configured ? dpf::DashboardLink::NoAdapter :
                    !automatic_monitoring ? dpf::DashboardLink::Paused :
                    elm_snapshot.phase == dpf::BleElmPhase::Ready ? dpf::DashboardLink::AdapterReady :
                    dpf::DashboardLink::Connecting);
                if (battery_dirty) { ui.update_battery(battery); battery_dirty = false; }
                char power_text[96];
                if (power_error[0]) std::snprintf(power_text, sizeof(power_text), "%s", power_error);
                else if (parked) std::snprintf(power_text,sizeof(power_text),"Parked / wake: KEY3 or new USB power");
                else if (user_paused) std::snprintf(power_text,sizeof(power_text),"Auto paused / CONNECT TO VGATE to resume");
                else if (!battery.usb_valid) std::snprintf(power_text, sizeof(power_text), "Power unknown / sleep in %u s", power_policy.remaining_seconds(now));
                else if (battery.usb && latest_live_reading(live_snapshot, now))
                    std::snprintf(power_text, sizeof(power_text), "USB connected / receiving vehicle data");
                else std::snprintf(power_text, sizeof(power_text), "%s / sleep in %u s",
                    battery.usb ? "Waiting for vehicle data" : "On battery", power_policy.remaining_seconds(now));
                ui.update_power(power_text);
                if (applied_audio_revision != audio_snapshot.revision) {
                    ui.update_audio(audio_snapshot.busy, audio_snapshot.message); applied_audio_revision = audio_snapshot.revision;
                }
                if (!controls.restart_requested.load() && (applied_elm_revision != elm_snapshot.revision || adapter_view_dirty)) {
                    char text[96];
                    if (adapter_error[0]) std::snprintf(text, sizeof(text), "%s", adapter_error);
                    else if (elm_snapshot.phase == dpf::BleElmPhase::Ready && elm_snapshot.voltage_available &&
                             std::isfinite(elm_snapshot.voltage_v) && elm_snapshot.voltage_v >= 0 && elm_snapshot.voltage_v <= 36)
                        std::snprintf(text, sizeof(text), "%.*s / %.2f V", 48, elm_snapshot.identity, elm_snapshot.voltage_v);
                    else if (elm_snapshot.message[0]) std::snprintf(text, sizeof(text), "%s", elm_snapshot.message);
                    else std::snprintf(text, sizeof(text), "Select Vgate via BLE, then run CHECK ADAPTER");
                    ui.update_bench(elm_snapshot.phase == dpf::BleElmPhase::Ready, text);
                    applied_elm_revision = elm_snapshot.revision; adapter_view_dirty = false;
                }
                if (applied_ble_revision != ble_snapshot.revision) {
                    ui.update_ble(ble_snapshot); applied_ble_revision = ble_snapshot.revision;
                }
                if (ecu_view_revision != ecu_snapshot.revision || ecu_view_dirty) {
                    const bool busy = ecu_request_pending || (!ecu_snapshot.automatic && ecu_snapshot.phase == dpf::ecu::Phase::Running);
                    char text[96];
                    if (ecu_error[0]) std::snprintf(text, sizeof(text), "%s", ecu_error);
                    else if (ecu_request_pending) std::snprintf(text, sizeof(text), "Connecting for manual ECU DIAGNOSTICS...");
                    else if (ecu_snapshot.phase == dpf::ecu::Phase::Idle)
                        std::snprintf(text, sizeof(text), "%s", ecu_store.has_report() ? "Saved ECU report available over USB" : "No saved ECU diagnostic report");
                    else std::snprintf(text, sizeof(text), "%.70s%s", ecu_snapshot.message,
                        ecu_saved_revision == ecu_snapshot.revision ? " / SAVED" : "");
                    ui.update_ecu(busy, ecu_snapshot.phase == dpf::ecu::Phase::Complete &&
                        ecu_saved_revision == ecu_snapshot.revision && ecu_snapshot.dpf_positive_replies > 0, text);
                    ecu_view_revision = ecu_snapshot.revision; ecu_view_dirty = false;
                }
                if (live_view_revision != live_snapshot.revision || live_elm_revision != elm_snapshot.revision || live_view_dirty) {
                    const bool probe_rejected = ecu_snapshot.automatic && elm_snapshot.phase == dpf::BleElmPhase::Ready &&
                        (ecu_snapshot.phase == dpf::ecu::Phase::Mismatch || ecu_snapshot.phase == dpf::ecu::Phase::Error);
                    const char* message = live_error[0] ? live_error : live_snapshot.active ? live_snapshot.message :
                        probe_rejected ? ecu_snapshot.message :
                        elm_snapshot.message[0] ? elm_snapshot.message : live_snapshot.message;
                    ui.update_live(message);
                    live_view_revision = live_snapshot.revision; live_elm_revision = elm_snapshot.revision; live_view_dirty = false;
                }
                for (unsigned count=0; count<8; ++count) {
                    auto action = dpf::board_keys_poll();
                    const bool physical = action != dpf::KeyAction::None;
                    if (!physical && xQueueReceive(controls.navigation, &action, 0) != pdTRUE) break;
                    if(physical && action != dpf::KeyAction::Regeneration && parked && !user_paused) { controls.power_off_requested=false;controls.live_requested=true; }
                    if (screen_dark && !controls.power_off_requested.load()) reveal_probe = true;
                    service_until=now+60000;
                    switch (action) {
                    case dpf::KeyAction::Next: ui.next_screen(); break;
                    case dpf::KeyAction::Previous: ui.previous_screen(); break;
                    case dpf::KeyAction::Settings: ui.toggle_settings_panel(); break;
                    case dpf::KeyAction::Regeneration: ui.show(dpf::Screen::Regeneration); break;
                    default: break;
                    }
                    ESP_LOGI("field", "NAV source=%s action=%u screen=%u", physical ? (action == dpf::KeyAction::Regeneration ? "BOOT" : "KEY3") : "USB",
                        static_cast<unsigned>(action), static_cast<unsigned>(ui.screen()));
                }
                missed_locks = 0;
            } else if (++missed_locks % 50 == 1) ESP_LOGW(tag, "LVGL busy; data processing continues");
        }
        if (reveal_probe) {
            if (!reveal_monitor_display(brightness)) {
                monitor_recovery_sleep(dpf::usb_power(battery));
            }
            if (latest_live_reading(live_snapshot, now)) mark_monitor_reconnect_complete();
            ESP_LOGI("field", "RECONNECT_PROBE screen=visible");
            applied_brightness = brightness;
            screen_dark=false;dark_since=0;
            event(PowerEvent::DataResumed,confirmed_data?1:0);
        }
        if (controls.restart_requested.exchange(false)) {
            if (ecu_request_pending || (!ecu_snapshot.automatic && ecu_snapshot.phase == dpf::ecu::Phase::Running)) {
                std::snprintf(adapter_error, sizeof(adapter_error), "RESTART CANCELED / wait for ECU DIAGNOSTICS");
                adapter_view_dirty = true; continue;
            }
            if (xQueueReceive(controls.settings, &settings, 0) == pdTRUE) monitor.set_settings(settings);
            if (xQueueReceive(controls.preferences, &preference_edit, 0) == pdTRUE && dpf::valid_preferences(preference_edit)) preferences = preference_edit;
            const bool raw_saved=flush_raw_trace();
            const bool history_saved = store.save(monitor), preferences_saved = preferences_store.save(preferences);
            saves.attempted(history_saved, now); preference_saves.attempted(preferences_saved, now);
            if (history_saved && preferences_saved && raw_saved) {
                ESP_LOGI("field", "SAVE_RESTART committed real history and preferences");
                set_monitor_automation_paused(user_paused);
                vTaskDelay(pdMS_TO_TICKS(100)); esp_restart();
            } else {
                std::snprintf(adapter_error, sizeof(adapter_error), "RESTART CANCELED / history or settings not saved"); adapter_view_dirty = true;
            }
        }
        const bool low = low_battery.update(battery,now);
        const bool manual_off = controls.power_off_requested.load();
        const bool bench_sleep = controls.sleep_requested.exchange(false);
        const bool force_sleep = bench_sleep || low || manual_off || recovery_requested || parked_boot;
        if (((due != dpf::SleepReason::None && now>=service_until) || force_sleep) && now>=persistence_retry_at && !controls.live_requested.load()) {
            // Blank BEFORE storage/audio/radio work: failed saves never keep the screen lit.
            if (!screen_dark) {
                if (!blank_monitor_display()) {
                    if(!blank_failed_since)blank_failed_since=now;
                    if(now-blank_failed_since<5000) { vTaskDelay(pdMS_TO_TICKS(100));continue; }
                    // A wedged UI cannot own the panel forever: preserve main-task
                    // state before a parked reboot. Never restart on failed saves.
                    if(store.save(monitor) && preferences_store.save(preferences) && flush_raw_trace())
                        monitor_recovery_sleep(dpf::usb_power(battery));
                    persistence_retry_at=now+10000;continue;
                }
                screen_dark=true;dark_since=now;
            }
            if (!dark_since) dark_since=now;
            if (audio_snapshot.busy && now-dark_since<5000) { vTaskDelay(pdMS_TO_TICKS(100));continue; }
            if (!prepare_monitor_display_sleep()) { persistence_retry_at=now+10000;power_policy.defer(now);continue; }
            if (xQueueReceive(controls.settings, &settings, 0) == pdTRUE) monitor.set_settings(settings);
            if (xQueueReceive(controls.preferences, &preference_edit, 0) == pdTRUE && dpf::valid_preferences(preference_edit)) preferences = preference_edit;
            const bool raw_saved=flush_raw_trace();
            const bool history_saved=store.save(monitor), preferences_saved=preferences_store.save(preferences);
            saves.attempted(history_saved,now);preference_saves.attempted(preferences_saved,now);
            if(!history_saved || !preferences_saved || !raw_saved) {
                event(PowerEvent::SaveFailed);power_log.flush();power_policy.defer(now);persistence_retry_at=now+10000;
                // Keep RAM and the dark display; retry persistence after ten seconds.
                if(!cancel_monitor_display_sleep()) { vTaskDelay(pdMS_TO_TICKS(1000)); }
                continue;
            }
            battery=dpf::board_battery_read();battery_dirty=true;
            if(low) {
                event(PowerEvent::LowBattery);power_log.flush();
                if(dpf::usb_power(battery)==dpf::UsbPower::Absent &&
                    (battery.state==dpf::BatteryState::Ready && battery.percent<=10)) {
                    if(dpf::board_request_battery_power_off())vTaskDelay(pdMS_TO_TICKS(500));
                }
                // USB present or PMU refusal: safe standby, never a reboot loop.
            }
            dpf::ble_live_snapshot(live_snapshot);
            if(!force_sleep && !parked && latest_live_reading(live_snapshot,uptime_ms()) &&
                sleep_reason(dpf::usb_power(battery),uptime_ms())==dpf::SleepReason::None) {
                cancel_monitor_display_sleep();continue;
            }
            event(PowerEvent::Standby);
            power_log.flush();
            set_monitor_automation_paused(user_paused);
            set_monitor_parked(true,dpf::usb_power(battery));
            dpf::ble_allow_vehicle_radio(false);
            orientation.stop();
            if (!dpf::ble_shutdown_for_sleep()) {
                event(PowerEvent::Recovery,1);power_log.flush();
                sleep_monitor_display();monitor_recovery_sleep(dpf::usb_power(battery));
            }
            const auto reason=bench_sleep?dpf::SleepReason::Bench:(due==dpf::SleepReason::None?dpf::SleepReason::NoData:due);
            if (!enter_monitor_sleep(reason, dpf::usb_power(battery))) {
                // Radio is already stopped. Remain parked in RAM if sleep
                // setup fails, preserving KEY3 and USB as the only wake paths.
                parked=true;parked_boot=true;automatic_monitoring=false;communication.park();
                ble_started=false;quiet_confirmed=true;
                persistence_retry_at=uptime_ms()+10000;
                cancel_monitor_display_sleep();
            }
        }
        vTaskDelay(pdMS_TO_TICKS(100));
    }
}
