// GDW Mirror NDI helper for Windows (x64).
// Commands: displays | discover | send --display-id <id> [--fps 30] | view --name <name> --url <url>
// Requires the NDI SDK headers and Processing.NDI.Lib.x64.dll at runtime.

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <d3d11.h>
#include <dxgi1_2.h>
#include <wrl/client.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <mmsystem.h>
#include <deque>
#include <thread>

#include <algorithm>
#include <atomic>
#include <chrono>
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

static std::string wideToUtf8(const wchar_t *value) {
    if (!value || !*value) return {};
    int len = WideCharToMultiByte(CP_UTF8, 0, value, -1, nullptr, 0, nullptr, nullptr);
    if (len <= 0) return {};
    std::string out(static_cast<size_t>(len), '\0');
    WideCharToMultiByte(CP_UTF8, 0, value, -1, out.data(), len, nullptr, nullptr);
    out.resize(static_cast<size_t>(len - 1));
    return out;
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

static void scaleBgra(const uint8_t *src, int sw, int sh, int sstride, uint8_t *dst, int dw, int dh) {
    for (int y = 0; y < dh; y++) {
        double sy = (y + 0.5) * sh / dh - 0.5;
        int y0 = sy < 0 ? 0 : static_cast<int>(sy);
        int y1 = y0 + 1 < sh ? y0 + 1 : sh - 1;
        double fy = sy - y0;
        if (fy < 0) fy = 0;
        uint8_t *drow = dst + static_cast<size_t>(y) * dw * 4;
        const uint8_t *r0 = src + static_cast<size_t>(y0) * sstride;
        const uint8_t *r1 = src + static_cast<size_t>(y1) * sstride;
        for (int x = 0; x < dw; x++) {
            double sx = (x + 0.5) * sw / dw - 0.5;
            int x0 = sx < 0 ? 0 : static_cast<int>(sx);
            int x1 = x0 + 1 < sw ? x0 + 1 : sw - 1;
            double fx = sx - x0;
            if (fx < 0) fx = 0;
            for (int c = 0; c < 4; c++) {
                double v00 = r0[x0 * 4 + c], v10 = r0[x1 * 4 + c];
                double v01 = r1[x0 * 4 + c], v11 = r1[x1 * 4 + c];
                double top = v00 + (v10 - v00) * fx;
                double bottom = v01 + (v11 - v01) * fx;
                drow[x * 4 + c] = static_cast<uint8_t>(top + (bottom - top) * fy + 0.5);
            }
        }
    }
}

static void startAudioCapture(NDIlib_send_instance_t sender) {
    std::thread([sender]() {
        CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        IMMDeviceEnumerator *enumerator = nullptr;
        HRESULT hr = CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                      __uuidof(IMMDeviceEnumerator), reinterpret_cast<void **>(&enumerator));
        if (FAILED(hr) || !enumerator) { CoUninitialize(); return; }
        IMMDevice *device = nullptr;
        hr = enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &device);
        if (FAILED(hr) || !device) { enumerator->Release(); CoUninitialize(); return; }
        IAudioClient *client = nullptr;
        hr = device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, reinterpret_cast<void **>(&client));
        if (FAILED(hr) || !client) { device->Release(); enumerator->Release(); CoUninitialize(); return; }
        WAVEFORMATEX *mix = nullptr;
        hr = client->GetMixFormat(&mix);
        if (FAILED(hr) || !mix) { client->Release(); device->Release(); enumerator->Release(); CoUninitialize(); return; }
        hr = client->Initialize(AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_LOOPBACK, 10000000, 0, mix, nullptr);
        IAudioCaptureClient *capture = nullptr;
        if (SUCCEEDED(hr)) hr = client->GetService(__uuidof(IAudioCaptureClient), reinterpret_cast<void **>(&capture));
        if (FAILED(hr) || !capture) {
            CoTaskMemFree(mix); client->Release(); device->Release(); enumerator->Release(); CoUninitialize(); return;
        }
        bool isFloat = mix->wFormatTag == WAVE_FORMAT_IEEE_FLOAT ||
                       (mix->wFormatTag == WAVE_FORMAT_EXTENSIBLE && mix->wBitsPerSample == 32);
        bool isPcm16 = !isFloat && (mix->wFormatTag == WAVE_FORMAT_PCM ||
                       (mix->wFormatTag == WAVE_FORMAT_EXTENSIBLE && mix->wBitsPerSample == 16));
        int mixChannels = mix->nChannels;
        int mixRate = mix->nSamplesPerSec;
        client->Start();
        for (;;) {
            Sleep(10);
            UINT32 packet = 0;
            while (SUCCEEDED(capture->GetNextPacketSize(&packet)) && packet > 0) {
                BYTE *data = nullptr;
                UINT32 frames = 0;
                DWORD flags = 0;
                if (FAILED(capture->GetBuffer(&data, &frames, &flags, nullptr, nullptr))) break;
                if (frames > 0 && data && !(flags & AUDCLNT_BUFFERFLAGS_SILENT) && (isFloat || isPcm16)) {
                    std::vector<float> planar(static_cast<size_t>(frames) * 2, 0.0f);
                    const float *fp = reinterpret_cast<const float *>(data);
                    const int16_t *sp = reinterpret_cast<const int16_t *>(data);
                    for (UINT32 i = 0; i < frames; i++) {
                        auto sampleAt = [&](int ch) -> float {
                            int idx = static_cast<int>(i) * mixChannels + (ch < mixChannels ? ch : 0);
                            if (isFloat) return fp[idx];
                            return sp[idx] / 32768.0f;
                        };
                        planar[i] = sampleAt(0);
                        planar[frames + i] = mixChannels > 1 ? sampleAt(1) : sampleAt(0);
                    }
                    NDIlib_audio_frame_v2_t audioFrame;
                    std::memset(&audioFrame, 0, sizeof(audioFrame));
                    audioFrame.sample_rate = mixRate;
                    audioFrame.no_channels = 2;
                    audioFrame.no_samples = static_cast<int>(frames);
                    audioFrame.timecode = NDIlib_send_timecode_synthesize;
                    audioFrame.p_data = planar.data();
                    audioFrame.channel_stride_in_bytes = static_cast<int>(frames) * sizeof(float);
                    NDIlib_send_send_audio_v2(sender, &audioFrame);
                }
                capture->ReleaseBuffer(frames);
            }
        }
    }).detach();
}

