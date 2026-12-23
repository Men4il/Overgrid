#include "widgets/core_audio.hpp"
#include <algorithm>

namespace overgrid {

class CoreAudioController::VolumeCallback final : public IAudioEndpointVolumeCallback {
public:
    VolumeCallback(std::atomic<float>& vol, std::atomic<bool>& mut, HWND hwnd, UINT msg)
        : vol_(vol), mut_(mut), hwnd_(hwnd), msg_(msg) {}

    ULONG STDMETHODCALLTYPE AddRef() override { return ++ref_; }
    ULONG STDMETHODCALLTYPE Release() override {
        ULONG r = --ref_;
        if (r == 0) delete this;
        return r;
    }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (riid == IID_IUnknown || riid == __uuidof(IAudioEndpointVolumeCallback)) {
            *ppv = static_cast<IAudioEndpointVolumeCallback*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }

    HRESULT STDMETHODCALLTYPE OnNotify(PAUDIO_VOLUME_NOTIFICATION_DATA data) override {
        if (data) {
            vol_.store(std::clamp(data->fMasterVolume, 0.0f, 1.0f));
            mut_.store(data->bMuted != FALSE);
            if (hwnd_ && IsWindow(hwnd_)) {
                PostMessageW(hwnd_, msg_, 0, 0);
            }
        }
        return S_OK;
    }

private:
    std::atomic<ULONG> ref_{ 1 };
    std::atomic<float>& vol_;
    std::atomic<bool>& mut_;
    HWND hwnd_ = nullptr;
    UINT msg_ = 0;
};

CoreAudioController::CoreAudioController() = default;

CoreAudioController::~CoreAudioController() {
    shutdown();
}

bool CoreAudioController::initialize(HWND notify_hwnd, UINT notify_msg) {
    shutdown();
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                IID_PPV_ARGS(&enumerator_)))) {
        return false;
    }
    if (FAILED(enumerator_->GetDefaultAudioEndpoint(eRender, eMultimedia, &device_))) {
        return false;
    }
    if (FAILED(device_->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_ALL, nullptr,
                                 reinterpret_cast<void**>(endpoint_.GetAddressOf())))) {
        return false;
    }

    float vol = 0.5f;
    BOOL mut = FALSE;
    if (SUCCEEDED(endpoint_->GetMasterVolumeLevelScalar(&vol))) volume_.store(std::clamp(vol, 0.0f, 1.0f));
    if (SUCCEEDED(endpoint_->GetMute(&mut))) muted_.store(mut != FALSE);

    callback_ = new VolumeCallback(volume_, muted_, notify_hwnd, notify_msg);
    endpoint_->RegisterControlChangeNotify(callback_);
    return true;
}

void CoreAudioController::shutdown() {
    if (endpoint_ && callback_) {
        endpoint_->UnregisterControlChangeNotify(callback_);
    }
    if (callback_) {
        callback_->Release();
        callback_ = nullptr;
    }
    endpoint_.Reset();
    device_.Reset();
    enumerator_.Reset();
}

void CoreAudioController::set_volume(float scalar_01) {
    scalar_01 = std::clamp(scalar_01, 0.0f, 1.0f);
    volume_.store(scalar_01);
    if (endpoint_) {
        GUID ctx = GUID_NULL;
        endpoint_->SetMasterVolumeLevelScalar(scalar_01, &ctx);
        if (scalar_01 > 0.0f && muted_.load()) {
            muted_.store(false);
            endpoint_->SetMute(FALSE, &ctx);
        }
    }
}

void CoreAudioController::set_mute(bool mute) {
    muted_.store(mute);
    if (endpoint_) {
        GUID ctx = GUID_NULL;
        endpoint_->SetMute(mute ? TRUE : FALSE, &ctx);
    }
}

void CoreAudioController::toggle_mute() {
    set_mute(!muted_.load());
}

void CoreAudioController::send_media_key(WORD vk) {
    INPUT inputs[2]{};
    inputs[0].type = INPUT_KEYBOARD;
    inputs[0].ki.wVk = vk;
    inputs[1].type = INPUT_KEYBOARD;
    inputs[1].ki.wVk = vk;
    inputs[1].ki.dwFlags = KEYEVENTF_KEYUP;
    SendInput(2, inputs, sizeof(INPUT));
}

} // namespace overgrid
