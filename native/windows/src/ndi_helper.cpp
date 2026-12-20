// GDW Mirror NDI helper for Windows (x64).
// Commands: displays | discover | send --display-id <id> [--fps 30] | view --name <name> --url <url>
// Requires the NDI SDK headers and Processing.NDI.Lib.x64.dll at runtime.

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <dxgi1_2.h>
#include <wrl/client.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <mmsystem.h>
#include <winsock2.h>
#include <ws2ipdef.h>
#include <iphlpapi.h>
#include <netioapi.h>
#include <deque>
#include <map>
#include <set>
#include <thread>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "Processing.NDI.Lib.h"

using Microsoft::WRL::ComPtr;

static const UINT WM_GDW_FIRST_FRAME = WM_APP + 1;
static const UINT WM_GDW_VIDEO_RESIZE = WM_APP + 2;
static const UINT_PTR TIMER_GDW_DONATION = 3;
static const ULONGLONG kDonationBannerDurationMs = 8000;

static void emitJson(const std::string &json) {
    std::fwrite(json.data(), 1, json.size(), stdout);
    std::fputc('\n', stdout);
    std::fflush(stdout);
}

static std::string jsonEscape(const std::string &value) {
    std::string out;
    out.reserve(value.size() + 8);
    for (char c : value) {
        switch (c) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default: out += c; break;
        }
    }
    return out;
}

static void emitError(const std::string &message, int code = 1) {
    emitJson("{\"type\":\"error\",\"error\":\"" + jsonEscape(message) + "\"}");
    std::exit(code);
}

static std::string formatHresult(HRESULT hr) {
    char buffer[16];
    std::snprintf(buffer, sizeof(buffer), "0x%08lX", static_cast<unsigned long>(hr));
    return buffer;
}

static std::string wideToUtf8(const wchar_t *value) {
    if (!value || !*value) return {};
    int len = WideCharToMultiByte(CP_UTF8, 0, value, -1, nullptr, 0, nullptr, nullptr);
    if (len <= 0) return {};
    std::string out(static_cast<size_t>(len), '\0');
    WideCharToMultiByte(CP_UTF8, 0, value, -1, out.data(), len, nullptr, nullptr);
    out.resize(static_cast<size_t>(len - 1));
    return out;
}

static std::wstring utf8ToWide(const std::string &value) {
    if (value.empty()) return {};
    int len = MultiByteToWideChar(CP_UTF8, 0, value.c_str(), -1, nullptr, 0);
    if (len <= 0) return {};
    std::wstring out(static_cast<size_t>(len), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, value.c_str(), -1, out.data(), len);
    out.resize(static_cast<size_t>(len - 1));
    return out;
}

static const char *kSenderUyvyShader = R"HLSL(
cbuffer Params : register(b0) {
    uint dstWidth;
    uint dstHeight;
    uint pad0;
    uint pad1;
};
Texture2D<float4> srcTex : register(t0);
SamplerState linearSampler : register(s0);
RWStructuredBuffer<uint> outUyvy : register(u0);

[numthreads(32, 8, 1)]
void CSMain(uint3 id : SV_DispatchThreadID) {
    uint pairX = id.x;
    uint y = id.y;
    uint pairCount = dstWidth >> 1;
    if (pairX >= pairCount || y >= dstHeight) return;

    float invW = 1.0 / (float)dstWidth;
    float invH = 1.0 / (float)dstHeight;
    float2 uv0 = float2(((float)(pairX * 2) + 0.5) * invW, ((float)y + 0.5) * invH);
    float2 uv1 = float2(((float)(pairX * 2) + 1.5) * invW, ((float)y + 0.5) * invH);
    float4 c0 = srcTex.SampleLevel(linearSampler, uv0, 0);
    float4 c1 = srcTex.SampleLevel(linearSampler, uv1, 0);

    // BT.709 limited range, matching the NDI SDK BGRA -> UYVY conversion.
    float3 rgb0 = c0.rgb;
    float3 rgb1 = c1.rgb;
    float lum0 = dot(rgb0, float3(0.2126, 0.7152, 0.0722));
    float lum1 = dot(rgb1, float3(0.2126, 0.7152, 0.0722));
    float cb0 = (rgb0.b - lum0) / 1.8556;
    float cb1 = (rgb1.b - lum1) / 1.8556;
    float cr0 = (rgb0.r - lum0) / 1.5748;
    float cr1 = (rgb1.r - lum1) / 1.5748;

    float y0 = 16.0 + 219.0 * lum0;
    float y1 = 16.0 + 219.0 * lum1;
    float cb = 128.0 + 224.0 * (cb0 + cb1) * 0.5;
    float cr = 128.0 + 224.0 * (cr0 + cr1) * 0.5;

    uint u = (uint)clamp(floor(cb + 0.5), 0.0, 255.0);
    uint v = (uint)clamp(floor(cr + 0.5), 0.0, 255.0);
    uint yy0 = (uint)clamp(floor(y0 + 0.5), 0.0, 255.0);
    uint yy1 = (uint)clamp(floor(y1 + 0.5), 0.0, 255.0);
    outUyvy[y * pairCount + pairX] = u | (yy0 << 8) | (v << 16) | (yy1 << 24);
}
)HLSL";

static const char *kViewerVertexShader = R"HLSL(
struct VSOut {
    float4 pos : SV_Position;
    float2 uv : TEXCOORD0;
};
VSOut VSMain(uint id : SV_VertexID) {
    VSOut o;
    float2 uv = float2((float)((id << 1) & 2), (float)(id & 2));
    o.uv = uv;
    o.pos = float4(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0, 0.0, 1.0);
    return o;
}
)HLSL";

static const char *kViewerUyvyShader = R"HLSL(
Texture2D<uint> rawTex : register(t0);

float4 PSMain(float4 pos : SV_Position) : SV_Target {
    int x = (int)pos.x;
    int y = (int)pos.y;
    int base = (x >> 1) * 4;
    uint u = rawTex.Load(int3(base, y, 0));
    uint y0 = rawTex.Load(int3(base + 1, y, 0));
    uint v = rawTex.Load(int3(base + 2, y, 0));
    uint y1 = rawTex.Load(int3(base + 3, y, 0));

    float Y = (float)((x & 1) ? y1 : y0);
    float C = (Y - 16.0) / 219.0;
    float D = ((float)u - 128.0) / 224.0;
    float E = ((float)v - 128.0) / 224.0;
    float r = C + 1.5748 * E;
    float g = C - 0.1873 * D - 0.4681 * E;
    float b = C + 1.8556 * D;
    return float4(saturate(float3(r, g, b)), 1.0);
}
)HLSL";

static const char *kViewerPresentShader = R"HLSL(
Texture2D<float4> tex : register(t0);
SamplerState linearSampler : register(s0);

float4 PSMain(float4 pos : SV_Position, float2 uv : TEXCOORD0) : SV_Target {
    return float4(tex.Sample(linearSampler, uv).rgb, 1.0);
}
)HLSL";

static ComPtr<ID3DBlob> compileShader(const char *source, const char *entry, const char *target) {
    ComPtr<ID3DBlob> code;
    ComPtr<ID3DBlob> errors;
    HRESULT hr = D3DCompile(source, std::strlen(source), nullptr, nullptr, nullptr, entry, target,
                            D3DCOMPILE_ENABLE_STRICTNESS, 0, &code, &errors);
    if (FAILED(hr)) {
        std::string message = std::string("No se pudo compilar el shader ") + target + ": ";
        if (errors && errors->GetBufferPointer()) {
            message.append(static_cast<const char *>(errors->GetBufferPointer()), errors->GetBufferSize());
        }
        emitError(message);
    }
    return code;
}

struct MonitorInfoEx {
    unsigned long long id;
    std::string name;
    int width;
    int height;
};

static BOOL CALLBACK monitorEnumProc(HMONITOR monitor, HDC, LPRECT, LPARAM lParam) {
    auto *list = reinterpret_cast<std::vector<MonitorInfoEx> *>(lParam);
    MONITORINFOEXA info;
    info.cbSize = sizeof(info);
    if (!GetMonitorInfoA(monitor, &info)) return TRUE;
    int width = info.rcMonitor.right - info.rcMonitor.left;
    int height = info.rcMonitor.bottom - info.rcMonitor.top;
    list->push_back({reinterpret_cast<unsigned long long>(monitor), info.szDevice, width, height});
    return TRUE;
}

static std::vector<MonitorInfoEx> enumerateMonitors() {
    std::vector<MonitorInfoEx> list;
    EnumDisplayMonitors(nullptr, nullptr, monitorEnumProc, reinterpret_cast<LPARAM>(&list));
    return list;
}

static void runDisplays() {
    std::string out = "{\"type\":\"displays\",\"displays\":[";
    auto monitors = enumerateMonitors();
    for (size_t i = 0; i < monitors.size(); i++) {
        if (i) out += ",";
        out += "{\"id\":" + std::to_string(monitors[i].id) + ",\"name\":\"" + jsonEscape(monitors[i].name) +
               "\",\"width\":" + std::to_string(monitors[i].width) + ",\"height\":" +
               std::to_string(monitors[i].height) + "}";
    }
    out += "]}";
    emitJson(out);
}

static void runDiscover() {
    if (!NDIlib_initialize()) emitError("No se pudo inicializar NDI");
    NDIlib_find_create_t settings;
    std::memset(&settings, 0, sizeof(settings));
    settings.show_local_sources = false;
    NDIlib_find_instance_t finder = NDIlib_find_create_v2(&settings);
    if (!finder) emitError("No se pudo iniciar el descubrimiento NDI");
    std::string last;
    for (;;) {
        NDIlib_find_wait_for_sources(finder, 500);
        uint32_t count = 0;
        const NDIlib_source_t *sources = NDIlib_find_get_current_sources(finder, &count);
        std::string out = "{\"type\":\"sources\",\"sources\":[";
        for (uint32_t i = 0; i < count; i++) {
            if (i) out += ",";
            out += "{\"name\":\"" + jsonEscape(sources[i].p_ndi_name ? sources[i].p_ndi_name : "") +
                   "\",\"url\":\"" + jsonEscape(sources[i].p_url_address ? sources[i].p_url_address : "") + "\"}";
        }
        out += "]}";
        if (out != last) {
            last = out;
            emitJson(out);
        }
    }
}

enum class AudioSampleKind {
    Float32,
    Float64,
    Pcm8,
    Pcm16,
    Pcm24,
    Pcm32,
};

static bool resolveAudioFormat(const WAVEFORMATEX *format, AudioSampleKind &kind, int &bytesPerSample) {
    if (!format) return false;
    WORD tag = format->wFormatTag;
    if (tag == WAVE_FORMAT_EXTENSIBLE && format->cbSize >= sizeof(WAVEFORMATEXTENSIBLE) - sizeof(WAVEFORMATEX)) {
        const auto *ext = reinterpret_cast<const WAVEFORMATEXTENSIBLE *>(format);
        static const GUID kFloatGuid = {0x00000003, 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71}};
        static const GUID kPcmGuid = {0x00000001, 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71}};
        if (IsEqualGUID(ext->SubFormat, kFloatGuid)) tag = WAVE_FORMAT_IEEE_FLOAT;
        else if (IsEqualGUID(ext->SubFormat, kPcmGuid)) tag = WAVE_FORMAT_PCM;
        else return false;
    }
    bytesPerSample = format->wBitsPerSample / 8;
    if (bytesPerSample <= 0) return false;
    if (tag == WAVE_FORMAT_IEEE_FLOAT) {
        if (bytesPerSample == 4) { kind = AudioSampleKind::Float32; return true; }
        if (bytesPerSample == 8) { kind = AudioSampleKind::Float64; return true; }
        return false;
    }
    if (tag == WAVE_FORMAT_PCM) {
        if (bytesPerSample == 1) { kind = AudioSampleKind::Pcm8; return true; }
        if (bytesPerSample == 2) { kind = AudioSampleKind::Pcm16; return true; }
        if (bytesPerSample == 3) { kind = AudioSampleKind::Pcm24; return true; }
        if (bytesPerSample == 4) { kind = AudioSampleKind::Pcm32; return true; }
    }
    return false;
}

static float readAudioSample(const BYTE *data, UINT32 frame, int channel, int channels,
                             AudioSampleKind kind, int bytesPerSample) {
    const BYTE *sample = data + (static_cast<size_t>(frame) * channels + channel) * bytesPerSample;
    switch (kind) {
    case AudioSampleKind::Float32: { float value; std::memcpy(&value, sample, sizeof(value)); return std::isfinite(value) ? value : 0.0f; }
    case AudioSampleKind::Float64: { double value; std::memcpy(&value, sample, sizeof(value)); return std::isfinite(value) ? static_cast<float>(value) : 0.0f; }
    case AudioSampleKind::Pcm8: return (static_cast<int>(sample[0]) - 128) / 128.0f;
    case AudioSampleKind::Pcm16: { int16_t value; std::memcpy(&value, sample, sizeof(value)); return value / 32768.0f; }
    case AudioSampleKind::Pcm24: {
        int32_t value = static_cast<int32_t>(sample[0]) | (static_cast<int32_t>(sample[1]) << 8) | (static_cast<int32_t>(sample[2]) << 16);
        if (value & 0x800000) value |= ~0xFFFFFF;
        return value / 8388608.0f;
    }
    case AudioSampleKind::Pcm32: { int32_t value; std::memcpy(&value, sample, sizeof(value)); return static_cast<float>(value / 2147483648.0); }
    }
    return 0.0f;
}

struct AudioDeviceQueue {
    std::mutex mutex;
    std::deque<float> samples;

    void push(const std::vector<float> &data) {
        std::lock_guard<std::mutex> lock(mutex);
        samples.insert(samples.end(), data.begin(), data.end());
        const size_t maxSamples = 48000u * 2u * 2u;
        while (samples.size() > maxSamples) samples.pop_front();
    }

    void clear() {
        std::lock_guard<std::mutex> lock(mutex);
        samples.clear();
    }
};

static void captureAudioDevice(const std::string &deviceId,
                               const std::shared_ptr<AudioDeviceQueue> &queue,
                               const std::shared_ptr<std::atomic<bool>> &finished,
                               const std::shared_ptr<std::atomic<bool>> &stop) {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    {
        ComPtr<IMMDeviceEnumerator> enumerator;
        HRESULT hr = CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                      __uuidof(IMMDeviceEnumerator), reinterpret_cast<void **>(enumerator.GetAddressOf()));
        if (FAILED(hr) || !enumerator) { finished->store(true); CoUninitialize(); return; }
        std::wstring wideId = utf8ToWide(deviceId);
        ComPtr<IMMDevice> device;
        hr = enumerator->GetDevice(wideId.c_str(), device.GetAddressOf());
        if (FAILED(hr) || !device) { finished->store(true); CoUninitialize(); return; }
        ComPtr<IAudioClient> client;
        hr = device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, reinterpret_cast<void **>(client.GetAddressOf()));
        if (FAILED(hr) || !client) { finished->store(true); CoUninitialize(); return; }
        WAVEFORMATEX *mix = nullptr;
        hr = client->GetMixFormat(&mix);
        if (FAILED(hr) || !mix) { finished->store(true); CoUninitialize(); return; }
        AudioSampleKind kind;
        int bytesPerSample = 0;
        if (!resolveAudioFormat(mix, kind, bytesPerSample) || mix->nChannels <= 0 || mix->nSamplesPerSec <= 0) {
            CoTaskMemFree(mix);
            finished->store(true);
            CoUninitialize();
            return;
        }
        const int channels = mix->nChannels;
        const int rate = mix->nSamplesPerSec;
        const bool needsResample = rate != 48000;
        hr = client->Initialize(AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_LOOPBACK, 10000000, 0, mix, nullptr);
        ComPtr<IAudioCaptureClient> capture;
        if (SUCCEEDED(hr)) hr = client->GetService(__uuidof(IAudioCaptureClient), reinterpret_cast<void **>(capture.GetAddressOf()));
        if (FAILED(hr) || !capture) {
            CoTaskMemFree(mix);
            finished->store(true);
            CoUninitialize();
            return;
        }
        client->Start();
        const double inputFramesPerOutputFrame = static_cast<double>(rate) / 48000.0;
        double position = 0.0;
        float previousLeft = 0.0f;
        float previousRight = 0.0f;
        bool hasPrevious = false;
        bool failed = false;
        std::vector<float> converted;
        while (!stop->load() && !failed) {
            Sleep(10);
            UINT32 packetFrames = 0;
            hr = capture->GetNextPacketSize(&packetFrames);
            if (FAILED(hr)) break;
            while (packetFrames > 0 && !stop->load()) {
                BYTE *data = nullptr;
                UINT32 frames = 0;
                DWORD flags = 0;
                hr = capture->GetBuffer(&data, &frames, &flags, nullptr, nullptr);
                if (FAILED(hr)) { failed = true; break; }
                if (frames > 0 && data && !(flags & AUDCLNT_BUFFERFLAGS_SILENT)) {
                    converted.clear();
                    bool audible = false;
                    if (!needsResample) {
                        converted.reserve(static_cast<size_t>(frames) * 2);
                        for (UINT32 i = 0; i < frames; i++) {
                            float left = readAudioSample(data, i, 0, channels, kind, bytesPerSample);
                            float right = channels > 1 ? readAudioSample(data, i, 1, channels, kind, bytesPerSample) : left;
                            converted.push_back(left);
                            converted.push_back(right);
                            if (std::fabs(left) > 1e-6f || std::fabs(right) > 1e-6f) audible = true;
                        }
                    } else {
                        converted.reserve(static_cast<size_t>(frames / inputFramesPerOutputFrame + 2) * 2);
                        for (UINT32 i = 0; i < frames; i++) {
                            float left = readAudioSample(data, i, 0, channels, kind, bytesPerSample);
                            float right = channels > 1 ? readAudioSample(data, i, 1, channels, kind, bytesPerSample) : left;
                            if (!hasPrevious) {
                                previousLeft = left;
                                previousRight = right;
                                hasPrevious = true;
                                continue;
                            }
                            while (position < 1.0) {
                                float t = static_cast<float>(position);
                                float outLeft = previousLeft + (left - previousLeft) * t;
                                float outRight = previousRight + (right - previousRight) * t;
                                converted.push_back(outLeft);
                                converted.push_back(outRight);
                                if (std::fabs(outLeft) > 1e-6f || std::fabs(outRight) > 1e-6f) audible = true;
                                position += inputFramesPerOutputFrame;
                            }
                            position -= 1.0;
                            previousLeft = left;
                            previousRight = right;
                        }
                    }
                    if (audible && !converted.empty()) queue->push(converted);
                }
                hr = capture->ReleaseBuffer(frames);
                if (FAILED(hr)) { failed = true; break; }
                hr = capture->GetNextPacketSize(&packetFrames);
                if (FAILED(hr)) { failed = true; break; }
            }
            if (FAILED(hr)) failed = true;
        }
        client->Stop();
        CoTaskMemFree(mix);
    }
    finished->store(true);
    CoUninitialize();
}

