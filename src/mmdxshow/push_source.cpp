#include "mmdxshow.hpp"

#include <new>

CPushSourceDIBSq::CPushSourceDIBSq(LPUNKNOWN outer, HRESULT* result)
    : CSource(nullptr, outer, &MMDXSHOW_CLSID_PushSourceDIBSq),
      m_pPin(new (std::nothrow) CPushPinDIBSq(result, this)) {
    if (!m_pPin)
        *result = E_OUTOFMEMORY;
}

CPushSourceDIBSq::~CPushSourceDIBSq() {
    // CSource owns the pins. Wake the worker before its pin is destroyed.
    if (m_pPin)
        m_pPin->EndStream();
}

CUnknown* MMDxShow_NewPushSourceDIBSq(LPUNKNOWN outer, HRESULT* result) {
    auto* source = new (std::nothrow) CPushSourceDIBSq(outer, result);
    if (!source)
        *result = E_OUTOFMEMORY;
    return source;
}

HRESULT STDMETHODCALLTYPE CPushSourceDIBSq::NonDelegatingQueryInterface(REFIID iid, void** object) {
    if (IsEqualIID(iid, MMDXSHOW_IID_IPushSource))
        return MMDxShow_ReturnSelf(static_cast<IPushSource*>(this), object);
    return CBaseFilter::NonDelegatingQueryInterface(iid, object);
}

HRESULT STDMETHODCALLTYPE CPushSourceDIBSq::QueryInterface(REFIID iid, void** object) {
    return m_pOuterUnknown->QueryInterface(iid, object);
}

ULONG STDMETHODCALLTYPE CPushSourceDIBSq::AddRef() {
    return m_pOuterUnknown->AddRef();
}

ULONG STDMETHODCALLTYPE CPushSourceDIBSq::Release() {
    return m_pOuterUnknown->Release();
}

STDMETHODIMP CPushSourceDIBSq::SetBitmapInfo(const void* bitmap, int size, float fps) {
    if (m_pPin->m_bStreamEnded)
        return E_FAIL;
    if (!bitmap)
        return E_POINTER;
    return m_pPin->Configure(*static_cast<const BITMAPINFOHEADER*>(bitmap), size, fps);
}

STDMETHODIMP CPushSourceDIBSq::GetStreamingState(void* state) {
    if (m_pPin->m_bStreamEnded)
        return E_FAIL;
    if (!state)
        return E_POINTER;
    *static_cast<BYTE*>(state) = m_pPin->m_bFrameAck.load();
    return S_OK;
}

STDMETHODIMP CPushSourceDIBSq::StartStreaming(DWORD_PTR bits) {
    return m_pPin->Submit(reinterpret_cast<const void*>(bits));
}

// Despite its name, this is the host's end-of-stream notification.
STDMETHODIMP CPushSourceDIBSq::BeginStreaming() {
    return m_pPin->EndStream();
}

STDMETHODIMP CPushSourceDIBSq::GetRate(float* version) {
    if (m_pPin->m_bStreamEnded)
        return E_FAIL;
    if (!version)
        return E_POINTER;
    *version = 1.02f;
    return S_OK;
}
