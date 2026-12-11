#include "audio.h"

#include <audioclient.h>
#include <functiondiscoverykeys_devpkey.h>
#include <wrl/client.h>
#include <algorithm>
#include <memory>

namespace audio {
namespace {
using Microsoft::WRL::ComPtr;

void check(HRESULT hr, const wchar_t* action) {
    if (FAILED(hr)) throw Error{action, hr};
}

template<class T> ComPtr<T> create(REFCLSID clsid, const wchar_t* action) {
    ComPtr<T> object;
    check(CoCreateInstance(clsid, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&object)), action);
    return object;
}

std::wstring deviceId(IMMDevice* device) {
    wchar_t* raw = nullptr;
    check(device->GetId(&raw), L"Read device ID");
    std::unique_ptr<wchar_t, decltype(&CoTaskMemFree)> id(raw, CoTaskMemFree);
    return id.get();
}

std::wstring defaultId(IMMDeviceEnumerator* enumerator, EDataFlow flow, ERole role) {
    ComPtr<IMMDevice> device;
    return SUCCEEDED(enumerator->GetDefaultAudioEndpoint(flow, role, &device))
        ? deviceId(device.Get()) : L"";
}

std::vector<Device> devices(IMMDeviceEnumerator* enumerator, EDataFlow flow) {
    ComPtr<IMMDeviceCollection> collection;
    check(enumerator->EnumAudioEndpoints(flow, DEVICE_STATE_ACTIVE, &collection), L"List audio devices");
    UINT count = 0;
    check(collection->GetCount(&count), L"Count audio devices");
    std::vector<Device> result;
    for (UINT i = 0; i < count; ++i) {
        ComPtr<IMMDevice> device;
        ComPtr<IPropertyStore> properties;
        if (FAILED(collection->Item(i, &device)) ||
            FAILED(device->OpenPropertyStore(STGM_READ, &properties))) continue;
        PROPVARIANT value{};
        Device entry{deviceId(device.Get()), L"Unnamed device", GUID_NULL};
        if (SUCCEEDED(properties->GetValue(PKEY_Device_FriendlyName, &value)) &&
            value.vt == VT_LPWSTR && value.pwszVal) entry.name = value.pwszVal;
        PropVariantClear(&value);
        if (SUCCEEDED(properties->GetValue(PKEY_Device_ContainerId, &value)) &&
            value.vt == VT_CLSID && value.puuid) entry.container = *value.puuid;
        PropVariantClear(&value);
        result.push_back(std::move(entry));
    }
    return result;
}

ComPtr<IAudioClient> client(IMMDeviceEnumerator* enumerator, const std::wstring& id) {
    ComPtr<IMMDevice> device;
    check(enumerator->GetDevice(id.c_str(), &device), L"Find selected device");
    ComPtr<IAudioClient> result;
    check(device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, &result), L"Open audio device");
    return result;
}

struct Event {
    HANDLE handle = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    Event() {
        if (!handle) throw Error{L"Create audio event", HRESULT_FROM_WIN32(GetLastError())};
    }
    ~Event() { CloseHandle(handle); }
    Event(const Event&) = delete;
    Event& operator=(const Event&) = delete;
};

void sendPacket(IAudioRenderClient* render, const WAVEFORMATEX& format, UINT32 available,
                bool empty, const BYTE* source, UINT32 frames, DWORD flags) {
    const UINT32 copied = std::min(frames, available);
    if (!copied) return;
    // Re-prime after silence. Bound queued audio when the device clocks drift.
    const UINT32 lead = empty ? std::min<UINT32>(available - copied, format.nSamplesPerSec / 50u) : 0u;
    BYTE* dest = nullptr;
    check(render->GetBuffer(lead + copied, &dest), L"Get cable buffer");
    const bool silent = (flags & AUDCLNT_BUFFERFLAGS_SILENT) != 0;
    if (!silent) {
        const size_t leadBytes = static_cast<size_t>(lead) * format.nBlockAlign;
        memset(dest, format.wBitsPerSample == 8 ? 128 : 0, leadBytes);
        memcpy(dest + leadBytes, source, static_cast<size_t>(copied) * format.nBlockAlign);
    }
    check(render->ReleaseBuffer(lead + copied, silent ? AUDCLNT_BUFFERFLAGS_SILENT : 0),
          L"Send audio to cable");
}

} // namespace