static void startAudioCapture(NDIlib_send_instance_t sender) {
    std::thread([sender]() {
        CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        struct AudioCaptureSession {
            std::shared_ptr<AudioDeviceQueue> queue;
            std::shared_ptr<std::atomic<bool>> finished;
            std::shared_ptr<std::atomic<bool>> stop;
            std::thread thread;
            std::chrono::steady_clock::time_point nextRetry{};
            bool running = false;
        };
        std::map<std::string, AudioCaptureSession> sessions;
        std::chrono::steady_clock::time_point lastScan{};
        std::vector<float> mixed;
        std::vector<float> planar;
        for (;;) {
            auto now = std::chrono::steady_clock::now();
            if (lastScan.time_since_epoch().count() == 0 || now - lastScan >= std::chrono::milliseconds(1500)) {
                lastScan = now;
                std::set<std::string> activeIds;
                ComPtr<IMMDeviceEnumerator> enumerator;
                HRESULT hr = CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                              __uuidof(IMMDeviceEnumerator), reinterpret_cast<void **>(enumerator.GetAddressOf()));
                if (SUCCEEDED(hr) && enumerator) {
                    ComPtr<IMMDeviceCollection> collection;
                    hr = enumerator->EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE, collection.GetAddressOf());
                    if (SUCCEEDED(hr) && collection) {
                        UINT count = 0;
                        if (SUCCEEDED(collection->GetCount(&count))) {
                            for (UINT i = 0; i < count; i++) {
                                ComPtr<IMMDevice> device;
                                if (FAILED(collection->Item(i, device.GetAddressOf())) || !device) continue;
                                LPWSTR id = nullptr;
                                if (SUCCEEDED(device->GetId(&id)) && id) {
                                    activeIds.insert(wideToUtf8(id));
                                    CoTaskMemFree(id);
                                }
                            }
                        }
                    }
                }
                for (auto it = sessions.begin(); it != sessions.end();) {
                    if (activeIds.find(it->first) == activeIds.end()) {
                        it->second.stop->store(true);
                        if (it->second.thread.joinable()) it->second.thread.join();
                        it = sessions.erase(it);
                    } else {
                        ++it;
                    }
                }
                for (auto &entry : sessions) {
                    AudioCaptureSession &session = entry.second;
                    if (session.running && session.finished->load()) {
                        if (session.thread.joinable()) session.thread.join();
                        session.running = false;
                        session.queue->clear();
                        session.nextRetry = now + std::chrono::milliseconds(5000);
                    }
                }
                for (const auto &id : activeIds) {
                    auto it = sessions.find(id);
                    if (it == sessions.end()) {
                        it = sessions.emplace(id, AudioCaptureSession{}).first;
                        it->second.queue = std::make_shared<AudioDeviceQueue>();
                        it->second.finished = std::make_shared<std::atomic<bool>>(false);
                        it->second.stop = std::make_shared<std::atomic<bool>>(false);
                    }
                    AudioCaptureSession &session = it->second;
                    if (!session.running && now >= session.nextRetry) {
                        session.finished->store(false);
                        session.stop->store(false);
                        session.running = true;
                        session.thread = std::thread(captureAudioDevice, id, session.queue, session.finished, session.stop);
                    }
                }
            }
            size_t targetFrames = 0;
            for (auto &entry : sessions) {
                auto &queue = entry.second.queue;
                std::lock_guard<std::mutex> lock(queue->mutex);
                targetFrames = std::max(targetFrames, queue->samples.size() / 2);
            }
            if (targetFrames > 0) {
                targetFrames = std::min<size_t>(targetFrames, 4800);
                mixed.assign(targetFrames * 2, 0.0f);
                for (auto &entry : sessions) {
                    auto &queue = entry.second.queue;
                    std::lock_guard<std::mutex> lock(queue->mutex);
                    size_t take = std::min(targetFrames, queue->samples.size() / 2);
                    for (size_t i = 0; i < take * 2; i++) mixed[i] += queue->samples[i];
                    queue->samples.erase(queue->samples.begin(), queue->samples.begin() + static_cast<std::ptrdiff_t>(take * 2));
                }
                planar.assign(targetFrames * 2, 0.0f);
                for (size_t i = 0; i < targetFrames; i++) {
                    planar[i] = std::max(-1.0f, std::min(1.0f, mixed[i * 2]));
                    planar[targetFrames + i] = std::max(-1.0f, std::min(1.0f, mixed[i * 2 + 1]));
                }
                NDIlib_audio_frame_v2_t audioFrame;
                std::memset(&audioFrame, 0, sizeof(audioFrame));
                audioFrame.sample_rate = 48000;
                audioFrame.no_channels = 2;
                audioFrame.no_samples = static_cast<int>(targetFrames);
                audioFrame.timecode = NDIlib_send_timecode_synthesize;
                audioFrame.p_data = planar.data();
                audioFrame.channel_stride_in_bytes = static_cast<int>(targetFrames) * static_cast<int>(sizeof(float));
                NDIlib_send_send_audio_v2(sender, &audioFrame);
            }
            Sleep(10);
        }
    }).detach();
}

static ComPtr<IDXGIAdapter> findAdapterForOutput(const std::string &monitorName) {
    ComPtr<IDXGIFactory1> factory;
    if (FAILED(CreateDXGIFactory1(__uuidof(IDXGIFactory1), reinterpret_cast<void **>(factory.GetAddressOf())))) {
        return nullptr;
    }
    for (UINT i = 0;; i++) {
        ComPtr<IDXGIAdapter1> candidate;
        if (factory->EnumAdapters1(i, candidate.GetAddressOf()) == DXGI_ERROR_NOT_FOUND) break;
        for (UINT j = 0;; j++) {
            ComPtr<IDXGIOutput> output;
            HRESULT hr = candidate->EnumOutputs(j, output.GetAddressOf());
            if (hr == DXGI_ERROR_NOT_FOUND) break;
            if (FAILED(hr)) break;
            DXGI_OUTPUT_DESC desc;
            output->GetDesc(&desc);
            if (wideToUtf8(desc.DeviceName) == monitorName) {
                ComPtr<IDXGIAdapter> adapter;
                candidate.As(&adapter);
                return adapter;
            }
        }
    }
    return nullptr;
}

static void runSend(unsigned long long displayId, int fps, const std::string &scaleMode, bool includeAudio) {
    if (!NDIlib_initialize()) emitError("No se pudo inicializar NDI");
    auto monitors = enumerateMonitors();
    MonitorInfoEx *monitor = nullptr;
    for (auto &m : monitors) {
        if (m.id == displayId) { monitor = &m; break; }
    }
    if (!monitor) emitError("No se encontró la pantalla solicitada");

    ComPtr<IDXGIAdapter> selectedAdapter = findAdapterForOutput(monitor->name);
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    D3D_FEATURE_LEVEL level;
    HRESULT hr = D3D11CreateDevice(selectedAdapter.Get(),
                                   selectedAdapter ? D3D_DRIVER_TYPE_UNKNOWN : D3D_DRIVER_TYPE_HARDWARE,
                                   nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &device, &level, &context);
    if (FAILED(hr)) emitError("No se pudo crear el dispositivo D3D11");

    ComPtr<IDXGIDevice> dxgiDevice;
    device.As(&dxgiDevice);
    ComPtr<IDXGIAdapter> adapter;
    dxgiDevice->GetAdapter(&adapter);
    ComPtr<IDXGIOutput> output;
    ComPtr<IDXGIOutput1> output1;
    for (UINT i = 0;; i++) {
        ComPtr<IDXGIOutput> candidate;
        if (adapter->EnumOutputs(i, &candidate) == DXGI_ERROR_NOT_FOUND) break;
        DXGI_OUTPUT_DESC desc;
        candidate->GetDesc(&desc);
        if (wideToUtf8(desc.DeviceName) == monitor->name) {
            output = candidate;
            candidate.As(&output1);
            break;
        }
    }
    if (!output1) emitError("No se encontró la salida DXGI para la pantalla");
    ComPtr<IDXGIOutputDuplication> duplication;
    hr = output1->DuplicateOutput(device.Get(), &duplication);
    if (FAILED(hr)) emitError("No se pudo iniciar DXGI Desktop Duplication");

    NDIlib_send_create_t sendSettings;
    std::memset(&sendSettings, 0, sizeof(sendSettings));
    sendSettings.p_ndi_name = "GDW Mirror";
    sendSettings.p_groups = nullptr;
    sendSettings.clock_video = true;
    sendSettings.clock_audio = true;
    NDIlib_send_instance_t sender = NDIlib_send_create(&sendSettings);
    if (!sender) emitError("No se pudo crear el emisor NDI");
    const NDIlib_source_t *sourceName = NDIlib_send_get_source_name(sender);
    std::string ndiName = sourceName && sourceName->p_ndi_name ? sourceName->p_ndi_name : "GDW Mirror";
    if (includeAudio) startAudioCapture(sender);

    DXGI_OUTPUT_DESC outDesc;
    output->GetDesc(&outDesc);
    int width = outDesc.DesktopCoordinates.right - outDesc.DesktopCoordinates.left;
    int height = outDesc.DesktopCoordinates.bottom - outDesc.DesktopCoordinates.top;
    auto even = [](int v) { return v < 2 ? 2 : (v / 2) * 2; };
    int targetWidth = even(width);
    int targetHeight = even(height);
    if (scaleMode == "logical") {
        targetWidth = even(monitor->width);
        targetHeight = even(monitor->height);
    } else if (scaleMode == "half") {
        targetWidth = even(width / 2);
        targetHeight = even(height / 2);
    } else if (scaleMode == "hd") {
        double factor = std::min({1920.0 / width, 1080.0 / height, 1.0});
        targetWidth = even(static_cast<int>(width * factor + 0.5));
        targetHeight = even(static_cast<int>(height * factor + 0.5));
    }

    // All scaling and BGRA -> UYVY color conversion happens on the GPU.
    ComPtr<ID3DBlob> csBlob = compileShader(kSenderUyvyShader, "CSMain", "cs_5_0");
    ComPtr<ID3D11ComputeShader> computeShader;
    hr = device->CreateComputeShader(csBlob->GetBufferPointer(), csBlob->GetBufferSize(), nullptr, &computeShader);
    if (FAILED(hr)) emitError("No se pudo crear el compute shader de captura");

    D3D11_TEXTURE2D_DESC srcDesc = {};
    srcDesc.Width = width;
    srcDesc.Height = height;
    srcDesc.MipLevels = 1;
    srcDesc.ArraySize = 1;
    srcDesc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    srcDesc.SampleDesc.Count = 1;
    srcDesc.Usage = D3D11_USAGE_DEFAULT;
    srcDesc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    ComPtr<ID3D11Texture2D> srcTexture;
    hr = device->CreateTexture2D(&srcDesc, nullptr, &srcTexture);
    if (FAILED(hr)) emitError("No se pudo crear la textura GPU de captura");
    ComPtr<ID3D11ShaderResourceView> srcSrv;
    hr = device->CreateShaderResourceView(srcTexture.Get(), nullptr, &srcSrv);
    if (FAILED(hr)) emitError("No se pudo crear la vista GPU de captura");

    D3D11_SAMPLER_DESC samplerDesc = {};
    samplerDesc.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    samplerDesc.AddressU = D3D11_TEXTURE_ADDRESS_CLAMP;
    samplerDesc.AddressV = D3D11_TEXTURE_ADDRESS_CLAMP;
    samplerDesc.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    samplerDesc.MaxLOD = D3D11_FLOAT32_MAX;
    ComPtr<ID3D11SamplerState> linearSampler;
    hr = device->CreateSamplerState(&samplerDesc, &linearSampler);
    if (FAILED(hr)) emitError("No se pudo crear el sampler GPU");

    struct SenderParams {
        UINT dstWidth;
        UINT dstHeight;
        UINT pad0;
        UINT pad1;
    } params = {static_cast<UINT>(targetWidth), static_cast<UINT>(targetHeight), 0, 0};
    D3D11_BUFFER_DESC cbDesc = {};
    cbDesc.ByteWidth = sizeof(SenderParams);
    cbDesc.Usage = D3D11_USAGE_DEFAULT;
    cbDesc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    D3D11_SUBRESOURCE_DATA cbInit = {&params, 0, 0};
    ComPtr<ID3D11Buffer> constantBuffer;
    hr = device->CreateBuffer(&cbDesc, &cbInit, &constantBuffer);
    if (FAILED(hr)) emitError("No se pudo crear el búfer de parámetros GPU");

    const UINT pairCount = static_cast<UINT>(targetWidth / 2) * static_cast<UINT>(targetHeight);
    D3D11_BUFFER_DESC uyvyDesc = {};
    uyvyDesc.ByteWidth = pairCount * static_cast<UINT>(sizeof(uint32_t));
    uyvyDesc.Usage = D3D11_USAGE_DEFAULT;
    uyvyDesc.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
    uyvyDesc.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
    uyvyDesc.StructureByteStride = sizeof(uint32_t);
    ComPtr<ID3D11Buffer> uyvyOut;
    hr = device->CreateBuffer(&uyvyDesc, nullptr, &uyvyOut);
    if (FAILED(hr)) emitError("No se pudo crear el búfer GPU UYVY");
    D3D11_UNORDERED_ACCESS_VIEW_DESC uavDesc = {};
    uavDesc.Format = DXGI_FORMAT_UNKNOWN;
    uavDesc.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
    uavDesc.Buffer.FirstElement = 0;
    uavDesc.Buffer.NumElements = pairCount;
    ComPtr<ID3D11UnorderedAccessView> uyvyUav;
    hr = device->CreateUnorderedAccessView(uyvyOut.Get(), &uavDesc, &uyvyUav);
    if (FAILED(hr)) emitError("No se pudo crear la vista UAV UYVY");

    D3D11_BUFFER_DESC stagingDesc = {};
    stagingDesc.ByteWidth = uyvyDesc.ByteWidth;
    stagingDesc.Usage = D3D11_USAGE_STAGING;
    stagingDesc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ComPtr<ID3D11Buffer> staging[2];
    bool slotMapped[2] = {false, false};
    for (int i = 0; i < 2; i++) {
        hr = device->CreateBuffer(&stagingDesc, nullptr, &staging[i]);
        if (FAILED(hr)) emitError("No se pudo crear el búfer de lectura UYVY");
    }

    emitJson("{\"type\":\"started\",\"source\":\"" + jsonEscape(ndiName) + "\",\"displayId\":" +
             std::to_string(displayId) + ",\"width\":" + std::to_string(targetWidth) + ",\"height\":" +
             std::to_string(targetHeight) + ",\"fps\":" + std::to_string(fps) +
             ",\"audio\":" + (includeAudio ? "true" : "false") + "}");

    int frames = 0;
    int currentSlot = 0;
    auto lastStats = std::chrono::steady_clock::now();
    const auto framePeriod = std::chrono::duration_cast<std::chrono::steady_clock::duration>(
        std::chrono::duration<double>(1.0 / std::max(1, fps)));
    const auto frameTolerance = std::chrono::milliseconds(1);
    std::chrono::steady_clock::time_point nextSend{};
    for (;;) {
        DXGI_OUTDUPL_FRAME_INFO frameInfo;
        ComPtr<IDXGIResource> resource;
        hr = duplication->AcquireNextFrame(200, &frameInfo, &resource);
        if (hr == DXGI_ERROR_WAIT_TIMEOUT) continue;
        if (hr == DXGI_ERROR_ACCESS_LOST) {
            duplication.Reset();
            HRESULT recreateHr = DXGI_ERROR_ACCESS_LOST;
            for (int attempt = 0; attempt < 20; attempt++) {
                std::this_thread::sleep_for(std::chrono::milliseconds(250));
                recreateHr = output1->DuplicateOutput(device.Get(), &duplication);
                if (SUCCEEDED(recreateHr)) break;
                if (recreateHr != DXGI_ERROR_ACCESS_LOST && recreateHr != DXGI_ERROR_NOT_CURRENTLY_AVAILABLE) break;
            }
            if (FAILED(recreateHr)) {
                emitError("Se perdió la captura DXGI (AcquireNextFrame " + formatHresult(hr) +
                          ", DuplicateOutput " + formatHresult(recreateHr) + ")");
            }
            continue;
        }
        if (FAILED(hr)) {
            emitError("Falló AcquireNextFrame de DXGI (" + formatHresult(hr) + ")");
        }
        ComPtr<ID3D11Texture2D> frameTexture;
        resource.As(&frameTexture);
        D3D11_TEXTURE2D_DESC frameDesc = {};
        frameTexture->GetDesc(&frameDesc);
        if (frameDesc.Width != static_cast<UINT>(width) || frameDesc.Height != static_cast<UINT>(height)) {
            duplication->ReleaseFrame();
            emitError("Cambió la resolución de la pantalla durante la captura; reinicia la captura para continuar");
        }
        auto nowFrame = std::chrono::steady_clock::now();
        bool shouldSend = nextSend.time_since_epoch().count() == 0 || nowFrame + frameTolerance >= nextSend;
        if (shouldSend) {
            if (nextSend.time_since_epoch().count() == 0 || nowFrame > nextSend + framePeriod) {
                nextSend = nowFrame + framePeriod;
            } else {
                do {
                    nextSend += framePeriod;
                } while (nextSend + frameTolerance <= nowFrame);
            }
            context->CopyResource(srcTexture.Get(), frameTexture.Get());

            ID3D11ShaderResourceView *srvs[1] = {srcSrv.Get()};
            ID3D11SamplerState *samplers[1] = {linearSampler.Get()};
            ID3D11Buffer *cbuffers[1] = {constantBuffer.Get()};
            ID3D11UnorderedAccessView *uavs[1] = {uyvyUav.Get()};
            context->CSSetShader(computeShader.Get(), nullptr, 0);
            context->CSSetShaderResources(0, 1, srvs);
            context->CSSetSamplers(0, 1, samplers);
            context->CSSetConstantBuffers(0, 1, cbuffers);
            context->CSSetUnorderedAccessViews(0, 1, uavs, nullptr);
            const UINT groupsX = (pairCount / static_cast<UINT>(targetHeight) + 31) / 32;
            const UINT groupsY = (static_cast<UINT>(targetHeight) + 7) / 8;
            context->Dispatch(groupsX, groupsY, 1);
            ID3D11UnorderedAccessView *nullUav[1] = {nullptr};
            ID3D11ShaderResourceView *nullSrv[1] = {nullptr};
            context->CSSetUnorderedAccessViews(0, 1, nullUav, nullptr);
            context->CSSetShaderResources(0, 1, nullSrv);

            context->CopyResource(staging[currentSlot].Get(), uyvyOut.Get());
            D3D11_MAPPED_SUBRESOURCE mapped = {};
            if (SUCCEEDED(context->Map(staging[currentSlot].Get(), 0, D3D11_MAP_READ, 0, &mapped))) {
                NDIlib_video_frame_v2_t frame;
                std::memset(&frame, 0, sizeof(frame));
                frame.xres = targetWidth;
                frame.yres = targetHeight;
                frame.FourCC = NDIlib_FourCC_video_type_UYVY;
                frame.frame_rate_N = fps;
                frame.frame_rate_D = 1;
                frame.picture_aspect_ratio = static_cast<float>(targetWidth) / static_cast<float>(targetHeight);
                frame.frame_format_type = NDIlib_frame_format_type_progressive;
                frame.timecode = NDIlib_send_timecode_synthesize;
                frame.p_data = static_cast<uint8_t *>(mapped.pData);
                frame.line_stride_in_bytes = targetWidth * 2;
                NDIlib_send_send_video_async_v2(sender, &frame);
                const int previousSlot = 1 - currentSlot;
                if (slotMapped[previousSlot]) {
                    context->Unmap(staging[previousSlot].Get(), 0);
                    slotMapped[previousSlot] = false;
                }
                slotMapped[currentSlot] = true;
                currentSlot = previousSlot;
                frames++;
            }
        }
        duplication->ReleaseFrame();
        auto now = std::chrono::steady_clock::now();
        double elapsed = std::chrono::duration<double>(now - lastStats).count();
        if (elapsed >= 1.0) {
            char buffer[256];
            std::snprintf(buffer, sizeof(buffer),
                          "{\"type\":\"stats\",\"fps\":%.1f,\"width\":%d,\"height\":%d,\"connections\":%d}",
                          frames / elapsed, targetWidth, targetHeight, NDIlib_send_get_no_connections(sender, 0));
            emitJson(buffer);
            frames = 0;
            lastStats = now;
        }
    }
}

