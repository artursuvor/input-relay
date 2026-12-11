#include "audio.h"
#include "resource.h"

#include <commctrl.h>
#include <algorithm>
#include <cstdint>
#include <cwctype>
#include <exception>
#include <thread>

namespace {
constexpr UINT routeReady = WM_APP + 1;
constexpr UINT routeFailed = WM_APP + 2;
enum class Mode { stopped, microphone, computer };

bool contains(const std::wstring& name, const wchar_t* fragment) {
    std::wstring lower = name;
    std::transform(lower.begin(), lower.end(), lower.begin(), std::towlower);
    return lower.find(fragment) != std::wstring::npos;
}

int indexOf(const std::vector<audio::Device>& list, const std::wstring& id) {
    auto it = std::find_if(list.begin(), list.end(), [&](const auto& d) { return d.id == id; });
    return it == list.end() ? -1 : static_cast<int>(it - list.begin());
}

struct App {
    HWND window{};
    HANDLE cancel{};
    audio::Devices devices;
    std::thread worker;
    UINT_PTR generation{};
    Mode mode = Mode::stopped;
    audio::Error failure{}; // Read on the UI thread after joining the worker.

    void status(const std::wstring& message) const {
        SetDlgItemTextW(window, IDC_STATUS, message.c_str());
    }

    void showError(const audio::Error& error) const {
        wchar_t code[16]{};
        swprintf_s(code, L"0x%08lX", static_cast<unsigned long>(error.code));
        if (error.code == E_ACCESSDENIED) {
            status(L"Access denied. Allow microphone access for desktop apps in Windows Settings.");
        } else {
            status(std::wstring(error.action) + L" failed (" + code + L"). Check devices and refresh.");
        }
    }

    const audio::Device* selected(int control) const {
        const auto& list = control == IDC_MIC_DEVICE ? devices.microphones : devices.outputs;
        const LRESULT index = SendDlgItemMessageW(window, control, CB_GETCURSEL, 0, 0);
        if (index < 0 || static_cast<size_t>(index) >= list.size()) return nullptr;
        return &list[static_cast<size_t>(index)];
    }

    std::wstring selectionId(int control) const {
        const auto* device = selected(control);
        return device ? device->id : L"";
    }

    void fill(int control, const std::vector<audio::Device>& list, int index) const {
        SendDlgItemMessageW(window, control, CB_RESETCONTENT, 0, 0);
        for (const auto& device : list) {
            SendDlgItemMessageW(window, control, CB_ADDSTRING, 0,
                                reinterpret_cast<LPARAM>(device.name.c_str()));
        }
        SendDlgItemMessageW(window, control, CB_SETCURSEL, index, 0);
    }

    bool canRoute(Mode target) const {
        const auto* cable = selected(IDC_CABLE_DEVICE);
        const auto* src = selected(target == Mode::computer ? IDC_PC_DEVICE : IDC_MIC_DEVICE);
        if (!cable || !src || !cancel || cable->id == src->id) return false;
        // Never feed a selected speaker/headphone source back into itself, even in mic mode.
        if (cable->id == selectionId(IDC_PC_DEVICE)) return false;
        return target != Mode::microphone || !contains(src->name, L"cable output") ||
               src->container == GUID_NULL || src->container != cable->container;
    }

    void buttons() const {
        EnableWindow(GetDlgItem(window, IDC_MIC), mode != Mode::microphone && canRoute(Mode::microphone));
        EnableWindow(GetDlgItem(window, IDC_PC), mode != Mode::computer && canRoute(Mode::computer));
        EnableWindow(GetDlgItem(window, IDC_STOP), mode != Mode::stopped);
    }

    void stop() {
        ++generation; // Old notifications can still be in the window queue.
        if (worker.joinable()) {
            SetEvent(cancel);
            worker.join();
        }
        mode = Mode::stopped;
    }

    void idle() {
        stop();
        buttons();
        if (!cancel) status(L"Cannot create the routing event. Reopen Input Relay.");
        else if (!selected(IDC_CABLE_DEVICE)) status(L"Choose a virtual cable as the destination. After installing one, refresh devices.");
        else if (selectionId(IDC_PC_DEVICE) == selectionId(IDC_CABLE_DEVICE)) status(L"Choose separate devices for computer audio and the virtual cable.");
        else if (!canRoute(Mode::microphone) && !canRoute(Mode::computer)) status(L"Choose an available audio source.");
        else status(L"Stopped. Choose a source above to start sending audio.");
    }

