// MicBoard audio engine: mixes the real microphone with sound clips and sends
// the result to a virtual cable, while playing the clips on the speakers too.
#pragma once
#include <windows.h>
#include <atomic>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

const int kRate = 48000;  // everything runs at 48 kHz stereo float

struct DeviceInfo {
    std::wstring id, name;
};

// Lists active playback or recording devices. defaultId gets the system default.
std::vector<DeviceInfo> ListDevices(bool capture, std::wstring* defaultId = nullptr);

// The format a device is set to in Windows sound settings.
bool GetDeviceFormat(bool capture, const std::wstring& id, int& channels, int& rate);
// Lists the raw formats a device accepts (diagnostics).
std::string ProbeFormats(bool capture, const std::wstring& id);

// Decodes any file Windows can read (mp3, wav, m4a, aac, flac, wma, mp4)
// into 48 kHz stereo float samples.
bool DecodeFile(const std::wstring& path, std::vector<float>& out, std::wstring& err);

// Records from a device for a while and reports loudness and pitch (self-test).
bool MeasureCapture(const std::wstring& deviceId, int ms, double& rms, double& freq);

typedef std::shared_ptr<const std::vector<float>> Pcm;

struct EngineConfig {
    bool useMic = false;
    std::wstring micId;      // empty = default microphone
    bool useCable = false;
    std::wstring cableId;
    bool useMonitor = false;
    std::wstring monitorId;  // empty = default speakers
};

class Engine {
public:
    ~Engine() { Stop(); }
    bool Start(const EngineConfig& cfg, std::wstring& err);
    void Stop();
    void Play(Pcm pcm);
    void StopSounds();
    bool Playing();

    std::atomic<float> soundVol{1.0f};
    std::atomic<float> micVol{1.0f};
    std::atomic<bool> hearMyself{true};
    std::atomic<float> peak{0.0f};      // level being sent to the cable
    std::atomic<bool> failed{false};    // a device went away

private:
    struct Voice {
        Pcm pcm;
        size_t pos[2];  // read position per output: 0 = cable, 1 = speakers
    };
    void Run();
    void Mix(float* dst, UINT32 frames, int which);

    EngineConfig cfg_;
    std::thread thread_;
    HANDLE stop_ = nullptr, ready_ = nullptr;
    std::wstring startErr_;
    std::mutex lock_;
    std::vector<Voice> voices_;
    std::vector<float> mic_;  // microphone samples waiting to be sent
    bool micPrimed_ = false;
    bool haveOut_[2] = {false, false};
};
