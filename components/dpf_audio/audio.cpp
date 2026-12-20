#include "dpf/audio.hpp"
#include "dpf/audio_gain.hpp"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>

#include "bsp/esp-bsp.h"
#include "driver/gpio.h"
#include "driver/i2s_std.h"
#include "esp_codec_dev_defaults.h"
#include "esp_err.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"

namespace dpf {
namespace {
constexpr char kTag[] = "dpf_audio";
constexpr uint32_t kWriteTimeoutMs = 50;
constexpr uint32_t kSampleRate = 16000;
constexpr size_t kChunkFrames = 128;
extern const uint8_t regen_start_pcm[] asm("_binary_regen_start_pcm_start");
extern const uint8_t regen_start_pcm_end[] asm("_binary_regen_start_pcm_end");
extern const uint8_t regen_complete_pcm[] asm("_binary_regen_complete_pcm_start");
extern const uint8_t regen_complete_pcm_end[] asm("_binary_regen_complete_pcm_end");
extern const uint8_t regen_start_chime[] asm("_binary_regen_start_chime_pcm_start");
extern const uint8_t regen_start_chime_end[] asm("_binary_regen_start_chime_pcm_end");
extern const uint8_t regen_complete_chime[] asm("_binary_regen_complete_chime_pcm_start");
extern const uint8_t regen_complete_chime_end[] asm("_binary_regen_complete_chime_pcm_end");

struct Clip {
    const uint8_t* begin;
    const uint8_t* end;
    const char* status;
};
constexpr Clip clips[2][2]{
    {{regen_start_pcm, regen_start_pcm_end, "Playing start announcement"},
     {regen_complete_pcm, regen_complete_pcm_end, "Playing completion announcement"}},
    {{regen_start_chime, regen_start_chime_end, "Playing start chime"},
     {regen_complete_chime, regen_complete_chime_end, "Playing completion chime"}},
};

struct Playback {
    SoundCue cue;
    SoundStyle style;
    uint8_t volume_percent;
};
AudioSnapshot state{false, 0, "Sound preview ready after audio worker starts"};
portMUX_TYPE state_mux = portMUX_INITIALIZER_UNLOCKED;
QueueHandle_t commands = nullptr;
std::atomic<bool> started{false};
std::atomic_flag starting = ATOMIC_FLAG_INIT;

void publish(bool busy, const char* message) {
    portENTER_CRITICAL(&state_mux);
    state.busy = busy;
    std::snprintf(state.message, sizeof(state.message), "%s", message);
    ++state.revision;
    portEXIT_CRITICAL(&state_mux);
    ESP_LOGI(kTag, "%s", message);
}

struct Failure {
    const char* operation = nullptr;
    int code = ESP_OK;

    bool check(const char* name, int result) {
        if (result == ESP_OK) return true;
        if (operation == nullptr) {
            operation = name;
            code = result;
        }
        return false;
    }
};

// The pinned ES8311 driver ignores/overwrites several nested I2C return codes.
// Retain the first failure so every codec phase also checks the actual bus I/O.
// This is the pinned codec I2C interface's one-byte-register protocol, with a
// checked IDF 5.5.5 device lifecycle and a 100 ms transaction timeout.
struct CheckedControl {
    audio_codec_ctrl_if_t interface{};
    i2c_master_dev_handle_t device = nullptr;
    int first_error = ESP_OK;

