#if !defined(_WIN32_WINNT) || _WIN32_WINNT < 0x0A00
#undef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#if !defined(WINVER) || WINVER < 0x0A00
#undef WINVER
#define WINVER 0x0A00
#endif

#include <windows.h>
#include <commctrl.h>
#include <crtdbg.h>
#include <dwmapi.h>
#include <mmsystem.h>
#include <shellapi.h>
#include <uxtheme.h>

#include <audiopolicy.h>
#include <endpointvolume.h>
#include <mmdeviceapi.h>

#include <winrt/windows.foundation.h>
#include <winrt/windows.foundation.collections.h>
#include <winrt/windows.media.control.h>

#include <algorithm>
#include <atomic>
#include <array>
#include <cmath>
#include <cstdint>
#include <cwchar>
#include <string>
#include <string_view>
#include <vector>

#include "fade_curve.h"
#include "quiet_gate.h"
#include "timing_options.h"

namespace {

constexpr wchar_t kAppName[] = L"TalkFade";
constexpr wchar_t kWindowClass[] = L"TalkFade.Window";
constexpr wchar_t kSettingsKey[] = L"Software\\TalkFade";
constexpr wchar_t kRunKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
constexpr wchar_t kMutexName[] = L"Local\\TalkFade.Singleton";
constexpr UINT kIconId = 101;
constexpr DWORD kSettingsVersion = 3;
constexpr int kClientWidth = 520;
constexpr int kClientHeight = 570;
constexpr std::uint32_t kCaptureReleaseDebounceMilliseconds = 250;
constexpr DWORD kWindowStyle = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;

constexpr UINT kTrayMessage = WM_APP + 1;
constexpr UINT kShowMessage = WM_APP + 2;
constexpr UINT kExitMessage = WM_APP + 3;
constexpr UINT kMicrophoneStateMessage = WM_APP + 4;
constexpr UINT kMonitorTimer = 1;
constexpr UINT kFadeTimer = 2;
constexpr UINT kToastTimer = 3;

constexpr int kMonitoringToggle = 1001;
constexpr int kStartupToggle = 1002;
constexpr int kDarkToggle = 1003;
constexpr int kFadeToggle = 1004;
constexpr int kFadeDurationButton = 1005;

constexpr int kTrayShow = 2001;
constexpr int kTrayMonitoring = 2002;
constexpr int kTrayStartup = 2003;
constexpr int kTrayExit = 2004;
constexpr int kFadeMenuBase = 3000;

constexpr GUID kVolumeContext = {
    0x5784d521, 0x71f4, 0x4e96, {0xa1, 0x92, 0x6b, 0xe8, 0xf0, 0xf7, 0xd2, 0x64}
};

std::wstring executablePath() {
    std::wstring path(32768, L'\0');
    const DWORD length = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
    path.resize(length);
    return path;
}

bool hasArgument(std::wstring_view wanted) {
    int count = 0;
    LPWSTR* values = CommandLineToArgvW(GetCommandLineW(), &count);
    if (!values) return false;
    bool found = false;
    for (int i = 1; i < count; ++i) {
        if (_wcsicmp(values[i], wanted.data()) == 0) {
            found = true;
            break;
        }
    }
    LocalFree(values);
    return found;
}

DWORD readDword(const wchar_t* name, DWORD fallback) {
    DWORD value = fallback;
    DWORD size = sizeof(value);
    if (RegGetValueW(HKEY_CURRENT_USER, kSettingsKey, name, RRF_RT_REG_DWORD, nullptr, &value, &size) != ERROR_SUCCESS) {
        return fallback;
    }
    return value;
}

void writeDword(const wchar_t* name, DWORD value) {
    HKEY key = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, kSettingsKey, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &key, nullptr) == ERROR_SUCCESS) {
        RegSetValueExW(key, name, 0, REG_DWORD, reinterpret_cast<const BYTE*>(&value), sizeof(value));
        RegCloseKey(key);
    }
}

bool systemUsesDarkAppearance() {
    DWORD light = 1;
    DWORD size = sizeof(light);
    const LONG result = RegGetValueW(
        HKEY_CURRENT_USER,
        L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
        L"AppsUseLightTheme",
        RRF_RT_REG_DWORD,
        nullptr,
        &light,
        &size);
    return result == ERROR_SUCCESS && light == 0;
}

bool startupEnabled() {
    DWORD size = 0;
    return RegGetValueW(HKEY_CURRENT_USER, kRunKey, kAppName, RRF_RT_REG_SZ, nullptr, nullptr, &size) == ERROR_SUCCESS;
}

bool setStartup(bool enabled) {
    HKEY key = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, kRunKey, 0, nullptr, 0, KEY_SET_VALUE | KEY_QUERY_VALUE, nullptr, &key, nullptr) != ERROR_SUCCESS) {
        return false;
    }
    LONG result = ERROR_SUCCESS;
    if (enabled) {
        const std::wstring value = L"\"" + executablePath() + L"\" /background";
        result = RegSetValueExW(
            key,
            kAppName,
            0,
            REG_SZ,
            reinterpret_cast<const BYTE*>(value.c_str()),
            static_cast<DWORD>((value.size() + 1) * sizeof(wchar_t)));
    } else {
        result = RegDeleteValueW(key, kAppName);
        if (result == ERROR_FILE_NOT_FOUND) result = ERROR_SUCCESS;
    }
    RegCloseKey(key);
    return result == ERROR_SUCCESS;
}

struct Settings {
    bool monitoring = true;
    bool fadeEnabled = true;
    bool dark = false;
    bool firstRun = false;
    bool hadSavedMonitoring = false;
    int fadeMilliseconds = 500;

    static Settings load() {
        Settings value;
        value.firstRun = readDword(L"SettingsVersion", 0) < kSettingsVersion;
        DWORD savedMonitoringSize = 0;
        value.hadSavedMonitoring = RegGetValueW(
            HKEY_CURRENT_USER,
            kSettingsKey,
            L"Monitoring",
            RRF_RT_REG_DWORD,
            nullptr,
            nullptr,
            &savedMonitoringSize) == ERROR_SUCCESS;
        value.monitoring = readDword(L"Monitoring", 1) != 0;
        value.fadeEnabled = readDword(L"FadeEnabled", 1) != 0;
        const DWORD savedTheme = readDword(L"Dark", 2);
        value.dark = savedTheme == 2 ? systemUsesDarkAppearance() : savedTheme != 0;
        value.fadeMilliseconds = normalizedFadeDuration(static_cast<int>(readDword(L"Fade", 500)));
        return value;
    }

    void save() const {
        writeDword(L"SettingsVersion", kSettingsVersion);
        writeDword(L"Monitoring", monitoring ? 1 : 0);
        writeDword(L"FadeEnabled", fadeEnabled ? 1 : 0);
        writeDword(L"Dark", dark ? 1 : 0);
        writeDword(L"Fade", static_cast<DWORD>(fadeMilliseconds));
    }
};

class MicrophoneMonitor {
public:
    ~MicrophoneMonitor() {
        stop();
    }

    bool start(HWND window, bool enabled) {
        if (thread_) return true;
        window_ = window;
        enabled_.store(enabled);
        wakeEvent_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        if (!wakeEvent_) return false;
        thread_ = CreateThread(nullptr, 0, &MicrophoneMonitor::threadProcedure, this, 0, nullptr);
        if (thread_) return true;
        CloseHandle(wakeEvent_);
        wakeEvent_ = nullptr;
        return false;
    }

    void setEnabled(bool enabled) {
        enabled_.store(enabled);
        if (wakeEvent_) SetEvent(wakeEvent_);
    }

