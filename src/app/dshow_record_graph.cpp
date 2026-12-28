#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>
#include <dshow.h>
#include <ocidl.h>
#include <vfw.h>
#include <wrl/client.h>

#include <cstdlib>
#include <string>
#include <utility>

#include "../media/media_time.hpp"
#include "mikudancestudio/dshow_recorder.hpp"
#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/ported_funcs.hpp"

namespace mikudancestudio {
namespace {

using Microsoft::WRL::ComPtr;

#include "dshow_record_graph_jp.inc"

// The Sample Grabber is still installed with DirectShow, but qedit.h is no
// longer part of the SDK.
constexpr CLSID kClsidSampleGrabber = {
    0xc1f400a0, 0x3f08, 0x11d3, {0x9f, 0x0b, 0x00, 0x60, 0x08, 0x03, 0x9e, 0x37}};
struct ISampleGrabberCB;
MIDL_INTERFACE("6B652FFF-11FE-4FCE-92AD-0266B5D7C78F")
ISampleGrabber : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE SetOneShot(BOOL) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetMediaType(const AM_MEDIA_TYPE*) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetConnectedMediaType(AM_MEDIA_TYPE*) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetBufferSamples(BOOL) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetCurrentBuffer(LONG*, LONG*) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetCurrentSample(IMediaSample**) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetCallback(ISampleGrabberCB*, LONG) = 0;
};

template<class T> void Release(T*& slot) {
    if (auto* object = std::exchange(slot, nullptr))
        object->Release();
}

IPin* FindPin(IBaseFilter* filter, PIN_DIRECTION direction, int index = 0) {
    ComPtr<IEnumPins> pins;
    if (!filter || FAILED(filter->EnumPins(&pins)))
        return nullptr;
    ComPtr<IPin> pin;
    ULONG fetched;
    while (pins->Next(1, &pin, &fetched) == S_OK) {
        PIN_DIRECTION current;
        if (SUCCEEDED(pin->QueryDirection(&current)) && current == direction && index-- == 0)
            return pin.Detach();
    }
    return nullptr;
}

bool Connect(IGraphBuilder* graph, IPin* output, IPin* input) {
    return output && input && SUCCEEDED(graph->Connect(output, input));
}

ComPtr<IEnumMoniker> VideoCompressors(HWND combo = nullptr) {
    ComPtr<ICreateDevEnum> devices;
    if (FAILED(CoCreateInstance(CLSID_SystemDeviceEnum, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(&devices)))) {
        if (combo)
            MessageBoxA(combo, "Failed to create system enumerator", "DirectShow", 0);
        return {};
    }
    ComPtr<IEnumMoniker> codecs;
    const auto hr = devices->CreateClassEnumerator(CLSID_VideoCompressorCategory, &codecs, 0);
    if (FAILED(hr) && combo)
        MessageBoxA(combo, "Failed to create class enumerator", "DirectShow", 0);
    return codecs;
}

void ClearCodecState(DShowRecorder& rec) {
    std::free(std::exchange(rec.compressorState, nullptr));
    rec.compressorStateSize = 0;
}

void ReleaseProbe(DShowRecorder& rec) {
    Release(rec.compressorInput);
    Release(rec.sourceOutput);
    Release(rec.videoSource);
    Release(rec.graph);
}

HRESULT BindCompressor(DShowRecorder& rec) {
    Release(rec.compressor);
    Release(rec.compressorDialogs);
    if (rec.selectedCodec < 0)
        return S_FALSE;
    auto codecs = VideoCompressors();
    if (!codecs)
        return S_FALSE;
    ComPtr<IMoniker> moniker;
    ULONG fetched;
    for (int i = 0; i <= rec.selectedCodec; ++i)
        if (codecs->Next(1, &moniker, &fetched) != S_OK)
            return S_FALSE;
    const HRESULT hr = moniker->BindToObject(nullptr, nullptr, IID_PPV_ARGS(&rec.compressor));
    if (SUCCEEDED(hr))
        rec.compressor->QueryInterface(IID_PPV_ARGS(&rec.compressorDialogs));
    return hr;
}

void ProbeCodec(DShowRecorder& rec) {
    if (FAILED(CoCreateInstance(CLSID_FilterGraph, nullptr, CLSCTX_INPROC,
                                IID_PPV_ARGS(&rec.graph))) ||
        FAILED(CoCreateInstance(kMmdxShowClsid, nullptr, CLSCTX_INPROC,
                                IID_PPV_ARGS(&rec.videoSource))))
        return;
    rec.graph->AddFilter(rec.videoSource, L"File Source");
    rec.sourceOutput = FindPin(rec.videoSource, PINDIR_OUTPUT);
    ComPtr<IPushSource> push;
    if (SUCCEEDED(rec.videoSource->QueryInterface(IID_PPV_ARGS(&push)))) {
        BITMAPINFOHEADER bitmap{};
        bitmap.biSize = sizeof bitmap;
        bitmap.biWidth = bitmap.biHeight = 10;
        bitmap.biPlanes = 1;
        bitmap.biBitCount = 32;
        bitmap.biSizeImage = 10 * 10 * sizeof(DWORD);
        push->SetBitmapInfo(&bitmap, sizeof bitmap, 30.0f);
    }
}

void RestoreCodecState(const DShowRecorder& rec) {
    if (!rec.compressorDialogs || !rec.compressorState || rec.compressorStateSize <= 0)
        return;
#ifdef _WIN64
    // SendDriverMessage takes two 32-bit LONGs even when the state address is 64-bit.
    rec.compressorDialogs->SetState(rec.compressorState, rec.compressorStateSize);
#else
    rec.compressorDialogs->SendDriverMessage(ICM_SETSTATE, reinterpret_cast<LONG>(rec.compressorState),
                                              rec.compressorStateSize);
#endif
}

struct GraphMessages {
    HWND window;
    bool english;

