// Song recognition capture on Windows XP (see Capture.h): a miniaudio capture device, i.e. DirectSound Capture, with
// WinMM's waveIn as the fallback - WASAPI, the API the Windows build uses, does not exist before Vista.
//
// System sound: XP has no loopback client either. What a machine plays can only be captured through the sound card's own
// mixer input - the "Stereo Mix" / "Wave Out Mix" / "What U Hear" recording device that most XP drivers expose - so
// that input is what Source::System opens here. It is the whole mix, ShadeTube's own playback included
// (ownSoundIncluded() says so, and the app tells the user). A machine whose driver has no such input cannot capture
// what it plays: start() then fails with NoDevice instead of quietly recording the microphone. Microphone: the default
// capture device.
//
// miniaudio converts the device's own rate and channel count to the signature's 16 kHz mono float, and runs the capture
// on its own thread; this module's thread only keeps the device alive until stop() (the same 20 ms pieces arrive through
// deliver() as on Linux).
#include "recognize/Capture.h"

#include "audio/Platform.h"
#include "core/Log.h"
#include "recognize/Signature.h"

#include <miniaudio.h>

#include <atomic>
#include <cctype>
#include <string>

namespace st::recognize {

namespace {

constexpr char kTag[] = "recognize";

const char* sourceName(Source s) { return s == Source::System ? "system sound" : "microphone"; }

// The names drivers give their mixer input: Realtek's "Stereo Mix", VIA's "Wave Out Mix", Creative's "What U Hear",
// "Mono Mix", and the "Record What You Hear" / "Wave Mix" spellings of older cards.
bool looksLikeMixerInput(const char* name) {
    std::string lower = name ? name : "";
    for (auto& c : lower) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return lower.find("stereo mix") != std::string::npos || lower.find("wave out mix") != std::string::npos ||
           lower.find("wave mix") != std::string::npos || lower.find("what u hear") != std::string::npos ||
           lower.find("what you hear") != std::string::npos || lower.find("mono mix") != std::string::npos ||
           lower.find("loopback") != std::string::npos;
}

} // namespace

struct Capture::Device {
    ma_context context{};
    ma_device device{};
    bool contextOk = false, deviceOk = false;
    Capture* owner = nullptr;

    ~Device() { close(); }

    // miniaudio's capture callback (its own thread): already 16 kHz mono f32, as asked in open().
    static void onData(ma_device* dev, void* out, const void* in, ma_uint32 frames) {
        (void)out;
        auto* self = static_cast<Device*>(dev->pUserData);
        if (!self || !self->owner || !in || frames == 0) return;
        self->owner->deliver(static_cast<const float*>(in), frames, 1, kSampleRate, false);
    }

    bool open(Source source) {
        close();
        ma_backend backends[] = {ma_backend_dsound, ma_backend_winmm};
        ma_context_config cfg = ma_context_config_init();
        if (ma_context_init(backends, 2, &cfg, &context) != MA_SUCCESS) {
            ST_LOG_WARN(kTag, "no DirectSound / WinMM device: nothing to capture from");
            return false;
        }
        contextOk = true;

        ma_device_id chosen{};
        bool haveChosen = false;
        if (source == Source::System) {
            ma_device_info* captureInfos = nullptr;
            ma_uint32 captureCount = 0;
            if (ma_context_get_devices(&context, nullptr, nullptr, &captureInfos, &captureCount) != MA_SUCCESS)
                return false;
            for (ma_uint32 i = 0; i < captureCount; ++i) {
                if (looksLikeMixerInput(captureInfos[i].name)) {
                    chosen = captureInfos[i].id;
                    haveChosen = true;
                    ST_LOG_INFO(kTag, "capturing what the PC plays from \"{}\" (the mixer input)", captureInfos[i].name);
                    break;
                }
            }
            if (!haveChosen) {
                ST_LOG_WARN(kTag, "this PC has no mixer input (\"Stereo Mix\"): what it plays can't be captured, use the "
                                  "microphone");
                return false;
            }
        }

        ma_device_config dc = ma_device_config_init(ma_device_type_capture);
        dc.capture.pDeviceID = haveChosen ? &chosen : nullptr;   // microphone: the default capture device
        dc.capture.format = ma_format_f32;
        dc.capture.channels = 1;
        dc.sampleRate = kSampleRate;                             // miniaudio resamples the device's own rate to this
        dc.periodSizeInMilliseconds = 20;
        dc.dataCallback = &Device::onData;
        dc.pUserData = this;
        if (ma_device_init(&context, &dc, &device) != MA_SUCCESS) {
            ST_LOG_WARN(kTag, "the {} can't be opened", sourceName(source));
            return false;
        }
        deviceOk = true;
        if (ma_device_start(&device) != MA_SUCCESS) {
            ST_LOG_WARN(kTag, "the {} can't be started", sourceName(source));
            return false;
        }
        return true;
    }

    void close() {
        if (deviceOk) {
            ma_device_uninit(&device);
            deviceOk = false;
        }
        if (contextOk) {
            ma_context_uninit(&context);
            contextOk = false;
        }
    }
};

bool Capture::outputHeldExclusively() { return false; }   // DirectSound only mixes: nothing holds the output exclusively

bool Capture::start(Source source) {
    stop();
    source_ = source;
    error_ = CaptureError::None;
    level_ = 0;
    reopened_ = 0;
    {
        std::lock_guard lock(mutex_);
        out_.clear();
    }
    newConversion();
    auto d = std::make_shared<Device>();
    d->owner = this;
    if (!d->open(source)) {
        error_ = source == Source::System ? CaptureError::NoDevice : CaptureError::Failed;
        return false;
    }
    ownIncluded_ = source == Source::System;   // the mixer input carries ShadeTube's own playback too
    thread_ = std::jthread([this, d](std::stop_token st) {
        audio::plat::setThreadName("st-capture");
        run(st, d);
    });
    return true;
}

void Capture::stop() {
    if (!thread_.joinable()) return;
    thread_.request_stop();
    thread_.join();
    level_ = 0;
}

// miniaudio's device thread does the capturing; this one keeps it open until stop(), then closes it (which is also when
// the device's own thread ends, so nothing is delivered after run() returns).
void Capture::run(std::stop_token st, std::shared_ptr<Device> d) {
    while (!st.stop_requested()) audio::plat::sleepMs(20);
    d->close();
}

} // namespace st::recognize
