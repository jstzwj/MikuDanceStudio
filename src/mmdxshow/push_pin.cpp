#include "mmdxshow.hpp"

#include <algorithm>
#include <amvideo.h>
#include <uuids.h>
#include <vfwmsgs.h>
#include <cstring>
#include <new>

namespace {

void ProbeDisplayFormat(VIDEOINFOHEADER& video) {
    HDC dc = CreateDCA("DISPLAY", nullptr, nullptr, nullptr);
    if (!dc)
        return;
    auto& bitmap = video.bmiHeader;
    bitmap.biSize = sizeof bitmap;
    if (HBITMAP image = CreateCompatibleBitmap(dc, 1, 1)) {
        auto* info = reinterpret_cast<BITMAPINFO*>(&bitmap);
        GetDIBits(dc, image, 0, 1, nullptr, info, DIB_RGB_COLORS);
        GetDIBits(dc, image, 0, 1, nullptr, info, DIB_RGB_COLORS);
        DeleteObject(image);
    }
    DeleteDC(dc);
    if (bitmap.biBitCount <= 8 && !bitmap.biClrUsed)
        bitmap.biClrUsed = 1u << bitmap.biBitCount;
    if (bitmap.biClrImportant > bitmap.biClrUsed)
        bitmap.biClrImportant = 1u << (bitmap.biBitCount & 31);
    if (!bitmap.biSizeImage)
        bitmap.biSizeImage = DIBSIZE(bitmap);
}

} // namespace

CPushPinDIBSq::CPushPinDIBSq(HRESULT* result, CSource* parent)
    : CSourceStream(nullptr, result, parent, L"Out"), m_padF0{}, m_frameCount(0),
      m_displayBlock{} {
    InitializeCriticalSection(&m_csRender);
    InitializeCriticalSection(&m_csDisplay);
    auto* video = new (m_displayBlock) VIDEOINFOHEADER{};
    ProbeDisplayFormat(*video);
}

CPushPinDIBSq::~CPushPinDIBSq() {
    EndStream();
    StopWorker();
    DeleteCriticalSection(&m_csDisplay);
    DeleteCriticalSection(&m_csRender);
}

HRESULT CPushPinDIBSq::Configure(const BITMAPINFOHEADER& bitmap, int size, float fps) {
    // DirectShow timestamps use 100 ns units. MMDxShow truncates the rate first.
    if (!(fps >= 1.0f && fps <= 10000000.0f))
        return E_INVALIDARG;
    ScopedCriticalSection lock(m_pFilter->m_CritSec);
    if (m_pFilter->m_State != State_Stopped)
        return VFW_E_NOT_STOPPED;
    if (!m_pPushCfg) {
        m_pPushCfg.reset(new (std::nothrow) BITMAPINFOHEADER);
        if (!m_pPushCfg)
            return E_OUTOFMEMORY;
    }
    *m_pPushCfg = bitmap;
    m_nPushExtra = size;
    m_rtAvgPerFrame = 10000000 / static_cast<unsigned>(fps);
    m_bBitmapSet = true;
    m_bFrameAck = true;
    return S_OK;
}

HRESULT CPushPinDIBSq::Submit(const void* pixels) {
    ScopedCriticalSection lock(m_csRender);
    if (m_bStreamEnded)
        return E_FAIL;
    if (!pixels)
        return E_POINTER;
    m_bFrameAck = false;
    m_pFrameBits = pixels;
    m_bFrameReady = true;
    return S_OK;
}

HRESULT CPushPinDIBSq::EndStream() {
    ScopedCriticalSection lock(m_csRender);
    if (m_bStreamEnded)
        return E_FAIL;
    m_bStreamEnded = true;
    m_bFrameAck = false;
    m_bFrameReady = false;
    m_pFrameBits = nullptr;
    return S_OK;
}