    void stop() {
        if (!thread_) return;
        stopping_.store(true);
        SetEvent(wakeEvent_);
        WaitForSingleObject(thread_, INFINITE);
        CloseHandle(thread_);
        CloseHandle(wakeEvent_);
        thread_ = nullptr;
        wakeEvent_ = nullptr;
        enumerator_ = nullptr;
    }

private:
    static DWORD WINAPI threadProcedure(void* context) {
        return static_cast<MicrophoneMonitor*>(context)->run();
    }

    DWORD run() {
        const HRESULT apartment = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        int previousState = -1;
        while (!stopping_.load()) {
            if (!enabled_.load()) {
                previousState = -1;
                WaitForSingleObject(wakeEvent_, INFINITE);
                continue;
            }

            const bool active = detectActiveCapture();
            if (previousState != static_cast<int>(active)) {
                PostMessageW(window_, kMicrophoneStateMessage, active ? TRUE : FALSE, 0);
                previousState = static_cast<int>(active);
            }
            WaitForSingleObject(wakeEvent_, 150);
        }
        if (SUCCEEDED(apartment)) CoUninitialize();
        return 0;
    }

    bool ensureEnumerator() {
        if (enumerator_) return true;
        return SUCCEEDED(CoCreateInstance(
            __uuidof(MMDeviceEnumerator),
            nullptr,
            CLSCTX_INPROC_SERVER,
            __uuidof(IMMDeviceEnumerator),
            enumerator_.put_void()));
    }

    bool detectActiveCapture() {
        if (!ensureEnumerator()) return false;

        winrt::com_ptr<IMMDeviceCollection> devices;
        if (FAILED(enumerator_->EnumAudioEndpoints(eCapture, DEVICE_STATE_ACTIVE, devices.put()))) {
            enumerator_ = nullptr;
            return false;
        }

        UINT deviceCount = 0;
        if (FAILED(devices->GetCount(&deviceCount))) return false;
        for (UINT deviceIndex = 0; deviceIndex < deviceCount; ++deviceIndex) {
            winrt::com_ptr<IMMDevice> device;
            if (FAILED(devices->Item(deviceIndex, device.put()))) continue;

            winrt::com_ptr<IAudioSessionManager2> manager;
            if (FAILED(device->Activate(__uuidof(IAudioSessionManager2), CLSCTX_INPROC_SERVER, nullptr, manager.put_void()))) continue;

            winrt::com_ptr<IAudioSessionEnumerator> sessions;
            if (FAILED(manager->GetSessionEnumerator(sessions.put()))) continue;

            int sessionCount = 0;
            if (FAILED(sessions->GetCount(&sessionCount))) continue;
            for (int sessionIndex = 0; sessionIndex < sessionCount; ++sessionIndex) {
                winrt::com_ptr<IAudioSessionControl> session;
                if (FAILED(sessions->GetSession(sessionIndex, session.put()))) continue;
                AudioSessionState state = AudioSessionStateInactive;
                if (SUCCEEDED(session->GetState(&state)) && state == AudioSessionStateActive) return true;
            }
        }
        return false;
    }

    HWND window_ = nullptr;
    HANDLE thread_ = nullptr;
    HANDLE wakeEvent_ = nullptr;
    std::atomic_bool enabled_{false};
    std::atomic_bool stopping_{false};
    winrt::com_ptr<IMMDeviceEnumerator> enumerator_;
};

class AudioEngine {
public:
    using Session = winrt::Windows::Media::Control::GlobalSystemMediaTransportControlsSession;
    using SessionManager = winrt::Windows::Media::Control::GlobalSystemMediaTransportControlsSessionManager;
    using PlaybackStatus = winrt::Windows::Media::Control::GlobalSystemMediaTransportControlsSessionPlaybackStatus;

    void initialize() {
        ensureEnumerator();
        restoreRecovery();
    }

    void setQuiet(bool quiet, bool fadeEnabled, int durationMilliseconds) {
        if (quiet == targetQuiet_) return;
        targetQuiet_ = quiet;
        fadeEnabled_ = fadeEnabled;

        if (quiet) {
            pausedSessions_.clear();
            if (!fadeEnabled) {
                pausePlayingSessions();
                phase_ = Phase::Quiet;
                return;
            }
            captureEndpoints(false);
            saveRecovery();
            startFade(0.0f, durationMilliseconds);
        } else {
            if (!fadeEnabled || endpoints_.empty()) {
                resumeSessions();
                phase_ = Phase::Normal;
                return;
            }
            const bool resumingFromSilence = mix_ <= 0.001f;
            resumeSessions();
            if (resumingFromSilence) {
                pendingFadeMilliseconds_ = durationMilliseconds;
                phase_ = Phase::PrimingUp;
                transitionUntil_ = GetTickCount64() + kResumePrimeMilliseconds;
            } else {
                startFade(1.0f, durationMilliseconds);
            }
        }
    }

    void configureFade(bool enabled, bool quiet) {
        fadeEnabled_ = enabled;
        targetQuiet_ = quiet;
        if (enabled) {
            if (quiet && endpoints_.empty()) {
                captureEndpoints(false);
                mix_ = 0.0f;
                applyMix();
                saveRecovery();
            }
            phase_ = quiet ? Phase::Quiet : Phase::Normal;
            return;
        }

        if (quiet) pausePlayingSessions();
        restoreEndpointVolumes();
        endpoints_.clear();
        mix_ = 1.0f;
        transitionUntil_ = 0;
        phase_ = quiet ? Phase::Quiet : Phase::Normal;
        clearRecovery();
        if (!quiet) resumeSessions();
    }

    bool tick(std::uint64_t now) {
        if (phase_ == Phase::SettlingDown) {
            mix_ = 0.0f;
            applyMix();
            if (now < transitionUntil_) return true;
            pausePlayingSessions();
            phase_ = Phase::Quiet;
            return false;
        }

        if (phase_ == Phase::PrimingUp) {
            mix_ = 0.0f;
            applyMix();
            if (now < transitionUntil_) return true;
            startFade(1.0f, pendingFadeMilliseconds_);
            return true;
        }

        if (phase_ != Phase::FadingDown && phase_ != Phase::FadingUp) return false;

        const float elapsed = static_cast<float>(now - fadeStarted_);
        const float linear = fadeDuration_ == 0 ? 1.0f : std::clamp(elapsed / static_cast<float>(fadeDuration_), 0.0f, 1.0f);
        const float smooth = fadeCurve(linear);
        mix_ = fadeFrom_ + (fadeTo_ - fadeFrom_) * smooth;
        applyMix();

        if (linear < 1.0f) return true;

        mix_ = fadeTo_;
        applyMix();
        if (fadeTo_ == 0.0f) {
            phase_ = Phase::SettlingDown;
            transitionUntil_ = now + kPauseSettleMilliseconds;
            return true;
        } else {
            phase_ = Phase::Normal;
            endpoints_.clear();
            clearRecovery();
        }
        return false;
    }

    void maintainQuiet() {
        if (phase_ != Phase::Quiet) return;
        if (fadeEnabled_) captureEndpoints(true);
        pausePlayingSessions();
    }

    void restoreAndResume() {
        restoreEndpointVolumes();
        endpoints_.clear();
        mix_ = 1.0f;
        targetQuiet_ = false;
        phase_ = Phase::Normal;
        transitionUntil_ = 0;
        pendingFadeMilliseconds_ = 500;
        clearRecovery();
        resumeSessions();
    }

    bool animating() const {
        return phase_ == Phase::FadingDown || phase_ == Phase::SettlingDown ||
            phase_ == Phase::PrimingUp || phase_ == Phase::FadingUp;
    }