struct ViewerState {
    HWND hwnd = nullptr;
    HICON icon = nullptr;
    std::mutex mutex;
    int statsWidth = 0;
    int statsHeight = 0;
    double statsFps = 0;
    double statsRenderMs = 0;
    double statsCaptureMs = 0;
    double statsSourceFps = 0;
    int statsQueue = 0;
    std::string statsNetwork;
    bool hasAudio = false;
    std::string sourceName;
    std::atomic<bool> alwaysOnTop{false};
    std::atomic<bool> fullscreenMode{false};
    std::atomic<bool> audioMuted{false};
    std::atomic<bool> overlayVisible{false};
    std::atomic<bool> fullscreenHintVisible{false};
    std::atomic<bool> reconnectNotice{false};
    std::atomic<bool> ended{false};
    std::atomic<bool> closing{false};
    std::atomic<bool> reconnectRequested{false};
    std::atomic<int> hoveredButton{-1};
    std::atomic<bool> interactiveMove{false};
    std::atomic<bool> donationRefresh{false};
    std::atomic<bool> initialFramePresented{false};
    std::atomic<ULONGLONG> donationStartedMs{0};
    std::atomic<ULONGLONG> donationUntilMs{0};
    std::atomic<bool> overlayDirty{false};
    std::atomic<bool> hintDirty{false};
    bool initialSized = false;
    int pendingResizeWidth = 0;
    int pendingResizeHeight = 0;
    RECT savedWindowRect = {};
    RECT savedMaxRect = {};
    bool maximizedMode = false;
    RECT overlayButtons[7] = {};
    RECT donationButton = {};
    HWAVEOUT waveOut = nullptr;
    int waveRate = 0;
    std::mutex waveMutex;
    std::deque<WAVEHDR *> waveDone;
};

static ViewerState g_viewer;

static void drawOverlay(HDC dc, int cw, int ch);
static const wchar_t *hudButtonTooltip(int index);
static bool updateTooltipTexture(const std::wstring &text);

struct ViewerGpu {
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    ComPtr<IDXGISwapChain> swapchain;
    ComPtr<ID3D11RenderTargetView> backbufferRtv;
    ComPtr<ID3D11VertexShader> vs;
    ComPtr<ID3D11PixelShader> psUyvyToRgb;
    ComPtr<ID3D11PixelShader> psPresent;
    ComPtr<ID3D11SamplerState> linearSampler;
    ComPtr<ID3D11RasterizerState> rasterizer;
    ComPtr<ID3D11Texture2D> uyvyTex;
    ComPtr<ID3D11ShaderResourceView> uyvySrv;
    int uyvyW = 0;
    int uyvyH = 0;
    ComPtr<ID3D11Texture2D> bgraTex;
    ComPtr<ID3D11ShaderResourceView> bgraSrv;
    int bgraW = 0;
    int bgraH = 0;
    ComPtr<ID3D11Texture2D> convertedTex;
    ComPtr<ID3D11RenderTargetView> convertedRtv;
    ComPtr<ID3D11ShaderResourceView> convertedSrv;
    int convertedW = 0;
    int convertedH = 0;
    ComPtr<ID3D11Texture2D> overlayTex;
    ComPtr<ID3D11ShaderResourceView> overlaySrv;
    int overlayW = 0;
    int overlayH = 0;
    ComPtr<ID3D11Texture2D> tooltipTex;
    ComPtr<ID3D11ShaderResourceView> tooltipSrv;
    int tooltipW = 0;
    std::wstring tooltipText;
    ComPtr<ID3D11Texture2D> hintTex;
    ComPtr<ID3D11ShaderResourceView> hintSrv;
    bool hintValid = false;
    ComPtr<ID3D11Texture2D> noticeTex;
    ComPtr<ID3D11ShaderResourceView> noticeSrv;
    bool noticeValid = false;
    ComPtr<ID3D11Texture2D> donationTex;
    ComPtr<ID3D11ShaderResourceView> donationSrv;
    int donationW = 0;
    bool donationValid = false;
    ComPtr<ID3D11Texture2D> endedTex;
    ComPtr<ID3D11ShaderResourceView> endedSrv;
    bool endedValid = false;
    ID3D11ShaderResourceView *lastSourceSrv = nullptr;
    int lastSourceW = 0;
    int lastSourceH = 0;
    int clientW = 0;
    int clientH = 0;
};

static ViewerGpu g_gpu;

static bool createUploadTexture(int width, int height, ComPtr<ID3D11Texture2D> &texture,
                                ComPtr<ID3D11ShaderResourceView> &srv) {
    texture.Reset();
    srv.Reset();
    D3D11_TEXTURE2D_DESC desc = {};
    desc.Width = static_cast<UINT>(width);
    desc.Height = static_cast<UINT>(height);
    desc.MipLevels = 1;
    desc.ArraySize = 1;
    desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.Usage = D3D11_USAGE_DEFAULT;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    if (FAILED(g_gpu.device->CreateTexture2D(&desc, nullptr, &texture))) return false;
    return SUCCEEDED(g_gpu.device->CreateShaderResourceView(texture.Get(), nullptr, &srv));
}

static ComPtr<IDXGIAdapter> pickHighPerformanceAdapter() {
    ComPtr<IDXGIFactory1> factory;
    if (FAILED(CreateDXGIFactory1(__uuidof(IDXGIFactory1), reinterpret_cast<void **>(factory.GetAddressOf())))) {
        return nullptr;
    }
    ComPtr<IDXGIAdapter> best;
    SIZE_T bestMemory = 0;
    for (UINT i = 0;; i++) {
        ComPtr<IDXGIAdapter1> candidate;
        if (factory->EnumAdapters1(i, candidate.GetAddressOf()) == DXGI_ERROR_NOT_FOUND) break;
        DXGI_ADAPTER_DESC1 desc;
        if (FAILED(candidate->GetDesc1(&desc))) continue;
        if (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) continue;
        if (desc.DedicatedVideoMemory > bestMemory) {
            bestMemory = desc.DedicatedVideoMemory;
            ComPtr<IDXGIAdapter> base;
            candidate.As(&base);
            best = base;
        }
    }
    return best;
}

static HRESULT createViewerDeviceAndSwapChain(IDXGIAdapter *adapter, HWND hwnd, int width, int height,
                                               DXGI_SWAP_EFFECT effect, UINT bufferCount,
                                               ComPtr<ID3D11Device> &device,
                                               ComPtr<ID3D11DeviceContext> &context,
                                               ComPtr<IDXGISwapChain> &swapchain) {
    DXGI_SWAP_CHAIN_DESC desc = {};
    desc.BufferCount = bufferCount;
    desc.BufferDesc.Width = static_cast<UINT>(width);
    desc.BufferDesc.Height = static_cast<UINT>(height);
    desc.BufferDesc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    desc.OutputWindow = hwnd;
    desc.SampleDesc.Count = 1;
    desc.Windowed = TRUE;
    desc.SwapEffect = effect;
    D3D_FEATURE_LEVEL level;
    D3D_DRIVER_TYPE driverType = adapter ? D3D_DRIVER_TYPE_UNKNOWN : D3D_DRIVER_TYPE_HARDWARE;
    return D3D11CreateDeviceAndSwapChain(adapter, driverType, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
                                         nullptr, 0, D3D11_SDK_VERSION, &desc, swapchain.GetAddressOf(),
                                         device.GetAddressOf(), &level, context.GetAddressOf());
}

static bool initViewerGpu(HWND hwnd) {
    RECT rc;
    GetClientRect(hwnd, &rc);
    int width = std::max(1, static_cast<int>(rc.right - rc.left));
    int height = std::max(1, static_cast<int>(rc.bottom - rc.top));

    ComPtr<IDXGIAdapter> preferred = pickHighPerformanceAdapter();
    HRESULT hr = E_FAIL;
    if (preferred) {
        hr = createViewerDeviceAndSwapChain(preferred.Get(), hwnd, width, height,
                                            DXGI_SWAP_EFFECT_FLIP_DISCARD, 2,
                                            g_gpu.device, g_gpu.context, g_gpu.swapchain);
    }
    if (FAILED(hr)) {
        g_gpu.device.Reset();
        g_gpu.context.Reset();
        g_gpu.swapchain.Reset();
        hr = createViewerDeviceAndSwapChain(nullptr, hwnd, width, height,
                                            DXGI_SWAP_EFFECT_FLIP_DISCARD, 2,
                                            g_gpu.device, g_gpu.context, g_gpu.swapchain);
    }
    if (FAILED(hr)) {
        g_gpu.device.Reset();
        g_gpu.context.Reset();
        g_gpu.swapchain.Reset();
        hr = createViewerDeviceAndSwapChain(nullptr, hwnd, width, height,
                                            DXGI_SWAP_EFFECT_DISCARD, 1,
                                            g_gpu.device, g_gpu.context, g_gpu.swapchain);
    }
    if (FAILED(hr)) return false;
    g_gpu.clientW = width;
    g_gpu.clientH = height;

    ComPtr<ID3D11Texture2D> backbuffer;
    hr = g_gpu.swapchain->GetBuffer(0, __uuidof(ID3D11Texture2D),
                                    reinterpret_cast<void **>(backbuffer.GetAddressOf()));
    if (FAILED(hr)) return false;
    hr = g_gpu.device->CreateRenderTargetView(backbuffer.Get(), nullptr, &g_gpu.backbufferRtv);
    if (FAILED(hr)) return false;

    ComPtr<ID3DBlob> vsBlob = compileShader(kViewerVertexShader, "VSMain", "vs_5_0");
    ComPtr<ID3DBlob> uyvyBlob = compileShader(kViewerUyvyShader, "PSMain", "ps_5_0");
    ComPtr<ID3DBlob> presentBlob = compileShader(kViewerPresentShader, "PSMain", "ps_5_0");
    if (FAILED(g_gpu.device->CreateVertexShader(vsBlob->GetBufferPointer(), vsBlob->GetBufferSize(), nullptr, &g_gpu.vs)) ||
        FAILED(g_gpu.device->CreatePixelShader(uyvyBlob->GetBufferPointer(), uyvyBlob->GetBufferSize(), nullptr, &g_gpu.psUyvyToRgb)) ||
        FAILED(g_gpu.device->CreatePixelShader(presentBlob->GetBufferPointer(), presentBlob->GetBufferSize(), nullptr, &g_gpu.psPresent))) {
        return false;
    }

    D3D11_SAMPLER_DESC samplerDesc = {};
    samplerDesc.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    samplerDesc.AddressU = D3D11_TEXTURE_ADDRESS_CLAMP;
    samplerDesc.AddressV = D3D11_TEXTURE_ADDRESS_CLAMP;
    samplerDesc.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    samplerDesc.MaxLOD = D3D11_FLOAT32_MAX;
    if (FAILED(g_gpu.device->CreateSamplerState(&samplerDesc, &g_gpu.linearSampler))) return false;

    D3D11_RASTERIZER_DESC rasterDesc = {};
    rasterDesc.FillMode = D3D11_FILL_SOLID;
    rasterDesc.CullMode = D3D11_CULL_NONE;
    rasterDesc.DepthClipEnable = TRUE;
    if (FAILED(g_gpu.device->CreateRasterizerState(&rasterDesc, &g_gpu.rasterizer))) return false;
    return true;
}

static bool ensureUyvyTexture(int widthBytes, int height) {
    if (g_gpu.uyvyTex && g_gpu.uyvyW == widthBytes && g_gpu.uyvyH == height) return true;
    g_gpu.uyvySrv.Reset();
    g_gpu.uyvyTex.Reset();
    D3D11_TEXTURE2D_DESC desc = {};
    desc.Width = static_cast<UINT>(widthBytes);
    desc.Height = static_cast<UINT>(height);
    desc.MipLevels = 1;
    desc.ArraySize = 1;
    desc.Format = DXGI_FORMAT_R8_UINT;
    desc.SampleDesc.Count = 1;
    desc.Usage = D3D11_USAGE_DEFAULT;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    if (FAILED(g_gpu.device->CreateTexture2D(&desc, nullptr, &g_gpu.uyvyTex))) return false;
    D3D11_SHADER_RESOURCE_VIEW_DESC srvDesc = {};
    srvDesc.Format = DXGI_FORMAT_R8_UINT;
    srvDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
    srvDesc.Texture2D.MostDetailedMip = 0;
    srvDesc.Texture2D.MipLevels = 1;
    if (FAILED(g_gpu.device->CreateShaderResourceView(g_gpu.uyvyTex.Get(), &srvDesc, &g_gpu.uyvySrv))) return false;
    g_gpu.uyvyW = widthBytes;
    g_gpu.uyvyH = height;
    return true;
}

static bool ensureBgraTexture(int width, int height) {
    if (g_gpu.bgraTex && g_gpu.bgraW == width && g_gpu.bgraH == height) return true;
    if (!createUploadTexture(width, height, g_gpu.bgraTex, g_gpu.bgraSrv)) return false;
    g_gpu.bgraW = width;
    g_gpu.bgraH = height;
    return true;
}

static bool ensureConvertedTexture(int width, int height) {
    if (g_gpu.convertedTex && g_gpu.convertedW == width && g_gpu.convertedH == height) return true;
    g_gpu.convertedSrv.Reset();
    g_gpu.convertedRtv.Reset();
    g_gpu.convertedTex.Reset();
    D3D11_TEXTURE2D_DESC desc = {};
    desc.Width = static_cast<UINT>(width);
    desc.Height = static_cast<UINT>(height);
    desc.MipLevels = 1;
    desc.ArraySize = 1;
    desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.Usage = D3D11_USAGE_DEFAULT;
    desc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    if (FAILED(g_gpu.device->CreateTexture2D(&desc, nullptr, &g_gpu.convertedTex))) return false;
    if (FAILED(g_gpu.device->CreateRenderTargetView(g_gpu.convertedTex.Get(), nullptr, &g_gpu.convertedRtv))) return false;
    if (FAILED(g_gpu.device->CreateShaderResourceView(g_gpu.convertedTex.Get(), nullptr, &g_gpu.convertedSrv))) return false;
    g_gpu.convertedW = width;
    g_gpu.convertedH = height;
    return true;
}