    CheckedControl() {
        interface.is_open = [](const audio_codec_ctrl_if_t* h) {
            const auto* self = reinterpret_cast<const CheckedControl*>(h);
            return self->device != nullptr;
        };
        interface.read_reg = [](const audio_codec_ctrl_if_t* h, int reg, int reg_len,
                                void* data, int data_len) {
            auto* self = const_cast<CheckedControl*>(reinterpret_cast<const CheckedControl*>(h));
            // Some codec paths continue using the value after a failed read.
            if (data != nullptr && data_len > 0) std::memset(data, 0, static_cast<size_t>(data_len));
            if (self->first_error != ESP_OK) return self->first_error;
            if (reg_len != 1 || data_len != 1 || data == nullptr) return self->record(ESP_ERR_INVALID_ARG);
            const uint8_t address = static_cast<uint8_t>(reg);
            return self->record(i2c_master_transmit_receive(self->device, &address, 1,
                                                          static_cast<uint8_t*>(data), 1, 100));
        };
        interface.write_reg = [](const audio_codec_ctrl_if_t* h, int reg, int reg_len,
                                 void* data, int data_len) {
            auto* self = const_cast<CheckedControl*>(reinterpret_cast<const CheckedControl*>(h));
            if (self->first_error != ESP_OK) return self->first_error;
            if (reg_len != 1 || data_len != 1 || data == nullptr) return self->record(ESP_ERR_INVALID_ARG);
            const uint8_t bytes[] = {static_cast<uint8_t>(reg), *static_cast<uint8_t*>(data)};
            return self->record(i2c_master_transmit(self->device, bytes, sizeof(bytes), 100));
        };
    }

    int initialize(i2c_master_bus_handle_t bus) {
        i2c_device_config_t config{};
        config.dev_addr_length = I2C_ADDR_BIT_LEN_7;
        config.device_address = ES8311_CODEC_DEFAULT_ADDR >> 1;
        config.scl_speed_hz = 100000;
        return record(i2c_master_bus_add_device(bus, &config, &device));
    }

    int record(int result) {
        if (result != ESP_OK && first_error == ESP_OK) first_error = result;
        return result;
    }
};

class Speaker {
public:
    explicit Speaker(Failure& failure) : failure_(failure) {}

    bool initialize() {
        // Pins, DAC mode and gain voltages are from Waveshare BSP 2.0.1's
        // speaker initializer. Its convenience function also enables RX, so
        // only this private TX channel is created; DIN is never connected.
        gpio_config_t amplifier{};
        amplifier.pin_bit_mask = 1ULL << BSP_POWER_AMP_IO;
        amplifier.mode = GPIO_MODE_OUTPUT;
        if (!failure_.check("Amplifier GPIO", gpio_config(&amplifier))) return false;
        amplifier_configured_ = true;
        if (!failure_.check("Amplifier off", gpio_set_level(BSP_POWER_AMP_IO, 0))) return false;
        if (!failure_.check("Audio I2C bus", bsp_i2c_init())) return false;
        const auto bus = bsp_i2c_get_handle();
        if (bus == nullptr) return failure_.check("Audio I2C handle", ESP_ERR_INVALID_STATE);
        if (!failure_.check("ES8311 probe", i2c_master_probe(bus, ES8311_CODEC_DEFAULT_ADDR >> 1, 100))) {
            return false;
        }

        i2s_chan_config_t channel = I2S_CHANNEL_DEFAULT_CONFIG(static_cast<i2s_port_t>(CONFIG_BSP_I2S_NUM), I2S_ROLE_MASTER);
        channel.dma_desc_num = 2;
        channel.dma_frame_num = kChunkFrames;
        channel.auto_clear_after_cb = true;
        if (!failure_.check("I2S TX allocate", i2s_new_channel(&channel, &tx_, nullptr))) return false;
        i2s_std_config_t format{};
        format.clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(kSampleRate);
        format.slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_MONO);
        format.gpio_cfg.mclk = BSP_I2S_MCLK;
        format.gpio_cfg.bclk = BSP_I2S_SCLK;
        format.gpio_cfg.ws = BSP_I2S_LCLK;
        format.gpio_cfg.dout = BSP_I2S_DOUT;
        format.gpio_cfg.din = I2S_GPIO_UNUSED;
        if (!failure_.check("I2S TX format", i2s_channel_init_std_mode(tx_, &format))) return false;
        if (!failure_.check("I2S TX enable", i2s_channel_enable(tx_))) return false;
        tx_enabled_ = true;