    bool error(const char* en, const char* jp) const {
        MessageBoxA(window, english ? en : jp, "DirectShow", MB_OK);
        return false;
    }
};

bool AddGrabber(IGraphBuilder* graph, IBaseFilter** target, bool video, GraphMessages messages) {
    const auto fail = [&](const char* english, const char* japanese) {
        if (video)
            messages.error(english, japanese);
        return false;
    };
    if (FAILED(CoCreateInstance(kClsidSampleGrabber, nullptr, CLSCTX_INPROC, IID_PPV_ARGS(target))))
        return fail("Failed create a SampleGrabber filter", JP_SG_FILTER);
    ComPtr<ISampleGrabber> grabber;
    if (FAILED((*target)->QueryInterface(IID_PPV_ARGS(&grabber))))
        return fail("Failed create a SampleGrabber Interface", JP_SG_IF);
    AM_MEDIA_TYPE type{};
    type.bFixedSizeSamples = TRUE;
    type.lSampleSize = 1;
    type.majortype = video ? MEDIATYPE_Video : MEDIATYPE_Audio;
    if (video)
        type.subtype = MEDIASUBTYPE_ARGB32;
    if (FAILED(grabber->SetMediaType(&type)))
        return fail("Failed insert a SampleGrabber", JP_SG_INSERT);
    if (FAILED(graph->AddFilter(*target, video ? L"Sample Grabber" : L"AudioGrabber")))
        return fail("Could not add Sample Grabber filter to the graph.", JP_SG_ADD);
    return true;
}

bool AddVideoSource(DShowRecorder& rec, const BITMAPINFOHEADER& format, float fps,
                    GraphMessages messages) {
    if (FAILED(CoCreateInstance(kMmdxShowClsid, nullptr, CLSCTX_INPROC,
                                IID_PPV_ARGS(&rec.videoSource))))
        return messages.error("cannot read MMDxShow->dll\n\nthere is not 'MMDxShow->dll' in 'Data' "
                              "folder.\nplease download the newest ver. MikuMikuDance.",
                              JP_CANNOT_READ_DLL);
    if (FAILED(rec.graph->AddFilter(rec.videoSource, L"File Source")))
        return messages.error("Could not add DIB Sequential source filter to the graph.", JP_DIB_ADD);
    if (FAILED(rec.videoSource->QueryInterface(IID_PPV_ARGS(&rec.framePush))))
        return messages.error("Could not get DIB Sequential source filter interface.", JP_DIB_IF);
    float version = 0;
    if (FAILED(rec.framePush->GetRate(&version)) || version < 1.02f)
        return messages.error("MMDxShow->dll is too old.\n\nPlease get newest MikuMikuDance and put "
                              "MMDxShow->dll to 'Data'folder.", JP_DLL_OLD);
    return SUCCEEDED(rec.framePush->SetBitmapInfo(&format, sizeof format, fps));
}

bool ConnectVideo(DShowRecorder& rec, const wchar_t* path, GraphMessages messages) {
    auto* graph = rec.graph;
    ComPtr<ICaptureGraphBuilder2> builder;
    if (FAILED(CoCreateInstance(CLSID_CaptureGraphBuilder2, nullptr, CLSCTX_INPROC,
                                IID_PPV_ARGS(&builder))))
        return messages.error("failed create a CaptureGraphBuilder", JP_CGB);
    if (FAILED(builder->SetFiltergraph(graph)))
        return messages.error("failed set a filter graph", JP_SET_GRAPH);
    if (FAILED(builder->SetOutputFileName(&MEDIASUBTYPE_Avi, path, &rec.aviMux, &rec.fileWriter)))
        return messages.error("Cannot set up MUX and File Writer", JP_MUX);
    builder.Reset();

    if (rec.compressor && FAILED(graph->AddFilter(rec.compressor, L"Compressor")))
        return messages.error("Could not add selected compressor to the graph.", JP_DRIVER);
    rec.sourceOutput = FindPin(rec.videoSource, PINDIR_OUTPUT);
    rec.grabberInput = FindPin(rec.videoGrabber, PINDIR_INPUT);
    rec.grabberOutput = FindPin(rec.videoGrabber, PINDIR_OUTPUT);
    rec.muxVideoInput = FindPin(rec.aviMux, PINDIR_INPUT);
    if (!Connect(graph, rec.sourceOutput, rec.grabberInput))
        return messages.error("Could not connect SourcePin to pVideoIn.", JP_SRC_PIN);
    if (!rec.compressor) {
        if (!Connect(graph, rec.grabberOutput, rec.muxVideoInput))
            return messages.error("Could not connect pVideoOut to pMuxIn1.", JP_MUX_IN1);
        return true;
    }
    rec.compressorInput = FindPin(rec.compressor, PINDIR_INPUT);
    rec.compressorOutput = FindPin(rec.compressor, PINDIR_OUTPUT);
    if (!Connect(graph, rec.grabberOutput, rec.compressorInput))
        return messages.error("Could not connect pVideoOut to CompressorIn.", JP_COMP_IN);
    if (!Connect(graph, rec.compressorOutput, rec.muxVideoInput))
        return messages.error("Could not use selected compressor", JP_CANNOT_USE);
    RestoreCodecState(rec);
    return true;
}

void ReleaseAudio(DShowRecorder& rec) {
    Release(rec.audioGrabber);
    Release(rec.audioGrabberInput);
    Release(rec.audioGrabberOutput);
    Release(rec.waveOutput);
    Release(rec.waveSource);
    Release(rec.muxAudioInput);
}

void ConnectAudio(DShowRecorder& rec, const wchar_t* path, float seconds, GraphMessages messages) {
    auto* graph = rec.graph;
    if (FAILED(graph->AddSourceFilter(path, L"Source", &rec.waveSource))) {
        messages.error("Could not read WAVE file.\n\nTrying output only movie.", JP_WAVE_READ);
        return;
    }
    rec.waveOutput = FindPin(rec.waveSource, PINDIR_OUTPUT);
    rec.muxAudioInput = FindPin(rec.aviMux, PINDIR_INPUT, 1);
    if (AddGrabber(graph, &rec.audioGrabber, false, messages)) {
        rec.audioGrabberInput = FindPin(rec.audioGrabber, PINDIR_INPUT);
        rec.audioGrabberOutput = FindPin(rec.audioGrabber, PINDIR_OUTPUT);
    }
    if (!Connect(graph, rec.waveOutput, rec.audioGrabberInput) ||
        !Connect(graph, rec.audioGrabberOutput, rec.muxAudioInput)) {
        if (rec.audioGrabber)
            graph->RemoveFilter(rec.audioGrabber);
        graph->RemoveFilter(rec.waveSource);
        ReleaseAudio(rec);
        messages.error("Could not out Wave file.\n\nTrying output only movie.", JP_WAVE_OUT);
        return;
    }

    ComPtr<IAMStreamControl> stream;
    if (SUCCEEDED(rec.muxAudioInput->QueryInterface(IID_PPV_ARGS(&stream)))) {
        stream->StartAt(nullptr, 0);
        REFERENCE_TIME stop = MediaTicks(seconds, 10000000);
        stream->StopAt(&stop, FALSE, 0);
    }
    ComPtr<IConfigAviMux> mux;
    if (SUCCEEDED(rec.aviMux->QueryInterface(IID_PPV_ARGS(&mux))))
        mux->SetMasterStream(1);
}

bool RunGraph(DShowRecorder& rec, GraphMessages messages) {
    ComPtr<IMediaFilter> filter;
    if (SUCCEEDED(rec.graph->QueryInterface(IID_PPV_ARGS(&filter))) &&
        FAILED(filter->SetSyncSource(nullptr)))
        messages.error("Could not SetSyncSource NULL on the graph", JP_SYNC);

    ComPtr<IConfigInterleaving> interleave;
    if (FAILED(rec.aviMux->QueryInterface(IID_PPV_ARGS(&interleave))) ||
        FAILED(interleave->put_Mode(INTERLEAVE_FULL)))
        return messages.error("Could not set interleaving mode", JP_ILV_MODE);
    REFERENCE_TIME interval = 10000000;
    REFERENCE_TIME preroll = 7500000;
    if (FAILED(interleave->put_Interleaving(&interval, &preroll)))
        return messages.error("Could not put interleave time", JP_ILV_TIME);

    ComPtr<IMediaEvent> events;
    if (FAILED(rec.graph->QueryInterface(IID_PPV_ARGS(&events))) ||
        FAILED(rec.graph->QueryInterface(IID_PPV_ARGS(&rec.mediaControl))) ||
        FAILED(rec.mediaControl->Run()))
        return false;
    rec.mediaEvent = events.Detach();
    return true;
}


bool GraphEnded(IMediaEvent* events, long timeout) {
    if (!events)
        return false;
    long code;
    LONG_PTR first, second;
    for (;;) {
        const HRESULT hr = events->GetEvent(&code, &first, &second, timeout);
        if (hr != S_OK)
            return hr != E_ABORT;
        events->FreeEventParams(code, first, second);
        if (code == EC_COMPLETE || code == EC_USERABORT || code == EC_ERRORABORT)
            return true;
        timeout = 0;
    }
}

} // namespace