static bool resizeViewerSwapChain() {
    RECT rc;
    GetClientRect(g_viewer.hwnd, &rc);
    int cw = static_cast<int>(rc.right - rc.left);
    int ch = static_cast<int>(rc.bottom - rc.top);
    if (cw <= 0 || ch <= 0) return false;
    if (cw != g_gpu.clientW || ch != g_gpu.clientH) {
        g_gpu.context->OMSetRenderTargets(0, nullptr, nullptr);
        g_gpu.backbufferRtv.Reset();
        g_gpu.context->Flush();
        HRESULT hr = g_gpu.swapchain->ResizeBuffers(0, static_cast<UINT>(cw), static_cast<UINT>(ch),
                                                    DXGI_FORMAT_UNKNOWN, 0);
        if (FAILED(hr)) return false;
        ComPtr<ID3D11Texture2D> backbuffer;
        hr = g_gpu.swapchain->GetBuffer(0, __uuidof(ID3D11Texture2D),
                                        reinterpret_cast<void **>(backbuffer.GetAddressOf()));
        if (FAILED(hr)) return false;
        hr = g_gpu.device->CreateRenderTargetView(backbuffer.Get(), nullptr, &g_gpu.backbufferRtv);
        if (FAILED(hr)) return false;
        g_gpu.clientW = cw;
        g_gpu.clientH = ch;
        g_viewer.overlayDirty.store(true);
        g_viewer.hintDirty.store(true);
    }
    return true;
}

static bool prepareViewerVideoTexture(const NDIlib_video_frame_v2_t &video,
                                      ID3D11ShaderResourceView **outSrv) {
    int width = video.xres;
    int height = video.yres;
    ID3D11DeviceContext *ctx = g_gpu.context.Get();
    if (video.FourCC == NDIlib_FourCC_video_type_UYVY || video.FourCC == NDIlib_FourCC_video_type_UYVA) {
        int stride = video.line_stride_in_bytes > 0 ? video.line_stride_in_bytes : width * 2;
        if (stride < width * 2) return false;
        if (!ensureUyvyTexture(stride, height)) return false;
        if (!ensureConvertedTexture(width, height)) return false;
        ctx->UpdateSubresource(g_gpu.uyvyTex.Get(), 0, nullptr, video.p_data, static_cast<UINT>(stride), 0);

        ID3D11RenderTargetView *rtv = g_gpu.convertedRtv.Get();
        ctx->OMSetRenderTargets(1, &rtv, nullptr);
        D3D11_VIEWPORT vp = {0.0f, 0.0f, static_cast<float>(width), static_cast<float>(height), 0.0f, 1.0f};
        ctx->RSSetViewports(1, &vp);
        ID3D11ShaderResourceView *srvs[1] = {g_gpu.uyvySrv.Get()};
        ctx->PSSetShaderResources(0, 1, srvs);
        ctx->PSSetShader(g_gpu.psUyvyToRgb.Get(), nullptr, 0);
        ctx->Draw(3, 0);
        ID3D11ShaderResourceView *nullSrv[1] = {nullptr};
        ctx->PSSetShaderResources(0, 1, nullSrv);
        *outSrv = g_gpu.convertedSrv.Get();
        g_gpu.lastSourceSrv = *outSrv;
        g_gpu.lastSourceW = width;
        g_gpu.lastSourceH = height;
        return true;
    }
    if (video.FourCC == NDIlib_FourCC_video_type_BGRA || video.FourCC == NDIlib_FourCC_video_type_BGRX) {
        int stride = video.line_stride_in_bytes > 0 ? video.line_stride_in_bytes : width * 4;
        if (stride < width * 4) return false;
        if (!ensureBgraTexture(width, height)) return false;
        ctx->UpdateSubresource(g_gpu.bgraTex.Get(), 0, nullptr, video.p_data, static_cast<UINT>(stride), 0);
        *outSrv = g_gpu.bgraSrv.Get();
        g_gpu.lastSourceSrv = *outSrv;
        g_gpu.lastSourceW = width;
        g_gpu.lastSourceH = height;
        return true;
    }
    return false;
}

static bool updateOverlayTexture(int cw, int ch) {
    if (!g_gpu.overlayTex || g_gpu.overlayW != cw || g_gpu.overlayH != 40) {
        if (!createUploadTexture(cw, 40, g_gpu.overlayTex, g_gpu.overlaySrv)) return false;
        g_gpu.overlayW = cw;
        g_gpu.overlayH = 40;
        g_viewer.overlayDirty.store(true);
    }
    if (!g_viewer.overlayDirty.exchange(false)) return true;
    BITMAPINFO bmi = {};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = cw;
    bmi.bmiHeader.biHeight = -40;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;
    void *bits = nullptr;
    HBITMAP bitmap = CreateDIBSection(nullptr, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!bitmap || !bits) return false;
    HDC dc = CreateCompatibleDC(nullptr);
    HGDIOBJ old = SelectObject(dc, bitmap);
    drawOverlay(dc, cw, ch);
    GdiFlush();
    g_gpu.context->UpdateSubresource(g_gpu.overlayTex.Get(), 0, nullptr, bits, static_cast<UINT>(cw * 4), 0);
    SelectObject(dc, old);
    DeleteDC(dc);
    DeleteObject(bitmap);
    return true;
}

static const wchar_t *hudButtonTooltip(int index) {
    bool alwaysOnTop = g_viewer.alwaysOnTop.load();
    bool fullscreenMode = g_viewer.fullscreenMode.load();
    bool audioMuted = g_viewer.audioMuted.load();
    bool maximized = g_viewer.maximizedMode;
    switch (index) {
    case 0: return L"Minimizar";
    case 1: return maximized ? L"Restaurar tamaño" : L"Maximizar";
    case 2: return alwaysOnTop ? L"Dejar de mantener siempre visible" : L"Mantener siempre visible";
    case 3: return fullscreenMode ? L"Salir de pantalla completa" : L"Pantalla completa";
    case 4: return L"Reconectar a la fuente";
    case 5: return audioMuted ? L"Activar audio" : L"Silenciar audio";
    case 6: return L"Cerrar";
    default: return L"";
    }
}

static bool updateTooltipTexture(const std::wstring &text) {
    if (!g_gpu.device || text.empty()) return false;
    const int tooltipH = 28;
    HDC measureDC = CreateCompatibleDC(nullptr);
    if (!measureDC) return false;
    HGDIOBJ oldMeasureFont = SelectObject(measureDC, GetStockObject(DEFAULT_GUI_FONT));
    SIZE textSize = {};
    GetTextExtentPoint32W(measureDC, text.c_str(), static_cast<int>(text.size()), &textSize);
    SelectObject(measureDC, oldMeasureFont);
    DeleteDC(measureDC);
    int tooltipW = std::max(64, static_cast<int>(textSize.cx) + 24);
    if (!g_gpu.tooltipTex || g_gpu.tooltipW != tooltipW) {
        if (!createUploadTexture(tooltipW, tooltipH, g_gpu.tooltipTex, g_gpu.tooltipSrv)) return false;
        g_gpu.tooltipW = tooltipW;
        g_gpu.tooltipText.clear();
    }
    if (g_gpu.tooltipText == text) return true;
    BITMAPINFO bmi = {};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = tooltipW;
    bmi.bmiHeader.biHeight = -tooltipH;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;
    void *bits = nullptr;
    HBITMAP bitmap = CreateDIBSection(nullptr, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!bitmap || !bits) return false;
    HDC dc = CreateCompatibleDC(nullptr);
    if (!dc) {
        DeleteObject(bitmap);
        return false;
    }
    HGDIOBJ old = SelectObject(dc, bitmap);
    RECT r = {0, 0, tooltipW, tooltipH};
    HBRUSH bg = CreateSolidBrush(RGB(28, 31, 43));
    FillRect(dc, &r, bg);
    DeleteObject(bg);
    HPEN border = CreatePen(PS_SOLID, 1, RGB(64, 72, 96));
    HGDIOBJ oldPen = SelectObject(dc, border);
    HGDIOBJ oldBrush = SelectObject(dc, GetStockObject(NULL_BRUSH));
    Rectangle(dc, 0, 0, tooltipW, tooltipH);
    SelectObject(dc, oldBrush);
    SelectObject(dc, oldPen);
    DeleteObject(border);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, RGB(240, 242, 248));
    HGDIOBJ oldf = SelectObject(dc, GetStockObject(DEFAULT_GUI_FONT));
    DrawTextW(dc, text.c_str(), -1, &r, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    SelectObject(dc, oldf);
    GdiFlush();
    g_gpu.context->UpdateSubresource(g_gpu.tooltipTex.Get(), 0, nullptr, bits, static_cast<UINT>(tooltipW * 4), 0);
    SelectObject(dc, old);
    DeleteDC(dc);
    DeleteObject(bitmap);
    g_gpu.tooltipText = text;
    return true;
}

static bool updateHintTexture() {
    const int hintW = 360;
    const int hintH = 34;
    if (!g_gpu.hintTex) {
        if (!createUploadTexture(hintW, hintH, g_gpu.hintTex, g_gpu.hintSrv)) return false;
        g_viewer.hintDirty.store(true);
    }
    if (!g_viewer.hintDirty.exchange(false) && g_gpu.hintValid) return true;
    BITMAPINFO bmi = {};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = hintW;
    bmi.bmiHeader.biHeight = -hintH;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;
    void *bits = nullptr;
    HBITMAP bitmap = CreateDIBSection(nullptr, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!bitmap || !bits) return false;
    HDC dc = CreateCompatibleDC(nullptr);
    HGDIOBJ old = SelectObject(dc, bitmap);
    RECT r = {0, 0, hintW, hintH};
    HBRUSH hb = CreateSolidBrush(RGB(12, 13, 18));
    FillRect(dc, &r, hb);
    DeleteObject(hb);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, RGB(240, 242, 248));
    HGDIOBJ oldf = SelectObject(dc, GetStockObject(DEFAULT_GUI_FONT));
    DrawTextW(dc, L"Para salir de pantalla completa, pulsa Esc", -1, &r, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    SelectObject(dc, oldf);
    GdiFlush();
    g_gpu.context->UpdateSubresource(g_gpu.hintTex.Get(), 0, nullptr, bits, static_cast<UINT>(hintW * 4), 0);
    SelectObject(dc, old);
    DeleteDC(dc);
    DeleteObject(bitmap);
    g_gpu.hintValid = true;
    return true;
}

static bool updateNoticeTexture() {
    const int w = 320;
    const int h = 42;
    if (!g_gpu.noticeTex) {
        if (!createUploadTexture(w, h, g_gpu.noticeTex, g_gpu.noticeSrv)) return false;
        g_gpu.noticeValid = false;
    }
    if (g_gpu.noticeValid) return true;
    BITMAPINFO bmi = {};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = w;
    bmi.bmiHeader.biHeight = -h;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;
    void *bits = nullptr;
    HBITMAP bitmap = CreateDIBSection(nullptr, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!bitmap || !bits) return false;
    HDC dc = CreateCompatibleDC(nullptr);
    HGDIOBJ old = SelectObject(dc, bitmap);
    RECT r = {0, 0, w, h};
    HBRUSH hb = CreateSolidBrush(RGB(12, 13, 18));
    FillRect(dc, &r, hb);
    DeleteObject(hb);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, RGB(240, 242, 248));
    HGDIOBJ oldf = SelectObject(dc, GetStockObject(DEFAULT_GUI_FONT));
    DrawTextW(dc, L"Reconectando con la transmisión…", -1, &r, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    SelectObject(dc, oldf);
    GdiFlush();
    g_gpu.context->UpdateSubresource(g_gpu.noticeTex.Get(), 0, nullptr, bits, static_cast<UINT>(w * 4), 0);
    SelectObject(dc, old);
    DeleteDC(dc);
    DeleteObject(bitmap);
    g_gpu.noticeValid = true;
    return true;
}

