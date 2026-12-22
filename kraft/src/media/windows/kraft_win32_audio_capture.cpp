#include <media/kraft_audio_capture.h>

#include <audioclient.h>
#include <audioclientactivationparams.h>
#include <mmdeviceapi.h>

#pragma comment(lib, "mmdevapi.lib")

namespace kraft {

struct SystemAudioCapture {
    IAudioClient* client;
    IAudioCaptureClient* capture_client;
    HANDLE arrived;
    b32 com_started;
};

struct AudioActivation : public IActivateAudioInterfaceCompletionHandler, public IAgileObject {
    HANDLE done;
    HRESULT result;
    IAudioClient* client;

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void** out) override {
        if (id == __uuidof(IUnknown) || id == __uuidof(IActivateAudioInterfaceCompletionHandler)) {
            *out = (IActivateAudioInterfaceCompletionHandler*)this;
            return S_OK;
        }

        if (id == __uuidof(IAgileObject)) {
            *out = (IAgileObject*)this;
            return S_OK;
        }

        *out = nullptr;
        return E_NOINTERFACE;
    }

    ULONG STDMETHODCALLTYPE AddRef() override {
        return 1;
    }

    ULONG STDMETHODCALLTYPE Release() override {
        return 1;
    }

    HRESULT STDMETHODCALLTYPE ActivateCompleted(IActivateAudioInterfaceAsyncOperation* operation) override {
        IUnknown* unknown = nullptr;
        HRESULT activated = S_OK;
        result = operation->GetActivateResult(&activated, &unknown);
        if (SUCCEEDED(result)) {
            result = activated;
        }

        if (SUCCEEDED(result) && unknown) {
            result = unknown->QueryInterface(__uuidof(IAudioClient), (void**)&client);
        }

        if (unknown) {
            unknown->Release();
        }

        SetEvent(done);
        return S_OK;
    }
};

b32 SystemAudioCaptureAvailable() {
    typedef LONG(WINAPI * RtlGetVersionFunction)(OSVERSIONINFOW*);
    HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    RtlGetVersionFunction get_version = ntdll ? (RtlGetVersionFunction)GetProcAddress(ntdll, "RtlGetVersion") : nullptr;
    OSVERSIONINFOW version = {};
    version.dwOSVersionInfoSize = sizeof(version);

    return get_version && get_version(&version) == 0 && version.dwBuildNumber >= 20348;
}