    int pausedSessionCount() const {
        return static_cast<int>(pausedSessions_.size());
    }

private:
    static constexpr std::uint64_t kPauseSettleMilliseconds = 100;
    static constexpr std::uint64_t kResumePrimeMilliseconds = 250;
    enum class Phase { Normal, FadingDown, SettlingDown, Quiet, PrimingUp, FadingUp };

    struct Endpoint {
        std::wstring id;
        winrt::com_ptr<IAudioEndpointVolume> volume;
        float originalVolume = 1.0f;
    };

    bool ensureEnumerator() {
        if (enumerator_) return true;
        return SUCCEEDED(CoCreateInstance(
            __uuidof(MMDeviceEnumerator),
            nullptr,
            CLSCTX_INPROC_SERVER,
            __uuidof(IMMDeviceEnumerator),
            enumerator_.put_void()));
    }

    void startFade(float target, int durationMilliseconds) {
        fadeFrom_ = mix_;
        fadeTo_ = target;
        const float distance = std::abs(fadeTo_ - fadeFrom_);
        fadeDuration_ = static_cast<std::uint32_t>(std::max(60.0f, durationMilliseconds * distance));
        fadeStarted_ = GetTickCount64();
        phase_ = target == 0.0f ? Phase::FadingDown : Phase::FadingUp;

        if (distance < 0.001f) {
            mix_ = target;
            applyMix();
            if (target == 0.0f) {
                phase_ = Phase::SettlingDown;
                transitionUntil_ = fadeStarted_ + kPauseSettleMilliseconds;
            } else {
                phase_ = Phase::Normal;
                endpoints_.clear();
                clearRecovery();
            }
        }
    }

    void captureEndpoints(bool forceQuiet) {
        if (!ensureEnumerator()) return;

        winrt::com_ptr<IMMDeviceCollection> devices;
        if (FAILED(enumerator_->EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE, devices.put()))) return;

        UINT count = 0;
        if (FAILED(devices->GetCount(&count))) return;
        bool recoveryChanged = false;

        for (UINT index = 0; index < count; ++index) {
            winrt::com_ptr<IMMDevice> device;
            if (FAILED(devices->Item(index, device.put()))) continue;

            LPWSTR rawId = nullptr;
            if (FAILED(device->GetId(&rawId)) || !rawId) continue;
            const std::wstring id(rawId);
            CoTaskMemFree(rawId);

            auto existing = std::find_if(endpoints_.begin(), endpoints_.end(), [&](const Endpoint& endpoint) {
                return endpoint.id == id;
            });

            if (existing != endpoints_.end()) {
                if (forceQuiet) {
                    float current = 0.0f;
                    if (SUCCEEDED(existing->volume->GetMasterVolumeLevelScalar(&current)) && current > 0.015f) {
                        existing->originalVolume = current;
                        existing->volume->SetMasterVolumeLevelScalar(0.0f, &kVolumeContext);
                        recoveryChanged = true;
                    }
                }
                continue;
            }

            winrt::com_ptr<IAudioEndpointVolume> volume;
            if (FAILED(device->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_INPROC_SERVER, nullptr, volume.put_void()))) continue;
            float current = 0.0f;
            if (FAILED(volume->GetMasterVolumeLevelScalar(&current))) continue;

            Endpoint endpoint;
            endpoint.id = id;
            endpoint.volume = std::move(volume);
            endpoint.originalVolume = current;
            endpoints_.push_back(std::move(endpoint));
            recoveryChanged = true;
            if (forceQuiet) endpoints_.back().volume->SetMasterVolumeLevelScalar(0.0f, &kVolumeContext);
        }

        if (recoveryChanged && forceQuiet) saveRecovery();
    }

    void applyMix() {
        for (auto& endpoint : endpoints_) {
            const float value = std::clamp(endpoint.originalVolume * mix_, 0.0f, 1.0f);
            endpoint.volume->SetMasterVolumeLevelScalar(value, &kVolumeContext);
        }
    }

    void restoreEndpointVolumes() {
        for (auto& endpoint : endpoints_) {
            endpoint.volume->SetMasterVolumeLevelScalar(endpoint.originalVolume, &kVolumeContext);
        }
    }

    void ensureMediaManager() {
        if (mediaManager_) return;
        mediaManager_ = SessionManager::RequestAsync().get();
    }

    bool sessionStored(const Session& session) const {
        const void* identity = winrt::get_abi(session);
        return std::any_of(pausedSessions_.begin(), pausedSessions_.end(), [&](const Session& stored) {
            return winrt::get_abi(stored) == identity;
        });
    }

    void pausePlayingSessions() {
        try {
            ensureMediaManager();
            for (const Session& session : mediaManager_.GetSessions()) {
                try {
                    if (session.GetPlaybackInfo().PlaybackStatus() != PlaybackStatus::Playing) continue;
                    if (session.TryPauseAsync().get() && !sessionStored(session)) pausedSessions_.push_back(session);
                } catch (...) {
                }
            }
        } catch (...) {
            mediaManager_ = nullptr;
        }
    }

    void resumeSessions() {
        for (const Session& session : pausedSessions_) {
            try {
                if (session.GetPlaybackInfo().PlaybackStatus() == PlaybackStatus::Paused) {
                    session.TryPlayAsync().get();
                }
            } catch (...) {
            }
        }
        pausedSessions_.clear();
    }

    void saveRecovery() const {
        if (endpoints_.empty()) return;

        std::vector<wchar_t> data;
        for (const auto& endpoint : endpoints_) {
            const std::wstring line = std::to_wstring(endpoint.originalVolume) + L"\t" + endpoint.id;
            data.insert(data.end(), line.begin(), line.end());
            data.push_back(L'\0');
        }
        data.push_back(L'\0');

        HKEY key = nullptr;
        if (RegCreateKeyExW(HKEY_CURRENT_USER, kSettingsKey, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &key, nullptr) == ERROR_SUCCESS) {
            RegSetValueExW(
                key,
                L"Recovery",
                0,
                REG_MULTI_SZ,
                reinterpret_cast<const BYTE*>(data.data()),
                static_cast<DWORD>(data.size() * sizeof(wchar_t)));
            RegCloseKey(key);
        }
    }

    void restoreRecovery() {
        DWORD size = 0;
        if (RegGetValueW(HKEY_CURRENT_USER, kSettingsKey, L"Recovery", RRF_RT_REG_MULTI_SZ, nullptr, nullptr, &size) != ERROR_SUCCESS || size < sizeof(wchar_t) * 2) {
            return;
        }

        std::vector<wchar_t> data(size / sizeof(wchar_t) + 1, L'\0');
        if (RegGetValueW(HKEY_CURRENT_USER, kSettingsKey, L"Recovery", RRF_RT_REG_MULTI_SZ, nullptr, data.data(), &size) != ERROR_SUCCESS) return;

        for (const wchar_t* current = data.data(); *current; current += std::wcslen(current) + 1) {
            const std::wstring line(current);
            const std::size_t separator = line.find(L'\t');
            if (separator == std::wstring::npos) continue;
            const float volumeValue = std::clamp(std::wcstof(line.c_str(), nullptr), 0.0f, 1.0f);
            const std::wstring id = line.substr(separator + 1);

            winrt::com_ptr<IMMDevice> device;
            if (!ensureEnumerator() || FAILED(enumerator_->GetDevice(id.c_str(), device.put()))) continue;
            winrt::com_ptr<IAudioEndpointVolume> endpointVolume;
            if (SUCCEEDED(device->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_INPROC_SERVER, nullptr, endpointVolume.put_void()))) {
                endpointVolume->SetMasterVolumeLevelScalar(volumeValue, &kVolumeContext);
            }
        }
        clearRecovery();
    }

    void clearRecovery() const {
        HKEY key = nullptr;
        if (RegOpenKeyExW(HKEY_CURRENT_USER, kSettingsKey, 0, KEY_SET_VALUE, &key) == ERROR_SUCCESS) {
            RegDeleteValueW(key, L"Recovery");
            RegCloseKey(key);
        }
    }

    winrt::com_ptr<IMMDeviceEnumerator> enumerator_;
    std::vector<Endpoint> endpoints_;
    SessionManager mediaManager_{nullptr};
    std::vector<Session> pausedSessions_;
    Phase phase_ = Phase::Normal;
    bool targetQuiet_ = false;
    bool fadeEnabled_ = true;
    float mix_ = 1.0f;
    float fadeFrom_ = 1.0f;
    float fadeTo_ = 1.0f;
    std::uint64_t fadeStarted_ = 0;
    std::uint64_t transitionUntil_ = 0;
    std::uint32_t fadeDuration_ = 0;
    int pendingFadeMilliseconds_ = 500;
};

