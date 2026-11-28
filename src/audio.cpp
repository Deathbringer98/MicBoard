#include "audio.h"

#include <mmdeviceapi.h>
#include <audioclient.h>
#include <mmreg.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <avrt.h>
#include <propidl.h>
#include <algorithm>
#include <cmath>
#include <cstring>

namespace {

template <class T>
struct Com {
    T* p = nullptr;
    Com() {}
    Com(const Com&) = delete;
    Com& operator=(const Com&) = delete;
    ~Com() { Reset(); }
    void Reset() { if (p) { p->Release(); p = nullptr; } }
    T* operator->() const { return p; }
    T** operator&() { return &p; }
    operator T*() const { return p; }
};

const PROPERTYKEY kFriendlyName = {
    {0xa45c254e, 0xdf1c, 0x4efd, {0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0}}, 14};
const GUID kFloatSub = {
    0x00000003, 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71}};

void FillFormat(WAVEFORMATEXTENSIBLE& w) {
    ZeroMemory(&w, sizeof(w));
    w.Format.wFormatTag = WAVE_FORMAT_EXTENSIBLE;
    w.Format.nChannels = 2;
    w.Format.nSamplesPerSec = kRate;
    w.Format.wBitsPerSample = 32;
    w.Format.nBlockAlign = 8;
    w.Format.nAvgBytesPerSec = kRate * 8;
    w.Format.cbSize = 22;
    w.Samples.wValidBitsPerSample = 32;
    w.dwChannelMask = 3;  // front left + front right
    w.SubFormat = kFloatSub;
}

std::wstring HrText(const wchar_t* what, HRESULT hr) {
    wchar_t b[160];
    swprintf(b, 160, L"%ls (error 0x%08lX)", what, (unsigned long)hr);
    return b;
}

// Opens a device as 48 kHz stereo float; Windows converts to the device format.
HRESULT OpenClient(bool capture, const std::wstring& id, IAudioClient** out) {
    Com<IMMDeviceEnumerator> en;
    HRESULT hr = CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                  __uuidof(IMMDeviceEnumerator), (void**)&en);
    if (FAILED(hr)) return hr;
    Com<IMMDevice> dev;
    if (id.empty())
        hr = en->GetDefaultAudioEndpoint(capture ? eCapture : eRender, eConsole, &dev);
    else
        hr = en->GetDevice(id.c_str(), &dev);
    if (FAILED(hr)) return hr;
    Com<IAudioClient> client;
    hr = dev->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, (void**)&client);
    if (FAILED(hr)) return hr;
    WAVEFORMATEXTENSIBLE w;
    FillFormat(w);
    const DWORD flags = 0x80000000 /*AUTOCONVERTPCM*/ | 0x08000000 /*SRC_DEFAULT_QUALITY*/;
    hr = client->Initialize(AUDCLNT_SHAREMODE_SHARED, flags, 60 * 10000 /*60 ms*/, 0,
                            &w.Format, nullptr);
    if (FAILED(hr)) return hr;
    *out = client.p;
    client.p = nullptr;
    return S_OK;
}

}  // namespace

std::vector<DeviceInfo> ListDevices(bool capture, std::wstring* defaultId) {
    std::vector<DeviceInfo> list;
    Com<IMMDeviceEnumerator> en;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                __uuidof(IMMDeviceEnumerator), (void**)&en)))
        return list;
    EDataFlow flow = capture ? eCapture : eRender;
    Com<IMMDeviceCollection> col;
    if (FAILED(en->EnumAudioEndpoints(flow, DEVICE_STATE_ACTIVE, &col))) return list;
    UINT n = 0;
    col->GetCount(&n);
    for (UINT i = 0; i < n; i++) {
        Com<IMMDevice> d;
        if (FAILED(col->Item(i, &d))) continue;
        DeviceInfo info;
        LPWSTR id = nullptr;
        if (SUCCEEDED(d->GetId(&id)) && id) {
            info.id = id;
            CoTaskMemFree(id);
        }
        Com<IPropertyStore> ps;
        if (SUCCEEDED(d->OpenPropertyStore(STGM_READ, &ps))) {
            PROPVARIANT v;
            PropVariantInit(&v);
            if (SUCCEEDED(ps->GetValue(kFriendlyName, &v)) && v.vt == VT_LPWSTR) info.name = v.pwszVal;
            PropVariantClear(&v);
        }
        if (info.name.empty()) info.name = L"(unnamed device)";
        list.push_back(info);
    }
    if (defaultId) {
        defaultId->clear();
        Com<IMMDevice> d;
        LPWSTR id = nullptr;
        if (SUCCEEDED(en->GetDefaultAudioEndpoint(flow, eConsole, &d)) &&
            SUCCEEDED(d->GetId(&id)) && id) {
            *defaultId = id;
            CoTaskMemFree(id);
        }
    }
    return list;
}