Devices enumerate() {
    auto enumerator = create<IMMDeviceEnumerator>(__uuidof(MMDeviceEnumerator), L"Open Windows audio");
    return {devices(enumerator.Get(), eCapture), devices(enumerator.Get(), eRender),
            defaultId(enumerator.Get(), eCapture, eCommunications),
            defaultId(enumerator.Get(), eRender, eMultimedia)};
}

void route(const std::wstring& sourceId, const std::wstring& destinationId,
           bool loopback, HANDLE stop, ReadyCallback ready, void* context) {
    if (sourceId.empty() || destinationId.empty() || sourceId == destinationId)
        throw Error{L"Choose distinct source and destination devices", E_INVALIDARG};

    Event packet;
    auto enumerator = create<IMMDeviceEnumerator>(__uuidof(MMDeviceEnumerator), L"Open Windows audio");
    auto input = client(enumerator.Get(), sourceId);
    auto output = client(enumerator.Get(), destinationId);
    WAVEFORMATEX* raw = nullptr;
    check(input->GetMixFormat(&raw), L"Read source format");
    std::unique_ptr<WAVEFORMATEX, decltype(&CoTaskMemFree)> format(raw, CoTaskMemFree);
    constexpr REFERENCE_TIME bufferTime = 100 * 10000; // 100 ms of headroom
    DWORD flags = AUDCLNT_STREAMFLAGS_EVENTCALLBACK;
    if (loopback) flags |= AUDCLNT_STREAMFLAGS_LOOPBACK;
    check(input->Initialize(AUDCLNT_SHAREMODE_SHARED, flags, bufferTime, 0, raw, nullptr),
          L"Open capture stream");
    check(input->SetEventHandle(packet.handle), L"Connect capture event");
    check(output->Initialize(AUDCLNT_SHAREMODE_SHARED,
          AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY,
          bufferTime, 0, raw, nullptr), L"Open cable playback stream");
    ComPtr<IAudioCaptureClient> capture;
    ComPtr<IAudioRenderClient> render;
    check(input->GetService(IID_PPV_ARGS(&capture)), L"Access capture buffer");
    check(output->GetService(IID_PPV_ARGS(&render)), L"Access playback buffer");
    UINT32 capacity = 0;
    check(output->GetBufferSize(&capacity), L"Read playback buffer size");
    check(output->Start(), L"Start cable playback");
    check(input->Start(), L"Start capture");
    ready(context);

    HANDLE events[]{stop, packet.handle};
    while (true) {
        const DWORD event = WaitForMultipleObjects(2, events, FALSE, 1000);
        if (event == WAIT_OBJECT_0) break;
        if (event == WAIT_FAILED) throw Error{L"Wait for audio", HRESULT_FROM_WIN32(GetLastError())};
        // Even an idle loopback source should notice a disconnected cable.
        UINT32 padding = 0;
        check(output->GetCurrentPadding(&padding), L"Check cable connection");
        UINT32 frames = 0;
        check(capture->GetNextPacketSize(&frames), L"Check capture device");
        while (frames && WaitForSingleObject(stop, 0) == WAIT_TIMEOUT) {
            BYTE* source = nullptr;
            DWORD packetFlags = 0;
            check(capture->GetBuffer(&source, &frames, &packetFlags, nullptr, nullptr), L"Read audio");
            if (!frames) break;
            check(output->GetCurrentPadding(&padding), L"Read cable buffer");
            sendPacket(render.Get(), *raw, capacity - padding, padding == 0, source, frames, packetFlags);
            check(capture->ReleaseBuffer(frames), L"Release captured audio");
            check(capture->GetNextPacketSize(&frames), L"Check capture device");
        }
    }
    input->Stop();
    output->Stop();
    output->Reset();
}

} // namespace audio