struct Palette {
    COLORREF background;
    COLORREF surface;
    COLORREF text;
    COLORREF secondary;
    COLORREF border;
    COLORREF accent;
    COLORREF good;
    COLORREF waiting;
    COLORREF danger;
    COLORREF selection;
    COLORREF toggleOff;
};

Palette paletteFor(bool dark) {
    if (dark) {
        return {
            RGB(18, 19, 22), RGB(29, 30, 34), RGB(245, 245, 247), RGB(166, 166, 171),
            RGB(55, 56, 61), RGB(10, 132, 255), RGB(48, 209, 88), RGB(255, 159, 10),
            RGB(255, 69, 58), RGB(38, 61, 89), RGB(72, 72, 74)
        };
    }
    return {
        RGB(246, 247, 249), RGB(255, 255, 255), RGB(28, 28, 30), RGB(102, 102, 108),
        RGB(224, 225, 229), RGB(0, 122, 255), RGB(40, 176, 82), RGB(219, 127, 0),
        RGB(215, 48, 39), RGB(222, 237, 255), RGB(229, 229, 234)
    };
}

class Application {
public:
    explicit Application(HINSTANCE instance) : instance_(instance), settings_(Settings::load()) {
        palette_ = paletteFor(settings_.dark);
        taskbarCreatedMessage_ = RegisterWindowMessageW(L"TaskbarCreated");
    }

    ~Application() {
        deleteUiObjects();
    }