static void runSend(unsigned long long displayId, int fps, const std::string &scaleMode, bool includeAudio) {
    // (audio helper is above)
    if (!NDIlib_initialize()) emitError("No se pudo inicializar NDI");
    auto monitors = enumerateMonitors();
    MonitorInfoEx *monitor = nullptr;
    for (auto &m : monitors) {
        if (m.id == displayId) { monitor = &m; break; }
    }
    if (!monitor) emitError("No se encontró la pantalla solicitada");

    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    D3D_FEATURE_LEVEL level;
    HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0,
                                   D3D11_SDK_VERSION, &device, &level, &context);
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
    std::vector<uint8_t> scaled;
    if (targetWidth != width || targetHeight != height) {
        scaled.resize(static_cast<size_t>(targetWidth) * targetHeight * 4);
    }

    D3D11_TEXTURE2D_DESC stagingDesc = {};
    stagingDesc.Width = width;
    stagingDesc.Height = height;
    stagingDesc.MipLevels = 1;
    stagingDesc.ArraySize = 1;
    stagingDesc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    stagingDesc.SampleDesc.Count = 1;
    stagingDesc.Usage = D3D11_USAGE_STAGING;
    stagingDesc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ComPtr<ID3D11Texture2D> staging;
    hr = device->CreateTexture2D(&stagingDesc, nullptr, &staging);
    if (FAILED(hr)) emitError("No se pudo crear la textura de lectura");

    emitJson("{\"type\":\"started\",\"source\":\"" + jsonEscape(ndiName) + "\",\"displayId\":" +
             std::to_string(displayId) + ",\"width\":" + std::to_string(targetWidth) + ",\"height\":" +
             std::to_string(height) + ",\"fps\":" + std::to_string(fps) + "}");

    int frames = 0;
    auto lastStats = std::chrono::steady_clock::now();
    std::chrono::steady_clock::time_point lastSend{};
    for (;;) {
        DXGI_OUTDUPL_FRAME_INFO frameInfo;
        ComPtr<IDXGIResource> resource;
        hr = duplication->AcquireNextFrame(200, &frameInfo, &resource);
        if (hr == DXGI_ERROR_WAIT_TIMEOUT) continue;
        if (FAILED(hr)) emitError("Se perdió la captura DXGI");
        ComPtr<ID3D11Texture2D> frameTexture;
        resource.As(&frameTexture);
        bool shouldSend = true;
        auto nowFrame = std::chrono::steady_clock::now();
        double sinceLast = std::chrono::duration<double>(nowFrame - lastStats).count();
        (void)sinceLast;
        if (lastSend.time_since_epoch().count() != 0) {
            double sinceSend = std::chrono::duration<double>(nowFrame - lastSend).count();
            if (sinceSend < 1.0 / std::max(1, fps)) shouldSend = false;
        }
        if (shouldSend) {
            lastSend = nowFrame;
            context->CopyResource(staging.Get(), frameTexture.Get());
            D3D11_MAPPED_SUBRESOURCE mapped;
            if (SUCCEEDED(context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped))) {
                NDIlib_video_frame_v2_t frame;
                std::memset(&frame, 0, sizeof(frame));
                frame.xres = targetWidth;
                frame.yres = targetHeight;
                frame.FourCC = NDIlib_FourCC_video_type_BGRA;
                frame.frame_rate_N = fps;
                frame.frame_rate_D = 1;
                frame.picture_aspect_ratio = static_cast<float>(targetWidth) / static_cast<float>(targetHeight);
                frame.frame_format_type = NDIlib_frame_format_type_progressive;
                frame.timecode = NDIlib_send_timecode_synthesize;
                if (!scaled.empty()) {
                    scaleBgra(static_cast<const uint8_t *>(mapped.pData), width, height, static_cast<int>(mapped.RowPitch),
                              scaled.data(), targetWidth, targetHeight);
                    frame.p_data = scaled.data();
                    frame.line_stride_in_bytes = targetWidth * 4;
                } else {
                    frame.p_data = static_cast<uint8_t *>(mapped.pData);
                    frame.line_stride_in_bytes = static_cast<int>(mapped.RowPitch);
                }
                NDIlib_send_send_video_async_v2(sender, &frame);
                context->Unmap(staging.Get(), 0);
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

struct FrameBuffer {
    int width = 0;
    int height = 0;
    std::vector<uint8_t> pixels;
};

struct ViewerState {
    HWND hwnd = nullptr;
    std::mutex mutex;
    std::shared_ptr<FrameBuffer> frame;
    HDC memDC = nullptr;
    HBITMAP memBitmap = nullptr;
    HBITMAP oldBitmap = nullptr;
    int backWidth = 0;
    int backHeight = 0;
    bool initialSized = false;
    bool alwaysOnTop = false;
    bool fullscreenMode = false;
    bool audioMuted = false;
    RECT savedWindowRect = {};
    HWAVEOUT waveOut = nullptr;
    int waveRate = 0;
    std::mutex waveMutex;
    std::deque<WAVEHDR *> waveDone;
    std::string sourceName;
    double statsFps = 0;
    int statsWidth = 0;
    int statsHeight = 0;
    bool hasAudio = false;
    bool overlayVisible = false;
    bool fullscreenHintVisible = false;
    RECT overlayButtons[4] = {};
};

static ViewerState g_viewer;

static void releaseBackBuffer() {
    if (g_viewer.memDC && g_viewer.oldBitmap) {
        SelectObject(g_viewer.memDC, g_viewer.oldBitmap);
        g_viewer.oldBitmap = nullptr;
    }
    if (g_viewer.memBitmap) {
        DeleteObject(g_viewer.memBitmap);
        g_viewer.memBitmap = nullptr;
    }
    if (g_viewer.memDC) {
        DeleteDC(g_viewer.memDC);
        g_viewer.memDC = nullptr;
    }
    g_viewer.backWidth = 0;
    g_viewer.backHeight = 0;
}

static bool ensureBackBuffer(HDC hdc, int width, int height) {
    if (width <= 0 || height <= 0) return false;
    if (g_viewer.memDC && g_viewer.backWidth == width && g_viewer.backHeight == height) return true;
    releaseBackBuffer();
    g_viewer.memDC = CreateCompatibleDC(hdc);
    if (!g_viewer.memDC) return false;
    g_viewer.memBitmap = CreateCompatibleBitmap(hdc, width, height);
    if (!g_viewer.memBitmap) {
        releaseBackBuffer();
        return false;
    }
    g_viewer.oldBitmap = static_cast<HBITMAP>(SelectObject(g_viewer.memDC, g_viewer.memBitmap));
    g_viewer.backWidth = width;
    g_viewer.backHeight = height;
    return true;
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
    if (g_viewer.audioMuted || !audio.p_data || audio.no_samples <= 0 || audio.no_channels <= 0 || audio.sample_rate <= 0) return;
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

static NDIlib_recv_instance_t openViewerReceiver(const std::string &name, const std::string &url) {
    NDIlib_recv_create_v3_t settings;
    std::memset(&settings, 0, sizeof(settings));
    settings.source_to_connect_to.p_ndi_name = name.empty() ? nullptr : name.c_str();
    settings.source_to_connect_to.p_url_address = url.empty() ? nullptr : url.c_str();
    settings.color_format = NDIlib_recv_color_format_BGRX_BGRA;
    settings.bandwidth = NDIlib_recv_bandwidth_highest;
    settings.allow_video_fields = false;
    settings.p_ndi_recv_name = "GDW Mirror Visitor";
    return NDIlib_recv_create_v3(&settings);
}

static void startViewerReceive(const std::string &name, const std::string &url) {
    std::string currentUrl = url;
    int frames = 0;
    auto lastStats = std::chrono::steady_clock::now();
    for (;;) {
        NDIlib_recv_instance_t recv = openViewerReceiver(name, currentUrl);
        if (!recv) {
            emitJson("{\"type\":\"status\",\"state\":\"reconnecting\"}");
            Sleep(500);
            currentUrl.clear();
            continue;
        }
        emitJson("{\"type\":\"status\",\"state\":\"connected\"}");
        auto lastVideo = std::chrono::steady_clock::now();
        frames = 0;
        lastStats = std::chrono::steady_clock::now();
        for (;;) {
            NDIlib_video_frame_v2_t video;
            NDIlib_audio_frame_v2_t audio;
            NDIlib_metadata_frame_t metadata;
            std::memset(&video, 0, sizeof(video));
            std::memset(&audio, 0, sizeof(audio));
            std::memset(&metadata, 0, sizeof(metadata));
            NDIlib_frame_type_e type = NDIlib_recv_capture_v2(recv, &video, &audio, &metadata, 200);
            if (type == NDIlib_frame_type_error) break;
            if (type == NDIlib_frame_type_video) {
                lastVideo = std::chrono::steady_clock::now();
                if (video.p_data && video.xres > 0 && video.yres > 0) {
                    int srcStride = video.line_stride_in_bytes > 0 ? video.line_stride_in_bytes : video.xres * 4;
                    size_t rowBytes = static_cast<size_t>(video.xres) * 4;
                    auto fb = std::make_shared<FrameBuffer>();
                    fb->width = video.xres;
                    fb->height = video.yres;
                    fb->pixels.resize(rowBytes * video.yres);
                    for (int y = 0; y < video.yres; y++) {
                        std::memcpy(fb->pixels.data() + static_cast<size_t>(y) * rowBytes,
                                    video.p_data + static_cast<size_t>(y) * srcStride, rowBytes);
                    }
                    {
                        std::lock_guard<std::mutex> lock(g_viewer.mutex);
                        g_viewer.frame = fb;
                        g_viewer.statsWidth = video.xres;
                        g_viewer.statsHeight = video.yres;
                    }
                    InvalidateRect(g_viewer.hwnd, nullptr, FALSE);
                    static bool postedFirst = false;
                    if (!postedFirst) {
                        postedFirst = true;
                        PostMessageA(g_viewer.hwnd, WM_GDW_FIRST_FRAME, 0, 0);
                    }
                }
                NDIlib_recv_free_video_v2(recv, &video);
                frames++;
                auto now = std::chrono::steady_clock::now();
                double elapsed = std::chrono::duration<double>(now - lastStats).count();
                if (elapsed >= 1.0) {
                    double fps = frames / elapsed;
                    {
                        std::lock_guard<std::mutex> lock(g_viewer.mutex);
                        g_viewer.statsFps = fps;
                    }
                    char buffer[256];
                    std::snprintf(buffer, sizeof(buffer),
                                  "{\"type\":\"stats\",\"fps\":%.1f,\"width\":%d,\"height\":%d,\"audio\":%s}",
                                  fps, video.xres, video.yres, g_viewer.hasAudio ? "true" : "false");
                    emitJson(buffer);
                    frames = 0;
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
        }
        NDIlib_recv_destroy(recv);
        emitJson("{\"type\":\"status\",\"state\":\"reconnecting\"}");
        currentUrl.clear();
        Sleep(500);
    }
}

static void drawOverlay(HDC dc, int cw, int ch) {
    const int barHeight = 40;
    RECT bar = {0, 0, cw, barHeight};
    HBRUSH barBrush = CreateSolidBrush(RGB(20, 22, 30));
    FillRect(dc, &bar, barBrush);
    DeleteObject(barBrush);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, RGB(240, 242, 248));
    HGDIOBJ oldFont = SelectObject(dc, GetStockObject(DEFAULT_GUI_FONT));
    std::string info = std::to_string(g_viewer.statsWidth) + "x" + std::to_string(g_viewer.statsHeight) + " · " +
                       std::to_string(static_cast<int>(g_viewer.statsFps + 0.5)) + " fps" +
                       (g_viewer.hasAudio ? " · audio" : "");
    RECT titleRect = {12, 0, 260, barHeight};
    DrawTextA(dc, g_viewer.sourceName.c_str(), -1, &titleRect, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    RECT infoRect = {270, 0, 500, barHeight};
    DrawTextA(dc, info.c_str(), -1, &infoRect, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    const char *labels[4] = {
        g_viewer.alwaysOnTop ? "Siempre visible ✓" : "Siempre visible",
        g_viewer.fullscreenMode ? "Salir de pantalla completa" : "Pantalla completa",
        g_viewer.audioMuted ? "Activar audio" : "Silenciar",
        "Cerrar"
    };
    int widths[4] = {120, 165, 105, 65};
    int total = 0;
    for (int i = 0; i < 4; i++) total += widths[i] + 8;
    int x = cw - total - 6;
    for (int i = 0; i < 4; i++) {
        RECT r = {x, 7, x + widths[i], barHeight - 7};
        g_viewer.overlayButtons[i] = r;
        bool active = (i == 0 && g_viewer.alwaysOnTop) || (i == 1 && g_viewer.fullscreenMode);
        HBRUSH b = CreateSolidBrush(active ? RGB(37, 99, 235) : RGB(40, 46, 62));
        FillRect(dc, &r, b);
        DeleteObject(b);
        SetTextColor(dc, RGB(245, 247, 251));
        DrawTextA(dc, labels[i], -1, &r, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        x += widths[i] + 8;
    }
    SelectObject(dc, oldFont);
    SetTextColor(dc, RGB(0, 0, 0));
}

static void toggleAlwaysOnTopWindow(HWND hwnd) {
    g_viewer.alwaysOnTop = !g_viewer.alwaysOnTop;
    SetWindowPos(hwnd, g_viewer.alwaysOnTop ? HWND_TOPMOST : HWND_NOTOPMOST, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
}

static void toggleFullscreenWindow(HWND hwnd) {
    if (!g_viewer.fullscreenMode) {
        GetWindowRect(hwnd, &g_viewer.savedWindowRect);
        HMONITOR monitor = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
        MONITORINFO info;
        info.cbSize = sizeof(info);
        if (GetMonitorInfoA(monitor, &info)) {
            SetWindowPos(hwnd, g_viewer.alwaysOnTop ? HWND_TOPMOST : HWND_NOTOPMOST,
                         info.rcMonitor.left, info.rcMonitor.top,
                         info.rcMonitor.right - info.rcMonitor.left, info.rcMonitor.bottom - info.rcMonitor.top,
                         SWP_FRAMECHANGED);
            g_viewer.fullscreenMode = true;
            g_viewer.overlayVisible = false;
            g_viewer.fullscreenHintVisible = true;
            SetTimer(hwnd, 2, 3200, nullptr);
        }
    } else {
        RECT &r = g_viewer.savedWindowRect;
        SetWindowPos(hwnd, g_viewer.alwaysOnTop ? HWND_TOPMOST : HWND_NOTOPMOST, r.left, r.top,
                     r.right - r.left, r.bottom - r.top, SWP_FRAMECHANGED);
        g_viewer.fullscreenMode = false;
        g_viewer.fullscreenHintVisible = false;
        KillTimer(hwnd, 2);
    }
}

static void showViewerContextMenu(HWND hwnd) {
    HMENU menu = CreatePopupMenu();
    if (!menu) return;
    AppendMenuA(menu, MF_STRING | (g_viewer.alwaysOnTop ? MF_CHECKED : 0), 1, "Siempre visible\tT");
    AppendMenuA(menu, MF_STRING | (g_viewer.fullscreenMode ? MF_CHECKED : 0), 2, "Pantalla completa\tF");
    AppendMenuA(menu, MF_STRING | (g_viewer.audioMuted ? MF_CHECKED : 0), 4, "Silenciar audio\tM");
    AppendMenuA(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuA(menu, MF_STRING, 3, "Cerrar\tEsc");
    POINT pt;
    GetCursorPos(&pt);
    SetForegroundWindow(hwnd);
    int choice = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTBUTTON, pt.x, pt.y, 0, hwnd, nullptr);
    DestroyMenu(menu);
    if (choice == 1) toggleAlwaysOnTopWindow(hwnd);
    else if (choice == 2) toggleFullscreenWindow(hwnd);
    else if (choice == 4) g_viewer.audioMuted = !g_viewer.audioMuted;
    else if (choice == 3) DestroyWindow(hwnd);
}

static void sizeWindowForFirstFrame(HWND hwnd, const FrameBuffer &fb) {
    if (fb.width <= 0 || fb.height <= 0) return;
    RECT work;
    SystemParametersInfoA(SPI_GETWORKAREA, 0, &work, 0);
    int maxW = static_cast<int>((work.right - work.left) * 0.85);
    int maxH = static_cast<int>((work.bottom - work.top) * 0.85);
    double scale = std::min({1.0, static_cast<double>(maxW) / fb.width, static_cast<double>(maxH) / fb.height});
    int clientW = static_cast<int>(fb.width * scale);
    int clientH = static_cast<int>(fb.height * scale);
    RECT outer = {0, 0, clientW, clientH};
    DWORD style = static_cast<DWORD>(GetWindowLongA(hwnd, GWL_STYLE));
    DWORD exStyle = static_cast<DWORD>(GetWindowLongA(hwnd, GWL_EXSTYLE));
    AdjustWindowRectEx(&outer, style, FALSE, exStyle);
    int outerW = outer.right - outer.left;
    int outerH = outer.bottom - outer.top;
    int x = work.left + ((work.right - work.left) - outerW) / 2;
    int y = work.top + ((work.bottom - work.top) - outerH) / 2;
    SetWindowPos(hwnd, nullptr, x, y, outerW, outerH, SWP_NOZORDER | SWP_NOACTIVATE);
}

static LRESULT CALLBACK viewerWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(hwnd, &ps);
        RECT rc;
        GetClientRect(hwnd, &rc);
        int cw = rc.right - rc.left;
        int ch = rc.bottom - rc.top;
        if (!ensureBackBuffer(hdc, cw, ch)) {
            EndPaint(hwnd, &ps);
            return 0;
        }
        FillRect(g_viewer.memDC, &rc, static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH)));
        std::shared_ptr<FrameBuffer> fb;
        {
            std::lock_guard<std::mutex> lock(g_viewer.mutex);
            fb = g_viewer.frame;
        }
        if (fb && fb->width > 0 && fb->height > 0) {
            BITMAPINFO bmi = {};
            bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
            bmi.bmiHeader.biWidth = fb->width;
            bmi.bmiHeader.biHeight = -fb->height;
            bmi.bmiHeader.biPlanes = 1;
            bmi.bmiHeader.biBitCount = 32;
            bmi.bmiHeader.biCompression = BI_RGB;
            double scale = std::min(static_cast<double>(cw) / fb->width, static_cast<double>(ch) / fb->height);
            int dw = static_cast<int>(fb->width * scale + 0.5);
            int dh = static_cast<int>(fb->height * scale + 0.5);
            int dx = (cw - dw) / 2;
            int dy = (ch - dh) / 2;
            SetStretchBltMode(g_viewer.memDC, HALFTONE);
            SetBrushOrgEx(g_viewer.memDC, 0, 0, nullptr);
            StretchDIBits(g_viewer.memDC, dx, dy, dw, dh, 0, 0, fb->width, fb->height,
                          fb->pixels.data(), &bmi, DIB_RGB_COLORS, SRCCOPY);
        }
        if (g_viewer.fullscreenMode && g_viewer.fullscreenHintVisible) {
            const char *hint = "Para salir de pantalla completa, pulsa Esc";
            RECT r = {cw / 2 - 180, ch - 70, cw / 2 + 180, ch - 36};
            HBRUSH hb = CreateSolidBrush(RGB(12, 13, 18));
            FillRect(g_viewer.memDC, &r, hb);
            DeleteObject(hb);
            SetBkMode(g_viewer.memDC, TRANSPARENT);
            SetTextColor(g_viewer.memDC, RGB(240, 242, 248));
            HGDIOBJ oldf = SelectObject(g_viewer.memDC, GetStockObject(DEFAULT_GUI_FONT));
            DrawTextA(g_viewer.memDC, hint, -1, &r, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            SelectObject(g_viewer.memDC, oldf);
            SetTextColor(g_viewer.memDC, RGB(0, 0, 0));
        }
        if (g_viewer.overlayVisible) {
            drawOverlay(g_viewer.memDC, cw, ch);
        }
        BitBlt(hdc, 0, 0, cw, ch, g_viewer.memDC, 0, 0, SRCCOPY);
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_MOUSEMOVE:
        if (g_viewer.fullscreenMode) return 0;
        if (!g_viewer.overlayVisible) {
            g_viewer.overlayVisible = true;
        }
        SetTimer(hwnd, 1, 2600, nullptr);
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    case WM_TIMER:
        if (wParam == 1) {
            KillTimer(hwnd, 1);
            g_viewer.overlayVisible = false;
            InvalidateRect(hwnd, nullptr, FALSE);
        } else if (wParam == 2) {
            KillTimer(hwnd, 2);
            g_viewer.fullscreenHintVisible = false;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    case WM_LBUTTONDOWN: {
        SetFocus(hwnd);
        if (g_viewer.overlayVisible) {
            POINT pt = {static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam))};
            for (int i = 0; i < 4; i++) {
                if (PtInRect(&g_viewer.overlayButtons[i], pt)) {
                    if (i == 0) toggleAlwaysOnTopWindow(hwnd);
                    else if (i == 1) toggleFullscreenWindow(hwnd);
                    else if (i == 2) g_viewer.audioMuted = !g_viewer.audioMuted;
                    else if (i == 3) { DestroyWindow(hwnd); return 0; }
                    SetTimer(hwnd, 1, 2600, nullptr);
                    InvalidateRect(hwnd, nullptr, FALSE);
                    return 0;
                }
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
            if (g_viewer.fullscreenMode) toggleFullscreenWindow(hwnd);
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
            g_viewer.audioMuted = !g_viewer.audioMuted;
            return 0;
        }
        break;
    case WM_DESTROY:
        releaseBackBuffer();
        PostQuitMessage(0);
        return 0;
    case WM_SIZE:
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    case WM_GDW_FIRST_FRAME: {
        std::shared_ptr<FrameBuffer> fb;
        {
            std::lock_guard<std::mutex> lock(g_viewer.mutex);
            fb = g_viewer.frame;
        }
        if (fb && !g_viewer.initialSized) {
            g_viewer.initialSized = true;
            sizeWindowForFirstFrame(hwnd, *fb);
        }
        return 0;
    }
    case WM_SIZING: {
        std::shared_ptr<FrameBuffer> fb;
        {
            std::lock_guard<std::mutex> lock(g_viewer.mutex);
            fb = g_viewer.frame;
        }
        if (!fb || fb->width <= 0 || fb->height <= 0) return TRUE;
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
        double aspect = static_cast<double>(fb->width) / fb->height;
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

static void runView(const std::string &name, const std::string &url) {
    if (!NDIlib_initialize()) emitError("No se pudo inicializar NDI");
    g_viewer.sourceName = name.empty() ? "GDW Mirror · NDI" : name;

    HINSTANCE instance = GetModuleHandleA(nullptr);
    WNDCLASSA cls = {};
    cls.style = CS_DBLCLKS;
    cls.lpfnWndProc = viewerWndProc;
    cls.hInstance = instance;
    cls.lpszClassName = "GDWMirrorNDIViewer";
    cls.hCursor = LoadCursor(nullptr, IDC_ARROW);
    cls.hbrBackground = nullptr;
    RegisterClassA(&cls);

    std::string title = name.empty() ? "GDW Mirror - NDI" : "GDW Mirror - " + name;
    HWND hwnd = CreateWindowExA(0, cls.lpszClassName, title.c_str(), WS_POPUP,
                                CW_USEDEFAULT, CW_USEDEFAULT, 960, 540, nullptr, nullptr, instance, nullptr);
    if (!hwnd) emitError("No se pudo crear la ventana del visor");
    g_viewer.hwnd = hwnd;
    ShowWindow(hwnd, SW_SHOW);
    UpdateWindow(hwnd);
    SetForegroundWindow(hwnd);
    SetFocus(hwnd);

    std::thread([name, url]() { startViewerReceive(name, url); }).detach();

    emitJson("{\"type\":\"started\",\"name\":\"" + jsonEscape(name) + "\"}");
    MSG msg;
    while (GetMessageA(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageA(&msg);
    }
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
        for (int i = 2; i + 1 < argc; i++) {
            if (std::strcmp(argv[i], "--name") == 0) name = argv[++i];
            else if (std::strcmp(argv[i], "--url") == 0) url = argv[++i];
        }
        runView(name, url);
    } else {
        emitJson("{\"type\":\"help\",\"commands\":[\"displays\",\"discover\",\"send --display-id <id>\",\"view --name <name> --url <url>\"]}");
    }
    return 0;
}