bool GetDeviceFormat(bool capture, const std::wstring& id, int& channels, int& rate) {
    Com<IMMDeviceEnumerator> en;
    Com<IMMDevice> dev;
    Com<IAudioClient> client;
    WAVEFORMATEX* w = nullptr;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                __uuidof(IMMDeviceEnumerator), (void**)&en)) ||
        FAILED(en->GetDevice(id.c_str(), &dev)) ||
        FAILED(dev->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, (void**)&client)) ||
        FAILED(client->GetMixFormat(&w)) || !w)
        return false;
    channels = w->nChannels;
    rate = (int)w->nSamplesPerSec;
    CoTaskMemFree(w);
    return true;
}

std::string ProbeFormats(bool capture, const std::wstring& id) {
    std::string out;
    Com<IMMDeviceEnumerator> en;
    Com<IMMDevice> dev;
    Com<IAudioClient> client;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                __uuidof(IMMDeviceEnumerator), (void**)&en)) ||
        FAILED(en->GetDevice(id.c_str(), &dev)) ||
        FAILED(dev->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, (void**)&client)))
        return "could not open";
    const int rates[] = {44100, 48000, 96000};
    for (int ch = 1; ch <= 2; ch++)
        for (int rate : rates)
            for (int bits : {16, 24, 32}) {
                WAVEFORMATEXTENSIBLE w;
                FillFormat(w);
                w.Format.nChannels = (WORD)ch;
                w.Format.nSamplesPerSec = rate;
                w.Format.wBitsPerSample = (WORD)(bits == 24 ? 24 : bits);
                w.Format.nBlockAlign = (WORD)(ch * w.Format.wBitsPerSample / 8);
                w.Format.nAvgBytesPerSec = rate * w.Format.nBlockAlign;
                w.Samples.wValidBitsPerSample = w.Format.wBitsPerSample;
                w.dwChannelMask = ch == 1 ? 4 : 3;
                static const GUID pcm = {0x00000001, 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71}};
                w.SubFormat = pcm;
                if (client->IsFormatSupported(AUDCLNT_SHAREMODE_EXCLUSIVE, &w.Format, nullptr) == S_OK)
                    out += " " + std::to_string(ch) + "ch/" + std::to_string(rate) + "/" + std::to_string(bits);
            }
    return out.empty() ? " none" : out;
}