    int run(bool background) {
        audio_.initialize();
        if (settings_.firstRun) {
            if (!settings_.hadSavedMonitoring) setStartup(true);
            settings_.firstRun = false;
            settings_.save();
        } else if (startupEnabled()) {
            setStartup(true);
        }

        WNDCLASSEXW windowClass{};
        windowClass.cbSize = sizeof(windowClass);
        windowClass.lpfnWndProc = &Application::windowProcedure;
        windowClass.hInstance = instance_;
        windowClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        windowClass.hIcon = static_cast<HICON>(LoadImageW(instance_, MAKEINTRESOURCEW(kIconId), IMAGE_ICON, 32, 32, LR_DEFAULTCOLOR));
        windowClass.hIconSm = static_cast<HICON>(LoadImageW(instance_, MAKEINTRESOURCEW(kIconId), IMAGE_ICON, 16, 16, LR_DEFAULTCOLOR));
        windowClass.lpszClassName = kWindowClass;
        if (!RegisterClassExW(&windowClass)) return 1;

        dpi_ = GetDpiForSystem();
        const SIZE windowSize = windowSizeForDpi(dpi_);

        window_ = CreateWindowExW(
            0,
            kWindowClass,
            kAppName,
            kWindowStyle,
            CW_USEDEFAULT,
            CW_USEDEFAULT,
            windowSize.cx,
            windowSize.cy,
            nullptr,
            nullptr,
            instance_,
            this);
        if (!window_) return 1;

        if (!background) {
            ShowWindow(window_, SW_SHOWNORMAL);
            UpdateWindow(window_);
        }

        MSG message{};
        while (GetMessageW(&message, nullptr, 0, 0) > 0) {
            if (!IsDialogMessageW(window_, &message)) {
                TranslateMessage(&message);
                DispatchMessageW(&message);
            }
        }
        return static_cast<int>(message.wParam);
    }

private:
    static LRESULT CALLBACK windowProcedure(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
        Application* app = reinterpret_cast<Application*>(GetWindowLongPtrW(window, GWLP_USERDATA));
        if (message == WM_NCCREATE) {
            const auto* create = reinterpret_cast<CREATESTRUCTW*>(lParam);
            app = static_cast<Application*>(create->lpCreateParams);
            app->window_ = window;
            SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(app));
        }
        return app ? app->handleMessage(message, wParam, lParam) : DefWindowProcW(window, message, wParam, lParam);
    }

    LRESULT handleMessage(UINT message, WPARAM wParam, LPARAM lParam) {
        if (taskbarCreatedMessage_ && message == taskbarCreatedMessage_) {
            trayAdded_ = false;
            addTrayIcon();
            return 0;
        }
        switch (message) {
        case WM_CREATE:
            onCreate();
            return 0;
        case WM_COMMAND:
            onCommand(LOWORD(wParam), HIWORD(wParam));
            return 0;
        case WM_TIMER:
            if (wParam == kMonitorTimer) monitorTick();
            if (wParam == kFadeTimer) fadeTick();
            if (wParam == kToastTimer) hideApplied();
            return 0;
        case WM_PAINT:
            paint();
            return 0;
        case WM_ERASEBKGND:
            return 1;
        case WM_DRAWITEM:
            return drawItem(reinterpret_cast<DRAWITEMSTRUCT*>(lParam));
        case WM_GETDPISCALEDSIZE:
            *reinterpret_cast<SIZE*>(lParam) = windowSizeForDpi(static_cast<UINT>(wParam));
            return TRUE;
        case WM_DPICHANGED:
            dpi_ = LOWORD(wParam);
            resizeForDpi(*reinterpret_cast<RECT*>(lParam));
            rebuildUiObjects();
            layout();
            RedrawWindow(window_, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN | RDW_UPDATENOW);
            return 0;
        case WM_SIZE:
            if (wParam == SIZE_MINIMIZED) ShowWindow(window_, SW_HIDE);
            return 0;
        case WM_CLOSE:
            if (exitRequested_) {
                DestroyWindow(window_);
            } else {
                settings_.save();
                if (!trayAdded_) addTrayIcon();
                if (!trayAdded_) {
                    MessageBoxW(window_, L"The system tray is not available yet. TalkFade will remain open.", kAppName, MB_OK | MB_ICONINFORMATION);
                    return 0;
                }
                ShowWindow(window_, SW_HIDE);
                showTrayHint();
            }
            return 0;
        case WM_QUERYENDSESSION:
            audio_.restoreAndResume();
            return TRUE;
        case WM_ENDSESSION:
            if (wParam) audio_.restoreAndResume();
            return 0;
        case kTrayMessage:
            onTrayMessage(LOWORD(lParam));
            return 0;
        case kShowMessage:
            showWindow();
            return 0;
        case kExitMessage:
            requestExit();
            return 0;
        case kMicrophoneStateMessage:
            microphoneActive_ = settings_.monitoring && wParam != FALSE;
            monitorTick();
            refreshStatus();
            return 0;
        case WM_DESTROY:
            microphoneMonitor_.stop();
            removeTrayIcon();
            KillTimer(window_, kMonitorTimer);
            stopFadeTimer();
            KillTimer(window_, kToastTimer);
            PostQuitMessage(0);
            return 0;
        default:
            return DefWindowProcW(window_, message, wParam, lParam);
        }
    }

    void onCreate() {
        dpi_ = GetDpiForWindow(window_);
        rebuildUiObjects();

        monitoringToggle_ = createToggle(kMonitoringToggle);
        startupToggle_ = createToggle(kStartupToggle);
        darkToggle_ = createToggle(kDarkToggle);
        fadeToggle_ = createToggle(kFadeToggle);
        fadeDurationButton_ = createDurationButton();

        setToggle(monitoringToggle_, settings_.monitoring);
        setToggle(startupToggle_, startupEnabled());
        setToggle(darkToggle_, settings_.dark);
        setToggle(fadeToggle_, settings_.fadeEnabled);
        updateDurationButton();
        applyTheme();
        layout();
        addTrayIcon();
        monitorAvailable_ = microphoneMonitor_.start(window_, settings_.monitoring);
        SetTimer(window_, kMonitorTimer, 100, nullptr);
        monitorTick();
    }

    HWND createToggle(int id) const {
        HWND control = CreateWindowExW(
            0,
            L"BUTTON",
            L"Off",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW,
            0, 0, 0, 0,
            window_,
            reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
            instance_,
            nullptr);
        SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(bodyFont_), TRUE);
        return control;
    }

    HWND createDurationButton() const {
        HWND control = CreateWindowExW(
            0,
            L"BUTTON",
            L"500 ms",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW,
            0, 0, 0, 0,
            window_,
            reinterpret_cast<HMENU>(static_cast<INT_PTR>(kFadeDurationButton)),
            instance_,
            nullptr);
        SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(bodyFont_), TRUE);
        return control;
    }

    void onCommand(int id, int notification) {
        if (id == kMonitoringToggle && notification == BN_CLICKED) {
            settings_.monitoring = !settings_.monitoring;
            setToggle(monitoringToggle_, settings_.monitoring);
            settings_.save();
            microphoneActive_ = false;
            if (!monitorAvailable_) monitorAvailable_ = microphoneMonitor_.start(window_, settings_.monitoring);
            microphoneMonitor_.setEnabled(settings_.monitoring);
            monitorTick();
            refreshStatus();
            showApplied();
        } else if (id == kStartupToggle && notification == BN_CLICKED) {
            const bool wanted = !startupEnabled();
            if (!setStartup(wanted)) {
                MessageBoxW(window_, L"Windows startup could not be changed.", kAppName, MB_OK | MB_ICONERROR);
            } else {
                showApplied();
            }
            setToggle(startupToggle_, startupEnabled());
        } else if (id == kDarkToggle && notification == BN_CLICKED) {
            settings_.dark = !settings_.dark;
            setToggle(darkToggle_, settings_.dark);
            settings_.save();
            applyTheme();
            showApplied();
        } else if (id == kFadeToggle && notification == BN_CLICKED) {
            settings_.fadeEnabled = !settings_.fadeEnabled;
            setToggle(fadeToggle_, settings_.fadeEnabled);
            settings_.save();
            audio_.configureFade(settings_.fadeEnabled, quiet_);
            if (!audio_.animating()) stopFadeTimer();
            updateDurationButton();
            showApplied();
        } else if (id == kFadeDurationButton && notification == BN_CLICKED) {
            showDurationMenu();
        } else if (id >= kFadeMenuBase && id < kFadeMenuBase + static_cast<int>(kFadeOptions.size())) {
            settings_.fadeMilliseconds = kFadeOptions[static_cast<std::size_t>(id - kFadeMenuBase)];
            settings_.save();
            updateDurationButton();
            showApplied();
        } else if (id == kTrayShow) {
            showWindow();
        } else if (id == kTrayMonitoring) {
            SendMessageW(window_, WM_COMMAND, MAKEWPARAM(kMonitoringToggle, BN_CLICKED), reinterpret_cast<LPARAM>(monitoringToggle_));
        } else if (id == kTrayStartup) {
            SendMessageW(window_, WM_COMMAND, MAKEWPARAM(kStartupToggle, BN_CLICKED), reinterpret_cast<LPARAM>(startupToggle_));
        } else if (id == kTrayExit) {
            requestExit();
        }
    }

    void monitorTick() {
        if (!trayAdded_ && ++trayRetryTicks_ >= 50) {
            trayRetryTicks_ = 0;
            addTrayIcon();
        }

        const bool active = settings_.monitoring && microphoneActive_;
        const bool quiet = gate_.update(active, settings_.monitoring, GetTickCount64(), kCaptureReleaseDebounceMilliseconds);

        if (quiet != quiet_) {
            quiet_ = quiet;
            audio_.setQuiet(quiet_, settings_.fadeEnabled, settings_.fadeMilliseconds);
            if (audio_.animating()) startFadeTimer();
        }

        if (quiet_ && ++quietMaintenanceTicks_ >= 5) {
            quietMaintenanceTicks_ = 0;
            audio_.maintainQuiet();
        }

        if (gate_.waiting() != waiting_) {
            waiting_ = gate_.waiting();
            refreshStatus();
        }
    }

    void fadeTick() {
        if (!audio_.tick(GetTickCount64())) {
            stopFadeTimer();
            refreshStatus();
        }
    }

    void startFadeTimer() {
        if (!fadeTimerResolutionActive_ && timeBeginPeriod(1) == TIMERR_NOERROR) {
            fadeTimerResolutionActive_ = true;
        }
        SetTimer(window_, kFadeTimer, 10, nullptr);
    }

    void stopFadeTimer() {
        KillTimer(window_, kFadeTimer);
        if (!fadeTimerResolutionActive_) return;
        timeEndPeriod(1);
        fadeTimerResolutionActive_ = false;
    }

    void refreshStatus() {
        InvalidateRect(window_, nullptr, FALSE);
        updateTrayTooltip();
    }

    void applyTheme() {
        palette_ = paletteFor(settings_.dark);
        rebuildBrushes();
        const BOOL enabled = settings_.dark ? TRUE : FALSE;
        DwmSetWindowAttribute(window_, 20, &enabled, sizeof(enabled));
        DwmSetWindowAttribute(window_, 19, &enabled, sizeof(enabled));
        InvalidateRect(window_, nullptr, TRUE);
        for (HWND control : {monitoringToggle_, startupToggle_, darkToggle_, fadeToggle_, fadeDurationButton_}) {
            RedrawWindow(control, nullptr, nullptr, RDW_INVALIDATE | RDW_FRAME);
        }
    }

    void layout() const {
        MoveWindow(monitoringToggle_, scale(392), scale(132), scale(84), scale(32), TRUE);
        MoveWindow(startupToggle_, scale(392), scale(256), scale(84), scale(32), TRUE);
        MoveWindow(fadeToggle_, scale(392), scale(342), scale(84), scale(32), TRUE);
        MoveWindow(fadeDurationButton_, scale(345), scale(397), scale(131), scale(38), TRUE);
        MoveWindow(darkToggle_, scale(392), scale(477), scale(84), scale(32), TRUE);
    }

    void paint() {
        PAINTSTRUCT paintInfo{};
        HDC target = BeginPaint(window_, &paintInfo);
        RECT client{};
        GetClientRect(window_, &client);

        HDC buffer = CreateCompatibleDC(target);
        HBITMAP bitmap = CreateCompatibleBitmap(target, client.right, client.bottom);
        const HGDIOBJ oldBitmap = SelectObject(buffer, bitmap);
        FillRect(buffer, &client, backgroundBrush_);

        DrawIconEx(buffer, scale(28), scale(26), appIcon_, scale(36), scale(36), 0, nullptr, DI_NORMAL);
        drawText(buffer, L"TalkFade", 76, 24, 470, 55, headingFont_, palette_.text, DT_SINGLELINE | DT_VCENTER);
        drawText(buffer, L"Quiet media while the microphone is active", 76, 58, 485, 83, bodyFont_, palette_.secondary, DT_SINGLELINE | DT_VCENTER);

        RECT card{scale(28), scale(104), scale(492), scale(200)};
        drawRoundedRectangle(buffer, card, 18, palette_.surface, palette_.border);

        COLORREF statusColor = palette_.good;
        std::wstring statusTitle = L"Ready";
        std::wstring statusDetail = L"Monitoring active in the system tray";
        if (!settings_.monitoring) {
            statusColor = palette_.secondary;
            statusTitle = L"Monitoring off";
            statusDetail = L"Media control is inactive";
        } else if (!monitorAvailable_) {
            statusColor = palette_.danger;
            statusTitle = L"Monitoring unavailable";
            statusDetail = L"Restart TalkFade to reconnect";
        } else if (microphoneActive_) {
            statusColor = palette_.danger;
            statusTitle = L"Microphone in use";
            statusDetail = audio_.pausedSessionCount() > 0 ? L"Media paused and output quiet" : L"Output quiet";
        } else if (waiting_) {
            statusColor = palette_.waiting;
            statusTitle = L"Finishing capture";
            statusDetail = L"Keeping the transition stable";
        }

        HBRUSH dotBrush = CreateSolidBrush(statusColor);
        HGDIOBJ oldBrush = SelectObject(buffer, dotBrush);
        HGDIOBJ oldPen = SelectObject(buffer, GetStockObject(NULL_PEN));
        Ellipse(buffer, scale(48), scale(136), scale(60), scale(148));
        SelectObject(buffer, oldPen);
        SelectObject(buffer, oldBrush);
        DeleteObject(dotBrush);

        drawText(buffer, statusTitle, 74, 119, 374, 151, titleFont_, palette_.text, DT_SINGLELINE | DT_VCENTER);
        drawText(buffer, statusDetail, 74, 151, 374, 179, bodyFont_, palette_.secondary, DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);

        drawSection(buffer, L"BEHAVIOR", 224);
        drawText(buffer, L"Start with Windows", 28, 248, 330, 276, titleFont_, palette_.text, DT_SINGLELINE | DT_VCENTER);
        drawText(buffer, L"Open quietly after sign in", 28, 276, 360, 300, smallFont_, palette_.secondary, DT_SINGLELINE | DT_VCENTER);

        drawSection(buffer, L"TIMING", 313);
        drawText(buffer, L"Fade transitions", 28, 334, 300, 366, titleFont_, palette_.text, DT_SINGLELINE | DT_VCENTER);
        drawText(buffer, L"Smooth volume before pause and play", 28, 362, 360, 386, smallFont_, palette_.secondary, DT_SINGLELINE | DT_VCENTER);
        drawText(buffer, L"Fade duration", 28, 391, 300, 423, titleFont_, palette_.text, DT_SINGLELINE | DT_VCENTER);
        drawText(buffer, L"Same timing in both directions", 28, 419, 330, 443, smallFont_, palette_.secondary, DT_SINGLELINE | DT_VCENTER);

        drawSection(buffer, L"APPEARANCE", 452);
        drawText(buffer, L"Dark appearance", 28, 474, 330, 506, titleFont_, palette_.text, DT_SINGLELINE | DT_VCENTER);

        if (appliedVisible_) {
            drawText(buffer, L"\x2713  Changes applied", 28, 511, 492, 532, smallFont_, palette_.good, DT_SINGLELINE | DT_CENTER | DT_VCENTER);
        }
        drawText(buffer, L"Designed By DevReCon", 28, 536, 492, 564, smallFont_, palette_.secondary, DT_SINGLELINE | DT_CENTER | DT_VCENTER);

        BitBlt(target, 0, 0, client.right, client.bottom, buffer, 0, 0, SRCCOPY);
        SelectObject(buffer, oldBitmap);
        DeleteObject(bitmap);
        DeleteDC(buffer);
        EndPaint(window_, &paintInfo);
    }

    void drawSection(HDC dc, const wchar_t* text, int top) const {
        drawText(dc, text, 28, top, 492, top + 24, sectionFont_, palette_.secondary, DT_SINGLELINE | DT_VCENTER);
    }

    void drawText(HDC dc, std::wstring_view text, int left, int top, int right, int bottom, HFONT font, COLORREF color, UINT format) const {
        RECT area{scale(left), scale(top), scale(right), scale(bottom)};
        const HGDIOBJ oldFont = SelectObject(dc, font);
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, color);
        DrawTextW(dc, text.data(), static_cast<int>(text.size()), &area, format);
        SelectObject(dc, oldFont);
    }

    void drawRoundedRectangle(HDC dc, const RECT& area, int radius, COLORREF fill, COLORREF outline) const {
        HBRUSH brush = CreateSolidBrush(fill);
        HPEN pen = CreatePen(PS_SOLID, 1, outline);
        const HGDIOBJ oldBrush = SelectObject(dc, brush);
        const HGDIOBJ oldPen = SelectObject(dc, pen);
        RoundRect(dc, area.left, area.top, area.right, area.bottom, scale(radius), scale(radius));
        SelectObject(dc, oldPen);
        SelectObject(dc, oldBrush);
        DeleteObject(pen);
        DeleteObject(brush);
    }

    LRESULT drawItem(DRAWITEMSTRUCT* item) {
        if (!item) return FALSE;
        if (item->CtlID == kMonitoringToggle || item->CtlID == kStartupToggle ||
            item->CtlID == kDarkToggle || item->CtlID == kFadeToggle) {
            drawToggleItem(item);
            return TRUE;
        }
        if (item->CtlID == kFadeDurationButton) {
            drawDurationItem(item);
            return TRUE;
        }
        return FALSE;
    }

    void drawToggleItem(DRAWITEMSTRUCT* item) const {
        const COLORREF parentColor = item->CtlID == kMonitoringToggle ? palette_.surface : palette_.background;
        HBRUSH parentBrush = CreateSolidBrush(parentColor);
        FillRect(item->hDC, &item->rcItem, parentBrush);
        DeleteObject(parentBrush);

        const bool checked = GetWindowLongPtrW(item->hwndItem, GWLP_USERDATA) != 0;
        RECT shape = item->rcItem;
        InflateRect(&shape, -scale(1), -scale(1));
        const COLORREF fill = checked ? palette_.good : palette_.toggleOff;
        const COLORREF outline = (item->itemState & ODS_FOCUS) ? palette_.accent : fill;
        HBRUSH brush = CreateSolidBrush(fill);
        HPEN pen = CreatePen(PS_SOLID, (item->itemState & ODS_FOCUS) ? scale(2) : scale(1), outline);
        const HGDIOBJ oldBrush = SelectObject(item->hDC, brush);
        const HGDIOBJ oldPen = SelectObject(item->hDC, pen);
        RoundRect(item->hDC, shape.left, shape.top, shape.right, shape.bottom, scale(16), scale(16));
        SelectObject(item->hDC, oldPen);
        SelectObject(item->hDC, oldBrush);
        DeleteObject(pen);
        DeleteObject(brush);

        wchar_t text[16]{};
        GetWindowTextW(item->hwndItem, text, static_cast<int>(std::size(text)));
        const HGDIOBJ oldFont = SelectObject(item->hDC, bodyFont_);
        SetBkMode(item->hDC, TRANSPARENT);
        SetTextColor(item->hDC, checked || settings_.dark ? RGB(255, 255, 255) : palette_.text);
        DrawTextW(item->hDC, text, -1, &shape, DT_SINGLELINE | DT_CENTER | DT_VCENTER);
        SelectObject(item->hDC, oldFont);
    }

    void drawDurationItem(DRAWITEMSTRUCT* item) const {
        HBRUSH parentBrush = CreateSolidBrush(palette_.background);
        FillRect(item->hDC, &item->rcItem, parentBrush);
        DeleteObject(parentBrush);

        RECT shape = item->rcItem;
        InflateRect(&shape, -scale(1), -scale(1));
        const bool disabled = (item->itemState & ODS_DISABLED) != 0;
        const COLORREF outline = (item->itemState & ODS_FOCUS) ? palette_.accent : palette_.border;
        HBRUSH brush = CreateSolidBrush(disabled ? palette_.background : palette_.surface);
        HPEN pen = CreatePen(PS_SOLID, (item->itemState & ODS_FOCUS) ? scale(2) : scale(1), outline);
        const HGDIOBJ oldBrush = SelectObject(item->hDC, brush);
        const HGDIOBJ oldPen = SelectObject(item->hDC, pen);
        RoundRect(item->hDC, shape.left, shape.top, shape.right, shape.bottom, scale(10), scale(10));
        SelectObject(item->hDC, oldPen);
        SelectObject(item->hDC, oldBrush);
        DeleteObject(pen);
        DeleteObject(brush);

        wchar_t text[32]{};
        GetWindowTextW(item->hwndItem, text, static_cast<int>(std::size(text)));
        RECT textArea = shape;
        textArea.left += scale(14);
        textArea.right -= scale(34);
        const HGDIOBJ oldFont = SelectObject(item->hDC, bodyFont_);
        SetBkMode(item->hDC, TRANSPARENT);
        SetTextColor(item->hDC, disabled ? palette_.secondary : palette_.text);
        DrawTextW(item->hDC, text, -1, &textArea, DT_SINGLELINE | DT_LEFT | DT_VCENTER | DT_END_ELLIPSIS);
        SelectObject(item->hDC, oldFont);

        const int centerX = shape.right - scale(18);
        const int centerY = (shape.top + shape.bottom) / 2;
        HPEN chevronPen = CreatePen(PS_SOLID, scale(1), disabled ? palette_.secondary : palette_.text);
        const HGDIOBJ previousPen = SelectObject(item->hDC, chevronPen);
        MoveToEx(item->hDC, centerX - scale(4), centerY - scale(2), nullptr);
        LineTo(item->hDC, centerX, centerY + scale(2));
        LineTo(item->hDC, centerX + scale(4), centerY - scale(2));
        SelectObject(item->hDC, previousPen);
        DeleteObject(chevronPen);
    }

    void setToggle(HWND control, bool checked) const {
        SetWindowLongPtrW(control, GWLP_USERDATA, checked ? 1 : 0);
        SetWindowTextW(control, checked ? L"On" : L"Off");
        InvalidateRect(control, nullptr, TRUE);
    }

    void updateDurationButton() const {
        const std::wstring label = std::to_wstring(settings_.fadeMilliseconds) + L" ms";
        SetWindowTextW(fadeDurationButton_, label.c_str());
        EnableWindow(fadeDurationButton_, settings_.fadeEnabled);
        InvalidateRect(fadeDurationButton_, nullptr, TRUE);
    }

    void showDurationMenu() {
        if (!settings_.fadeEnabled) return;
        HMENU menu = CreatePopupMenu();
        for (std::size_t index = 0; index < kFadeOptions.size(); ++index) {
            const int value = kFadeOptions[index];
            const std::wstring label = std::to_wstring(value) + L" ms";
            AppendMenuW(menu,
                MF_STRING | (value == settings_.fadeMilliseconds ? MF_CHECKED : 0),
                kFadeMenuBase + static_cast<UINT>(index),
                label.c_str());
        }

        RECT button{};
        GetWindowRect(fadeDurationButton_, &button);
        SetForegroundWindow(window_);
        const int selected = TrackPopupMenu(
            menu,
            TPM_RETURNCMD | TPM_LEFTALIGN | TPM_TOPALIGN | TPM_RIGHTBUTTON,
            button.left,
            button.bottom + scale(4),
            0,
            window_,
            nullptr);
        DestroyMenu(menu);
        if (selected) onCommand(selected, 0);
        PostMessageW(window_, WM_NULL, 0, 0);
    }

    void showApplied() {
        appliedVisible_ = true;
        KillTimer(window_, kToastTimer);
        SetTimer(window_, kToastTimer, 1800, nullptr);
        InvalidateRect(window_, nullptr, FALSE);
    }

    void hideApplied() {
        KillTimer(window_, kToastTimer);
        if (!appliedVisible_) return;
        appliedVisible_ = false;
        InvalidateRect(window_, nullptr, FALSE);
    }

    void rebuildUiObjects() {
        deleteFonts();
        headingFont_ = createFont(25, FW_SEMIBOLD, L"Segoe UI Variable Display");
        titleFont_ = createFont(11, FW_SEMIBOLD, L"Segoe UI Variable Text");
        bodyFont_ = createFont(10, FW_NORMAL, L"Segoe UI Variable Text");
        smallFont_ = createFont(9, FW_NORMAL, L"Segoe UI Variable Text");
        sectionFont_ = createFont(8, FW_SEMIBOLD, L"Segoe UI Variable Text");
        rebuildBrushes();
        appIcon_ = static_cast<HICON>(LoadImageW(instance_, MAKEINTRESOURCEW(kIconId), IMAGE_ICON, scale(36), scale(36), LR_DEFAULTCOLOR));

        if (trayAdded_) {
            trayData_.hIcon = appIcon_;
            trayData_.uFlags = NIF_ICON;
            Shell_NotifyIconW(NIM_MODIFY, &trayData_);
        }

        for (HWND control : {monitoringToggle_, startupToggle_, darkToggle_, fadeToggle_, fadeDurationButton_}) {
            if (control) SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(bodyFont_), TRUE);
        }
    }

    HFONT createFont(int points, int weight, const wchar_t* face) const {
        HFONT font = CreateFontW(
            -MulDiv(points, static_cast<int>(dpi_), 72),
            0, 0, 0, weight, FALSE, FALSE, FALSE,
            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
            CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, face);
        if (!font) {
            font = CreateFontW(
                -MulDiv(points, static_cast<int>(dpi_), 72),
                0, 0, 0, weight, FALSE, FALSE, FALSE,
                DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
        }
        return font;
    }

    void rebuildBrushes() {
        if (backgroundBrush_) DeleteObject(backgroundBrush_);
        if (surfaceBrush_) DeleteObject(surfaceBrush_);
        backgroundBrush_ = CreateSolidBrush(palette_.background);
        surfaceBrush_ = CreateSolidBrush(palette_.surface);
    }

    void deleteFonts() {
        for (HFONT* font : {&headingFont_, &titleFont_, &bodyFont_, &smallFont_, &sectionFont_}) {
            if (*font) {
                DeleteObject(*font);
                *font = nullptr;
            }
        }
        if (appIcon_) {
            DestroyIcon(appIcon_);
            appIcon_ = nullptr;
        }
    }

    void deleteUiObjects() {
        deleteFonts();
        if (backgroundBrush_) DeleteObject(backgroundBrush_);
        if (surfaceBrush_) DeleteObject(surfaceBrush_);
        backgroundBrush_ = nullptr;
        surfaceBrush_ = nullptr;
    }

    void addTrayIcon() {
        trayData_ = {};
        trayData_.cbSize = sizeof(trayData_);
        trayData_.hWnd = window_;
        trayData_.uID = 1;
        trayData_.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP | NIF_SHOWTIP;
        trayData_.uCallbackMessage = kTrayMessage;
        trayData_.hIcon = appIcon_;
        wcscpy_s(trayData_.szTip, kAppName);
        trayAdded_ = Shell_NotifyIconW(NIM_ADD, &trayData_) != FALSE;
        if (!trayAdded_) return;
        trayData_.uVersion = NOTIFYICON_VERSION_4;
        Shell_NotifyIconW(NIM_SETVERSION, &trayData_);
        trayRetryTicks_ = 0;
        updateTrayTooltip();
    }

    void removeTrayIcon() {
        if (trayAdded_) {
            Shell_NotifyIconW(NIM_DELETE, &trayData_);
            trayAdded_ = false;
        }
    }

    void updateTrayTooltip() {
        if (!trayAdded_) return;
        std::wstring text = L"TalkFade: Ready";
        if (!settings_.monitoring) text = L"TalkFade: Monitoring off";
        else if (!monitorAvailable_) text = L"TalkFade: Monitoring unavailable";
        else if (microphoneActive_) text = L"TalkFade: Microphone in use";
        else if (waiting_) text = L"TalkFade: Finishing capture";
        wcsncpy_s(trayData_.szTip, text.c_str(), _TRUNCATE);
        trayData_.uFlags = NIF_TIP;
        Shell_NotifyIconW(NIM_MODIFY, &trayData_);
    }

    void showTrayHint() {
        if (!trayAdded_) return;
        trayData_.uFlags = NIF_INFO;
        wcscpy_s(trayData_.szInfoTitle, L"TalkFade is still running");
        wcscpy_s(trayData_.szInfo, L"Monitoring stays active in the system tray. Use Exit from the tray menu to stop TalkFade.");
        trayData_.dwInfoFlags = NIIF_INFO | NIIF_NOSOUND;
        Shell_NotifyIconW(NIM_MODIFY, &trayData_);
    }

    void onTrayMessage(UINT event) {
        if (event == WM_LBUTTONUP || event == WM_LBUTTONDBLCLK) {
            showWindow();
        } else if (event == WM_RBUTTONUP || event == WM_CONTEXTMENU) {
            showTrayMenu();
        }
    }

    void showTrayMenu() {
        HMENU menu = CreatePopupMenu();
        AppendMenuW(menu, MF_STRING, kTrayShow, L"Open TalkFade");
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(menu, MF_STRING | (settings_.monitoring ? MF_CHECKED : 0), kTrayMonitoring, L"Monitoring");
        AppendMenuW(menu, MF_STRING | (startupEnabled() ? MF_CHECKED : 0), kTrayStartup, L"Start with Windows");
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(menu, MF_STRING, kTrayExit, L"Exit");

        POINT cursor{};
        GetCursorPos(&cursor);
        SetForegroundWindow(window_);
        const int selected = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_NONOTIFY, cursor.x, cursor.y, 0, window_, nullptr);
        DestroyMenu(menu);
        if (selected) onCommand(selected, 0);
    }

    void showWindow() {
        setToggle(monitoringToggle_, settings_.monitoring);
        setToggle(startupToggle_, startupEnabled());
        setToggle(darkToggle_, settings_.dark);
        setToggle(fadeToggle_, settings_.fadeEnabled);
        updateDurationButton();
        ShowWindow(window_, SW_RESTORE);
        SetForegroundWindow(window_);
    }

    void requestExit() {
        if (exitRequested_) return;
        exitRequested_ = true;
        audio_.restoreAndResume();
        DestroyWindow(window_);
    }

    int scale(int value) const {
        return MulDiv(value, static_cast<int>(dpi_), 96);
    }

    SIZE windowSizeForDpi(UINT dpi) const {
        RECT bounds{
            0,
            0,
            MulDiv(kClientWidth, static_cast<int>(dpi), 96),
            MulDiv(kClientHeight, static_cast<int>(dpi), 96)
        };
        AdjustWindowRectExForDpi(&bounds, kWindowStyle, FALSE, 0, dpi);
        return {bounds.right - bounds.left, bounds.bottom - bounds.top};
    }

    void resizeForDpi(const RECT& suggested) {
        const SIZE size = windowSizeForDpi(dpi_);
        RECT target{suggested.left, suggested.top, suggested.left + size.cx, suggested.top + size.cy};
        const HMONITOR monitor = MonitorFromRect(&target, MONITOR_DEFAULTTONEAREST);
        MONITORINFO info{};
        info.cbSize = sizeof(info);
        if (GetMonitorInfoW(monitor, &info)) {
            target.left = std::clamp(target.left, info.rcWork.left, std::max(info.rcWork.left, info.rcWork.right - size.cx));
            target.top = std::clamp(target.top, info.rcWork.top, std::max(info.rcWork.top, info.rcWork.bottom - size.cy));
        }
        SetWindowPos(
            window_,
            nullptr,
            target.left,
            target.top,
            size.cx,
            size.cy,
            SWP_NOZORDER | SWP_NOACTIVATE);
    }

    HINSTANCE instance_ = nullptr;
    HWND window_ = nullptr;
    HWND monitoringToggle_ = nullptr;
    HWND startupToggle_ = nullptr;
    HWND darkToggle_ = nullptr;
    HWND fadeToggle_ = nullptr;
    HWND fadeDurationButton_ = nullptr;
    UINT dpi_ = 96;
    UINT taskbarCreatedMessage_ = 0;

    Settings settings_;
    Palette palette_{};
    AudioEngine audio_;
    MicrophoneMonitor microphoneMonitor_;
    QuietGate gate_;

    bool microphoneActive_ = false;
    bool quiet_ = false;
    bool waiting_ = false;
    bool exitRequested_ = false;
    bool trayAdded_ = false;
    bool monitorAvailable_ = true;
    bool appliedVisible_ = false;
    bool fadeTimerResolutionActive_ = false;
    int quietMaintenanceTicks_ = 0;
    int trayRetryTicks_ = 0;

    HFONT headingFont_ = nullptr;
    HFONT titleFont_ = nullptr;
    HFONT bodyFont_ = nullptr;
    HFONT smallFont_ = nullptr;
    HFONT sectionFont_ = nullptr;
    HBRUSH backgroundBrush_ = nullptr;
    HBRUSH surfaceBrush_ = nullptr;
    HICON appIcon_ = nullptr;
    NOTIFYICONDATAW trayData_{};

};

} // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

    HANDLE mutex = CreateMutexW(nullptr, FALSE, kMutexName);
    const bool alreadyRunning = GetLastError() == ERROR_ALREADY_EXISTS;
    if (alreadyRunning) {
        HWND window = FindWindowW(kWindowClass, nullptr);
        if (window) PostMessageW(window, hasArgument(L"/quit") ? kExitMessage : kShowMessage, 0, 0);
        if (mutex) CloseHandle(mutex);
        return 0;
    }
    if (hasArgument(L"/quit")) {
        if (mutex) CloseHandle(mutex);
        return 0;
    }

    INITCOMMONCONTROLSEX controls{sizeof(controls), ICC_STANDARD_CLASSES};
    InitCommonControlsEx(&controls);

    int result = 1;
    bool apartmentInitialized = false;
    try {
        winrt::init_apartment(winrt::apartment_type::multi_threaded);
        apartmentInitialized = true;
        {
            Application application(instance);
            result = application.run(hasArgument(L"/background"));
        }
    } catch (const winrt::hresult_error& error) {
        MessageBoxW(nullptr, error.message().c_str(), kAppName, MB_OK | MB_ICONERROR);
    } catch (...) {
        MessageBoxW(nullptr, L"TalkFade could not start.", kAppName, MB_OK | MB_ICONERROR);
    }
    if (apartmentInitialized) winrt::uninit_apartment();

    if (mutex) CloseHandle(mutex);
    return result;
}