        if (!failure_.check("Codec I2C device", control_.initialize(bus))) return false;
        es8311_codec_cfg_t config{};
        config.ctrl_if = &control_.interface;
        config.codec_mode = ESP_CODEC_DEV_WORK_MODE_DAC;
        // Manage the BSP amplifier pin directly so GPIO errors are checked.
        config.pa_pin = -1;
        config.use_mclk = true;
        config.hw_gain.pa_voltage = 5.0F;
        config.hw_gain.codec_dac_voltage = 3.3F;
        codec_ = es8311_codec_new(&config);
        if (!codec_result("ES8311 initialize", codec_ == nullptr ? ESP_FAIL : ESP_OK)) return false;
        esp_codec_dev_sample_info_t sample{};
        sample.bits_per_sample = 16;
        sample.channel = 1;
        sample.sample_rate = kSampleRate;
        if (!codec_result("ES8311 format", codec_->set_fs(codec_, &sample))) return false;
        if (!codec_result("ES8311 enable", codec_->enable(codec_, true))) return false;
        if (!codec_result("ES8311 gain", codec_->set_vol(codec_, -12.0F))) return false;
        if (!codec_result("ES8311 unmute", codec_->mute(codec_, false))) return false;
        return failure_.check("Amplifier on", gpio_set_level(BSP_POWER_AMP_IO, 1));
    }

    bool write(const int16_t* pcm, size_t frames) {
        size_t written = 0;
        const size_t bytes = frames * sizeof(int16_t);
        if (!failure_.check("I2S TX write", i2s_channel_write(tx_, pcm, bytes, &written, kWriteTimeoutMs))) {
            return false;
        }
        return failure_.check("I2S TX short write", written == bytes ? ESP_OK : ESP_ERR_TIMEOUT);
    }

    ~Speaker() {
        // Always switch off the amplifier, even when initialization fails.
        if (amplifier_configured_) failure_.check("Amplifier stop", gpio_set_level(BSP_POWER_AMP_IO, 0));
        if (codec_ != nullptr) {
            codec_result("ES8311 mute", codec_->mute(codec_, true));
            codec_result("ES8311 disable", codec_->enable(codec_, false));
            codec_result("ES8311 release", audio_codec_delete_codec_if(codec_));
        }
        if (control_.device != nullptr) {
            // Also capture errors suppressed by the codec's close function.
            failure_.check("ES8311 I2C cleanup", control_.first_error);
            failure_.check("Codec I2C release", i2c_master_bus_rm_device(control_.device));
        }
        if (tx_enabled_) failure_.check("I2S TX disable", i2s_channel_disable(tx_));
        if (tx_ != nullptr) failure_.check("I2S TX release", i2s_del_channel(tx_));
    }

private:
    bool codec_result(const char* operation, int result) {
        const bool bus_ok = failure_.check(operation, control_.first_error);
        const bool codec_ok = failure_.check(operation, result);
        return bus_ok && codec_ok;
    }