SystemAudioCapture* SystemAudioCaptureOpen(ArenaAllocator* arena) {
    SystemAudioCapture* capture = ArenaPush(arena, SystemAudioCapture);
    HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    capture->com_started = SUCCEEDED(com);

    AUDIOCLIENT_ACTIVATION_PARAMS parameters = {};
    parameters.ActivationType = AUDIOCLIENT_ACTIVATION_TYPE_PROCESS_LOOPBACK;
    parameters.ProcessLoopbackParams.TargetProcessId = GetCurrentProcessId();
    // Every process but this one and those it started
    parameters.ProcessLoopbackParams.ProcessLoopbackMode = PROCESS_LOOPBACK_MODE_EXCLUDE_TARGET_PROCESS_TREE;

    PROPVARIANT activation = {};
    activation.vt = VT_BLOB;
    activation.blob.cbSize = sizeof(parameters);
    activation.blob.pBlobData = (BYTE*)&parameters;

    AudioActivation handler;
    handler.done = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    handler.result = E_FAIL;
    handler.client = nullptr;
    IActivateAudioInterfaceAsyncOperation* operation = nullptr;
    HRESULT result = ActivateAudioInterfaceAsync(VIRTUAL_AUDIO_DEVICE_PROCESS_LOOPBACK, __uuidof(IAudioClient), &activation, &handler, &operation);
    if (SUCCEEDED(result)) {
        result = WaitForSingleObject(handler.done, 5000) == WAIT_OBJECT_0 ? handler.result : HRESULT_FROM_WIN32(WAIT_TIMEOUT);
    }

    if (operation) {
        operation->Release();
    }

    CloseHandle(handler.done);
    capture->client = SUCCEEDED(result) ? handler.client : nullptr;
    if (!capture->client) {
        KERROR("[sound] this Windows cannot capture what it plays without this program: 0x%08X", (unsigned)result);
        SystemAudioCaptureClose(capture);
        return nullptr;
    }

    // A loopback of processes has no format of its own to ask for: it is told one, and converts to it.
    WAVEFORMATEX format = {};
    format.wFormatTag = WAVE_FORMAT_PCM;
    format.nChannels = KRAFT_AUDIO_CAPTURE_CHANNELS;
    format.nSamplesPerSec = KRAFT_AUDIO_CAPTURE_RATE;
    format.wBitsPerSample = 16;
    format.nBlockAlign = (WORD)(format.nChannels * format.wBitsPerSample / 8);
    format.nAvgBytesPerSec = format.nSamplesPerSec * format.nBlockAlign;
    capture->arrived = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    result =
        capture->client->Initialize(AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_LOOPBACK | AUDCLNT_STREAMFLAGS_EVENTCALLBACK | AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM, 200 * 10000, 0, &format, nullptr);
    if (SUCCEEDED(result)) {
        result = capture->client->SetEventHandle(capture->arrived);
    }

    if (SUCCEEDED(result)) {
        result = capture->client->GetService(__uuidof(IAudioCaptureClient), (void**)&capture->capture_client);
    }

    if (SUCCEEDED(result)) {
        result = capture->client->Start();
    }

    if (FAILED(result)) {
        KERROR("[sound] the capture of what this computer plays could not start: 0x%08X", (unsigned)result);
        SystemAudioCaptureClose(capture);
        return nullptr;
    }

    KINFO("[sound] Capturing audio at %u Hz in %u channels", KRAFT_AUDIO_CAPTURE_RATE, KRAFT_AUDIO_CAPTURE_CHANNELS);
    return capture;
}

u32 SystemAudioCaptureTake(SystemAudioCapture* capture, u32 timeout_milliseconds, f32* out_samples, u32 capacity_frames) {
    WaitForSingleObject(capture->arrived, timeout_milliseconds);
    u32 written = 0;
    UINT32 next = 0;
    while (SUCCEEDED(capture->capture_client->GetNextPacketSize(&next)) && next > 0 && written + next <= capacity_frames) {
        BYTE* data = nullptr;
        UINT32 frames = 0;
        DWORD flags = 0;
        if (FAILED(capture->capture_client->GetBuffer(&data, &frames, &flags, nullptr, nullptr))) {
            break;
        }

        f32* out = out_samples + (u64)written * KRAFT_AUDIO_CAPTURE_CHANNELS;
        if ((flags & AUDCLNT_BUFFERFLAGS_SILENT) || !data) {
            MemZero(out, (u64)frames * KRAFT_AUDIO_CAPTURE_CHANNELS * sizeof(f32));
        } else {
            const i16* samples = (const i16*)data;
            for (u64 index = 0; index < (u64)frames * KRAFT_AUDIO_CAPTURE_CHANNELS; index++) {
                out[index] = (f32)samples[index] / 32768.0f;
            }
        }

        capture->capture_client->ReleaseBuffer(frames);
        written += frames;
    }

    return written;
}

void SystemAudioCaptureClose(SystemAudioCapture* capture) {
    if (!capture) {
        return;
    }

    if (capture->client) {
        capture->client->Stop();
    }

    KRAFT_MEDIA_RELEASE(capture->capture_client);
    KRAFT_MEDIA_RELEASE(capture->client);
    if (capture->arrived) {
        CloseHandle(capture->arrived);
        capture->arrived = nullptr;
    }

    if (capture->com_started) {
        CoUninitialize();
        capture->com_started = false;
    }
}

} // namespace kraft