    void refresh() {
        stop();
        const auto oldMic = selectionId(IDC_MIC_DEVICE);
        const auto oldPc = selectionId(IDC_PC_DEVICE);
        const auto oldCable = selectionId(IDC_CABLE_DEVICE);
        try {
            devices = audio::enumerate();
        } catch (const audio::Error& error) {
            devices = {};
            fill(IDC_MIC_DEVICE, {}, -1);
            fill(IDC_PC_DEVICE, {}, -1);
            fill(IDC_CABLE_DEVICE, {}, -1);
            buttons();
            showError(error);
            return;
        }
        int cable = indexOf(devices.outputs, oldCable);
        if (cable < 0) {
            for (size_t i = 0; i < devices.outputs.size(); ++i) {
                if (contains(devices.outputs[i].name, L"cable input") &&
                    contains(devices.outputs[i].name, L"vb-audio")) { cable = static_cast<int>(i); break; }
            }
        }
        int pc = indexOf(devices.outputs, oldPc);
        if (pc < 0) pc = indexOf(devices.outputs, devices.defaultPlayback);
        if (pc < 0 || pc == cable) {
            pc = -1;
            for (size_t i = 0; i < devices.outputs.size(); ++i) {
                if (static_cast<int>(i) != cable) { pc = static_cast<int>(i); break; }
            }
        }
        int mic = indexOf(devices.microphones, oldMic);
        if (mic < 0) {
            mic = indexOf(devices.microphones, devices.defaultMicrophone);
            if (mic < 0 || contains(devices.microphones[mic].name, L"cable output")) {
                mic = -1;
                for (size_t i = 0; i < devices.microphones.size(); ++i) {
                    if (!contains(devices.microphones[i].name, L"cable output")) { mic = static_cast<int>(i); break; }
                }
            }
        }
        fill(IDC_MIC_DEVICE, devices.microphones, mic);
        fill(IDC_PC_DEVICE, devices.outputs, pc);
        fill(IDC_CABLE_DEVICE, devices.outputs, cable);
        idle();
    }

    struct Notification {
        HWND window;
        UINT_PTR generation;
    };

    void start(Mode target) {
        if (target == mode || !canRoute(target)) return;
        stop();
        ResetEvent(cancel);
        mode = target;
        buttons();
        status(L"Opening audio devices...");
        const auto source = selectionId(target == Mode::computer ? IDC_PC_DEVICE : IDC_MIC_DEVICE);
        const auto destination = selectionId(IDC_CABLE_DEVICE);
        Notification notice{window, generation};
        try {
            worker = std::thread([this, source, destination, target, notice]() mutable {
                HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
                try {
                    if (FAILED(hr)) throw audio::Error{L"Initialize audio worker", hr};
                    audio::route(source, destination, target == Mode::computer, cancel,
                        [](void* data) {
                            auto* state = static_cast<Notification*>(data);
                            PostMessageW(state->window, routeReady, state->generation, 0);
                        }, &notice);
                } catch (const audio::Error& error) {
                    failure = error;
                    PostMessageW(notice.window, routeFailed, notice.generation, 0);
                } catch (const std::exception&) {
                    failure = {L"Run audio worker", E_FAIL};
                    PostMessageW(notice.window, routeFailed, notice.generation, 0);
                }
                if (SUCCEEDED(hr)) CoUninitialize();
            });
        } catch (const std::exception&) {
            idle();
            status(L"Could not start the audio worker. Try again.");
        }
    }
};

INT_PTR CALLBACK dialog(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    auto* app = reinterpret_cast<App*>(GetWindowLongPtrW(window, DWLP_USER));
    if (message == WM_INITDIALOG) {
        app = reinterpret_cast<App*>(lParam);
        SetWindowLongPtrW(window, DWLP_USER, lParam);
        app->window = window;
        app->cancel = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        const bool hotkey = RegisterHotKey(window, 1, MOD_CONTROL | MOD_ALT | MOD_NOREPEAT, VK_F9) != FALSE;
        SetDlgItemTextW(window, IDC_HOTKEY, hotkey ? L"Ctrl + Alt + F9 switches source while live."
                                                  : L"Shortcut in use. Switch sources with the buttons.");
        app->refresh();
        return TRUE;
    }
    if (!app) return FALSE;
    switch (message) {
    case routeReady:
        if (wParam == app->generation)
            app->status(app->mode == Mode::computer ? L"Live: computer audio" : L"Live: microphone");
        return TRUE;
    case routeFailed:
        if (wParam == app->generation) {
            app->stop();
            app->buttons();
            app->showError(app->failure);
        }
        return TRUE;
    case WM_HOTKEY:
        if (wParam == 1 && app->mode != Mode::stopped)
            app->start(app->mode == Mode::microphone ? Mode::computer : Mode::microphone);
        return TRUE;
    case WM_COMMAND:
        switch (LOWORD(wParam)) {
        case IDC_MIC: app->start(Mode::microphone); return TRUE;
        case IDC_PC: app->start(Mode::computer); return TRUE;
        case IDC_STOP: app->idle(); return TRUE;
        case IDC_REFRESH: app->refresh(); return TRUE;
        case IDC_MIC_DEVICE: case IDC_PC_DEVICE: case IDC_CABLE_DEVICE:
            if (HIWORD(wParam) == CBN_SELCHANGE) app->idle();
            return TRUE;
        case IDCANCEL: SendMessageW(window, WM_CLOSE, 0, 0); return TRUE;
        }
        break;
    case WM_CLOSE:
        app->stop();
        UnregisterHotKey(window, 1);
        if (app->cancel) CloseHandle(app->cancel);
        EndDialog(window, 0);
        return TRUE;
    }
    return FALSE;
}
} // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int) {
    INITCOMMONCONTROLSEX controls{sizeof(controls), ICC_STANDARD_CLASSES};
    InitCommonControlsEx(&controls);
    if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED))) return 1;
    App app;
    auto result = DialogBoxParamW(instance, MAKEINTRESOURCEW(IDD_MAIN), nullptr, dialog,
                                  reinterpret_cast<LPARAM>(&app));
    CoUninitialize();
    return result == -1 ? 1 : 0;
}