bool DecodeFile(const std::wstring& path, std::vector<float>& out, std::wstring& err) {
    static bool mfStarted = SUCCEEDED(MFStartup(MF_VERSION, MFSTARTUP_LITE));
    if (!mfStarted) { err = L"Windows media decoder is not available"; return false; }
    const DWORD kAudio = (DWORD)MF_SOURCE_READER_FIRST_AUDIO_STREAM;

    Com<IMFSourceReader> rd;
    HRESULT hr = MFCreateSourceReaderFromURL(path.c_str(), nullptr, &rd);
    if (FAILED(hr)) { err = HrText(L"Could not open the file", hr); return false; }
    rd->SetStreamSelection((DWORD)MF_SOURCE_READER_ALL_STREAMS, FALSE);
    rd->SetStreamSelection(kAudio, TRUE);

    Com<IMFMediaType> want;
    MFCreateMediaType(&want);
    want->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
    want->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_Float);
    hr = rd->SetCurrentMediaType(kAudio, nullptr, want);
    if (FAILED(hr)) { err = HrText(L"Unsupported audio format", hr); return false; }

    Com<IMFMediaType> cur;
    UINT32 ch = 0, rate = 0;
    if (FAILED(rd->GetCurrentMediaType(kAudio, &cur)) ||
        FAILED(cur->GetUINT32(MF_MT_AUDIO_NUM_CHANNELS, &ch)) ||
        FAILED(cur->GetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, &rate)) || !ch || !rate) {
        err = L"Could not read the audio format";
        return false;
    }

    const size_t kMaxFrames = (size_t)rate * 60 * 10;  // 10 minute limit
    std::vector<float> raw;
    for (;;) {
        DWORD flags = 0;
        Com<IMFSample> s;
        hr = rd->ReadSample(kAudio, 0, nullptr, &flags, nullptr, &s);
        if (FAILED(hr) || (flags & MF_SOURCE_READERF_ENDOFSTREAM)) break;
        if (!s) continue;
        Com<IMFMediaBuffer> b;
        if (FAILED(s->ConvertToContiguousBuffer(&b))) break;
        BYTE* p = nullptr;
        DWORD len = 0;
        if (FAILED(b->Lock(&p, nullptr, &len))) break;
        raw.insert(raw.end(), (float*)p, (float*)p + len / sizeof(float));
        b->Unlock();
        if (raw.size() / ch >= kMaxFrames) break;
    }
    size_t inFrames = raw.size() / ch;
    if (!inFrames) { err = L"The file has no audio"; return false; }

    // To stereo, then to 48 kHz with linear interpolation.
    auto sample = [&](size_t frame, int side) -> float {
        if (frame >= inFrames) frame = inFrames - 1;
        return ch == 1 ? raw[frame] : raw[frame * ch + side];
    };
    size_t outFrames = (size_t)((double)inFrames * kRate / rate);
    out.resize(outFrames * 2);
    double step = (double)rate / kRate;
    for (size_t i = 0; i < outFrames; i++) {
        double x = i * step;
        size_t a = (size_t)x;
        float t = (float)(x - a);
        for (int c = 0; c < 2; c++)
            out[i * 2 + c] = sample(a, c) * (1 - t) + sample(a + 1, c) * t;
    }
    return true;
}

bool MeasureCapture(const std::wstring& deviceId, int ms, double& rms, double& freq) {
    rms = freq = 0;
    HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    bool ok = false;
    {
        Com<IAudioClient> client;
        Com<IAudioCaptureClient> cap;
        if (SUCCEEDED(OpenClient(true, deviceId, &client)) &&
            SUCCEEDED(client->GetService(__uuidof(IAudioCaptureClient), (void**)&cap)) &&
            SUCCEEDED(client->Start())) {
            std::vector<float> rec;
            DWORD end = GetTickCount() + ms;
            while ((int)(end - GetTickCount()) > 0) {
                Sleep(5);
                UINT32 pk = 0;
                while (SUCCEEDED(cap->GetNextPacketSize(&pk)) && pk) {
                    BYTE* d; UINT32 n; DWORD fl;
                    if (FAILED(cap->GetBuffer(&d, &n, &fl, nullptr, nullptr))) break;
                    for (UINT32 i = 0; i < n; i++)
                        rec.push_back((fl & AUDCLNT_BUFFERFLAGS_SILENT) ? 0 : ((float*)d)[i * 2]);
                    cap->ReleaseBuffer(n);
                }
            }
            client->Stop();
            if (const wchar_t* dump = _wgetenv(L"MICBOARD_DUMP")) {
                if (FILE* fp = _wfopen(dump, L"wb")) {
                    fwrite(rec.data(), sizeof(float), rec.size(), fp);
                    fclose(fp);
                }
            }
            double sum = 0;
            long first = -1, last = -1, count = 0;
            for (size_t i = 1; i < rec.size(); i++) {
                sum += rec[i] * rec[i];
                if (rec[i - 1] < 0 && rec[i] >= 0 && std::fabs(rec[i] - rec[i - 1]) > 0.002f) {
                    if (first < 0) first = (long)i;
                    last = (long)i;
                    count++;
                }
            }
            if (!rec.empty()) rms = std::sqrt(sum / rec.size());
            if (count > 1 && last > first) freq = (count - 1) * (double)kRate / (last - first);
            ok = true;
        }
    }
    if (SUCCEEDED(co)) CoUninitialize();
    return ok;
}