int FillCodecCombo(DShowRecorder* rec, HWND combo, char english) {
    TeardownDShowGraph(rec);
    SendMessageA(combo, CB_RESETCONTENT, 0, 0);
    auto codecs = VideoCompressors(combo);
    ComPtr<IMoniker> codec;
    ULONG fetched;
    while (codecs && codecs->Next(1, &codec, &fetched) == S_OK) {
        ComPtr<IPropertyBag> bag;
        if (FAILED(codec->BindToStorage(nullptr, nullptr, IID_PPV_ARGS(&bag))))
            continue;
        VARIANT name{};
        name.vt = VT_BSTR;
        if (bag->Read(L"FriendlyName", &name, nullptr) == S_OK && name.vt == VT_BSTR && name.bstrVal) {
            const int size = WideCharToMultiByte(CP_THREAD_ACP, 0, name.bstrVal, -1, nullptr, 0,
                                                 nullptr, nullptr);
            std::string label(size, '\0');
            if (size && WideCharToMultiByte(CP_THREAD_ACP, 0, name.bstrVal, -1, label.data(), size,
                                            nullptr, nullptr))
                SendMessageA(combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(label.c_str()));
        }
        VariantClear(&name);
    }
    const auto index = english
        ? SendMessageA(combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>("AVI Raw"))
        : SendMessageW(combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"\u672a\u5727\u7e2e"));
    SendMessageA(combo, CB_SETCURSEL, index, 0);
    return static_cast<int>(index);
}

