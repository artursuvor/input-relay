#pragma once

#include <windows.h>
#include <mmdeviceapi.h>
#include <string>
#include <vector>

namespace audio {

struct Error {
    const wchar_t* action;
    HRESULT code;
};

struct Device {
    std::wstring id;
    std::wstring name;
    GUID container;
};

struct Devices {
    std::vector<Device> microphones;
    std::vector<Device> outputs;
    std::wstring defaultMicrophone;
    std::wstring defaultPlayback;
};

// Call on a COM-initialized thread. Endpoint IDs stay in memory.
Devices enumerate();

// The worker owns both audio clients until cancellation or a device error.
using ReadyCallback = void (*) (void*);
void route(const std::wstring& sourceId, const std::wstring& destinationId,
           bool loopback, HANDLE stop, ReadyCallback ready, void* context);

} // namespace audio