bool Engine::Start(const EngineConfig& cfg, std::wstring& err) {
    Stop();
    cfg_ = cfg;
    failed = false;
    startErr_.clear();
    stop_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    ready_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    thread_ = std::thread([this] { Run(); });
    WaitForSingleObject(ready_, INFINITE);
    err = startErr_;
    return err.empty();
}

void Engine::Stop() {
    if (thread_.joinable()) {
        SetEvent(stop_);
        thread_.join();
    }
    if (stop_) { CloseHandle(stop_); stop_ = nullptr; }
    if (ready_) { CloseHandle(ready_); ready_ = nullptr; }
    std::lock_guard<std::mutex> g(lock_);
    voices_.clear();
    peak = 0;
}

void Engine::Play(Pcm pcm) {
    if (!pcm || pcm->empty()) return;
    std::lock_guard<std::mutex> g(lock_);
    if (voices_.size() >= 16) voices_.erase(voices_.begin());
    Voice v;
    v.pcm = pcm;
    // An output that is not open counts as already finished.
    v.pos[0] = haveOut_[0] ? 0 : pcm->size();
    v.pos[1] = haveOut_[1] ? 0 : pcm->size();
    voices_.push_back(v);
}

void Engine::StopSounds() {
    std::lock_guard<std::mutex> g(lock_);
    voices_.clear();
}

bool Engine::Playing() {
    std::lock_guard<std::mutex> g(lock_);
    return !voices_.empty();
}

// Adds every playing clip into dst for one output and advances that output's position.
void Engine::Mix(float* dst, UINT32 frames, int which) {
    float vol = soundVol;
    bool audible = which == 0 || hearMyself;
    std::lock_guard<std::mutex> g(lock_);
    for (auto& v : voices_) {
        size_t left = v.pcm->size() - v.pos[which];
        size_t n = std::min(left, (size_t)frames * 2);
        if (audible) {
            const float* src = v.pcm->data() + v.pos[which];
            for (size_t i = 0; i < n; i++) dst[i] += src[i] * vol;
        }
        v.pos[which] += n;
    }
    voices_.erase(std::remove_if(voices_.begin(), voices_.end(), [](const Voice& v) {
        return v.pos[0] >= v.pcm->size() && v.pos[1] >= v.pcm->size();
    }), voices_.end());
}