void RebindCodecOnComboChange(DShowRecorder* rec, int index, HWND button, char english) {
    EnableWindow(button, FALSE);
    if (!rec)
        return;
    TeardownDShowGraph(rec);
    rec->selectedCodec = index;
    if (index < 0)
        return;
    ProbeCodec(*rec);
    if (FAILED(BindCompressor(*rec))) {
        MessageBoxA(button, english ? "This codec cannot use in DirectShow." : JP_CANNOT_DS,
                    "DirectShow", MB_OK);
        return;
    }
    if (!rec->compressorDialogs ||
        rec->compressorDialogs->ShowDialog(VfwCompressDialog_QueryConfig, button) != S_OK) {
        Release(rec->compressorDialogs);
        return;
    }
    EnableWindow(button, TRUE);
    if (rec->graph && SUCCEEDED(rec->graph->AddFilter(rec->compressor, L"Compressor"))) {
        rec->compressorInput = FindPin(rec->compressor, PINDIR_INPUT);
        Connect(rec->graph, rec->sourceOutput, rec->compressorInput);
    }
}

void ShowCodecConfigDialog(DShowRecorder* rec, HWND dialog) {
    if (!rec || !rec->compressorDialogs)
        return;
    auto* codec = rec->compressorDialogs;
    ClearCodecState(*rec);
    codec->ShowDialog(VfwCompressDialog_Config, dialog);
#ifdef _WIN64
    int size = 0;
    if (FAILED(codec->GetState(nullptr, &size)))
        return;
#else
    int size = codec->SendDriverMessage(ICM_GETSTATE, 0, 0);
#endif
    if (size <= 0)
        return;
    void* data = std::calloc(1, size);
    if (!data)
        return;
#ifdef _WIN64
    const auto hr = codec->GetState(data, &size);
#else
    const auto hr = codec->SendDriverMessage(ICM_GETSTATE, reinterpret_cast<LONG>(data), size);
#endif
    if (FAILED(hr)) {
        std::free(data);
        return;
    }
    rec->compressorState = data;
    rec->compressorStateSize = size;
}