HRESULT CPushPinDIBSq::FillBuffer(IMediaSample* sample) {
    if (!sample)
        return E_POINTER;
    if (m_bStreamEnded)
        return S_FALSE;
    if (!m_bBitmapSet || !m_mediaType.pbFormat || m_mediaType.cbFormat < sizeof(VIDEOINFOHEADER))
        return E_FAIL;

    BYTE* dst = nullptr;
    const HRESULT hr = sample->GetPointer(&dst);
    if (FAILED(hr))
        return hr;
    const LONG capacity = sample->GetSize();
    if (!dst || capacity < 0)
        return E_FAIL;

    // Do not hold the copy lock while waiting for the host or for graph shutdown.
    while (!m_bFrameReady && !m_bStreamEnded) {
        if (PendingCommand(1) && Request() == Command::Stop)
            return S_FALSE;
    }
    {
        ScopedCriticalSection lock(m_csRender);
        if (m_bStreamEnded)
            return S_FALSE;
        const auto* video = reinterpret_cast<const VIDEOINFOHEADER*>(m_mediaType.pbFormat);
        const DWORD bytes = video->bmiHeader.biSizeImage;
        m_bFrameReady = false;
        std::memcpy(dst, m_pFrameBits, (std::min)(bytes, static_cast<DWORD>(capacity)));
        m_pFrameBits = nullptr;
        m_bFrameAck = true;
    }
    REFERENCE_TIME start = m_frameCount * m_rtAvgPerFrame;
    REFERENCE_TIME end = start + m_rtAvgPerFrame;
    sample->SetTime(&start, &end);
    ++m_frameCount;
    sample->SetSyncPoint(TRUE);
    MMDXTrace("FillBuffer delivered frame %d\n", m_frameCount);
    return S_OK;
}

HRESULT CPushPinDIBSq::GetMediaType(AM_MEDIA_TYPE* type) {
    if (!type)
        return E_POINTER;
    ScopedCriticalSection lock(m_pFilter->m_CritSec);
    if (m_bStreamEnded || !m_bBitmapSet)
        return E_FAIL;

    VIDEOINFOHEADER video{};
    video.AvgTimePerFrame = m_rtAvgPerFrame;
    video.bmiHeader = *m_pPushCfg;
    if (type->cbFormat != sizeof video || !type->pbFormat) {
        auto* buffer = static_cast<BYTE*>(CoTaskMemAlloc(sizeof video));
        if (!buffer)
            return E_OUTOFMEMORY;
        CoTaskMemFree(type->pbFormat);
        type->pbFormat = buffer;
        type->cbFormat = sizeof video;
    }
    std::memcpy(type->pbFormat, &video, sizeof video);
    type->majortype = MEDIATYPE_Video;
    type->formattype = FORMAT_VideoInfo;
    type->subtype = MEDIASUBTYPE_ARGB32;
    type->bFixedSizeSamples = video.bmiHeader.biSizeImage != 0;
    if (type->bFixedSizeSamples)
        type->lSampleSize = video.bmiHeader.biSizeImage;
    return S_OK;
}

HRESULT CPushPinDIBSq::DecideBufferSize(IMemAllocator* allocator, ALLOCATOR_PROPERTIES* props) {
    if (!allocator || !props)
        return E_POINTER;
    ScopedCriticalSection lock(m_pFilter->m_CritSec);
    if (m_bStreamEnded || !m_bBitmapSet || !m_mediaType.pbFormat ||
        m_mediaType.cbFormat < sizeof(VIDEOINFOHEADER))
        return E_FAIL;
    const auto* video = reinterpret_cast<const VIDEOINFOHEADER*>(m_mediaType.pbFormat);
    const DWORD bytes = video->bmiHeader.biSizeImage;
    if (bytes > LONG_MAX)
        return E_INVALIDARG;
    props->cBuffers = 1;
    props->cbBuffer = (std::max)(props->cbBuffer, static_cast<LONG>(bytes));
    ALLOCATOR_PROPERTIES actual{};
    const HRESULT hr = allocator->SetProperties(props, &actual);
    if (FAILED(hr))
        return hr;
    return actual.cbBuffer >= props->cbBuffer ? S_OK : E_FAIL;
}
