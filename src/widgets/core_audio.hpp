#pragma once

#include <windows.h>
#include <mmdeviceapi.h>
#include <endpointvolume.h>
#include <wrl/client.h>
#include <atomic>
#include <functional>

namespace overgrid {

/// Event-driven Windows CoreAudio WASAPI master volume & mute controller.
/// Uses IAudioEndpointVolumeCallback instead of 1-second polling timers!
class CoreAudioController {
public:
    CoreAudioController();
    ~CoreAudioController();

    bool initialize(HWND notify_hwnd, UINT notify_msg);
    void shutdown();

    float volume() const { return volume_.load(); }
    bool muted() const { return muted_.load(); }

    void set_volume(float scalar_01);
    void set_mute(bool mute);
    void toggle_mute();

    static void send_media_key(WORD vk);

private:
    class VolumeCallback;

    Microsoft::WRL::ComPtr<IMMDeviceEnumerator> enumerator_;
    Microsoft::WRL::ComPtr<IMMDevice> device_;
    Microsoft::WRL::ComPtr<IAudioEndpointVolume> endpoint_;
    VolumeCallback* callback_ = nullptr;

    std::atomic<float> volume_{ 0.5f };
    std::atomic<bool> muted_{ false };
};

} // namespace overgrid