bool BuildRecordingGraph(DShowRecorder* recorder, HWND window, unsigned char english,
                         const wchar_t* output, const BITMAPINFOHEADER& format, float fps,
                         const wchar_t* wavePath, float seconds) {
    if (!recorder)
        return false;
    auto& rec = *recorder;
    const GraphMessages messages{window, english != 0};
    const auto fail = [&] {
        TeardownDShowGraph(recorder);
        return false;
    };
    ReleaseProbe(rec);
    if (!ValidRecordingRate(fps))
        return fail();
    if (rec.compressor && BindCompressor(rec) != S_OK) {
        messages.error("Could not use selected compressor", JP_CANNOT_USE);
        return fail();
    }
    if (FAILED(CoCreateInstance(CLSID_FilterGraph, nullptr, CLSCTX_INPROC,
                                IID_PPV_ARGS(&rec.graph))) ||
        !AddVideoSource(rec, format, fps, messages) ||
        !AddGrabber(rec.graph, &rec.videoGrabber, true, messages) ||
        !ConnectVideo(rec, output, messages))
        return fail();
    if (wavePath)
        ConnectAudio(rec, wavePath, seconds, messages);
    if (!RunGraph(rec, messages))
        return fail();
    return true;
}

bool WaitForRecordedFrame(MMDApp& app) {
    auto* rec = app.Recorder();
    auto* complete = app.RecordingCompletionFlag();
    if (!rec || !rec->framePush || !complete)
        return true;
    // The pin borrows the readback buffer until the sample has been copied.
    for (;;) {
        if (GraphEnded(rec->mediaEvent, 0)) {
            Release(rec->mediaEvent);
            break;
        }
        if (rec->framePush->GetStreamingState(complete) != S_OK)
            break;
        if (*complete)
            return true;
        MSG message;
        while (PeekMessageA(&message, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&message);
            DispatchMessageA(&message);
            if (!app.FrameStepPlayback())
                return false;
        }
        Sleep(1);
    }
    FinishAviRecord(&app);
    return false;
}

void TeardownDShowGraph(DShowRecorder* recorder) {
    if (!recorder)
        return;
    auto rec = std::exchange(*recorder, DShowRecorder{});
    // The legacy BeginStreaming method signals end of stream.
    if (rec.framePush && rec.framePush->BeginStreaming() == S_OK && rec.mediaEvent) {
        while (!GraphEnded(rec.mediaEvent, 1)) {
            OAFilterState state;
            if (rec.mediaControl && rec.mediaControl->GetState(0, &state) == S_OK &&
                state == State_Stopped)
                break;
            MSG message;
            while (PeekMessageA(&message, nullptr, 0, 0, PM_REMOVE)) {
                TranslateMessage(&message);
                DispatchMessageA(&message);
            }
        }
    }
    if (rec.mediaControl)
        rec.mediaControl->Stop();

    Release(rec.mediaEvent);
    Release(rec.mediaControl);
    ReleaseAudio(rec);
    Release(rec.reservedInput1);
    Release(rec.reservedInput0);
    Release(rec.muxVideoInput);
    Release(rec.compressorOutput);
    Release(rec.compressorInput);
    Release(rec.grabberOutput);
    Release(rec.grabberInput);
    Release(rec.sourceOutput);
    Release(rec.fileWriter);
    Release(rec.aviMux);
    Release(rec.videoGrabber);
    Release(rec.framePush);
    Release(rec.videoSource);
    Release(rec.graph);
    ClearCodecState(rec);
    Release(rec.compressorDialogs);
    Release(rec.compressor);
}

} // namespace mikudancestudio