    Failure& failure_;
    i2s_chan_handle_t tx_ = nullptr;
    CheckedControl control_{};
    const audio_codec_if_t* codec_ = nullptr;
    bool tx_enabled_ = false;
    bool amplifier_configured_ = false;
};

void play(const Clip& clip, uint8_t volume_percent, int16_t (&pcm)[kChunkFrames], Failure& failure) {
    const size_t bytes = reinterpret_cast<uintptr_t>(clip.end) - reinterpret_cast<uintptr_t>(clip.begin);
    if (!failure.check("Audio sample length", bytes && bytes % 2 == 0 && bytes <= 4 * kSampleRate
                           ? ESP_OK : ESP_ERR_INVALID_SIZE)) return;
    const size_t frames = bytes / 2;
    const TickType_t playback_ticks = pdMS_TO_TICKS(frames * 1000 / kSampleRate + 750);
    Speaker speaker(failure);
    if (!speaker.initialize()) return;
    const TickType_t began = xTaskGetTickCount();
    for (size_t frame = 0; frame < frames; frame += kChunkFrames) {
        if (!failure.check("Audio deadline", xTaskGetTickCount() - began <= playback_ticks
                           ? ESP_OK : ESP_ERR_TIMEOUT)) return;
        const size_t count = std::min(kChunkFrames, frames - frame);
        for (size_t i = 0; i < count; ++i) {
            // Embedded clips are mono little-endian PCM with room for boost.
            const auto* sample = clip.begin + 2 * (frame + i);
            const int value = sample[0] | (sample[1] << 8);
            const auto signed_value = static_cast<int16_t>((value ^ 0x8000) - 0x8000);
            pcm[i] = detail::scale_pcm_sample(signed_value, volume_percent);
        }
        std::fill(pcm + count, pcm + kChunkFrames, 0);
        if (!speaker.write(pcm, kChunkFrames)) return;
    }
    std::memset(pcm, 0, sizeof(pcm));
    // Flush both small DMA buffers with silence before amplifier shutdown.
    if (!speaker.write(pcm, kChunkFrames) || !speaker.write(pcm, kChunkFrames)) return;
    vTaskDelay(pdMS_TO_TICKS(24));
}

void worker(void*) {
    int16_t pcm[kChunkFrames]{}; // 256-byte reusable PCM chunk.
    Playback request{};
    for (;;) {
        if (xQueueReceive(commands, &request, portMAX_DELAY) != pdTRUE) continue;
        if (request.volume_percent == 0) {
            publish(false, "Sound muted (volume 0%)");
            continue;
        }
        const auto& clip = clips[static_cast<unsigned>(request.style)][request.cue == SoundCue::RegenComplete];
        publish(true, clip.status);
        Failure failure;
        play(clip, request.volume_percent, pcm, failure);
        if (failure.operation != nullptr) {
            char message[sizeof(state.message)];
            std::snprintf(message, sizeof(message), "%s failed (code %d)", failure.operation, failure.code);
            publish(false, message);
        } else {
            publish(false, "Playback complete");
        }
    }
}
} // namespace

bool audio_start() {
    if (started.load(std::memory_order_acquire)) return true;
    if (starting.test_and_set(std::memory_order_acquire)) return false;
    commands = xQueueCreate(1, sizeof(Playback));
    if (commands == nullptr) {
        publish(false, "Audio queue allocation failed");
        starting.clear(std::memory_order_release);
        return false;
    }
    if (xTaskCreate(worker, "dpf_audio", 3072, nullptr, 2, nullptr) != pdPASS) {
        vQueueDelete(commands);
        commands = nullptr;
        publish(false, "Audio worker allocation failed");
        starting.clear(std::memory_order_release);
        return false;
    }
    publish(false, "Speaker ready for sound preview");
    started.store(true, std::memory_order_release);
    starting.clear(std::memory_order_release);
    return true;
}

bool audio_play(SoundCue cue, SoundStyle style, uint8_t volume_percent) {
    if ((cue != SoundCue::RegenStart && cue != SoundCue::RegenComplete) || style > SoundStyle::Chime) return false;
    if (!started.load(std::memory_order_acquire)) {
        publish(false, "Audio worker unavailable");
        return false;
    }
    portENTER_CRITICAL(&state_mux);
    if (state.busy) {
        portEXIT_CRITICAL(&state_mux);
        return false;
    }
    if (volume_percent > kMaxSoundVolumePercent) {
        std::snprintf(state.message, sizeof(state.message), "Audio volume must be 0 to %u%%",
                      static_cast<unsigned>(kMaxSoundVolumePercent));
        ++state.revision;
        portEXIT_CRITICAL(&state_mux);
        return false;
    }
    state.busy = true;
    std::snprintf(state.message, sizeof(state.message), "Sound queued");
    ++state.revision;
    portEXIT_CRITICAL(&state_mux);
    const Playback request{cue, style, volume_percent};
    if (xQueueSend(commands, &request, 0) != pdTRUE) {
        publish(false, "Audio queue rejected sound");
        return false;
    }
    return true;
}

void audio_snapshot(AudioSnapshot& out) {
    portENTER_CRITICAL(&state_mux);
    out = state;
    portEXIT_CRITICAL(&state_mux);
}

} // namespace dpf