static bool updateDonationTexture(int width) {
    const int height = 72;
    if (!g_gpu.donationTex || g_gpu.donationW != width) {
        if (!createUploadTexture(width, height, g_gpu.donationTex, g_gpu.donationSrv)) return false;
        g_gpu.donationW = width;
        g_gpu.donationValid = false;
    }
    if (g_gpu.donationValid) return true;

    BITMAPINFO bmi = {};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = width;
    bmi.bmiHeader.biHeight = -height;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;
    void *bits = nullptr;
    HBITMAP bitmap = CreateDIBSection(nullptr, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!bitmap || !bits) return false;
    HDC dc = CreateCompatibleDC(nullptr);
    HGDIOBJ oldBitmap = SelectObject(dc, bitmap);
    HBRUSH cardBrush = CreateSolidBrush(RGB(12, 13, 18));
    HPEN cardPen = CreatePen(PS_SOLID, 1, RGB(44, 48, 58));
    HGDIOBJ oldBrush = SelectObject(dc, cardBrush);
    HGDIOBJ oldPen = SelectObject(dc, cardPen);
    RoundRect(dc, 0, 0, width, height, 18, 18);
    SelectObject(dc, oldBrush);
    SelectObject(dc, oldPen);
    DeleteObject(cardBrush);
    DeleteObject(cardPen);

    SetBkMode(dc, TRANSPARENT);
    HPEN giftPen = CreatePen(PS_SOLID, 2, RGB(70, 165, 255));
    oldPen = SelectObject(dc, giftPen);
    oldBrush = SelectObject(dc, GetStockObject(HOLLOW_BRUSH));
    Rectangle(dc, 18, 34, 40, 54);
    MoveToEx(dc, 18, 41, nullptr);
    LineTo(dc, 40, 41);
    MoveToEx(dc, 29, 34, nullptr);
    LineTo(dc, 29, 54);
    Ellipse(dc, 20, 25, 30, 35);
    Ellipse(dc, 29, 25, 39, 35);
    SelectObject(dc, oldBrush);
    SelectObject(dc, oldPen);
    DeleteObject(giftPen);

    HFONT titleFont = CreateFontW(-16, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                                  OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
    HFONT bodyFont = CreateFontW(-12, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                                 OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
    HFONT buttonFont = CreateFontW(-13, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                                   OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
    HGDIOBJ oldFont = SelectObject(dc, titleFont);
    SetTextColor(dc, RGB(245, 247, 251));
    RECT button = {width - 104, 20, width - 18, 52};
    RECT title = {54, 10, button.left - 10, 32};
    DrawTextW(dc, L"GDW Mirror es gratis", -1, &title, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    SelectObject(dc, bodyFont);
    SetTextColor(dc, RGB(178, 184, 196));
    RECT subtitle = {54, 34, button.left - 10, 56};
    DrawTextW(dc, L"Si te sirve, puedes apoyar el desarrollo", -1, &subtitle,
              DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

    HBRUSH buttonBrush = CreateSolidBrush(RGB(74, 163, 247));
    HPEN buttonPen = CreatePen(PS_SOLID, 1, RGB(74, 163, 247));
    oldBrush = SelectObject(dc, buttonBrush);
    oldPen = SelectObject(dc, buttonPen);
    RoundRect(dc, button.left, button.top, button.right, button.bottom, 14, 14);
    SelectObject(dc, oldBrush);
    SelectObject(dc, oldPen);
    DeleteObject(buttonBrush);
    DeleteObject(buttonPen);
    SelectObject(dc, buttonFont);
    SetTextColor(dc, RGB(12, 20, 32));
    DrawTextW(dc, L"Apoyar", -1, &button, DT_CENTER | DT_VCENTER | DT_SINGLELINE);

    SelectObject(dc, oldFont);
    DeleteObject(titleFont);
    DeleteObject(bodyFont);
    DeleteObject(buttonFont);
    GdiFlush();
    g_gpu.context->UpdateSubresource(g_gpu.donationTex.Get(), 0, nullptr, bits, static_cast<UINT>(width * 4), 0);
    SelectObject(dc, oldBitmap);
    DeleteDC(dc);
    DeleteObject(bitmap);
    g_gpu.donationValid = true;
    return true;
}

static int viewerHoveredButtonAtCursor() {
    if (!g_viewer.hwnd) return -1;
    POINT cursor = {};
    if (!GetCursorPos(&cursor)) return -1;
    if (!ScreenToClient(g_viewer.hwnd, &cursor)) return -1;
    std::lock_guard<std::mutex> lock(g_viewer.mutex);
    for (int i = 0; i < 7; i++) {
        RECT r = g_viewer.overlayButtons[i];
        if (r.right > r.left && r.bottom > r.top && PtInRect(&r, cursor)) return i;
    }
    return -1;
}

static bool renderViewerFrame(const NDIlib_video_frame_v2_t *video) {
    if (!g_gpu.device) return false;
    if (!resizeViewerSwapChain()) return false;
    ID3D11DeviceContext *ctx = g_gpu.context.Get();
    ctx->IASetInputLayout(nullptr);
    ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx->RSSetState(g_gpu.rasterizer.Get());
    ctx->VSSetShader(g_gpu.vs.Get(), nullptr, 0);

    ID3D11ShaderResourceView *sourceSrv = nullptr;
    int sourceWidth = 0;
    int sourceHeight = 0;
    if (video) {
        if (!prepareViewerVideoTexture(*video, &sourceSrv) || !sourceSrv) return false;
        sourceWidth = video->xres;
        sourceHeight = video->yres;
    } else {
        sourceSrv = g_gpu.lastSourceSrv;
        sourceWidth = g_gpu.lastSourceW;
        sourceHeight = g_gpu.lastSourceH;
        if (!sourceSrv || sourceWidth <= 0 || sourceHeight <= 0) return false;
    }

    int cw = g_gpu.clientW;
    int ch = g_gpu.clientH;
    ID3D11RenderTargetView *rtv = g_gpu.backbufferRtv.Get();
    ctx->OMSetRenderTargets(1, &rtv, nullptr);
    const float black[4] = {0.0f, 0.0f, 0.0f, 1.0f};
    ctx->ClearRenderTargetView(rtv, black);

    double scale = std::min(static_cast<double>(cw) / sourceWidth, static_cast<double>(ch) / sourceHeight);
    double dw = sourceWidth * scale;
    double dh = sourceHeight * scale;
    double dx = (cw - dw) / 2.0;
    double dy = (ch - dh) / 2.0;
    // Evita una línea negra de 1 px por el redondeo a píxeles enteros cuando la ventana ya respeta el aspecto.
    if (cw - dw <= 1.5) { dx = 0.0; dw = cw; }
    if (ch - dh <= 1.5) { dy = 0.0; dh = ch; }
    D3D11_VIEWPORT vp = {static_cast<float>(dx), static_cast<float>(dy),
                         static_cast<float>(dw), static_cast<float>(dh), 0.0f, 1.0f};
    ctx->RSSetViewports(1, &vp);
    ctx->PSSetShader(g_gpu.psPresent.Get(), nullptr, 0);
    ID3D11SamplerState *samplers[1] = {g_gpu.linearSampler.Get()};
    ctx->PSSetSamplers(0, 1, samplers);
    ID3D11ShaderResourceView *srvs[1] = {sourceSrv};
    ctx->PSSetShaderResources(0, 1, srvs);
    ctx->Draw(3, 0);

    if (g_viewer.overlayVisible.load()) {
        if (updateOverlayTexture(cw, ch)) {
            D3D11_VIEWPORT overlayVp = {0.0f, 0.0f, static_cast<float>(cw), 40.0f, 0.0f, 1.0f};
            ctx->RSSetViewports(1, &overlayVp);
            ID3D11ShaderResourceView *overlaySrvs[1] = {g_gpu.overlaySrv.Get()};
            ctx->PSSetShaderResources(0, 1, overlaySrvs);
            ctx->Draw(3, 0);
            int hovered = viewerHoveredButtonAtCursor();
            if (g_viewer.hoveredButton.exchange(hovered) != hovered) {
                g_viewer.overlayDirty.store(true);
            }
            if (hovered >= 0 && hovered < 7) {
                RECT hoveredRect = {};
                {
                    std::lock_guard<std::mutex> lock(g_viewer.mutex);
                    hoveredRect = g_viewer.overlayButtons[hovered];
                }
                if (hoveredRect.right > hoveredRect.left) {
                    std::wstring tip = hudButtonTooltip(hovered);
                    if (!tip.empty() && updateTooltipTexture(tip)) {
                        int tipW = g_gpu.tooltipW;
                        const int tipH = 28;
                        int tipX = static_cast<int>(hoveredRect.left) +
                                   (static_cast<int>(hoveredRect.right - hoveredRect.left) - tipW) / 2;
                        tipX = std::max(0, std::min(tipX, std::max(0, cw - tipW)));
                        const int tipY = 44;
                        if (cw >= tipW && ch >= tipY + tipH) {
                            D3D11_VIEWPORT tipVp = {static_cast<float>(tipX), static_cast<float>(tipY),
                                                    static_cast<float>(tipW), static_cast<float>(tipH), 0.0f, 1.0f};
                            ctx->RSSetViewports(1, &tipVp);
                            ID3D11ShaderResourceView *tipSrvs[1] = {g_gpu.tooltipSrv.Get()};
                            ctx->PSSetShaderResources(0, 1, tipSrvs);
                            ctx->Draw(3, 0);
                        }
                    }
                }
            }
        }
    }
    if (g_viewer.fullscreenHintVisible.load()) {
        if (updateHintTexture()) {
            D3D11_VIEWPORT hintVp = {static_cast<float>(cw / 2 - 180), static_cast<float>(ch - 70), 360.0f, 34.0f, 0.0f, 1.0f};
            ctx->RSSetViewports(1, &hintVp);
            ID3D11ShaderResourceView *hintSrvs[1] = {g_gpu.hintSrv.Get()};
            ctx->PSSetShaderResources(0, 1, hintSrvs);
            ctx->Draw(3, 0);
        }
    }
    if (g_viewer.reconnectNotice.load()) {
        if (updateNoticeTexture()) {
            D3D11_VIEWPORT noticeVp = {static_cast<float>(cw / 2 - 160), static_cast<float>(ch / 2 - 21), 320.0f, 42.0f, 0.0f, 1.0f};
            ctx->RSSetViewports(1, &noticeVp);
            ID3D11ShaderResourceView *noticeSrvs[1] = {g_gpu.noticeSrv.Get()};
            ctx->PSSetShaderResources(0, 1, noticeSrvs);
            ctx->Draw(3, 0);
        }
    }
    if (GetTickCount64() < g_viewer.donationUntilMs.load()) {
        int bannerWidth = std::min(460, cw - 24);
        int bannerHeight = 72;
        if (bannerWidth >= 260 && ch >= bannerHeight + 16 && updateDonationTexture(bannerWidth)) {
            int bannerX = (cw - bannerWidth) / 2;
            ULONGLONG elapsed = GetTickCount64() - g_viewer.donationStartedMs.load();
            int bob = static_cast<int>(std::lround(2.0 * std::sin(elapsed / 220.0)));
            int bannerY = std::max(8, ch - bannerHeight - 20 + bob);
            RECT button = {bannerX + bannerWidth - 104, bannerY + 20,
                           bannerX + bannerWidth - 18, bannerY + 52};
            {
                std::lock_guard<std::mutex> lock(g_viewer.mutex);
                g_viewer.donationButton = button;
            }
            D3D11_VIEWPORT donationVp = {static_cast<float>(bannerX), static_cast<float>(bannerY),
                                         static_cast<float>(bannerWidth), static_cast<float>(bannerHeight), 0.0f, 1.0f};
            ctx->RSSetViewports(1, &donationVp);
            ID3D11ShaderResourceView *donationSrvs[1] = {g_gpu.donationSrv.Get()};
            ctx->PSSetShaderResources(0, 1, donationSrvs);
            ctx->Draw(3, 0);
        }
    } else {
        std::lock_guard<std::mutex> lock(g_viewer.mutex);
        g_viewer.donationButton = {};
    }
    ID3D11ShaderResourceView *nullSrv[1] = {nullptr};
    ctx->PSSetShaderResources(0, 1, nullSrv);
    g_gpu.swapchain->Present(0, 0);
    return true;
}

static void renderNoticeOnly() {
    if (!g_gpu.device || !g_gpu.swapchain) return;
    if (!resizeViewerSwapChain()) return;
    ID3D11DeviceContext *ctx = g_gpu.context.Get();
    ctx->IASetInputLayout(nullptr);
    ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx->RSSetState(g_gpu.rasterizer.Get());
    ctx->VSSetShader(g_gpu.vs.Get(), nullptr, 0);
    int cw = g_gpu.clientW;
    int ch = g_gpu.clientH;
    ID3D11RenderTargetView *rtv = g_gpu.backbufferRtv.Get();
    ctx->OMSetRenderTargets(1, &rtv, nullptr);
    const float black[4] = {0.0f, 0.0f, 0.0f, 1.0f};
    ctx->ClearRenderTargetView(rtv, black);
    ctx->PSSetShader(g_gpu.psPresent.Get(), nullptr, 0);
    ID3D11SamplerState *samplers[1] = {g_gpu.linearSampler.Get()};
    ctx->PSSetSamplers(0, 1, samplers);
    if (g_gpu.lastSourceSrv && g_gpu.lastSourceW > 0 && g_gpu.lastSourceH > 0) {
        double scale = std::min(static_cast<double>(cw) / g_gpu.lastSourceW, static_cast<double>(ch) / g_gpu.lastSourceH);
        int dw = std::max(1, static_cast<int>(g_gpu.lastSourceW * scale + 0.5));
        int dh = std::max(1, static_cast<int>(g_gpu.lastSourceH * scale + 0.5));
        D3D11_VIEWPORT vp = {static_cast<float>((cw - dw) / 2), static_cast<float>((ch - dh) / 2),
                             static_cast<float>(dw), static_cast<float>(dh), 0.0f, 1.0f};
        ctx->RSSetViewports(1, &vp);
        ID3D11ShaderResourceView *srvs[1] = {g_gpu.lastSourceSrv};
        ctx->PSSetShaderResources(0, 1, srvs);
        ctx->Draw(3, 0);
    }
    if (updateNoticeTexture()) {
        D3D11_VIEWPORT vp = {static_cast<float>(cw / 2 - 160), static_cast<float>(ch / 2 - 21), 320.0f, 42.0f, 0.0f, 1.0f};
        ctx->RSSetViewports(1, &vp);
        ID3D11ShaderResourceView *noticeSrvs[1] = {g_gpu.noticeSrv.Get()};
        ctx->PSSetShaderResources(0, 1, noticeSrvs);
        ctx->Draw(3, 0);
    }
    ID3D11ShaderResourceView *nullSrv[1] = {nullptr};
    ctx->PSSetShaderResources(0, 1, nullSrv);
    g_gpu.swapchain->Present(0, 0);
}

static void CALLBACK waveOutCallback(HWAVEOUT, UINT msg, DWORD_PTR, DWORD_PTR param1, DWORD_PTR) {
    if (msg == WOM_DONE) {
        std::lock_guard<std::mutex> lock(g_viewer.waveMutex);
        g_viewer.waveDone.push_back(reinterpret_cast<WAVEHDR *>(param1));
    }
}

static void drainWaveDone() {
    std::deque<WAVEHDR *> done;
    {
        std::lock_guard<std::mutex> lock(g_viewer.waveMutex);
        done.swap(g_viewer.waveDone);
    }
    for (WAVEHDR *header : done) {
        if (g_viewer.waveOut) waveOutUnprepareHeader(g_viewer.waveOut, header, sizeof(WAVEHDR));
        delete[] header->lpData;
        delete header;
    }
}

static void playNdiAudio(const NDIlib_audio_frame_v2_t &audio) {
    if (g_viewer.audioMuted.load() || !audio.p_data || audio.no_samples <= 0 || audio.no_channels <= 0 || audio.sample_rate <= 0) return;
    drainWaveDone();
    if (!g_viewer.waveOut || g_viewer.waveRate != audio.sample_rate) {
        if (g_viewer.waveOut) {
            waveOutReset(g_viewer.waveOut);
            waveOutClose(g_viewer.waveOut);
            g_viewer.waveOut = nullptr;
        }
        WAVEFORMATEX fmt = {};
        fmt.wFormatTag = WAVE_FORMAT_PCM;
        fmt.nChannels = 2;
        fmt.nSamplesPerSec = static_cast<DWORD>(audio.sample_rate);
        fmt.wBitsPerSample = 16;
        fmt.nBlockAlign = 4;
        fmt.nAvgBytesPerSec = static_cast<DWORD>(audio.sample_rate) * 4;
        if (waveOutOpen(&g_viewer.waveOut, WAVE_MAPPER, &fmt, reinterpret_cast<DWORD_PTR>(waveOutCallback), 0, CALLBACK_FUNCTION) != MMSYSERR_NOERROR) {
            g_viewer.waveOut = nullptr;
            return;
        }
        g_viewer.waveRate = audio.sample_rate;
    }
    int samples = audio.no_samples;
    int channels = audio.no_channels;
    int strideFloats = audio.channel_stride_in_bytes / static_cast<int>(sizeof(float));
    const float *base = audio.p_data;
    const float *srcL = base;
    const float *srcR = base + (channels > 1 ? strideFloats : 0);
    int16_t *pcm = new int16_t[static_cast<size_t>(samples) * 2];
    for (int i = 0; i < samples; i++) {
        float l = std::max(-1.0f, std::min(1.0f, srcL[i]));
        float r = std::max(-1.0f, std::min(1.0f, srcR[i]));
        pcm[i * 2] = static_cast<int16_t>(l * 32767.0f);
        pcm[i * 2 + 1] = static_cast<int16_t>(r * 32767.0f);
    }
    WAVEHDR *header = new WAVEHDR();
    std::memset(header, 0, sizeof(WAVEHDR));
    header->lpData = reinterpret_cast<LPSTR>(pcm);
    header->dwBufferLength = static_cast<DWORD>(static_cast<size_t>(samples) * 2 * sizeof(int16_t));
    if (waveOutPrepareHeader(g_viewer.waveOut, header, sizeof(WAVEHDR)) != MMSYSERR_NOERROR ||
        waveOutWrite(g_viewer.waveOut, header, sizeof(WAVEHDR)) != MMSYSERR_NOERROR) {
        delete[] pcm;
        delete header;
    }
}

static void resetViewerAudio() {
    if (g_viewer.waveOut) {
        waveOutReset(g_viewer.waveOut);
        drainWaveDone();
        waveOutClose(g_viewer.waveOut);
        g_viewer.waveOut = nullptr;
    }
    drainWaveDone();
    g_viewer.waveRate = 0;
    {
        std::lock_guard<std::mutex> lock(g_viewer.mutex);
        g_viewer.hasAudio = false;
    }
}

static NDIlib_recv_instance_t openViewerReceiver(const std::string &name, const std::string &url) {
    NDIlib_recv_create_v3_t settings;
    std::memset(&settings, 0, sizeof(settings));
    settings.source_to_connect_to.p_ndi_name = name.empty() ? nullptr : name.c_str();
    settings.source_to_connect_to.p_url_address = url.empty() ? nullptr : url.c_str();
    settings.color_format = NDIlib_recv_color_format_UYVY_BGRA;
    settings.bandwidth = NDIlib_recv_bandwidth_highest;
    settings.allow_video_fields = true;
    settings.p_ndi_recv_name = "GDW Mirror Visitor";
    return NDIlib_recv_create_v3(&settings);
}

static std::string viewerNetworkSummary() {
    DWORD ifIndex = 0;
    MIB_IPFORWARDROW route;
    std::memset(&route, 0, sizeof(route));
    if (GetBestRoute(0, 0, &route) == NO_ERROR && route.dwForwardIfIndex != 0) {
        ifIndex = route.dwForwardIfIndex;
    }
    PMIB_IF_TABLE2 table = nullptr;
    if (GetIfTable2(&table) != NO_ERROR || !table) return "Red desconocida";
    std::string result = "Red desconocida";
    for (ULONG i = 0; i < table->NumEntries; i++) {
        MIB_IF_ROW2 &row = table->Table[i];
        if (row.OperStatus != IfOperStatusUp) continue;
        if (ifIndex != 0 && row.InterfaceIndex != ifIndex) continue;
        if (row.Type == IF_TYPE_SOFTWARE_LOOPBACK) continue;
        bool wifi = row.Type == IF_TYPE_IEEE80211;
        bool ethernet = row.Type == IF_TYPE_ETHERNET_CSMACD;
        if (!wifi && !ethernet) continue;
        unsigned long long speed = row.ReceiveLinkSpeed > 0 ? row.ReceiveLinkSpeed : row.TransmitLinkSpeed;
        long long mbps = static_cast<long long>((speed + 500000ULL) / 1000000ULL);
        result = std::string(wifi ? "Wi-Fi" : "Ethernet") + " · " + std::to_string(mbps) + " Mbps";
        break;
    }
    FreeMibTable(table);
    return result;
}

static bool updateEndedTexture() {
    const int w = 640;
    const int h = 220;
    if (!g_gpu.endedTex) {
        if (!createUploadTexture(w, h, g_gpu.endedTex, g_gpu.endedSrv)) return false;
        g_gpu.endedValid = false;
    }
    if (g_gpu.endedValid) return true;
    BITMAPINFO bmi = {};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = w;
    bmi.bmiHeader.biHeight = -h;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;
    void *bits = nullptr;
    HBITMAP bitmap = CreateDIBSection(nullptr, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!bitmap || !bits) return false;
    HDC dc = CreateCompatibleDC(nullptr);
    HGDIOBJ old = SelectObject(dc, bitmap);
    RECT full = {0, 0, w, h};
    HBRUSH bg = CreateSolidBrush(RGB(8, 9, 13));
    FillRect(dc, &full, bg);
    DeleteObject(bg);
    SetBkMode(dc, TRANSPARENT);
    HFONT logoFont = CreateFontW(-38, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                                 OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
    HFONT msgFont = CreateFontW(-20, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                                OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
    HFONT hintFont = CreateFontW(-16, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                                 OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
    SetTextColor(dc, RGB(255, 255, 255));
    RECT logoRect = {0, 20, w, 80};
    HGDIOBJ prevFont = SelectObject(dc, logoFont);
    DrawTextW(dc, L"GDW Mirror", -1, &logoRect, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    SetTextColor(dc, RGB(225, 229, 238));
    RECT msgRect = {0, 86, w, 132};
    SelectObject(dc, msgFont);
    DrawTextW(dc, L"La conexión con la transmisión ya no existe", -1, &msgRect, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    RECT hintRect = {0, 146, w, 184};
    SelectObject(dc, hintFont);
    SetTextColor(dc, RGB(150, 158, 172));
    DrawTextW(dc, L"Pulsa Esc para cerrar", -1, &hintRect, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    SelectObject(dc, prevFont);
    DeleteObject(logoFont);
    DeleteObject(msgFont);
    DeleteObject(hintFont);
    GdiFlush();
    g_gpu.context->UpdateSubresource(g_gpu.endedTex.Get(), 0, nullptr, bits, static_cast<UINT>(w * 4), 0);
    SelectObject(dc, old);
    DeleteDC(dc);
    DeleteObject(bitmap);
    g_gpu.endedValid = true;
    return true;
}

static void renderEndedFrame() {
    if (!g_gpu.device || !g_gpu.swapchain) return;
    if (!resizeViewerSwapChain()) return;
    ID3D11DeviceContext *ctx = g_gpu.context.Get();
    ctx->IASetInputLayout(nullptr);
    ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx->RSSetState(g_gpu.rasterizer.Get());
    ctx->VSSetShader(g_gpu.vs.Get(), nullptr, 0);
    int cw = g_gpu.clientW;
    int ch = g_gpu.clientH;
    ID3D11RenderTargetView *rtv = g_gpu.backbufferRtv.Get();
    ctx->OMSetRenderTargets(1, &rtv, nullptr);
    const float black[4] = {0.0f, 0.0f, 0.0f, 1.0f};
    ctx->ClearRenderTargetView(rtv, black);
    ctx->PSSetShader(g_gpu.psPresent.Get(), nullptr, 0);
    ID3D11SamplerState *samplers[1] = {g_gpu.linearSampler.Get()};
    ctx->PSSetSamplers(0, 1, samplers);
    if (updateEndedTexture()) {
        double scale = std::min({1.0, (cw - 40.0) / 640.0, (ch - 40.0) / 220.0});
        if (scale < 0.2) scale = 0.2;
        float dw = static_cast<float>(640 * scale);
        float dh = static_cast<float>(220 * scale);
        D3D11_VIEWPORT vp = {static_cast<float>((cw - dw) / 2), static_cast<float>((ch - dh) / 2), dw, dh, 0.0f, 1.0f};
        ctx->RSSetViewports(1, &vp);
        ID3D11ShaderResourceView *srvs[1] = {g_gpu.endedSrv.Get()};
        ctx->PSSetShaderResources(0, 1, srvs);
        ctx->Draw(3, 0);
    }
    ID3D11ShaderResourceView *nullSrv[1] = {nullptr};
    ctx->PSSetShaderResources(0, 1, nullSrv);
    g_gpu.swapchain->Present(0, 0);
}

static void startViewerReceive(const std::string &name, const std::string &url, bool showDonationBanner) {
    std::string currentUrl = url;
    int frames = 0;
    auto lastStats = std::chrono::steady_clock::now();
    NDIlib_find_instance_t sourceFinder = nullptr;
    if (!name.empty()) {
        NDIlib_find_create_t findSettings;
        std::memset(&findSettings, 0, sizeof(findSettings));
        findSettings.show_local_sources = false;
        sourceFinder = NDIlib_find_create_v2(&findSettings);
    }
    auto sourceExists = [&]() -> bool {
        if (!sourceFinder) return true;
        uint32_t count = 0;
        const NDIlib_source_t *sources = NDIlib_find_get_current_sources(sourceFinder, &count);
        for (uint32_t i = 0; i < count; i++) {
            if (sources[i].p_ndi_name && name == sources[i].p_ndi_name) return true;
        }
        return false;
    };
    bool missing = false;
    std::chrono::steady_clock::time_point missingSince;
    std::chrono::milliseconds retryDelay(1000);
    bool donationShown = !showDonationBanner;
    int lastAspectWidth = 0;
    int lastAspectHeight = 0;
    auto waitBeforeRetry = [&]() {
        auto remaining = retryDelay;
        const auto sleepSlice = std::chrono::milliseconds(100);
        while (remaining.count() > 0 && !g_viewer.closing.load() && !g_viewer.reconnectRequested.load()) {
            auto slice = std::min(remaining, sleepSlice);
            std::this_thread::sleep_for(slice);
            remaining -= slice;
        }
        retryDelay = std::min(retryDelay * 2, std::chrono::milliseconds(15000));
    };
    for (; !g_viewer.closing.load();) {
        if (g_viewer.reconnectRequested.exchange(false)) {
            retryDelay = std::chrono::milliseconds(1000);
            missing = false;
            g_viewer.ended.store(false);
            g_viewer.reconnectNotice.store(true);
            resetViewerAudio();
            renderNoticeOnly();
            emitJson("{\"type\":\"status\",\"state\":\"reconnecting\"}");
        }
        if (sourceFinder) {
            if (sourceExists()) {
                if (missing && g_viewer.ended.exchange(false)) {
                    g_viewer.reconnectNotice.store(true);
                    renderNoticeOnly();
                    emitJson("{\"type\":\"status\",\"state\":\"reconnecting\"}");
                }
                missing = false;
            } else {
                auto now = std::chrono::steady_clock::now();
                if (!missing) {
                    missing = true;
                    missingSince = now;
                } else if (std::chrono::duration<double>(now - missingSince).count() > 5.0 &&
                           !g_viewer.ended.exchange(true)) {
                    if (!g_viewer.initialFramePresented.exchange(true)) {
                        SendMessageA(g_viewer.hwnd, WM_GDW_FIRST_FRAME, 0, 0);
                    }
                    g_viewer.reconnectNotice.store(false);
                    emitJson("{\"type\":\"status\",\"state\":\"ended\"}");
                    renderEndedFrame();
                }
                waitBeforeRetry();
                continue;
            }
        }
        g_viewer.reconnectNotice.store(true);
        NDIlib_recv_instance_t recv = openViewerReceiver(name, currentUrl);
        if (!recv) {
            if (!g_viewer.initialFramePresented.exchange(true)) {
                SendMessageA(g_viewer.hwnd, WM_GDW_FIRST_FRAME, 0, 0);
            }
            renderNoticeOnly();
            emitJson("{\"type\":\"status\",\"state\":\"reconnecting\"}");
            waitBeforeRetry();
            currentUrl.clear();
            continue;
        }
        auto lastVideo = std::chrono::steady_clock::now();
        auto lastSourceCheck = lastVideo;
        bool firstVideoThisConnection = false;
        frames = 0;
        double renderMsSum = 0;
        int renderSamples = 0;
        double captureMsSum = 0;
        int captureSamples = 0;
        double sourceFps = 0;
        lastStats = std::chrono::steady_clock::now();
        bool endedThisConnection = false;
        for (; !g_viewer.closing.load();) {
            if (g_viewer.reconnectRequested.load()) break;
            NDIlib_video_frame_v2_t video;
            NDIlib_audio_frame_v2_t audio;
            NDIlib_metadata_frame_t metadata;
            std::memset(&video, 0, sizeof(video));
            std::memset(&audio, 0, sizeof(audio));
            std::memset(&metadata, 0, sizeof(metadata));
            auto captureStart = std::chrono::steady_clock::now();
            int captureTimeout = GetTickCount64() < g_viewer.donationUntilMs.load() ? 16 : 200;
            NDIlib_frame_type_e type = NDIlib_recv_capture_v2(recv, &video, &audio, &metadata, captureTimeout);
            auto captureEnd = std::chrono::steady_clock::now();
            double captureMs = std::chrono::duration<double, std::milli>(captureEnd - captureStart).count();
            if (std::chrono::duration<double>(captureEnd - lastVideo).count() > 15.0) break;
            if (sourceFinder && std::chrono::duration<double>(captureEnd - lastSourceCheck).count() >= 1.0) {
                lastSourceCheck = captureEnd;
                if (!sourceExists()) {
                    if (!missing) {
                        missing = true;
                        missingSince = captureEnd;
                    } else if (std::chrono::duration<double>(captureEnd - missingSince).count() > 5.0 &&
                               !g_viewer.ended.exchange(true)) {
                        g_viewer.reconnectNotice.store(false);
                        emitJson("{\"type\":\"status\",\"state\":\"ended\"}");
                        renderEndedFrame();
                        endedThisConnection = true;
                        break;
                    }
                } else {
                    missing = false;
                }
            }
            if (type == NDIlib_frame_type_error) break;
            if (type == NDIlib_frame_type_video) {
                captureMsSum += captureMs;
                captureSamples++;
                if (video.frame_rate_D > 0 && video.frame_rate_N > 0) {
                    sourceFps = static_cast<double>(video.frame_rate_N) / video.frame_rate_D;
                }
                lastVideo = std::chrono::steady_clock::now();
                int frameW = video.xres;
                int frameH = video.yres;
                if (!firstVideoThisConnection) {
                    firstVideoThisConnection = true;
                    retryDelay = std::chrono::milliseconds(1000);
                    missing = false;
                    g_viewer.ended.store(false);
                    if (!donationShown) {
                        ULONGLONG now = GetTickCount64();
                        g_viewer.donationStartedMs.store(now);
                        g_viewer.donationUntilMs.store(now + kDonationBannerDurationMs);
                        donationShown = true;
                    }
                    g_viewer.reconnectNotice.store(false);
                    emitJson("{\"type\":\"status\",\"state\":\"connected\"}");
                }
                if (!g_viewer.initialFramePresented.exchange(true)) {
                    lastAspectWidth = frameW;
                    lastAspectHeight = frameH;
                    SendMessageA(g_viewer.hwnd, WM_GDW_FIRST_FRAME, static_cast<WPARAM>(frameW),
                                 static_cast<LPARAM>(frameH));
                } else if (frameW > 0 && frameH > 0) {
                    bool aspectChanged = lastAspectWidth <= 0 || lastAspectHeight <= 0;
                    if (!aspectChanged) {
                        double previousAspect = static_cast<double>(lastAspectWidth) / static_cast<double>(lastAspectHeight);
                        double currentAspect = static_cast<double>(frameW) / static_cast<double>(frameH);
                        aspectChanged = std::abs(currentAspect - previousAspect) > 0.002;
                    }
                    if (aspectChanged) {
                        lastAspectWidth = frameW;
                        lastAspectHeight = frameH;
                        PostMessageA(g_viewer.hwnd, WM_GDW_VIDEO_RESIZE, static_cast<WPARAM>(frameW),
                                     static_cast<LPARAM>(frameH));
                    }
                }
                auto renderStart = std::chrono::steady_clock::now();
                bool rendered = video.p_data && frameW > 0 && frameH > 0 &&
                                !g_viewer.interactiveMove.load() && renderViewerFrame(&video);
                auto renderEnd = std::chrono::steady_clock::now();
                renderMsSum += std::chrono::duration<double, std::milli>(renderEnd - renderStart).count();
                renderSamples++;
                if (rendered) {
                    {
                        std::lock_guard<std::mutex> lock(g_viewer.mutex);
                        g_viewer.statsWidth = frameW;
                        g_viewer.statsHeight = frameH;
                    }
                    frames++;
                }
                NDIlib_recv_free_video_v2(recv, &video);
                auto now = std::chrono::steady_clock::now();
                double elapsed = std::chrono::duration<double>(now - lastStats).count();
                if (elapsed >= 1.0) {
                    double fps = frames / elapsed;
                    bool hasAudio = false;
                    {
                        std::lock_guard<std::mutex> lock(g_viewer.mutex);
                        g_viewer.statsFps = fps;
                        g_viewer.statsWidth = frameW;
                        g_viewer.statsHeight = frameH;
                        hasAudio = g_viewer.hasAudio;
                    }
                    if (g_viewer.overlayVisible.load()) g_viewer.overlayDirty.store(true);
                    NDIlib_recv_queue_t queueInfo;
                    std::memset(&queueInfo, 0, sizeof(queueInfo));
                    NDIlib_recv_get_queue(recv, &queueInfo);
                    double avgRenderMs = renderSamples > 0 ? renderMsSum / renderSamples : 0.0;
                    double avgCaptureMs = captureSamples > 0 ? captureMsSum / captureSamples : 0.0;
                    std::string netSummary = viewerNetworkSummary();
                    {
                        std::lock_guard<std::mutex> lock(g_viewer.mutex);
                        g_viewer.statsRenderMs = avgRenderMs;
                        g_viewer.statsCaptureMs = avgCaptureMs;
                        g_viewer.statsSourceFps = sourceFps;
                        g_viewer.statsQueue = queueInfo.video_frames;
                        g_viewer.statsNetwork = netSummary;
                    }
                    char buffer[640];
                    std::snprintf(buffer, sizeof(buffer),
                                  "{\"type\":\"stats\",\"fps\":%.1f,\"width\":%d,\"height\":%d,\"audio\":%s,\"renderMs\":%.2f,\"captureMs\":%.2f,\"sourceFps\":%.1f,\"queue\":%d,\"network\":\"%s\"}",
                                  fps, frameW, frameH, hasAudio ? "true" : "false", avgRenderMs, avgCaptureMs, sourceFps, queueInfo.video_frames, jsonEscape(netSummary).c_str());
                    emitJson(buffer);
                    frames = 0;
                    renderMsSum = 0;
                    renderSamples = 0;
                    captureMsSum = 0;
                    captureSamples = 0;
                    lastStats = now;
                }
            } else if (type == NDIlib_frame_type_audio) {
                {
                    std::lock_guard<std::mutex> lock(g_viewer.mutex);
                    g_viewer.hasAudio = true;
                }
                playNdiAudio(audio);
                NDIlib_recv_free_audio_v2(recv, &audio);
            } else if (type == NDIlib_frame_type_metadata) {
                NDIlib_recv_free_metadata(recv, &metadata);
            } else {
                auto now = std::chrono::steady_clock::now();
                if (std::chrono::duration<double>(now - lastVideo).count() > 4.0) break;
            }
            if (type != NDIlib_frame_type_video && g_viewer.donationRefresh.exchange(false) &&
                !g_viewer.interactiveMove.load()) {
                renderViewerFrame(nullptr);
            }
        }
        NDIlib_recv_destroy(recv);
        if (g_viewer.closing.load()) break;
        if (g_viewer.reconnectRequested.load()) continue;
        if (endedThisConnection) continue;
        g_viewer.reconnectNotice.store(true);
        renderNoticeOnly();
        emitJson("{\"type\":\"status\",\"state\":\"reconnecting\"}");
        currentUrl.clear();
        if (!sourceFinder || sourceExists()) waitBeforeRetry();
    }
    if (sourceFinder) NDIlib_find_destroy(sourceFinder);
}

static void drawHudIcon(HDC dc, int index, const RECT &r, bool maximized, bool fullscreenMode,
                        bool audioMuted, COLORREF background) {
    int cx = (r.left + r.right) / 2;
    int cy = (r.top + r.bottom) / 2;
    const COLORREF iconColor = RGB(245, 247, 251);
    HPEN pen = CreatePen(PS_SOLID, 2, iconColor);
    HBRUSH iconBrush = CreateSolidBrush(iconColor);
    HBRUSH bgBrush = CreateSolidBrush(background);
    HGDIOBJ oldPen = SelectObject(dc, pen);
    HGDIOBJ oldBrush = SelectObject(dc, GetStockObject(NULL_BRUSH));
    auto line = [&](int x1, int y1, int x2, int y2) {
        MoveToEx(dc, x1, y1, nullptr);
        LineTo(dc, x2, y2);
    };
    switch (index) {
    case 0: // Minimizar
        line(cx - 5, cy + 4, cx + 5, cy + 4);
        break;
    case 1: // Maximizar / Restaurar
        if (!maximized) {
            Rectangle(dc, cx - 6, cy - 6, cx + 6, cy + 6);
            line(cx - 6, cy - 3, cx + 5, cy - 3);
        } else {
            Rectangle(dc, cx - 6, cy - 6, cx + 2, cy + 2);
            RECT hole = {cx - 1, cy - 2, cx + 6, cy + 6};
            FillRect(dc, &hole, bgBrush);
            Rectangle(dc, cx - 1, cy - 2, cx + 6, cy + 6);
        }
        break;
    case 2: { // Siempre visible (chincheta)
        POINT head[4] = {{cx - 4, cy - 6}, {cx + 4, cy - 6}, {cx + 2, cy - 1}, {cx - 2, cy - 1}};
        SelectObject(dc, iconBrush);
        Polygon(dc, head, 4);
        SelectObject(dc, GetStockObject(NULL_BRUSH));
        line(cx - 5, cy + 1, cx + 5, cy + 1);
        line(cx, cy + 1, cx, cy + 7);
        break;
    }
    case 3: // Pantalla completa
        if (!fullscreenMode) {
            line(cx - 6, cy - 2, cx - 6, cy - 6);
            line(cx - 6, cy - 6, cx - 2, cy - 6);
            line(cx + 2, cy - 6, cx + 6, cy - 6);
            line(cx + 6, cy - 6, cx + 6, cy - 2);
            line(cx - 6, cy + 2, cx - 6, cy + 6);
            line(cx - 6, cy + 6, cx - 2, cy + 6);
            line(cx + 2, cy + 6, cx + 6, cy + 6);
            line(cx + 6, cy + 6, cx + 6, cy + 2);
        } else {
            // Cuatro flechas hacia dentro para indicar salida de pantalla completa.
            line(cx - 6, cy - 6, cx - 2, cy - 2);
            line(cx - 2, cy - 2, cx - 5, cy - 2);
            line(cx - 2, cy - 2, cx - 2, cy - 5);
            line(cx + 6, cy - 6, cx + 2, cy - 2);
            line(cx + 2, cy - 2, cx + 5, cy - 2);
            line(cx + 2, cy - 2, cx + 2, cy - 5);
            line(cx - 6, cy + 6, cx - 2, cy + 2);
            line(cx - 2, cy + 2, cx - 5, cy + 2);
            line(cx - 2, cy + 2, cx - 2, cy + 5);
            line(cx + 6, cy + 6, cx + 2, cy + 2);
            line(cx + 2, cy + 2, cx + 5, cy + 2);
            line(cx + 2, cy + 2, cx + 2, cy + 5);
        }
        break;
    case 4: { // Reconectar
        const double pi = 3.14159265358979323846;
        const int count = 24;
        POINT pts[count];
        for (int i = 0; i < count; i++) {
            double angle = (30.0 + (300.0 - 30.0) * static_cast<double>(i) / static_cast<double>(count - 1)) * pi / 180.0;
            pts[i].x = cx + static_cast<LONG>(std::lround(5.5 * std::cos(angle)));
            pts[i].y = cy + static_cast<LONG>(std::lround(5.5 * std::sin(angle)));
        }
        Polyline(dc, pts, count);
        double endAngle = 300.0 * pi / 180.0;
        double ex = 5.5 * std::cos(endAngle);
        double ey = 5.5 * std::sin(endAngle);
        double tx = -std::sin(endAngle);
        double ty = std::cos(endAngle);
        double nx = -ty;
        double ny = tx;
        POINT tri[3] = {
            {cx + static_cast<LONG>(std::lround(ex + tx * 2.5)),
             cy + static_cast<LONG>(std::lround(ey + ty * 2.5))},
            {cx + static_cast<LONG>(std::lround(ex - tx * 2.0 + nx * 2.8)),
             cy + static_cast<LONG>(std::lround(ey - ty * 2.0 + ny * 2.8))},
            {cx + static_cast<LONG>(std::lround(ex - tx * 2.0 - nx * 2.8)),
             cy + static_cast<LONG>(std::lround(ey - ty * 2.0 - ny * 2.8))}
        };
        SelectObject(dc, iconBrush);
        Polygon(dc, tri, 3);
        SelectObject(dc, GetStockObject(NULL_BRUSH));
        break;
    }
    case 5: { // Silenciar / activar audio
        POINT speaker[6] = {
            {cx - 6, cy - 2}, {cx - 4, cy - 2}, {cx - 1, cy - 5},
            {cx - 1, cy + 5}, {cx - 4, cy + 2}, {cx - 6, cy + 2}
        };
        SelectObject(dc, iconBrush);
        Polygon(dc, speaker, 6);
        SelectObject(dc, GetStockObject(NULL_BRUSH));
        if (!audioMuted) {
            const double pi = 3.14159265358979323846;
            const double radii[2] = {3.0, 5.5};
            for (double radius : radii) {
                POINT wave[7] = {};
                for (int i = 0; i < 7; i++) {
                    double angle = (-45.0 + 90.0 * static_cast<double>(i) / 6.0) * pi / 180.0;
                    wave[i].x = cx - 1 + static_cast<LONG>(std::lround(radius * std::cos(angle)));
                    wave[i].y = cy + static_cast<LONG>(std::lround(radius * std::sin(angle)));
                }
                Polyline(dc, wave, 7);
            }
        } else {
            line(cx + 1, cy - 5, cx + 6, cy + 5);
        }
        break;
    }
    case 6: // Cerrar
        line(cx - 5, cy - 5, cx + 5, cy + 5);
        line(cx + 5, cy - 5, cx - 5, cy + 5);
        break;
    default:
        break;
    }
    SelectObject(dc, oldBrush);
    SelectObject(dc, oldPen);
    DeleteObject(bgBrush);
    DeleteObject(iconBrush);
    DeleteObject(pen);
}

static void drawOverlay(HDC dc, int cw, int ch) {
    const int barHeight = 40;
    const int buttonCount = 7;
    RECT bar = {0, 0, cw, barHeight};
    HBRUSH barBrush = CreateSolidBrush(RGB(20, 22, 30));
    FillRect(dc, &bar, barBrush);
    DeleteObject(barBrush);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, RGB(240, 242, 248));
    HGDIOBJ oldFont = SelectObject(dc, GetStockObject(DEFAULT_GUI_FONT));
    if (g_viewer.icon) DrawIconEx(dc, 10, 8, g_viewer.icon, 24, 24, 0, nullptr, DI_NORMAL);
    bool alwaysOnTop = g_viewer.alwaysOnTop.load();
    bool fullscreenMode = g_viewer.fullscreenMode.load();
    bool audioMuted = g_viewer.audioMuted.load();
    bool maximized = g_viewer.maximizedMode;
    int hoveredIndex = g_viewer.hoveredButton.load();

    int widths[buttonCount] = {};
    for (int i = 0; i < buttonCount; i++) widths[i] = 30;
    auto setWidth = [&](const int *indices, int count) {
        int total = 0;
        for (int i = 0; i < count; i++) total += widths[indices[i]] + (i > 0 ? 6 : 0);
        return total;
    };
    const int allButtons[7] = {0, 1, 2, 3, 4, 5, 6};
    const int compactButtons[5] = {0, 1, 4, 5, 6};
    const int minimalButtons[3] = {0, 1, 6};
    const int fallbackOrder[7] = {0, 1, 6, 5, 4, 2, 3};
    const int inset = 12;
    const int available = std::max(0, cw - inset * 2);
    int visible[7] = {};
    int visibleCount = 0;
    if (setWidth(allButtons, 7) <= available) {
        for (int i = 0; i < 7; i++) visible[visibleCount++] = i;
    } else if (setWidth(compactButtons, 5) <= available) {
        for (int i = 0; i < 5; i++) visible[visibleCount++] = compactButtons[i];
    } else if (setWidth(minimalButtons, 3) <= available) {
        for (int i = 0; i < 3; i++) visible[visibleCount++] = minimalButtons[i];
    } else {
        bool chosen[7] = {};
        for (int k = 0; k < 7; k++) {
            int candidate = fallbackOrder[k];
            int total = 0;
            int count = 0;
            for (int i = 0; i < 7; i++) {
                if (chosen[i] || i == candidate) {
                    total += widths[i] + (count > 0 ? 6 : 0);
                    count++;
                }
            }
            if (total <= available) chosen[candidate] = true;
        }
        for (int i = 0; i < 7; i++) {
            if (chosen[i]) visible[visibleCount++] = i;
        }
    }
    int rowTotal = 0;
    for (int k = 0; k < visibleCount; k++) {
        rowTotal += widths[visible[k]] + (k > 0 ? 6 : 0);
    }

    int statsWidth = 0;
    int statsHeight = 0;
    int statsFps = 0;
    bool hasAudio = false;
    std::string statsNetwork;
    {
        std::lock_guard<std::mutex> lock(g_viewer.mutex);
        statsWidth = g_viewer.statsWidth;
        statsHeight = g_viewer.statsHeight;
        statsFps = static_cast<int>(g_viewer.statsFps + 0.5);
        hasAudio = g_viewer.hasAudio;
        statsNetwork = g_viewer.statsNetwork;
    }
    std::string info = std::to_string(statsWidth) + "x" + std::to_string(statsHeight) + " · " +
                       std::to_string(statsFps) + " fps" +
                       (hasAudio ? " · audio" : "") +
                       (statsNetwork.empty() ? "" : " · " + statsNetwork);
    std::wstring titleW = utf8ToWide(g_viewer.sourceName);
    std::wstring infoW = utf8ToWide(info);

    int buttonsRight = cw - inset;
    int buttonsLeft = buttonsRight - rowTotal;
    int labelsStart = 40;
    int labelsEnd = visibleCount > 0 ? buttonsLeft - 8 : cw - inset;
    int leftWidth = std::max(0, labelsEnd - labelsStart);
    RECT titleRect = {};
    RECT infoRect = {};
    bool drawTitle = false;
    bool drawInfo = false;
    if (leftWidth >= 150) {
        SIZE titleSize = {};
        GetTextExtentPoint32W(dc, titleW.c_str(), static_cast<int>(titleW.size()), &titleSize);
        int titleWidth = std::min(static_cast<int>(titleSize.cx), std::max(60, static_cast<int>(leftWidth * 0.45)));
        int infoWidth = std::max(0, leftWidth - titleWidth - 8);
        titleRect = {labelsStart, 0, labelsStart + titleWidth, barHeight};
        infoRect = {titleRect.right + 8, 0, titleRect.right + 8 + infoWidth, barHeight};
        drawTitle = titleWidth > 0;
        drawInfo = infoWidth > 0;
    } else if (leftWidth >= 70) {
        titleRect = {labelsStart, 0, labelsStart + leftWidth, barHeight};
        drawTitle = true;
    } else if (leftWidth >= 40) {
        infoRect = {labelsStart, 0, labelsStart + leftWidth, barHeight};
        drawInfo = true;
    }
    if (drawTitle) {
        DrawTextW(dc, titleW.c_str(), -1, &titleRect, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    }
    if (drawInfo) {
        DrawTextW(dc, infoW.c_str(), -1, &infoRect, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    }

    RECT buttons[buttonCount] = {};
    int x = buttonsLeft;
    for (int k = 0; k < visibleCount; k++) {
        int i = visible[k];
        RECT r = {x, 6, x + widths[i], barHeight - 6};
        buttons[i] = r;
        bool active = (i == 2 && alwaysOnTop) || (i == 3 && fullscreenMode) || (i == 5 && audioMuted);
        bool hovered = (i == hoveredIndex);
        COLORREF bgColor = active ? RGB(37, 99, 235) : hovered ? RGB(58, 67, 92) : RGB(40, 46, 62);
        HBRUSH b = CreateSolidBrush(bgColor);
        FillRect(dc, &r, b);
        DeleteObject(b);
        drawHudIcon(dc, i, r, maximized, fullscreenMode, audioMuted, bgColor);
        x += widths[i] + 6;
    }
    {
        std::lock_guard<std::mutex> lock(g_viewer.mutex);
        for (int i = 0; i < buttonCount; i++) g_viewer.overlayButtons[i] = buttons[i];
    }
    SelectObject(dc, oldFont);
    SetTextColor(dc, RGB(0, 0, 0));
}

static RECT viewerWorkArea(HWND hwnd) {
    HMONITOR monitor = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
    MONITORINFO info = {};
    info.cbSize = sizeof(info);
    if (monitor && GetMonitorInfoA(monitor, &info)) return info.rcWork;
    RECT work = {};
    SystemParametersInfoA(SPI_GETWORKAREA, 0, &work, 0);
    return work;
}

static void applyViewerClientSize(HWND hwnd, const RECT &work, int clientW, int clientH, int centerX, int centerY) {
    if (clientW <= 0 || clientH <= 0) return;
    RECT wr = {};
    RECT cr = {};
    GetWindowRect(hwnd, &wr);
    GetClientRect(hwnd, &cr);
    int borderW = std::max(0, static_cast<int>((wr.right - wr.left) - (cr.right - cr.left)));
    int borderH = std::max(0, static_cast<int>((wr.bottom - wr.top) - (cr.bottom - cr.top)));
    int outerW = clientW + borderW;
    int outerH = clientH + borderH;
    int workW = static_cast<int>(work.right - work.left);
    int workH = static_cast<int>(work.bottom - work.top);
    int x = centerX - outerW / 2;
    int y = centerY - outerH / 2;
    if (outerW <= workW) x = std::max(static_cast<int>(work.left), std::min(x, static_cast<int>(work.right) - outerW));
    else x = static_cast<int>(work.left);
    if (outerH <= workH) y = std::max(static_cast<int>(work.top), std::min(y, static_cast<int>(work.bottom) - outerH));
    else y = static_cast<int>(work.top);
    SetWindowPos(hwnd, nullptr, x, y, outerW, outerH, SWP_NOZORDER | SWP_NOACTIVATE);
}

static void sizeWindowForFirstFrame(HWND hwnd, int frameWidth, int frameHeight) {
    if (frameWidth <= 0 || frameHeight <= 0) return;
    RECT work = viewerWorkArea(hwnd);
    int workW = std::max(1, static_cast<int>(work.right - work.left));
    int workH = std::max(1, static_cast<int>(work.bottom - work.top));
    double maxW = workW * 0.85;
    double maxH = workH * 0.85;
    double scale = std::min({1.0, maxW / frameWidth, maxH / frameHeight});
    int clientW = std::max(1, static_cast<int>(std::lround(frameWidth * scale)));
    int clientH = std::max(1, static_cast<int>(std::lround(frameHeight * scale)));
    applyViewerClientSize(hwnd, work, clientW, clientH, work.left + workW / 2, work.top + workH / 2);
}

static void sizeWindowForAspectChange(HWND hwnd, int frameWidth, int frameHeight) {
    if (frameWidth <= 0 || frameHeight <= 0 || IsIconic(hwnd)) return;
    double aspect = static_cast<double>(frameWidth) / static_cast<double>(frameHeight);
    RECT work = viewerWorkArea(hwnd);
    int workW = std::max(1, static_cast<int>(work.right - work.left));
    int workH = std::max(1, static_cast<int>(work.bottom - work.top));
    RECT wr = {};
    RECT cr = {};
    GetWindowRect(hwnd, &wr);
    GetClientRect(hwnd, &cr);
    int borderH = std::max(0, static_cast<int>((wr.bottom - wr.top) - (cr.bottom - cr.top)));
    if (g_viewer.maximizedMode) {
        int clientW = workW;
        int clientH = std::max(1, static_cast<int>(std::lround(clientW / aspect)));
        if (clientH > workH) {
            clientH = workH;
            clientW = std::max(1, static_cast<int>(std::lround(clientH * aspect)));
        }
        applyViewerClientSize(hwnd, work, clientW, clientH, work.left + workW / 2, work.top + workH / 2);
        return;
    }
    int clientH = std::max(1, static_cast<int>(wr.bottom - wr.top) - borderH);
    int clientW = std::max(1, static_cast<int>(std::lround(clientH * aspect)));
    if (clientW > workW) {
        clientW = workW;
        clientH = std::max(1, static_cast<int>(std::lround(clientW / aspect)));
    }
    if (clientH > workH) {
        clientH = workH;
        clientW = std::max(1, static_cast<int>(std::lround(clientH * aspect)));
    }
    int centerX = static_cast<int>(wr.left + (wr.right - wr.left) / 2);
    int centerY = static_cast<int>(wr.top + (wr.bottom - wr.top) / 2);
    applyViewerClientSize(hwnd, work, clientW, clientH, centerX, centerY);
}

static void toggleMaximizeWindow(HWND hwnd) {
    if (g_viewer.fullscreenMode.load()) return;
    if (g_viewer.maximizedMode) {
        RECT &r = g_viewer.savedMaxRect;
        SetWindowPos(hwnd, g_viewer.alwaysOnTop.load() ? HWND_TOPMOST : HWND_NOTOPMOST, r.left, r.top,
                     r.right - r.left, r.bottom - r.top, SWP_FRAMECHANGED);
        g_viewer.maximizedMode = false;
    } else {
        GetWindowRect(hwnd, &g_viewer.savedMaxRect);
        int frameWidth = 0;
        int frameHeight = 0;
        {
            std::lock_guard<std::mutex> lock(g_viewer.mutex);
            frameWidth = g_viewer.statsWidth;
            frameHeight = g_viewer.statsHeight;
        }
        if (frameWidth > 0 && frameHeight > 0) {
            RECT work = viewerWorkArea(hwnd);
            int workW = std::max(1, static_cast<int>(work.right - work.left));
            int workH = std::max(1, static_cast<int>(work.bottom - work.top));
            double aspect = static_cast<double>(frameWidth) / static_cast<double>(frameHeight);
            int clientW = workW;
            int clientH = std::max(1, static_cast<int>(std::lround(clientW / aspect)));
            if (clientH > workH) {
                clientH = workH;
                clientW = std::max(1, static_cast<int>(std::lround(clientH * aspect)));
            }
            applyViewerClientSize(hwnd, work, clientW, clientH, work.left + workW / 2, work.top + workH / 2);
            g_viewer.maximizedMode = true;
        }
    }
    g_viewer.overlayDirty.store(true);
}

static void toggleAlwaysOnTopWindow(HWND hwnd) {
    bool next = !g_viewer.alwaysOnTop.load();
    g_viewer.alwaysOnTop.store(next);
    g_viewer.overlayDirty.store(true);
    SetWindowPos(hwnd, next ? HWND_TOPMOST : HWND_NOTOPMOST, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
}

static void toggleFullscreenWindow(HWND hwnd) {
    if (!g_viewer.fullscreenMode.load()) {
        GetWindowRect(hwnd, &g_viewer.savedWindowRect);
        HMONITOR monitor = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
        MONITORINFO info;
        info.cbSize = sizeof(info);
        if (GetMonitorInfoA(monitor, &info)) {
            SetWindowPos(hwnd, g_viewer.alwaysOnTop.load() ? HWND_TOPMOST : HWND_NOTOPMOST,
                         info.rcMonitor.left, info.rcMonitor.top,
                         info.rcMonitor.right - info.rcMonitor.left, info.rcMonitor.bottom - info.rcMonitor.top,
                         SWP_FRAMECHANGED);
            g_viewer.fullscreenMode.store(true);
            g_viewer.overlayVisible.store(false);
            g_viewer.hoveredButton.store(-1);
            g_viewer.fullscreenHintVisible.store(true);
            g_viewer.hintDirty.store(true);
            g_viewer.overlayDirty.store(true);
            SetTimer(hwnd, 2, 3200, nullptr);
        }
    } else {
        RECT &r = g_viewer.savedWindowRect;
        SetWindowPos(hwnd, g_viewer.alwaysOnTop.load() ? HWND_TOPMOST : HWND_NOTOPMOST, r.left, r.top,
                     r.right - r.left, r.bottom - r.top, SWP_FRAMECHANGED);
        g_viewer.fullscreenMode.store(false);
        g_viewer.fullscreenHintVisible.store(false);
        g_viewer.overlayDirty.store(true);
        g_viewer.hintDirty.store(true);
        KillTimer(hwnd, 2);
        if (g_viewer.pendingResizeWidth > 0 && g_viewer.pendingResizeHeight > 0) {
            int frameWidth = g_viewer.pendingResizeWidth;
            int frameHeight = g_viewer.pendingResizeHeight;
            g_viewer.pendingResizeWidth = 0;
            g_viewer.pendingResizeHeight = 0;
            sizeWindowForAspectChange(hwnd, frameWidth, frameHeight);
        }
    }
}

static void requestViewerReconnect() {
    g_viewer.reconnectRequested.store(true);
    g_viewer.ended.store(false);
    g_viewer.reconnectNotice.store(true);
    g_viewer.overlayDirty.store(true);
}

static void showViewerContextMenu(HWND hwnd) {
    HMENU menu = CreatePopupMenu();
    if (!menu) return;
    AppendMenuA(menu, MF_STRING | (g_viewer.alwaysOnTop.load() ? MF_CHECKED : 0), 1, "Siempre visible\tT");
    AppendMenuA(menu, MF_STRING | (g_viewer.fullscreenMode.load() ? MF_CHECKED : 0), 2, "Pantalla completa\tF");
    AppendMenuA(menu, MF_STRING | (g_viewer.audioMuted.load() ? MF_CHECKED : 0), 4, "Silenciar audio\tM");
    AppendMenuA(menu, MF_STRING, 5, "Reconectar\tR");
    AppendMenuA(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuA(menu, MF_STRING, 3, "Cerrar\tEsc");
    POINT pt;
    GetCursorPos(&pt);
    SetForegroundWindow(hwnd);
    int choice = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTBUTTON, pt.x, pt.y, 0, hwnd, nullptr);
    DestroyMenu(menu);
    if (choice == 1) toggleAlwaysOnTopWindow(hwnd);
    else if (choice == 2) toggleFullscreenWindow(hwnd);
    else if (choice == 4) { g_viewer.audioMuted.store(!g_viewer.audioMuted.load()); g_viewer.overlayDirty.store(true); }
    else if (choice == 5) requestViewerReconnect();
    else if (choice == 3) DestroyWindow(hwnd);
}

static LRESULT CALLBACK viewerWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_ERASEBKGND:
        return 1;
    case WM_NCCALCSIZE:
        return 0;
    case WM_NCPAINT:
        return 0;
    case WM_NCACTIVATE:
        return TRUE;
    case WM_NCHITTEST: {
        if (g_viewer.fullscreenMode.load()) return HTCLIENT;
        POINT pt = {static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam))};
        ScreenToClient(hwnd, &pt);
        RECT rc;
        GetClientRect(hwnd, &rc);
        const int border = 8;
        bool left = pt.x < border;
        bool right = pt.x > rc.right - border;
        bool top = pt.y < border;
        bool bottom = pt.y > rc.bottom - border;
        if (top && left) return HTTOPLEFT;
        if (top && right) return HTTOPRIGHT;
        if (bottom && left) return HTBOTTOMLEFT;
        if (bottom && right) return HTBOTTOMRIGHT;
        if (left) return HTLEFT;
        if (right) return HTRIGHT;
        if (top) return HTTOP;
        if (bottom) return HTBOTTOM;
        return HTCLIENT;
    }
    case WM_PAINT: {
        PAINTSTRUCT ps;
        BeginPaint(hwnd, &ps);
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_ENTERSIZEMOVE:
        g_viewer.interactiveMove.store(true);
        if (g_viewer.maximizedMode) {
            g_viewer.maximizedMode = false;
            g_viewer.overlayDirty.store(true);
        }
        return 0;
    case WM_EXITSIZEMOVE:
        g_viewer.interactiveMove.store(false);
        if (!g_viewer.fullscreenMode.load() && g_viewer.pendingResizeWidth > 0 && g_viewer.pendingResizeHeight > 0) {
            int frameWidth = g_viewer.pendingResizeWidth;
            int frameHeight = g_viewer.pendingResizeHeight;
            g_viewer.pendingResizeWidth = 0;
            g_viewer.pendingResizeHeight = 0;
            sizeWindowForAspectChange(hwnd, frameWidth, frameHeight);
        }
        g_viewer.overlayDirty.store(true);
        return 0;
    case WM_MOUSEMOVE: {
        if (g_viewer.fullscreenMode.load()) {
            g_viewer.hoveredButton.store(-1);
            return 0;
        }
        TRACKMOUSEEVENT tme = {};
        tme.cbSize = sizeof(tme);
        tme.dwFlags = TME_LEAVE;
        tme.hwndTrack = hwnd;
        TrackMouseEvent(&tme);
        if (!g_viewer.overlayVisible.exchange(true)) {
            g_viewer.overlayDirty.store(true);
        }
        POINT pt = {static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam))};
        int hovered = -1;
        {
            std::lock_guard<std::mutex> lock(g_viewer.mutex);
            for (int i = 0; i < 7; i++) {
                RECT r = g_viewer.overlayButtons[i];
                if (r.right > r.left && r.bottom > r.top && PtInRect(&r, pt)) {
                    hovered = i;
                    break;
                }
            }
        }
        if (g_viewer.hoveredButton.exchange(hovered) != hovered) {
            g_viewer.overlayDirty.store(true);
        }
        if (hovered >= 0) KillTimer(hwnd, 1);
        else SetTimer(hwnd, 1, 2600, nullptr);
        return 0;
    }
    case WM_MOUSELEAVE:
        g_viewer.hoveredButton.store(-1);
        g_viewer.overlayDirty.store(true);
        if (g_viewer.overlayVisible.load()) SetTimer(hwnd, 1, 350, nullptr);
        return 0;
    case WM_TIMER:
        if (wParam == 1) {
            if (g_viewer.hoveredButton.load() >= 0 && g_viewer.overlayVisible.load()) {
                SetTimer(hwnd, 1, 2600, nullptr);
            } else {
                KillTimer(hwnd, 1);
                g_viewer.overlayVisible.store(false);
                g_viewer.hoveredButton.store(-1);
                g_viewer.overlayDirty.store(true);
            }
        } else if (wParam == 2) {
            KillTimer(hwnd, 2);
            g_viewer.fullscreenHintVisible.store(false);
        } else if (wParam == TIMER_GDW_DONATION) {
            if (GetTickCount64() >= g_viewer.donationUntilMs.load()) {
                KillTimer(hwnd, TIMER_GDW_DONATION);
                g_viewer.donationUntilMs.store(0);
            }
            g_viewer.donationRefresh.store(true);
        }
        return 0;
    case WM_LBUTTONDOWN: {
        SetFocus(hwnd);
        if (g_viewer.overlayVisible.load()) {
            POINT pt = {static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam))};
            RECT buttons[7];
            {
                std::lock_guard<std::mutex> lock(g_viewer.mutex);
                for (int i = 0; i < 7; i++) buttons[i] = g_viewer.overlayButtons[i];
            }
            for (int i = 0; i < 7; i++) {
                if (buttons[i].right <= buttons[i].left || buttons[i].bottom <= buttons[i].top) continue;
                if (PtInRect(&buttons[i], pt)) {
                    if (i == 0) { ShowWindow(hwnd, SW_MINIMIZE); return 0; }
                    else if (i == 1) toggleMaximizeWindow(hwnd);
                    else if (i == 2) toggleAlwaysOnTopWindow(hwnd);
                    else if (i == 3) toggleFullscreenWindow(hwnd);
                    else if (i == 4) requestViewerReconnect();
                    else if (i == 5) { g_viewer.audioMuted.store(!g_viewer.audioMuted.load()); g_viewer.overlayDirty.store(true); }
                    else if (i == 6) { DestroyWindow(hwnd); return 0; }
                    SetTimer(hwnd, 1, 2600, nullptr);
                    g_viewer.overlayDirty.store(true);
                    return 0;
                }
            }
        }
        if (GetTickCount64() < g_viewer.donationUntilMs.load()) {
            POINT pt = {static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam))};
            RECT button;
            {
                std::lock_guard<std::mutex> lock(g_viewer.mutex);
                button = g_viewer.donationButton;
            }
            if (PtInRect(&button, pt)) {
                emitJson("{\"type\":\"donate\"}");
                return 0;
            }
        }
        ReleaseCapture();
        SendMessageA(hwnd, WM_NCLBUTTONDOWN, HTCAPTION, 0);
        return 0;
    }
    case WM_LBUTTONDBLCLK:
        toggleFullscreenWindow(hwnd);
        return 0;
    case WM_RBUTTONUP:
        showViewerContextMenu(hwnd);
        return 0;
    case WM_KEYDOWN:
        if (wParam == VK_ESCAPE) {
            if (g_viewer.fullscreenMode.load()) toggleFullscreenWindow(hwnd);
            else DestroyWindow(hwnd);
            return 0;
        }
        if (wParam == 'F') {
            toggleFullscreenWindow(hwnd);
            return 0;
        }
        if (wParam == 'T') {
            toggleAlwaysOnTopWindow(hwnd);
            return 0;
        }
        if (wParam == 'M') {
            g_viewer.audioMuted.store(!g_viewer.audioMuted.load());
            g_viewer.overlayDirty.store(true);
            return 0;
        }
        if (wParam == 'R') {
            requestViewerReconnect();
            return 0;
        }
        break;
    case WM_DESTROY:
        g_viewer.closing.store(true);
        PostQuitMessage(0);
        return 0;
    case WM_SIZE:
        g_viewer.overlayDirty.store(true);
        g_viewer.hintDirty.store(true);
        if (wParam == SIZE_RESTORED && !g_viewer.interactiveMove.load() && !g_viewer.fullscreenMode.load() &&
            g_viewer.pendingResizeWidth > 0 && g_viewer.pendingResizeHeight > 0) {
            int frameWidth = g_viewer.pendingResizeWidth;
            int frameHeight = g_viewer.pendingResizeHeight;
            g_viewer.pendingResizeWidth = 0;
            g_viewer.pendingResizeHeight = 0;
            sizeWindowForAspectChange(hwnd, frameWidth, frameHeight);
        }
        if (g_viewer.ended.load()) renderEndedFrame();
        return 0;
    case WM_GDW_VIDEO_RESIZE: {
        int frameWidth = static_cast<int>(wParam);
        int frameHeight = static_cast<int>(lParam);
        if (frameWidth <= 0 || frameHeight <= 0) return 0;
        {
            std::lock_guard<std::mutex> lock(g_viewer.mutex);
            g_viewer.statsWidth = frameWidth;
            g_viewer.statsHeight = frameHeight;
        }
        if (g_viewer.fullscreenMode.load() || g_viewer.interactiveMove.load() || IsIconic(hwnd)) {
            g_viewer.pendingResizeWidth = frameWidth;
            g_viewer.pendingResizeHeight = frameHeight;
        } else {
            g_viewer.pendingResizeWidth = 0;
            g_viewer.pendingResizeHeight = 0;
            sizeWindowForAspectChange(hwnd, frameWidth, frameHeight);
        }
        g_viewer.overlayDirty.store(true);
        return 0;
    }
    case WM_GDW_FIRST_FRAME: {
        int frameWidth = static_cast<int>(wParam);
        int frameHeight = static_cast<int>(lParam);
        if (frameWidth > 0 && frameHeight > 0 && !g_viewer.initialSized) {
            g_viewer.initialSized = true;
            sizeWindowForFirstFrame(hwnd, frameWidth, frameHeight);
        } else if (frameWidth <= 0 || frameHeight <= 0) {
            g_viewer.initialSized = true;
        }
        if (GetTickCount64() < g_viewer.donationUntilMs.load()) {
            SetTimer(hwnd, TIMER_GDW_DONATION, 16, nullptr);
        }
        ShowWindow(hwnd, SW_SHOW);
        UpdateWindow(hwnd);
        SetForegroundWindow(hwnd);
        SetFocus(hwnd);
        return 0;
    }
    case WM_SIZING: {
        int frameWidth = 0;
        int frameHeight = 0;
        {
            std::lock_guard<std::mutex> lock(g_viewer.mutex);
            frameWidth = g_viewer.statsWidth;
            frameHeight = g_viewer.statsHeight;
        }
        if (frameWidth <= 0 || frameHeight <= 0) return TRUE;
        RECT *r = reinterpret_cast<RECT *>(lParam);
        RECT wr;
        GetWindowRect(hwnd, &wr);
        RECT cr;
        GetClientRect(hwnd, &cr);
        int borderW = (wr.right - wr.left) - (cr.right - cr.left);
        int borderH = (wr.bottom - wr.top) - (cr.bottom - cr.top);
        int targetW = (r->right - r->left) - borderW;
        int targetH = (r->bottom - r->top) - borderH;
        if (targetW <= 0 || targetH <= 0) return TRUE;
        double aspect = static_cast<double>(frameWidth) / frameHeight;
        if (wParam == WMSZ_TOP || wParam == WMSZ_BOTTOM) {
            targetW = static_cast<int>(targetH * aspect + 0.5);
        } else {
            targetH = static_cast<int>(targetW / aspect + 0.5);
        }
        if (wParam == WMSZ_LEFT || wParam == WMSZ_RIGHT || wParam == WMSZ_TOPLEFT || wParam == WMSZ_TOPRIGHT) {
            r->left = r->right - (targetW + borderW);
        } else {
            r->right = r->left + (targetW + borderW);
        }
        if (wParam == WMSZ_TOP || wParam == WMSZ_BOTTOM || wParam == WMSZ_TOPLEFT || wParam == WMSZ_TOPRIGHT) {
            r->top = r->bottom - (targetH + borderH);
        } else {
            r->bottom = r->top + (targetH + borderH);
        }
        return TRUE;
    }
    }
    return DefWindowProcA(hwnd, msg, wParam, lParam);
}

static void runView(const std::string &name, const std::string &url, bool showDonationBanner) {
    if (!NDIlib_initialize()) emitError("No se pudo inicializar NDI");
    g_viewer.sourceName = name.empty() ? "GDW Mirror · NDI" : name;

    HINSTANCE instance = GetModuleHandleA(nullptr);
    WNDCLASSEXA cls = {};
    cls.cbSize = sizeof(cls);
    cls.style = CS_DBLCLKS;
    cls.lpfnWndProc = viewerWndProc;
    cls.hInstance = instance;
    cls.lpszClassName = "GDWMirrorNDIViewer";
    cls.hCursor = LoadCursor(nullptr, IDC_ARROW);
    cls.hIcon = LoadIconA(instance, "GDW_MIRROR_ICON");
    cls.hIconSm = cls.hIcon;
    if (!cls.hIcon) emitError("No se pudo cargar el icono del visor");
    cls.hbrBackground = nullptr;
    RegisterClassExA(&cls);
    g_viewer.icon = cls.hIcon;

    std::string title = name.empty() ? "GDW Mirror - NDI" : "GDW Mirror - " + name;
    HWND hwnd = CreateWindowExA(WS_EX_APPWINDOW, cls.lpszClassName, title.c_str(), WS_POPUP | WS_THICKFRAME,
                                CW_USEDEFAULT, CW_USEDEFAULT, 960, 540, nullptr, nullptr, instance, nullptr);
    if (!hwnd) emitError("No se pudo crear la ventana del visor");
    g_viewer.hwnd = hwnd;
    SendMessageA(hwnd, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(g_viewer.icon));
    SendMessageA(hwnd, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(g_viewer.icon));

    if (!initViewerGpu(hwnd)) emitError("No se pudo inicializar el renderizador GPU D3D11");

    std::thread receiverThread([name, url, showDonationBanner]() { startViewerReceive(name, url, showDonationBanner); });

    emitJson("{\"type\":\"started\",\"name\":\"" + jsonEscape(name) + "\"}");
    MSG msg;
    while (GetMessageA(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageA(&msg);
    }
    g_viewer.closing.store(true);
    if (receiverThread.joinable()) receiverThread.join();
    NDIlib_destroy();
}

static void enableDpiAwareness() {
    HMODULE user32 = GetModuleHandleA("user32.dll");
    if (user32) {
        using SetDpiCtxFn = BOOL(WINAPI *)(HANDLE);
        auto setDpiCtx = reinterpret_cast<SetDpiCtxFn>(GetProcAddress(user32, "SetProcessDpiAwarenessContext"));
        if (setDpiCtx) {
            setDpiCtx(reinterpret_cast<HANDLE>(-4)); // PER_MONITOR_AWARE_V2
            return;
        }
        auto setDpiAware = reinterpret_cast<BOOL(WINAPI *)()>(GetProcAddress(user32, "SetProcessDPIAware"));
        if (setDpiAware) setDpiAware();
    }
}

int main(int argc, char **argv) {
    SetConsoleOutputCP(CP_UTF8);
    enableDpiAwareness();
    std::string command = argc > 1 ? argv[1] : "help";
    if (command == "displays") {
        runDisplays();
    } else if (command == "discover") {
        runDiscover();
    } else if (command == "send") {
        unsigned long long displayId = 0;
        int fps = 30;
        std::string scaleMode = "native";
        bool includeAudio = false;
        for (int i = 2; i < argc; i++) {
            if (std::strcmp(argv[i], "--display-id") == 0 && i + 1 < argc) displayId = std::strtoull(argv[++i], nullptr, 10);
            else if (std::strcmp(argv[i], "--fps") == 0 && i + 1 < argc) fps = std::atoi(argv[++i]);
            else if (std::strcmp(argv[i], "--scale") == 0 && i + 1 < argc) scaleMode = argv[++i];
            else if (std::strcmp(argv[i], "--audio") == 0) includeAudio = true;
        }
        if (displayId == 0) emitError("Falta --display-id");
        runSend(displayId, std::max(1, fps), scaleMode, includeAudio);
    } else if (command == "view") {
        std::string name;
        std::string url;
        bool showDonationBanner = true;
        for (int i = 2; i < argc; i++) {
            if (std::strcmp(argv[i], "--name") == 0 && i + 1 < argc) name = argv[++i];
            else if (std::strcmp(argv[i], "--url") == 0 && i + 1 < argc) url = argv[++i];
            else if (std::strcmp(argv[i], "--no-donation-banner") == 0) showDonationBanner = false;
        }
        runView(name, url, showDonationBanner);
    } else {
        emitJson("{\"type\":\"help\",\"commands\":[\"displays\",\"discover\",\"send --display-id <id>\",\"view --name <name> --url <url>\"]}");
    }
    return 0;
}
