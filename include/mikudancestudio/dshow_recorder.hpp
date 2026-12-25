#pragma once

#include <cstdint>
#include <Windows.h>

struct IBaseFilter;
struct IFileSinkFilter;
struct IGraphBuilder;
struct IAMVfwCompressDialogs;
struct IMediaControl;
struct IMediaEvent;
struct IPin;

namespace mikudancestudio {

inline constexpr CLSID kMmdxShowClsid = {
    0x2f1713b8, 0xdd1f, 0x4186, {0x93, 0xbe, 0xfd, 0xa5, 0x0b, 0xf6, 0x87, 0xc7}};

// Application-facing interface of the MMDxShow source filter.
struct __declspec(uuid("ECFAB031-72BA-4120-B9F7-8A3D5FD38DEC")) IPushSource : IUnknown {
    virtual HRESULT STDMETHODCALLTYPE SetBitmapInfo(const void* pBitmapInfo, int n, float fps) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetStreamingState(void* pState) = 0;
    virtual HRESULT STDMETHODCALLTYPE StartStreaming(DWORD_PTR dwBits) = 0;
    virtual HRESULT STDMETHODCALLTYPE BeginStreaming() = 0;
    virtual HRESULT STDMETHODCALLTYPE GetRate(float* pRate) = 0;
};

// DirectShow recording graph owned by MMDApp.  The original x86 object is
// 27 four-byte slots (0x6C); on x64 the COM members use their native width.
struct DShowRecorder {
    IBaseFilter* compressor;
    IAMVfwCompressDialogs* compressorDialogs;
    void* compressorState;
    IGraphBuilder* graph;
    IBaseFilter* videoSource;
    IBaseFilter* videoGrabber;
    IBaseFilter* aviMux;
    IFileSinkFilter* fileWriter;
    IPin* sourceOutput;
    IPin* grabberInput;
    IPin* grabberOutput;
    IPin* compressorInput;
    IPin* compressorOutput;
    IPin* muxVideoInput;
    IPin* reservedInput0;
    IPin* reservedInput1;
    IPin* muxAudioInput;
    IMediaControl* mediaControl;
    IBaseFilter* waveSource;
    IPin* waveOutput;
    IBaseFilter* audioGrabber;
    IPin* audioGrabberInput;
    IPin* audioGrabberOutput;
    IMediaEvent* mediaEvent;
    std::int32_t compressorStateSize;
    std::int32_t selectedCodec;
    IPushSource* framePush;
};

class MMDApp;

inline bool ValidRecordingRate(float fps) {
    return fps >= 1.0f && fps <= 10000000.0f;
}

int FillCodecCombo(DShowRecorder* recorder, HWND combo, char english);
void RebindCodecOnComboChange(DShowRecorder* recorder, int index, HWND button, char english);
void ShowCodecConfigDialog(DShowRecorder* recorder, HWND dialog);
bool WaitForRecordedFrame(MMDApp& app);
bool BuildRecordingGraph(DShowRecorder* recorder, HWND window, unsigned char english,
                         const wchar_t* output, const BITMAPINFOHEADER& format, float fps,
                         const wchar_t* wavePath, float seconds);

#if INTPTR_MAX == INT32_MAX
static_assert(sizeof(DShowRecorder) == 0x6C);
#endif

} // namespace mikudancestudio