void Engine::Run() {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    timeBeginPeriod(1);
    {
        Com<IAudioClient> micClient, outClient[2];
        Com<IAudioCaptureClient> cap;
        Com<IAudioRenderClient> render[2];
        UINT32 bufFrames[2] = {0, 0};
        HRESULT hr;

        if (cfg_.useMic) {
            hr = OpenClient(true, cfg_.micId, &micClient);
            if (SUCCEEDED(hr)) hr = micClient->GetService(__uuidof(IAudioCaptureClient), (void**)&cap);
            if (FAILED(hr)) startErr_ = HrText(L"Could not open the microphone", hr);
        }
        const bool use[2] = {cfg_.useCable, cfg_.useMonitor};
        const std::wstring* ids[2] = {&cfg_.cableId, &cfg_.monitorId};
        const wchar_t* names[2] = {L"Could not open the virtual cable", L"Could not open the speakers"};
        for (int o = 0; o < 2 && startErr_.empty(); o++) {
            if (!use[o]) continue;
            hr = OpenClient(false, *ids[o], &outClient[o]);
            if (SUCCEEDED(hr)) hr = outClient[o]->GetService(__uuidof(IAudioRenderClient), (void**)&render[o]);
            if (SUCCEEDED(hr)) hr = outClient[o]->GetBufferSize(&bufFrames[o]);
            if (FAILED(hr)) startErr_ = HrText(names[o], hr);
        }
        {
            std::lock_guard<std::mutex> g(lock_);
            haveOut_[0] = startErr_.empty() && render[0].p;
            haveOut_[1] = startErr_.empty() && render[1].p;
        }
        if (startErr_.empty()) {
            if (micClient.p) micClient->Start();
            for (int o = 0; o < 2; o++)
                if (outClient[o].p) outClient[o]->Start();
        }
        SetEvent(ready_);

        if (startErr_.empty()) {
            DWORD task = 0;
            HANDLE mm = AvSetMmThreadCharacteristicsW(L"Pro Audio", &task);
            mic_.clear();
            micPrimed_ = false;
            const UINT32 kTarget = kRate * 30 / 1000;   // keep 30 ms queued on each output
            const size_t kPrime = kRate * 20 / 1000 * 2;  // mic samples held back to absorb jitter
            const size_t kMaxMic = kRate * 100 / 1000 * 2;
            float shownPeak = 0;

            while (WaitForSingleObject(stop_, 4) == WAIT_TIMEOUT) {
                // 1. Pull whatever the microphone recorded.
                if (cap.p) {
                    UINT32 pk = 0;
                    for (;;) {
                        hr = cap->GetNextPacketSize(&pk);
                        if (FAILED(hr)) { failed = true; break; }
                        if (!pk) break;
                        BYTE* d; UINT32 n; DWORD fl;
                        if (FAILED(cap->GetBuffer(&d, &n, &fl, nullptr, nullptr))) break;
                        size_t old = mic_.size();
                        mic_.resize(old + (size_t)n * 2);
                        if (fl & AUDCLNT_BUFFERFLAGS_SILENT)
                            std::fill(mic_.begin() + old, mic_.end(), 0.0f);
                        else
                            memcpy(mic_.data() + old, d, (size_t)n * 8);
                        cap->ReleaseBuffer(n);
                    }
                    if (mic_.size() > kMaxMic)  // fell behind: skip ahead
                        mic_.erase(mic_.begin(), mic_.end() - kPrime);
                }
                // 2. Top up each output.
                for (int o = 0; o < 2; o++) {
                    if (!render[o].p) continue;
                    UINT32 pad = 0;
                    hr = outClient[o]->GetCurrentPadding(&pad);
                    if (FAILED(hr)) { failed = true; continue; }
                    if (pad >= kTarget) continue;
                    UINT32 n = std::min(kTarget - pad, bufFrames[o] - pad);
                    BYTE* d = nullptr;
                    if (!n || FAILED(render[o]->GetBuffer(n, &d))) continue;
                    float* f = (float*)d;
                    std::fill(f, f + (size_t)n * 2, 0.0f);
                    if (o == 0 && cap.p) {
                        if (!micPrimed_ && mic_.size() >= kPrime) micPrimed_ = true;
                        if (micPrimed_) {
                            size_t take = std::min(mic_.size(), (size_t)n * 2);
                            float mv = micVol;
                            for (size_t i = 0; i < take; i++) f[i] = mic_[i] * mv;
                            mic_.erase(mic_.begin(), mic_.begin() + take);
                            if (take < (size_t)n * 2) micPrimed_ = false;  // ran dry
                        }
                    }
                    Mix(f, n, o);
                    float pkv = 0;
                    for (size_t i = 0; i < (size_t)n * 2; i++) {
                        if (f[i] > 1) f[i] = 1;
                        if (f[i] < -1) f[i] = -1;
                        pkv = std::max(pkv, std::fabs(f[i]));
                    }
                    render[o]->ReleaseBuffer(n, 0);
                    if (o == 0) {
                        shownPeak = std::max(pkv, shownPeak * 0.9f);
                        peak = shownPeak;
                    }
                }
            }
            if (micClient.p) micClient->Stop();
            for (int o = 0; o < 2; o++)
                if (outClient[o].p) outClient[o]->Stop();
            if (mm) AvRevertMmThreadCharacteristics(mm);
        }
    }
    {
        std::lock_guard<std::mutex> g(lock_);
        haveOut_[0] = haveOut_[1] = false;
    }
    timeEndPeriod(1);
    CoUninitialize();
}
