#include "mmdxshow.hpp"
#include <new>
#include <stdlib.h>  // _wtoi
#include <evcode.h>
#include <vfwmsgs.h>
#include <wrl/client.h>

// =============================================================================
// Undeclared-slot access + extern GUID re-declarations
// =============================================================================

// GUIDs instantiated in dll_main.cpp (DEFINE_GUID = extern "C" linkage).
extern "C" {
extern const GUID MMDXSHOW_GUID_NULL;          // .rdata 0x100089EC
extern const GUID MMDXSHOW_CLSID_FilterMapper; // .rdata 0x10008680
extern const GUID MMDXSHOW_IID_IFilterMapper;  // .rdata 0x100085C0
}

// .rdata 0x10008660 {1E651CC0-B199-11D0-8212-00C04FC32C45}: the DirectShow
// memory-allocator CLSID used by InitAllocator; and .rdata 0x100085F0 = IID_IMemAllocator.
static const GUID MMDXSHOW_CLSID_MemoryAllocator = {
    0x1e651cc0, 0xb199, 0x11d0, {0x82, 0x12, 0x0, 0xc0, 0x4f, 0xc3, 0x2c, 0x45}};
static const GUID MMDXSHOW_IID_IMemAllocator = {
    0x56a8689c, 0xad4, 0x11ce, {0xb0, 0x3a, 0x0, 0x20, 0xaf, 0xb, 0xa7, 0x70}};
// .rdata 0x100085E0 = IID_IMemInputPin (peer QI in CheckConnect)
static const GUID MMDXSHOW_IID_IMemInputPin = {
    0x56a8689d, 0xad4, 0x11ce, {0xb0, 0x3a, 0x0, 0x20, 0xaf, 0xb, 0xa7, 0x70}};
// .rdata 0x10008590 {56A868A2-0AD4-11CE-B03A-0020AF0BA770} (JoinFilterGraph QI)
static const GUID MMDXSHOW_IID_56A868A2 = {
    0x56a868a2, 0xad4, 0x11ce, {0xb0, 0x3a, 0x0, 0x20, 0xaf, 0xb, 0xa7, 0x70}};

// Native member access preserves compiler-adjusted COM base pointers.
static inline CLSID& F_clsid(CBaseFilter* filter) {
    return filter->m_clsid;
}
static inline CRITICAL_SECTION*& F_pLock(CBaseFilter* filter) {
    return filter->m_pLockSlot;
}
static inline FILTER_STATE& F_state(CBaseFilter* filter) {
    return filter->m_State;
}
static inline IFilterGraph*& F_pGraph(CBaseFilter* filter) {
    return filter->m_pGraph;
}
static inline IUnknown*& F_pEventSink(CBaseFilter* filter) {
    return filter->m_pEventSink;
}

struct MMDxShowStateAccess {
#if defined(_M_X64)
    static_assert(offsetof(CBasePin, m_pLock) == 0x40);
    static_assert(offsetof(CBasePin, m_bRun) == 0x48);
    static_assert(offsetof(CBasePin, m_bConnectWhileActive) == 0x49);
    static_assert(offsetof(CBasePin, m_bEnumPeerTypesFirst) == 0x4A);
    static_assert(offsetof(CBasePin, m_mediaType) == 0x68);
    static_assert(offsetof(CBasePin, m_tStart) == 0xC0);
    static_assert(offsetof(CBasePin, m_tStop) == 0xC8);
    static_assert(offsetof(CBasePin, m_dRate) == 0xD0);
    static_assert(offsetof(CAMThread, m_hThread) == 0x20);
    static_assert(offsetof(CAMThread, m_CritSecSend) == 0x28);
#else
    static_assert(offsetof(CBasePin, m_pLock) == 0x20);
    static_assert(offsetof(CBasePin, m_bRun) == 0x24);
    static_assert(offsetof(CBasePin, m_bConnectWhileActive) == 0x25);
    static_assert(offsetof(CBasePin, m_bEnumPeerTypesFirst) == 0x26);
    static_assert(offsetof(CBasePin, m_mediaType) == 0x34);
    static_assert(offsetof(CBasePin, m_tStart) == 0x80);
    static_assert(offsetof(CBasePin, m_tStop) == 0x88);
    static_assert(offsetof(CBasePin, m_dRate) == 0x90);
    static_assert(offsetof(CAMThread, m_hThread) == 0x14);
    static_assert(offsetof(CAMThread, m_CritSecSend) == 0x18);
#endif
    static WCHAR*& P_pNameW(CBasePin* pin) { return pin->m_pName; }
    static PIN_DIRECTION& P_dir(CBasePin* pin) { return pin->m_dir; }
    static CRITICAL_SECTION*& P_pLock(CBasePin* pin) { return pin->m_pLock; }
    static unsigned char& RunFlag(CBasePin* pin) { return pin->m_bRun; }
    static unsigned char& ConnectWhileActive(CBasePin* pin) { return pin->m_bConnectWhileActive; }
    static unsigned char& EnumPeerTypesFirst(CBasePin* pin) { return pin->m_bEnumPeerTypesFirst; }
    static CBaseFilter*& FilterBackPointer(CBasePin* pin) { return pin->m_pFilter; }
    static CBaseFilter*& P_pOwner(CBasePin* pin) { return pin->m_pFilterOwner; }
    static IPin*& P_connected(CBasePin* pin) { return pin->m_Connected; }
    static IMemAllocator*& P_alloc(CBasePin* pin) { return pin->m_pAllocator; }
    static IMemInputPin*& P_input(CBasePin* pin) { return pin->m_pInputPin; }
    static void*& P_pNotify(CBasePin* pin) { return pin->m_pQSink; }
    static AM_MEDIA_TYPE& P_mt(CBasePin* pin) { return pin->m_mediaType; }
    static REFERENCE_TIME& P_tStart(CBasePin* pin) { return pin->m_tStart; }
    static REFERENCE_TIME& P_tStop(CBasePin* pin) { return pin->m_tStop; }
    static double& P_dRate(CBasePin* pin) { return pin->m_dRate; }
};

// =============================================================================
// Small support helpers (original VAs in banners)
// =============================================================================

// VA 0x10005C90 - lstrlenW equivalent (byte-exact loop)
static int MMDxShow_wcslen(LPCWSTR p) {
    int n = -1;
    do {
        ++n;
    } while (p[n]);
    return n;
}

// VA 0x10005C50 - bounded wide-string copy: copies at most a3-1 wchars and
// always NUL-terminates; stops at the source NUL.
static WCHAR* MMDxShow_wcsncpyClamp(WCHAR* dst, const WCHAR* src, int cchMax) {
    if (cchMax == 0)
        return dst;
    for (int i = 1; i < cchMax; ++i) {
        WCHAR c = *src;
        *dst++ = *src++;
        if (c == 0)
            return dst; // early-out on embedded NUL
    }
    *dst = 0; // clamp termination
    return dst;
}

// VA 0x10005CB0 - "%d" -> wide (wsprintfA + MultiByteToWideChar, 32 wchars)
static int MMDxShow_IntToWide(int v, LPWSTR dst) {
    CHAR buf[32];
    wsprintfA(buf, "%d", v);
    return MultiByteToWideChar(0, 0, buf, -1, dst, 32);
}

// VA 0x10002A70 - CBaseFilter::NotifyEvent: forward an event code through the
// graph's IMediaEventSink (slot +0x44).  EC-complete-style codes (==1) pass
// the filter's IBaseFilter subobject as p2.
static HRESULT MMDxShow_NotifyEvent(CBaseFilter* pFilter, LONG lCode, LONG_PTR lParam1,
                                    LONG_PTR lParam2) {
    IUnknown* pSink = F_pEventSink(pFilter);
    if (pSink == NULL)
        return E_POINTER;
    LONG_PTR p2 = (lCode == 1) ? (LONG_PTR) static_cast<IBaseFilter*>(pFilter) : lParam2;
    // IMediaEventSink::Notify = vtable slot +0x0C
    return reinterpret_cast<IMediaEventSink*>(pSink)->Notify(lCode, lParam1, p2);
}

// =============================================================================
// CMediaType comparison helpers (C ABI, AM_MEDIA_TYPE*)
//   Used by CheckMediaType (0x100021E0 / 0x10001430) and the connection
//   machinery (0x10004080 -> 0x10003F90).  AM_MEDIA_TYPE offsets used below
//   (validated against the binary): +0x00 majortype, +0x10 subtype,
//   +0x2C formattype, +0x40 cbFormat, +0x44 pbFormat (GUID_NULL at 0x100089EC).
// =============================================================================

// VA 0x10004DD0 - partial equality: majortype, subtype, formattype, then
// cbFormat bytes of pbFormat.  Returns TRUE when all equal.
static BOOL MMDxShow_MediaTypePartialEqual(const AM_MEDIA_TYPE* pmt1, const AM_MEDIA_TYPE* pmt2) {
    if (!MMDxShow_IsEqualGUID16(&pmt1->majortype, &pmt2->majortype))
        return FALSE;
    if (!MMDxShow_IsEqualGUID16(&pmt1->subtype, &pmt2->subtype))
        return FALSE;
    if (!MMDxShow_IsEqualGUID16(&pmt1->formattype, &pmt2->formattype))
        return FALSE;
    if (pmt1->cbFormat != pmt2->cbFormat)
        return FALSE;
    if (pmt1->cbFormat == 0)
        return TRUE;
    // the original is an unrolled memcmp over the format block
    return memcmp(pmt1->pbFormat, pmt2->pbFormat, pmt1->cbFormat) == 0;
}

// VA 0x10004BA0 - TRUE when the media type's majortype OR formattype is the
// GUID_NULL wildcard (0x100089EC) â€” i.e. the type cannot be matched exactly.
static BOOL MMDxShow_MediaTypeIsWildcard(const AM_MEDIA_TYPE* pmt) {
    if (MMDxShow_IsEqualGUID16(&pmt->majortype, &MMDXSHOW_GUID_NULL))
        return TRUE;
    if (MMDxShow_IsEqualGUID16(&pmt->formattype, &MMDXSHOW_GUID_NULL))
        return TRUE;
    return FALSE;
}

// VA 0x10004BD0 - partial match with GUID_NULL wildcards: pmtMatch's
// majortype must be GUID_NULL or equal; its subtype likewise; a GUID_NULL
// formattype matches anything, otherwise formattype must be equal and the
// format blocks byte-identical.
static BOOL MMDxShow_MediaTypePartialMatch(const AM_MEDIA_TYPE* pmt,
                                           const AM_MEDIA_TYPE* pmtMatch) {
    if (MMDxShow_IsEqualGUID16(&pmtMatch->majortype, &MMDXSHOW_GUID_NULL) ||
        MMDxShow_IsEqualGUID16(&pmt->majortype, &pmtMatch->majortype)) {
        if (!MMDxShow_IsEqualGUID16(&pmtMatch->subtype, &MMDXSHOW_GUID_NULL) &&
            !MMDxShow_IsEqualGUID16(&pmt->subtype, &pmtMatch->subtype))
            return FALSE;
        if (MMDxShow_IsEqualGUID16(&pmtMatch->formattype, &MMDXSHOW_GUID_NULL))
            return TRUE;
        if (!MMDxShow_IsEqualGUID16(&pmt->formattype, &pmtMatch->formattype))
            return FALSE;
        if (pmt->cbFormat != pmtMatch->cbFormat)
            return FALSE;
        if (pmt->cbFormat == 0)
            return TRUE;
        return memcmp(pmt->pbFormat, pmtMatch->pbFormat, pmt->cbFormat) == 0;
    }
    return FALSE; // majortype mismatch and not a wildcard
}

// VA 0x10004F50 - free a heap (CoTaskMemAlloc'd) AM_MEDIA_TYPE: free its
// innards first, then the struct itself.  NULL is a no-op.
static void MMDxShow_DeleteMediaType(AM_MEDIA_TYPE* pmt) {
    if (pmt != NULL) {
        MMDxShow_FreeMediaType(pmt); // 0x10004D70
        CoTaskMemFree(pmt);
    }
}

// =============================================================================
// CUnknown â€” delegating (outer) IUnknown for the interface branches
//   0x10001180 (QI), 0x10001710 (AddRef), 0x100011A0 (Release) are the
//   IBaseFilter/IPin sub-vtable entries; 0x10001900/0x10001920/0x10002740 are
//   the IAMovieSetup/IQualityControl (+0x10 subobject) wrappers of the same
//   thunks.  MSVC regenerates all of them from these definitions.
// =============================================================================

// 0x10001180 family
STDMETHODIMP CBaseFilter::QueryInterface(REFIID riid, void** ppv) {
    return m_pOuterUnknown->QueryInterface(riid, ppv);
}

// 0x10001710 family
STDMETHODIMP_(ULONG) CBaseFilter::AddRef() {
    return m_pOuterUnknown->AddRef();
}

// 0x100011A0 family
STDMETHODIMP_(ULONG) CBaseFilter::Release() {
    return m_pOuterUnknown->Release();
}

STDMETHODIMP CBasePin::QueryInterface(REFIID riid, void** ppv) {
    return m_pOuterUnknown->QueryInterface(riid, ppv);
}

STDMETHODIMP_(ULONG) CBasePin::AddRef() {
    return m_pOuterUnknown->AddRef();
}

STDMETHODIMP_(ULONG) CBasePin::Release() {
    return m_pOuterUnknown->Release();
}

// =============================================================================
// CUnknown â€” NonDelegating trio (shared interlocked stubs 0x10005080/0x100050A0)
// =============================================================================

// 0x10005080: InterlockedIncrement then the min-1 clamp.
STDMETHODIMP_(ULONG) CUnknown::NonDelegatingAddRef() {
    InterlockedIncrement(&m_cRef);
    const ULONG c = static_cast<ULONG>(m_cRef);
    return c <= 1 ? 1 : c; // 0x10005095
}

// 0x100050A0: on zero, re-increment to 1 (0x100050B4) and invoke the scalar
// deleting dtor (primary vtable +0x0C) with flag 1; else the min-1 clamp.
STDMETHODIMP_(ULONG) CUnknown::NonDelegatingRelease() {
    if (InterlockedDecrement(&m_cRef) == 0) {
        ++m_cRef;    // 0x100050B4
        delete this; // 0x100050C0
        return 0;
    }
    const ULONG c = static_cast<ULONG>(m_cRef);
    return c <= 1 ? 1 : c;
}

// Base-level QI default: every concrete class overrides this (CBaseFilter
// 0x10002790, CBasePin 0x10002DC0); the shared tail (0x10005030 shape) is
// IUnknown-or-E_NOINTERFACE.
STDMETHODIMP CUnknown::NonDelegatingQueryInterface(REFIID riid, void** ppv) {
    static const GUID kIID_IUnknown_ = {
        0x00000000, 0x0000, 0x0000, {0xC0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46}};
    if (MMDxShow_IsEqualGUID16(&riid, &kIID_IUnknown_))
        return MMDxShow_ReturnSelf(static_cast<INonDelegatingUnknown*>(this), ppv);
    return E_NOINTERFACE;
}

// ~CUnknown â€” the base destructor is a no-op in the original (inlined into
// the derived destructor cores: 0x10001F20 -> 0x10003600 filter side,
// 0x10001DC0 -> 0x10002D50/0x10005D50 pin side, both of which are ported as
// ~CSource / ~CSourceStream below).
CUnknown::~CUnknown() {
}

CAMThread::CAMThread()
    : m_hEventSend(CreateEventW(nullptr, TRUE, FALSE, nullptr)),
      m_hEventReply(CreateEventW(nullptr, FALSE, FALSE, nullptr)) {
    InitializeCriticalSection(&m_CritSecSend);
    InitializeCriticalSection(&m_CritSecReply);
}

CAMThread::~CAMThread() {
    JoinWorker();
    DeleteCriticalSection(&m_CritSecReply);
    DeleteCriticalSection(&m_CritSecSend);
    if (m_hEventReply)
        CloseHandle(m_hEventReply);
    if (m_hEventSend)
        CloseHandle(m_hEventSend);
}

static DWORD WINAPI StreamThread(void* context) {
    const auto hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED | COINIT_DISABLE_OLE1DDE);
    const DWORD result = static_cast<CAMThread*>(context)->ThreadProc();
    if (SUCCEEDED(hr))
        CoUninitialize();
    return result;
}

HRESULT CAMThread::StartWorker() {
    if (m_hThread || !m_hEventSend || !m_hEventReply)
        return E_FAIL;
    m_hThread = CreateThread(nullptr, 0, StreamThread, this, 0, nullptr);
    if (!m_hThread)
        return HRESULT_FROM_WIN32(GetLastError());
    const HRESULT hr = CallWorker(Command::Init);
    if (FAILED(hr)) {
        JoinWorker();
        return hr;
    }
    return CallWorker(Command::Pause);
}

void CAMThread::JoinWorker() {
    if (m_hThread) {
        WaitForSingleObject(m_hThread, INFINITE);
        CloseHandle(m_hThread);
        m_hThread = nullptr;
    }
}

HRESULT CAMThread::StopWorker() {
    if (!m_hThread)
        return S_OK;
    HRESULT hr = CallWorker(Command::Stop);
    if (SUCCEEDED(hr))
        hr = CallWorker(Command::Exit);
    JoinWorker();
    return hr;
}

HRESULT CAMThread::CallWorker(Command command) {
    ScopedCriticalSection lock(m_CritSecSend);
    if (!m_hThread)
        return E_FAIL;
    m_uParam = command;
    SetEvent(m_hEventSend);
    const HANDLE handles[] = {m_hEventReply, m_hThread};
    return WaitForMultipleObjects(2, handles, FALSE, INFINITE) == WAIT_OBJECT_0
               ? m_uReply : E_FAIL;
}

bool CAMThread::PendingCommand(DWORD timeout) const {
    return WaitForSingleObject(m_hEventSend, timeout) == WAIT_OBJECT_0;
}

void CAMThread::Reply(HRESULT result) {
    m_uReply = result;
    ResetEvent(m_hEventSend);
    SetEvent(m_hEventReply);
}

DWORD CAMThread::ThreadProc() {
    while (PendingCommand(INFINITE) && Request() != Command::Init)
        Reply(E_UNEXPECTED);
    const auto hr = static_cast<HRESULT>(OnThreadInit());
    if (FAILED(hr)) {
        OnThreadExit();
        Reply(hr);
        return 1;
    }
    Reply(S_OK);
    while (PendingCommand(INFINITE)) {
        switch (Request()) {
        case Command::Pause:
        case Command::Run:
            Reply(S_OK);
            DoBufferProcessingLoop();
            break;
        case Command::Stop:
            Reply(S_OK);
            break;
        case Command::Exit:
            Reply(S_OK);
            return FAILED(static_cast<HRESULT>(OnThreadExit()));
        default:
            Reply(E_NOTIMPL);
            break;
        }
    }
    return 1;
}

DWORD CSourceStream::DoBufferProcessingLoop() {
    OnLoopEnter();
    for (;;) {
        if (PendingCommand()) {
            const auto command = Request();
            // Leave Stop pending for ThreadProc to acknowledge after the last sample.
            if (command == Command::Stop)
                return S_FALSE;
            Reply(command == Command::Pause || command == Command::Run ? S_OK : E_UNEXPECTED);
            continue;
        }
        Microsoft::WRL::ComPtr<IMediaSample> sample;
        if (FAILED(GetDeliveryBuffer(&sample, nullptr, nullptr, 0))) {
            Sleep(1);
            continue;
        }
        const HRESULT hr = FillBuffer(sample.Get());
        if (hr == S_OK) {
            const HRESULT delivered = Deliver(sample.Get());
            if (delivered == S_OK)
                continue;
            MMDxShow_NotifyEvent(m_pFilter, EC_ERRORABORT, FAILED(delivered) ? delivered : E_FAIL, 0);
            return S_OK;
        }
        sample.Reset();
        if (PendingCommand() && Request() == Command::Stop)
            return S_FALSE;
        DeliverEndOfStream();
        if (hr == S_FALSE)
            return S_OK;
        MMDxShow_NotifyEvent(m_pFilter, EC_ERRORABORT, hr, 0);
        return hr;
    }
}

// =============================================================================
// CBaseFilter â€” primary-vtable continued
// =============================================================================

// VA 0x100028B0 - StreamTime (was Filter_v10_StreamTime): current graph-clock
// time minus m_tStart.  VFW_E_NO_CLOCK (0x80040213) when no clock is set.
// strmbase spells the argument CRefTime& â€” same single pointer in the ABI.
HRESULT CBaseFilter::StreamTime(REFERENCE_TIME* prtStream) {
    if (m_pClock == NULL)
        return (HRESULT)0x80040213; // VFW_E_NO_CLOCK
    // IReferenceClock::GetTime = vtable slot +0x0C
    const HRESULT hr = m_pClock->GetTime(prtStream);
    if (hr < 0)
        return hr;
    // 0x100028d7..0x100628df: 32-bit lo/hi subtract with borrow == plain
    // 64-bit wrap-around subtraction
    *prtStream = (REFERENCE_TIME)((ULONGLONG)*prtStream - (ULONGLONG)m_tStart);
    return S_OK;
}

// VA 0x10002AB0 - GetPinVersion: plain member fetch.
LONG CBaseFilter::GetPinVersion() {
    return m_PinVersion; // +0x48
}

// VA 0x100011D0 - GetSetupData (was Filter_v20): returns NULL (the shared
// `xor eax,eax; ret` stub), so Register/Unregister treat it as "no setup
// data" and take their S_FALSE early-out â€” see those bodies.
const MMDXSHOW_FILTER_SETUP* CBaseFilter::GetSetupData() {
    return NULL;
}

// =============================================================================
// CBaseFilter â€” IBaseFilter / IPersist (sub-vtable at object +0x0C)
// =============================================================================

// VA 0x10002860 - IPersist::GetClassID: copy the 16-byte CLSID stored by the
// ctor at +0x28 (x86) / +0x40 (x64).
STDMETHODIMP CBaseFilter::GetClassID(CLSID* pClassID) {
    if (pClassID == NULL)
        return E_POINTER;
    *pClassID = m_clsid; // x86 this[7..10] / x64 this[8..11]
    return S_OK;
}

// VA 0x10002890 - GetState: the original ignores dwMillis entirely.
STDMETHODIMP CBaseFilter::GetState(DWORD /*dwMillis*/, FILTER_STATE* pState) {
    if (pState == NULL)
        return E_POINTER;
    *pState = m_State; // +0x14
    return S_OK;
}

// VA 0x100037A0 - Stop: when running/paused, call each CONNECTED pin's
// primary-vtable +0x18 entry (Inactive â€” which parks the worker thread);
// keep only the first failure.  State -> State_Stopped.
STDMETHODIMP CBaseFilter::Stop() {
    EnterCriticalSection(F_pLock(this)); // *(this+0x38)
    HRESULT hr = S_OK;
    if (m_State != State_Stopped) {
        const int cPins = GetPinCount(); // slot +0x18
        for (int i = 0; i < cPins; ++i) {
            CBasePin* pPin = GetPin(i); // slot +0x1C
            if (MMDxShowStateAccess::P_connected(pPin) != NULL) {
                const HRESULT hrPin = pPin->Inactive(); // slot +0x18
                if (hrPin < 0 && hr >= 0)
                    hr = hrPin;
            }
        }
    }
    m_State = State_Stopped; // 0x1000382a
    LeaveCriticalSection(F_pLock(this));
    return hr;
}

// VA 0x10003850 - Pause: if already paused, or there are no pins, just set
// State_Paused.  Otherwise call each connected pin's primary-vtable +0x14
// entry (Active â€” thread start + allocator commit; the binary dispatches it
// with NO stack argument) and fail out on the first error.
STDMETHODIMP CBaseFilter::Pause() {
    EnterCriticalSection(F_pLock(this));
    if (m_State != State_Stopped) {
        m_State = State_Paused; // 0x100038cf
        LeaveCriticalSection(F_pLock(this));
        return S_OK;
    }
    const int cPins = GetPinCount();
    if (cPins > 0) {
        for (int i = 0; i < cPins; ++i) {
            CBasePin* pPin = GetPin(i);
            if (MMDxShowStateAccess::P_connected(pPin) != NULL) {
                const HRESULT hr = pPin->Active(); // slot +0x14
                if (hr < 0) {
                    LeaveCriticalSection(F_pLock(this));
                    return hr;
                }
            }
        }
    }
    m_State = State_Paused;
    LeaveCriticalSection(F_pLock(this));
    return S_OK;
}

// VA 0x10003910 - Run(tStart): store m_tStart; when stopped, Pause() first;
// unless already running, forward tStart to every connected pin's
// primary-vtable +0x1C entry = CBasePin::Run(REFERENCE_TIME) (the 0x10003040
// stub ignores the value); State -> State_Running.
STDMETHODIMP CBaseFilter::Run(REFERENCE_TIME tStart) {
    EnterCriticalSection(F_pLock(this));
    m_tStart = tStart; // +0x20/+0x24
    if (m_State == State_Stopped) {
        const HRESULT hr = Pause(); // sub-vtable +0x14
        if (hr < 0) {
            LeaveCriticalSection(F_pLock(this));
            return hr;
        }
    }
    if (m_State != State_Running) {
        const int cPins = GetPinCount();
        for (int i = 0; i < cPins; ++i) {
            CBasePin* pPin = GetPin(i);
            if (MMDxShowStateAccess::P_connected(pPin) != NULL) {
                // slot +0x1C receives the start time.  In the original this
                // slot was reached by pushing tStart as two 32-bit stack
                // words (ret 8) through pointer casts; a plain C++ call to
                // Run(REFERENCE_TIME) emits the identical 8 argument bytes.
                const HRESULT hr = pPin->Run(tStart);
                if (hr < 0) {
                    LeaveCriticalSection(F_pLock(this));
                    return hr;
                }
            }
        }
    }
    m_State = State_Running; // 0x100039cf
    LeaveCriticalSection(F_pLock(this));
    return S_OK;
}

// VA 0x10003680 - SetSyncSource: AddRef the new clock, Release the old.
STDMETHODIMP CBaseFilter::SetSyncSource(IReferenceClock* pClock) {
    EnterCriticalSection(F_pLock(this));
    if (pClock != NULL)
        pClock->AddRef();
    if (m_pClock != NULL)
        m_pClock->Release();
    m_pClock = pClock; // +0x18
    LeaveCriticalSection(F_pLock(this));
    return S_OK;
}

// VA 0x10003700 - GetSyncSource: AddRef'd transfer.
STDMETHODIMP CBaseFilter::GetSyncSource(IReferenceClock** ppClock) {
    if (ppClock == NULL)
        return E_POINTER;
    EnterCriticalSection(F_pLock(this));
    if (m_pClock != NULL)
        m_pClock->AddRef();
    *ppClock = m_pClock;
    LeaveCriticalSection(F_pLock(this));
    return S_OK;
}

// VA 0x10004A10 (x64 0x180004B70) - EnumPins: news a 0x30-byte (x64
// 0x48-byte) CEnumPins on the primary subobject.
STDMETHODIMP CBaseFilter::EnumPins(IEnumPins** ppEnum) {
    if (ppEnum == NULL)
        return E_POINTER;
    CEnumPins* pEnum = new CEnumPins(this, NULL); // operator new(0x30) / x64 new(0x48)
    *ppEnum = pEnum;
    return pEnum != NULL ? S_OK : E_OUTOFMEMORY;
}

// VA 0x10001CA0 - FindPin: Id is the decimal pin index (1-based); returns the
// +0x0C IPin subobject AddRef'd.  VFW_E_NOT_FOUND (0x80040216) otherwise.
STDMETHODIMP CBaseFilter::FindPin(LPCWSTR Id, IPin** ppPin) {
    if (ppPin == NULL)
        return E_POINTER;
    CBasePin* pPin = GetPin(_wtoi(Id) - 1); // slot +0x1C
    *ppPin = pPin ? static_cast<IPin*>(pPin) : NULL;
    if (pPin == NULL)
        return (HRESULT)0x80040216; // VFW_E_NOT_FOUND
    static_cast<IPin*>(pPin)->AddRef();
    return S_OK;
}

// VA 0x100028F0 - QueryFilterInfo: instance name from +0x3C, graph from
// +0x40 (AddRef'd).
STDMETHODIMP CBaseFilter::QueryFilterInfo(FILTER_INFO* pInfo) {
    if (pInfo == NULL)
        return E_POINTER;
    if (m_pName != NULL)
        MMDxShow_wcsncpyClamp(pInfo->achName, m_pName, 128); // 0x10005C50
    else
        pInfo->achName[0] = 0;
    pInfo->pGraph = F_pGraph(this); // +0x40
    if (pInfo->pGraph != NULL)
        pInfo->pGraph->AddRef();
    return S_OK;
}

// VA 0x10002950 - JoinFilterGraph: store the graph (QI it for the
// 0x56A868A2 interface into the +0x44 sink slot and Release immediately â€”
// a faithful no-op probe), replace the instance name.
STDMETHODIMP CBaseFilter::JoinFilterGraph(IFilterGraph* pGraph, LPCWSTR pName) {
    EnterCriticalSection(F_pLock(this));
    F_pGraph(this) = pGraph; // +0x40
    if (pGraph != NULL) {
        IUnknown* pUnk = NULL;
        if (pGraph->QueryInterface(MMDXSHOW_IID_56A868A2, (void**)&pUnk) >= 0)
            pUnk->Release(); // 0x100029b4
    } else {
        F_pEventSink(this) = NULL; // +0x44
    }
    if (m_pName != NULL) { // +0x3C
        ::operator delete(m_pName);
        m_pName = NULL;
    }
    if (pName != NULL) {
        const int cch = MMDxShow_wcslen(pName) + 1; // 0x10005C90
        m_pName = (WCHAR*)operator new(2 * cch);
        if (m_pName != NULL)
            memcpy(m_pName, pName, 2 * cch);
    }
    LeaveCriticalSection(F_pLock(this));
    return S_OK;
}

// VA 0x10002A60 - QueryVendorInfo: plain E_NOTIMPL.
STDMETHODIMP CBaseFilter::QueryVendorInfo(LPWSTR* /*pVendorInfo*/) {
    return E_NOTIMPL;
}

// =============================================================================
// IAMovieSetup (sub-vtable at object +0x10) â€” Register/Unregister
//   Both fetch the setup blob through the primary +0x20 entry (GetSetupData,
//   was Filter_v20 â€” the 0x100011D0 stub returning NULL), so both take the
//   early-out and return S_FALSE before touching the mapper â€” kept
//   bit-faithful, full body ported.
// =============================================================================

// VA 0x10003A10 - Register (v1 IFilterMapper path; hr of the mapper call is
// discarded, always returns S_OK when it gets that far).
STDMETHODIMP CBaseFilter::Register() {
    const MMDXSHOW_FILTER_SETUP* pSetup = GetSetupData(); // primary +0x20
    if (pSetup == NULL)
        return 1; // S_FALSE (always, here)
    CoInitialize(NULL);
    IFilterMapper* pMapper = NULL;
    if (CoCreateInstance(MMDXSHOW_CLSID_FilterMapper, NULL, CLSCTX_INPROC_SERVER,
                         MMDXSHOW_IID_IFilterMapper, (LPVOID*)&pMapper) >= 0) {
        RegisterFilterMapper1(pSetup, pMapper, TRUE); // 0x10003400
        pMapper->Release();
    }
    CoFreeUnusedLibraries();
    CoUninitialize();
    return S_OK;
}

// VA 0x10003A80 - Unregister (maps ERROR_FILE_NOT_FOUND to S_OK).
STDMETHODIMP CBaseFilter::Unregister() {
    const MMDXSHOW_FILTER_SETUP* pSetup = GetSetupData(); // primary +0x20
    if (pSetup == NULL)
        return 1; // S_FALSE (always, here)
    CoInitialize(NULL);
    IFilterMapper* pMapper = NULL;
    HRESULT hr;
    if ((hr = CoCreateInstance(MMDXSHOW_CLSID_FilterMapper, NULL, CLSCTX_INPROC_SERVER,
                               MMDXSHOW_IID_IFilterMapper, (LPVOID*)&pMapper)) >= 0) {
        hr = RegisterFilterMapper1(pSetup, pMapper, FALSE); // 0x10003400
        pMapper->Release();
    }
    CoFreeUnusedLibraries();
    CoUninitialize();
    return (hr == HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND)) ? S_OK : hr;
}

// =============================================================================
// CBaseFilter â€” NonDelegatingQueryInterface (primary +0x00) â€” VA 0x10002790
//   IBaseFilter (.rdata 0x10008600) / IMediaFilter (0x10008610) / IPersist
//   (0x10008A1C) -> the +0x0C subobject;  IAMovieSetup (0x100085D0) -> +0x10;
//   else the shared IUnknown tail.  (x64: IBaseFilter +0x18, IAMovieSetup +0x20.)
// =============================================================================
STDMETHODIMP CBaseFilter::NonDelegatingQueryInterface(REFIID riid, void** ppv) {
    static const GUID kIID_IAMovieSetup_ = {
        0xA3D8CEC0, 0x7E5A, 0x11CF, {0xBB, 0xC5, 0x00, 0x80, 0x5F, 0x6C, 0xEF, 0x20}};
    if (MMDxShow_IsEqualGUID16(&riid, &IID_IBaseFilter) ||
        MMDxShow_IsEqualGUID16(&riid, &IID_IMediaFilter) ||
        MMDxShow_IsEqualGUID16(&riid, &IID_IPersist))
        return MMDxShow_ReturnSelf(static_cast<IBaseFilter*>(this), ppv);
    if (MMDxShow_IsEqualGUID16(&riid, &kIID_IAMovieSetup_))
        return MMDxShow_ReturnSelf(static_cast<IAMovieSetup*>(this), ppv);
    return CUnknown::NonDelegatingQueryInterface(riid, ppv);
}

// =============================================================================
// CSource â€” pin array + construction / destruction
//   ctor chain 0x10001A70 -> 0x10001E90 (CSource core) -> 0x100049B0
//   (CBaseFilter core) -> 0x10005000 (CUnknown core: LockModule first).
// =============================================================================

// VA 0x10001E90 (+0x100049B0 +0x10005000) - CSource ctor.
CSource::CSource(const char* pName, LPUNKNOWN pUnkOuter, const CLSID* pClsID)
    : CBaseFilter(pName, pUnkOuter) {
    MMDxShow_LockModule();                 // 0x10005000 / 0x10004F80 (runs first in the original)
    m_State = State_Stopped;               // +0x14 (0x100049ca)
    m_pClock = NULL;                       // +0x18
    m_tStart = 0;                          // +0x20
    F_clsid(this) = *pClsID;               // +0x28 (by value in the original)
    F_pLock(this) = &m_CritSec;            // +0x38 (0x100049f1: a4 = &m_CritSec)
    m_pName = NULL;                        // +0x3C
    F_pGraph(this) = NULL;                 // +0x40
    F_pEventSink(this) = NULL;             // +0x44
    m_PinVersion = 1;                      // +0x48 (0x100049fd)
    m_cPins = 0;                           // +0x50 (0x10001ef2)
    m_ppPins = NULL;                       // +0x54 (0x10001ef5)
    InitializeCriticalSection(&m_CritSec); // +0x58 (0x10001ef8)
}

// VA 0x10001F20 (+0x10003600) - ~CSource core: destroy every pin through the
// root-vtable +0x04 deleting dtor, delete the filter critsec, the instance
// name, release the clock, unlock the module.
CSource::~CSource() {
    // vftable resets to CSource's are implicit
    while (m_cPins > 0) { // 0x10001f5c
        CSourceStream* pPin = m_ppPins[m_cPins - 1];
        if (pPin != NULL)
            delete pPin; // root vtable +0x04, flag 1
    }
    DeleteCriticalSection(&m_CritSec); // 0x10001f91
    // 0x10003600 tail:
    ::operator delete(m_pName); // +0x3C (delete NULL is a no-op)
    if (m_pClock != NULL) {     // +0x18
        m_pClock->Release();
        m_pClock = NULL;
    }
    MMDxShow_UnlockModule(); // 0x10004FA0
}

// VA 0x10002090 - CSource::GetPinCount: critsec-guarded read of m_cPins.
int CSource::GetPinCount() {
    EnterCriticalSection(&m_CritSec); // +0x58
    const int cPins = m_cPins;        // +0x50
    LeaveCriticalSection(&m_CritSec);
    return cPins;
}

// VA 0x100020B0 - CSource::GetPin: critsec-guarded; returns the CBasePin
// subobject (m_ppPins[n] + kPin_CBasePin) or NULL when out of range / empty slot.
CBasePin* CSource::GetPin(int n) {
    EnterCriticalSection(&m_CritSec);
    if (n >= 0 && n < m_cPins && m_ppPins != NULL && m_ppPins[n] != NULL) {
        CBasePin* pPin = m_ppPins[n]; // +0x48 adjust applied by C++
        LeaveCriticalSection(&m_CritSec);
        return pPin;
    }
    LeaveCriticalSection(&m_CritSec);
    return NULL;
}

// VA 0x10001FC0 - CSource::AddPin: grow the array by one under the critsec.
void CSource::AddPin(CSourceStream* pPin) {
    EnterCriticalSection(&m_CritSec);
    CSourceStream** ppNew =
        static_cast<CSourceStream**>(operator new(sizeof(*ppNew) * (m_cPins + 1)));
    if (ppNew != NULL) {
        if (m_ppPins != NULL) {
            memcpy(ppNew, m_ppPins, sizeof(*ppNew) * m_cPins);
            ppNew[m_cPins] = pPin; // 0x1000204d
            ::operator delete(m_ppPins);
        }
        ppNew[m_cPins] = pPin; // 0x10002062 (stored twice, faithful)
        m_ppPins = ppNew;
        ++m_cPins;
        LeaveCriticalSection(&m_CritSec);
    } else {
        LeaveCriticalSection(&m_CritSec);
        // the original returns E_OUTOFMEMORY through the ctor's phr slot;
        // the header's AddPin returns void.
    }
}

// VA 0x10001C20 - CSource::RemovePin: drop one entry (shift the tail left);
// returns 1 when the pin was not found.
void CSource::RemovePin(CSourceStream* pPin) {
    if (m_cPins <= 0)
        return;
    int i = 0;
    for (; i < m_cPins; ++i)
        if (m_ppPins[i] == pPin)
            break;
    if (i >= m_cPins)
        return; // not found -> 1
    if (m_cPins == 1) {
        ::operator delete(m_ppPins);
        --m_cPins;
        m_ppPins = NULL;
        return;
    }
    for (int j = i + 1; j < m_cPins; ++j)
        m_ppPins[j - 1] = m_ppPins[j];
    --m_cPins;
}

// =============================================================================
// CBasePin â€” construction / NonDelegating trio / primary-vtable slots
// =============================================================================

// VA 0x100046B0 - CBasePin ctor core (original signature:
// (pUnkOuter, pFilter, pLock, pName(LPCWSTR), dir); the header's is
// (pName(char*), pFilter, phr) â€” see the deviations note up top).
// The x64 rebuild's ctor is 0x180004720 â€” same member order, +0x28 name,
// +0x30 connected, +0x38 dir, +0x40 lock, +0x48 flags, +0x50 owner,
// +0x58 qsink, +0x60 type version, +0x68 m_mt, +0xC0..+0xD0 segment cache,
// +0xD8/+0xE0 allocator/input (the CBaseOutputPin layer zeroes those),
// +0xE8 the CSourceStream-stored filter back-pointer.
CBasePin::CBasePin(const char* /*pName*/, CBaseFilter* pFilter, HRESULT* /*phr*/)
    : CUnknown("", NULL) {
    // Pin the CBasePin-internal slots the byte-offset accessors below (and
    // the derived pin's absolute offsets) depend on.  m_pFilter is protected,
    // so these can only live inside a member function.
#if defined(_M_X64)
    static_assert(offsetof(CPushPinDIBSq, m_pFilter) == 0x160,
                  "x64 CBasePin::m_pFilter back-pointer");
    static_assert(offsetof(CPushPinDIBSq, m_pAllocator) == 0x150, "x64 m_pAllocator");
    static_assert(offsetof(CPushPinDIBSq, m_pInputPin) == 0x158, "x64 m_pInputPin");
#elif defined(_M_IX86)
    static_assert(offsetof(CPushPinDIBSq, m_pFilter) == 0xE8, "CBasePin::m_pFilter back-pointer");
    static_assert(offsetof(CPushPinDIBSq, m_pAllocator) == 0xE0, "m_pAllocator");
    static_assert(offsetof(CPushPinDIBSq, m_pInputPin) == 0xE4, "m_pInputPin");
#endif
    MMDxShow_LockModule();                            // 0x10005000/0x10004F80
    MMDxShowStateAccess::P_pNameW(this) = NULL;       // +0x14/x64+0x28 (dup'd by CSourceStream)
    m_Connected = NULL;                               // +0x18/x64+0x30
    MMDxShowStateAccess::P_dir(this) = PINDIR_OUTPUT; // +0x1C/x64+0x38 (a7 == 1 for output pins)
    MMDxShowStateAccess::P_pLock(this) =
        &pFilter->m_CritSec;                           // +0x20/x64+0x40 (a4 = the parent's critsec)
    MMDxShowStateAccess::RunFlag(this) = 0;            // +0x24/x64+0x48
    MMDxShowStateAccess::ConnectWhileActive(this) = 0; // +0x25/x64+0x49 (connect-while-active)
    MMDxShowStateAccess::EnumPeerTypesFirst(this) = 0; // +0x26/x64+0x4A (enum-first flag)
    MMDxShowStateAccess::P_pOwner(this) = pFilter;     // +0x28/x64+0x50 (a3)
    MMDxShowStateAccess::P_pNotify(this) = NULL;       // +0x2C/x64+0x58
    m_TypeVersion = 1;                                 // +0x30/x64+0x60 (0x10004716)
    MMDxShow_InitMediaType(&MMDxShowStateAccess::P_mt(this)); // +0x34/x64+0x68 (0x10004DC0)
    MMDxShowStateAccess::P_tStart(this) = 0;                  // +0x80/x64+0xC0
    MMDxShowStateAccess::P_tStop(this) =
        (REFERENCE_TIME)((ULONGLONG)0x7FFFFFFF << 32 |
                         0xFFFFFFFF);         // +0x88/x64+0xC8 (lo=-1, hi=0x7FFFFFFF)
    MMDxShowStateAccess::P_dRate(this) = 1.0; // +0x90/x64+0xD0
    m_pAllocator = NULL;                      // +0x98/x64+0xD8 (CBaseOutputPin layer 0x10004997)
    m_pInputPin = NULL;                       // +0x9C/x64+0xE0 (0x1000499d)
    // (m_pFilter at +0xA0/x64+0xE8 is stored by the CSourceStream ctor, 0x1000218c)
}

// VA 0x10002DC0 - CBasePin::NonDelegatingQueryInterface:
//   IID_IPin (0x10008640) -> +0x0C subobject;  IID_IQualityControl
//   (0x100085A0) -> +0x10;  else the shared tail.  (x64: +0x18 / +0x20.)
STDMETHODIMP CBasePin::NonDelegatingQueryInterface(REFIID riid, void** ppv) {
    if (MMDxShow_IsEqualGUID16(&riid, &IID_IPin))
        return MMDxShow_ReturnSelf(static_cast<IPin*>(this), ppv);
    if (MMDxShow_IsEqualGUID16(&riid, &IID_IQualityControl))
        return MMDxShow_ReturnSelf(static_cast<IQualityControl*>(this), ppv);
    return CUnknown::NonDelegatingQueryInterface(riid, ppv);
}

// VA 0x10002E50 / 0x10002E70 - CBasePin NonDelegatingAddRef / Release
// delegate to the owner filter's IBaseFilter (+0x0C) AddRef/Release (which
// forward to the outer unknown).
STDMETHODIMP_(ULONG) CBasePin::NonDelegatingAddRef() {
    return static_cast<IBaseFilter*>(MMDxShowStateAccess::P_pOwner(this))->AddRef(); // 0x10002E50
}

STDMETHODIMP_(ULONG) CBasePin::NonDelegatingRelease() {
    return static_cast<IBaseFilter*>(MMDxShowStateAccess::P_pOwner(this))->Release(); // 0x10002E70
}

// VA 0x10003030 - GetMediaTypeVersion: plain member fetch (+0x30).
LONG CBasePin::GetMediaTypeVersion() {
    return m_TypeVersion;
}

// VA 0x10003040 - CBasePin::Run default (was mislabeled CompleteConnect;
// primary vtable +0x1C): 5-byte stub (`xor eax,eax; ret 8`) succeeding
// unconditionally â€” CBaseFilter::Run forwards tStart here and the default
// body ignores it, exactly like strmbase.
HRESULT CBasePin::Run(REFERENCE_TIME /*tStart*/) {
    return S_OK;
}

HRESULT CSourceStream::Active() {
    ScopedCriticalSection lock(m_pFilter->m_CritSec);
    if (m_pFilter->m_State != State_Stopped)
        return S_FALSE;
    if (!m_Connected)
        return S_OK;
    if (!m_pAllocator)
        return VFW_E_NO_ALLOCATOR;
    HRESULT hr = m_pAllocator->Commit();
    if (FAILED(hr))
        return hr;
    hr = StartWorker();
    if (FAILED(hr))
        m_pAllocator->Decommit();
    return hr;
}

HRESULT CSourceStream::Inactive() {
    ScopedCriticalSection lock(m_pFilter->m_CritSec);
    if (!m_Connected)
        return S_OK;
    m_bRun = false;
    const HRESULT hr = m_pAllocator ? m_pAllocator->Decommit() : VFW_E_NO_ALLOCATOR;
    const HRESULT stopped = StopWorker();
    return FAILED(hr) ? hr : stopped;
}

HRESULT CSourceStream::GetMediaType(int index, AM_MEDIA_TYPE* type) {
    if (index < 0)
        return E_INVALIDARG;
    if (index > 0)
        return VFW_S_NO_MORE_ITEMS;
    return GetMediaType(type);
}

// VA 0x10002E90 (+0x10004F70 thunk -> 0x10004EC0) - SetMediaType (was
// Pin_v24): no-op when pmt is &m_mt, otherwise replace m_mt with a deep copy.
HRESULT CBasePin::SetMediaType(const AM_MEDIA_TYPE* pmt) {
    if (pmt == &MMDxShowStateAccess::P_mt(this))
        return S_OK;
    MMDxShow_FreeMediaType(&MMDxShowStateAccess::P_mt(this));               // 0x10004D70
    if (MMDxShow_CopyMediaType(&MMDxShowStateAccess::P_mt(this), pmt) >= 0) // 0x10004D00
        return S_OK;
    return E_OUTOFMEMORY;
}

// VA 0x100030F0 (+0x10002EB0) - CheckConnect (was Pin_v28): initialize the
// connection with the peer: reject same-filter peers (the original compares
// PIN_INFO.pFilter against the +0x1C slot â€” the DIRECTION member, an apparent
// original bug kept bit-faithful; the error 0x80040208 is
// VFW_E_INVALID_DIRECTION), then QI the peer for IMemInputPin into +0x9C.
HRESULT CBasePin::CheckConnect(IPin* pPeer) {
    // 0x10002EB0:
    PIN_INFO info;
    pPeer->QueryPinInfo(&info); // IPin vtable +0x24
    IBaseFilter* pPeerFilter = info.pFilter;
    // 0x10002eca: compare with the +0x1C slot (m_dir) â€” kept as-is
    if (reinterpret_cast<IBaseFilter*>((INT_PTR)MMDxShowStateAccess::P_dir(this)) == pPeerFilter)
        return (HRESULT)0x80040208;
    // 0x10003102:
    const HRESULT hr = pPeer->QueryInterface(MMDXSHOW_IID_IMemInputPin,
                                             (void**)&MMDxShowStateAccess::P_input(this)); // +0x9C
    return hr >= 0 ? S_OK : hr; // 0x10003117/0x1000311f
}

// VA 0x10003130 - BreakConnect (was Pin_v2C): connection teardown â€”
// Decommit+Release the allocator (+0x98), Release+NULL the IMemInputPin
// (+0x9C).
HRESULT CBasePin::BreakConnect() {
    if (m_pAllocator != NULL) {
        const HRESULT hr = m_pAllocator->Decommit(); // vtable +0x18
        if (hr < 0)
            return hr;
        m_pAllocator->Release();
        m_pAllocator = NULL;
    }
    if (m_pInputPin != NULL) {
        m_pInputPin->Release();
        m_pInputPin = NULL;
    }
    return S_OK;
}

// VA 0x100030D0 - CompleteConnect (was Pin_v30; one ignored argument in the
// binary, retn 4): tail-call DecideAllocator(m_pInputPin(+0x9C),
// &m_pAllocator(+0x98)) â€” the allocator negotiation is finalized here, like
// strmbase's CBaseOutputPin::CompleteConnect.
HRESULT CBasePin::CompleteConnect(IPin* /*pReceivePin*/) {
    return DecideAllocator(m_pInputPin, &m_pAllocator);
}

// VA 0x100031A0 - DecideAllocator (was Pin_v38): read the peer's buffer
// requirements (IMemInputPin vtable +0x14, the old ActiveMovie
// GetBufferRequirements), take its allocator (vtable +0x0C), size it via the
// +0x3C slot and hand it back (NotifyAllocator, vtable +0x10); on any
// failure create a fresh allocator through the +0x48 slot
// (CLSID_MemoryAllocator / IID_IMemAllocator, 0x10002770) and retry.
HRESULT CBasePin::DecideAllocator(IMemInputPin* pPin, IMemAllocator** ppAlloc) {
    *ppAlloc = NULL;                           // *a3 = 0
    ALLOCATOR_PROPERTIES props = {0, 0, 0, 0}; // zeroed stack block
    // Buffer-requirements query, vtable +0x14.  The old ActiveMovie SDK named
    // this slot GetBufferRequirements; today's strmif.h declares the same
    // slot as IMemInputPin::GetAllocatorRequirements.
    pPin->GetAllocatorRequirements(&props);
    // 0x100031dc: v7 (the ALLOCATOR_PROPERTIES dword at +8 == cbAlign)
    // defaults to 1 when the peer reports none.  A cbAlign of 0 handed to
    // the system CMemAllocator::SetProperties is rejected with
    // VFW_E_BADALIGN (0x8004020E) and the whole connection unwinds - the
    // original binaries rely on the 1 default.
    if (props.cbAlign == 0)
        props.cbAlign = 1;
    if (pPin->GetAllocator(ppAlloc) >= 0 &&        // vtable +12 decimal (0x0C)
        DecideBufferSize(*ppAlloc, &props) >= 0 && // slot +0x3C
        pPin->NotifyAllocator(*ppAlloc, 0) >= 0)   // vtable +16 decimal (0x10)
        return S_OK;
    if (*ppAlloc != NULL) {
        (*ppAlloc)->Release();
        *ppAlloc = NULL;
    }
    HRESULT hr = InitAllocator(ppAlloc); // slot +0x48 (fresh allocator)
    if (hr >= 0) {
        hr = DecideBufferSize(*ppAlloc, &props); // slot +0x3C
        if (hr >= 0) {
            hr = pPin->NotifyAllocator(*ppAlloc, 0); // vtable +0x10
            if (hr >= 0)
                return S_OK;
        }
    }
    if (*ppAlloc != NULL) {
        (*ppAlloc)->Release();
        *ppAlloc = NULL;
    }
    return hr;
}

// VA 0x100032A0 - GetDeliveryBuffer (was Pin_v40): forward to m_pAllocator
// (+0x98) GetBuffer (IMemAllocator vtable +0x1C); E_NOINTERFACE when absent.
HRESULT CBasePin::GetDeliveryBuffer(IMediaSample** ppSample, REFERENCE_TIME* pStartTime,
                                    REFERENCE_TIME* pEndTime, DWORD dwFlags) {
    if (m_pAllocator != NULL)
        return m_pAllocator->GetBuffer(ppSample, pStartTime, pEndTime, dwFlags);
    return E_NOINTERFACE; // 0x80004002
}

// VA 0x100032E0 - Deliver (was Pin_v44): forward the sample to m_pInputPin
// (+0x9C) Receive (IMemInputPin vtable +0x18); VFW_E_NOT_CONNECTED (0x80040209).
HRESULT CBasePin::Deliver(IMediaSample* pSample) {
    if (m_pInputPin != NULL)
        return m_pInputPin->Receive(pSample);
    return (HRESULT)0x80040209; // VFW_E_NOT_CONNECTED
}

// VA 0x10003190 (+0x10002770) - InitAllocator (was Pin_v48): CoCreateInstance(
// CLSID_MemoryAllocator{1E651CC0-B199-11D0-8212-00C04FC32C45}, NULL,
// CLSCTX_INPROC_SERVER, IID_IMemAllocator, ppAlloc) â€” the strmbase default
// InitAllocator/CreateMemoryAllocator shape.
HRESULT CBasePin::InitAllocator(IMemAllocator** ppAlloc) {
    return CoCreateInstance(MMDXSHOW_CLSID_MemoryAllocator, NULL, CLSCTX_INPROC_SERVER,
                            MMDXSHOW_IID_IMemAllocator, (LPVOID*)ppAlloc);
}

HRESULT CBasePin::DeliverEndOfStream() {
    return m_Connected ? m_Connected->EndOfStream() : VFW_E_NOT_CONNECTED;
}

HRESULT CBasePin::DeliverBeginFlush() {
    return m_Connected ? m_Connected->BeginFlush() : VFW_E_NOT_CONNECTED;
}

HRESULT CBasePin::DeliverEndFlush() {
    return m_Connected ? m_Connected->EndFlush() : VFW_E_NOT_CONNECTED;
}

HRESULT CBasePin::DeliverNewSegment(REFERENCE_TIME start, REFERENCE_TIME stop, double rate) {
    return m_Connected ? m_Connected->NewSegment(start, stop, rate) : VFW_E_NOT_CONNECTED;
}

// VA 0x10003ED0 - AgreeMediaType (helper of the connection machinery; the
// original reaches the +0x24/+0x28/+0x30/+0x2C slots virtually â€” those
// dispatches are kept: SetMediaType/CheckConnect/CompleteConnect/BreakConnect).
static HRESULT MMDxPin_AgreeMediaType(CBasePin* pPin, IPin* pReceivePin, const AM_MEDIA_TYPE* pmt) {
    HRESULT hr = pPin->CheckConnect(pReceivePin); // slot +0x28 (0x100030F0)
    if (hr < 0) {
        pPin->BreakConnect(); // slot +0x2C (0x10003130)
        return hr;
    }
    hr = pPin->CheckMediaType(pmt); // slot +0x20
    if (hr != 0) {
        if (hr >= 0 || hr == E_FAIL || hr == E_INVALIDARG) // 0x10003f53..63
            hr = (HRESULT)0x8004022A;                      // VFW_E_NO_ACCEPTABLE_TYPES
    } else {
        MMDxShowStateAccess::P_connected(pPin) = pReceivePin; // this[6]
        pReceivePin->AddRef();
        hr = pPin->SetMediaType(pmt); // slot +0x24 (0x10002E90)
        if (hr >= 0) {
            hr = pReceivePin->ReceiveConnection(static_cast<IPin*>(pPin), pmt); // IPin vtable +0x10
            if (hr >= 0) {
                hr = pPin->CompleteConnect(pReceivePin); // slot +0x30 (0x100030D0)
                if (hr >= 0)
                    return hr;
                pReceivePin->Disconnect(); // IPin vtable +0x14
            }
        }
    }
    pPin->BreakConnect(); // slot +0x2C (0x10003f6f)
    if (MMDxShowStateAccess::P_connected(pPin) != NULL) {
        MMDxShowStateAccess::P_connected(pPin)->Release();
        MMDxShowStateAccess::P_connected(pPin) = NULL;
    }
    return hr;
}

// VA 0x10003F90 - TryMediaTypes: walk pEnum, offering every type (optionally
// filtered by partial match against pmt) via AgreeMediaType.
static HRESULT MMDxPin_TryMediaTypes(CBasePin* pPin, IPin* pReceivePin, const AM_MEDIA_TYPE* pmt,
                                     IEnumMediaTypes* pEnum) {
    const HRESULT hrReset = pEnum->Reset(); // vtable +0x14
    if (hrReset < 0)
        return hrReset;
    HRESULT hrFail = S_OK;
    for (;;) {
        AM_MEDIA_TYPE* pmtCur = NULL;
        if (pEnum->Next(1, &pmtCur, NULL) != 0) // vtable +0x0C
            break;                              // enumeration exhausted
        HRESULT hrThis;
        if (pmt == NULL || MMDxShow_MediaTypePartialMatch(pmtCur, pmt)) {
            const HRESULT hrTry = MMDxPin_AgreeMediaType(pPin, pReceivePin, pmtCur);
            hrThis = hrTry;
            if (hrTry < 0 && hrFail >= 0 && hrTry != E_FAIL && hrTry != E_INVALIDARG &&
                hrTry != (HRESULT)0x8004022A)
                hrFail = hrTry; // first real failure sticks
        } else {
            hrThis = (HRESULT)0x80040207; // VFW_E_NO_ACCEPTABLE_TYPES
        }
        MMDxShow_DeleteMediaType(pmtCur); // 0x10004F50
        if (hrThis == 0)
            return S_OK;
    }
    return hrFail != 0 ? hrFail : (HRESULT)0x80040207;
}

// VA 0x10004080 - AgreeMediaTypeOrEnum: with a complete type, negotiate it
// directly; otherwise enumerate up to twice (the peer's enumerator first
// when the +0x26 flag is set, else ours first) and TryMediaTypes each.
static HRESULT MMDxPin_AgreeMediaTypeOrEnum(CBasePin* pPin, IPin* pReceivePin,
                                            const AM_MEDIA_TYPE* pmt) {
    if (pmt != NULL && !MMDxShow_MediaTypeIsWildcard(pmt)) // 0x10004BA0
        return MMDxPin_AgreeMediaType(pPin, pReceivePin, pmt);
    HRESULT hrFail = (HRESULT)0x80040207; // VFW_E_NO_ACCEPTABLE_TYPES
    for (int i = 0; i < 2; ++i) {
        IEnumMediaTypes* pEnum = NULL;
        IPin* pEnumSrc = ((DWORD)MMDxShowStateAccess::EnumPeerTypesFirst(pPin) ==
                          (DWORD)i) // v4 == *(BYTE*)(this+38)
                             ? pReceivePin
                             : static_cast<IPin*>(pPin);         // this+0x0C subobject
        const HRESULT hrEnum = pEnumSrc->EnumMediaTypes(&pEnum); // IPin vtable +0x30
        if (hrEnum >= 0) {
            const HRESULT hr = MMDxPin_TryMediaTypes(pPin, pReceivePin, pmt, pEnum);
            pEnum->Release();
            if (hr >= 0)
                return S_OK;
            if (hr != E_FAIL && hr != E_INVALIDARG && hr != (HRESULT)0x8004022A)
                hrFail = hr;
        }
    }
    return hrFail;
}

// VA 0x100047B0 - IPin::Connect.
STDMETHODIMP CBasePin::Connect(IPin* pReceivePin, const AM_MEDIA_TYPE* pmt) {
    if (pReceivePin == NULL)
        return E_POINTER;
    EnterCriticalSection(MMDxShowStateAccess::P_pLock(this)); // +0x20
    if (m_Connected != NULL) {
        LeaveCriticalSection(MMDxShowStateAccess::P_pLock(this));
        return (HRESULT)0x80040204; // VFW_E_ALREADY_CONNECTED
    }
    if (F_state(MMDxShowStateAccess::P_pOwner(this)) ==
            State_Stopped || // *(*(this+0x1C)+0x14)... see note
        MMDxShowStateAccess::ConnectWhileActive(this) != 0) {
        const HRESULT hr = MMDxPin_AgreeMediaTypeOrEnum(this, pReceivePin, pmt); // 0x10004080
        if (hr >= 0) {
            LeaveCriticalSection(MMDxShowStateAccess::P_pLock(this));
            return S_OK;
        }
        BreakConnect(); // slot +0x2C
        LeaveCriticalSection(MMDxShowStateAccess::P_pLock(this));
        return hr;
    }
    LeaveCriticalSection(MMDxShowStateAccess::P_pLock(this));
    return (HRESULT)0x80040224; // VFW_E_WRONG_STATE
}

// VA 0x10004160 - IPin::ReceiveConnection.
STDMETHODIMP CBasePin::ReceiveConnection(IPin* pConnector, const AM_MEDIA_TYPE* pmt) {
    if (pConnector == NULL || pmt == NULL)
        return E_POINTER;
    EnterCriticalSection(MMDxShowStateAccess::P_pLock(this)); // +0x20
    if (m_Connected != NULL) {
        LeaveCriticalSection(MMDxShowStateAccess::P_pLock(this));
        return (HRESULT)0x80040204; // VFW_E_ALREADY_CONNECTED
    }
    if (F_state(MMDxShowStateAccess::P_pOwner(this)) != State_Stopped &&
        MMDxShowStateAccess::ConnectWhileActive(this) == 0) {
        LeaveCriticalSection(MMDxShowStateAccess::P_pLock(this));
        return (HRESULT)0x80040224; // VFW_E_WRONG_STATE
    }
    HRESULT hr = CheckConnect(pConnector); // slot +0x28 (0x100030F0)
    if (hr >= 0) {
        hr = CheckMediaType(pmt); // slot +0x20
        if (hr != 0) {
            BreakConnect(); // slot +0x2C
            if (hr >= 0 || hr == E_FAIL || hr == E_INVALIDARG)
                hr = (HRESULT)0x8004022A; // VFW_E_NO_ACCEPTABLE_TYPES
        } else {
            m_Connected = pConnector; // +0x18
            pConnector->AddRef();
            hr = SetMediaType(pmt); // slot +0x24 (0x10002E90)
            if (hr >= 0) {
                hr = CompleteConnect(pConnector); // slot +0x30
                if (hr >= 0) {
                    LeaveCriticalSection(MMDxShowStateAccess::P_pLock(this));
                    return S_OK;
                }
            }
            m_Connected->Release();
            m_Connected = NULL;
            BreakConnect(); // slot +0x2C
        }
    } else {
        BreakConnect(); // slot +0x2C
    }
    LeaveCriticalSection(MMDxShowStateAccess::P_pLock(this));
    return hr;
}

// VA 0x10002EE0 - DisconnectPeer (helper): S_FALSE when already
// disconnected; otherwise teardown via the +0x2C slot and drop the
// connection reference.
static HRESULT MMDxPin_DisconnectPeer(CBasePin* pPin) {
    if (MMDxShowStateAccess::P_connected(pPin) == NULL)
        return 1;                            // S_FALSE
    const HRESULT hr = pPin->BreakConnect(); // slot +0x2C
    if (hr >= 0) {
        MMDxShowStateAccess::P_connected(pPin)->Release();
        MMDxShowStateAccess::P_connected(pPin) = NULL;
        return S_OK;
    }
    return hr;
}

// VA 0x100042D0 - IPin::Disconnect: refuses while the owner filter is not
// stopped (unless the +0x25 flag allows it).
STDMETHODIMP CBasePin::Disconnect() {
    EnterCriticalSection(MMDxShowStateAccess::P_pLock(this));            // +0x20
    if (F_state(MMDxShowStateAccess::P_pOwner(this)) != State_Stopped && // *(*(this+0x1C...))+0x14
        MMDxShowStateAccess::ConnectWhileActive(this) == 0) {
        LeaveCriticalSection(MMDxShowStateAccess::P_pLock(this));
        return (HRESULT)0x80040224; // VFW_E_WRONG_STATE
    }
    const HRESULT hr = MMDxPin_DisconnectPeer(this); // 0x10002EE0
    LeaveCriticalSection(MMDxShowStateAccess::P_pLock(this));
    return hr;
}

// VA 0x10002F20 - IPin::ConnectedTo.
STDMETHODIMP CBasePin::ConnectedTo(IPin** ppPin) {
    if (ppPin == NULL)
        return E_POINTER;
    *ppPin = m_Connected; // +0x18
    if (m_Connected == NULL)
        return (HRESULT)0x80040209; // VFW_E_NOT_CONNECTED
    m_Connected->AddRef();
    return S_OK;
}

// VA 0x10004360 - IPin::ConnectionMediaType: deep copy of m_mt (+0x34) under
// the pin lock; VFW_E_NOT_CONNECTED when disconnected.
STDMETHODIMP CBasePin::ConnectionMediaType(AM_MEDIA_TYPE* pmt) {
    if (pmt == NULL)
        return E_POINTER;
    EnterCriticalSection(MMDxShowStateAccess::P_pLock(this));          // +0x20
    if (m_Connected != NULL) {                                         // +0x18
        MMDxShow_CopyMediaType(pmt, &MMDxShowStateAccess::P_mt(this)); // 0x10004D00
        LeaveCriticalSection(MMDxShowStateAccess::P_pLock(this));
        return S_OK;
    }
    MMDxShow_InitMediaType(pmt); // 0x10004B80
    LeaveCriticalSection(MMDxShowStateAccess::P_pLock(this));
    return (HRESULT)0x80040209; // VFW_E_NOT_CONNECTED
}

// VA 0x10002F60 - IPin::QueryPinInfo.
STDMETHODIMP CBasePin::QueryPinInfo(PIN_INFO* pInfo) {
    if (pInfo == NULL)
        return E_POINTER;
    CBaseFilter* pOwner = MMDxShowStateAccess::P_pOwner(this); // +0x28
    pInfo->pFilter = pOwner ? static_cast<IBaseFilter*>(pOwner) : NULL;
    if (pOwner != NULL)
        pInfo->pFilter->AddRef();                    // vtable +0x04
    if (MMDxShowStateAccess::P_pNameW(this) != NULL) // +0x14
        MMDxShow_wcsncpyClamp(pInfo->achName, MMDxShowStateAccess::P_pNameW(this), 128);
    else
        pInfo->achName[0] = 0;
    pInfo->dir = MMDxShowStateAccess::P_dir(this); // +0x1C
    return S_OK;
}

// VA 0x10002FE0 - IPin::QueryDirection.
STDMETHODIMP CBasePin::QueryDirection(PIN_DIRECTION* pPinDir) {
    if (pPinDir == NULL)
        return E_POINTER;
    *pPinDir = MMDxShowStateAccess::P_dir(this); // +0x1C
    return S_OK;
}

// VA 0x10001D00 - FindPinIndex (helper): index of the pin whose IPin
// subobject (m_ppPins[i] + pin IPin branch) equals pIPin, else -1.
static int MMDxFilter_FindPinIndex(CBaseFilter* pFilter, IPin* pIPin) {
    const int cPins = static_cast<CSource*>(pFilter)->m_cPins; // m_cPins
    if (cPins <= 0)
        return -1;
    CSourceStream* const* ppPins = static_cast<CSource*>(pFilter)->m_ppPins;
    for (int i = 0; i < cPins; ++i)
        if (ppPins[i] != NULL && static_cast<IPin*>(ppPins[i]) == pIPin)
            return i;
    return -1;
}

// VA 0x10001D40 - IPin::QueryId: the decimal 1-based pin index as a string.
STDMETHODIMP CBasePin::QueryId(LPWSTR* Id) {
    if (Id == NULL)
        return E_POINTER;
    const int idx =
        MMDxFilter_FindPinIndex(MMDxShowStateAccess::P_pOwner(this), static_cast<IPin*>(this));
    const int n = idx + 1;
    if (n < 1)
        return (HRESULT)0x80040216; // VFW_E_NOT_FOUND
    WCHAR* p = (WCHAR*)CoTaskMemAlloc(8);
    *Id = p;
    if (p == NULL)
        return E_OUTOFMEMORY;
    MMDxShow_IntToWide(n, p); // 0x10005CB0
    return S_OK;
}

// VA 0x10003000 - IPin::QueryAccept: the +0x20 slot; S_FALSE on any failure
// HRESULT (0x10003024).
STDMETHODIMP CBasePin::QueryAccept(const AM_MEDIA_TYPE* pmt) {
    if (pmt == NULL)
        return E_POINTER;
    const HRESULT hr = CheckMediaType(pmt); // slot +0x20
    if (hr < 0)
        return 1; // S_FALSE
    return hr;
}

// VA 0x100048D0 (x64 0x180004A70) - IPin::EnumMediaTypes: news a 0x14-byte
// (x64 0x20-byte) CEnumMediaTypes on the primary subobject.
STDMETHODIMP CBasePin::EnumMediaTypes(IEnumMediaTypes** ppEnum) {
    if (ppEnum == NULL)
        return E_POINTER;
    CEnumMediaTypes* pEnum = new CEnumMediaTypes(this, NULL); // operator new(0x14) / x64 new(0x20)
    *ppEnum = pEnum;
    return pEnum != NULL ? S_OK : E_OUTOFMEMORY;
}

// VA 0x100011C0 - IPin::QueryInternalConnections: E_NOTIMPL stub.
STDMETHODIMP CBasePin::QueryInternalConnections(IPin** /*apPin*/, ULONG* /*nPin*/) {
    return E_NOTIMPL; // 0x80004001
}

// VA 0x10003370 - IPin::EndOfStream / BeginFlush / EndFlush: the same
// E_UNEXPECTED body shared with the default GetMediaType1.
// x64 original 0x180003C90: mov eax,8000FFFFh; ret; IPin slots
// 0x1800083C8/3D0/3D8 and CSourceStream slot 0x180008BD0.
STDMETHODIMP CBasePin::EndOfStream() {
    return E_UNEXPECTED;
}
STDMETHODIMP CBasePin::BeginFlush() {
    return E_UNEXPECTED;
}
STDMETHODIMP CBasePin::EndFlush() {
    return E_UNEXPECTED;
}

// VA 0x10003090 - IPin::NewSegment: cache the segment in the pin
// (+0x80/+0x88/+0x90) â€” nothing is forwarded here (DeliverNewSegment forwards).
STDMETHODIMP CBasePin::NewSegment(REFERENCE_TIME tStart, REFERENCE_TIME tStop, double dRate) {
    MMDxShowStateAccess::P_tStart(this) = tStart; // +0x80
    MMDxShowStateAccess::P_tStop(this) = tStop;   // +0x88
    MMDxShowStateAccess::P_dRate(this) = dRate;   // +0x90
    return S_OK;
}

// =============================================================================
// CBasePin â€” IQualityControl (sub-vtable at primary +0x10)
// =============================================================================

// VA 0x100011E0 - SetSink: E_FAIL stub (the sink slot is only written by
// Notify below).
STDMETHODIMP CBasePin::SetSink(IQualityControl* /*piqc*/) {
    return E_FAIL; // 0x80004005
}

// VA 0x10003050 - Notify: store pSelf into the +0x2C slot under the pin lock.
STDMETHODIMP CBasePin::Notify(IBaseFilter* pSelf, Quality /*q*/) {
    EnterCriticalSection(MMDxShowStateAccess::P_pLock(this)); // +0x20
    MMDxShowStateAccess::P_pNotify(this) = pSelf;             // +0x2C
    LeaveCriticalSection(MMDxShowStateAccess::P_pLock(this));
    return S_OK;
}

// =============================================================================
// CSourceStream
//   ctor chain 0x10001960 -> 0x10002110 (this core) -> 0x10005D10 (CAMThread)
//   -> 0x10004970 (CBaseOutputPin: CBasePin 0x100046B0 with dir=1 and the
//   parent's critsec as pLock) -> 0x10002197 AddPin (0x10001FC0).
// =============================================================================

CSourceStream::CSourceStream(const char* pName, HRESULT* phr, CSource* pParent, LPCWSTR pName2)
    : CAMThread(), CBaseOutputPin(pName, pParent, phr) {
    // CAMThread core 0x10005D10 runs first (base ctor), then the CBasePin
    // core 0x100046B0 (base ctor), then this body:

    // 0x10004755..0x1000478a: duplicate the wide pin name into +0x14
    if (pName2 != NULL) {
        const int cch = MMDxShow_wcslen(pName2) + 1; // 0x10005C90
        WCHAR* p = (WCHAR*)operator new(2 * cch);
        MMDxShowStateAccess::P_pNameW(this) = p; // +0x14
        if (p != NULL)
            memcpy(p, pName2, 2 * cch);
    }
    m_pFilter = pParent;   // x86 this[58]/+0xA0, x64 pin+0x160 (0x1000218c)
    *phr = S_OK;           // *a3 (AddPin's 0x10001FC0 result path)
    pParent->AddPin(this); // 0x10001FC0
}

// VA 0x10001DC0 (+0x10002D50) - CSourceStream dtor core: remove ourselves
// from the parent's pin array, run the CBasePin teardown (delete the wide
// name, free m_mt, unlock the module).  Declared as ~CSourceStream in the
// header; the compiler chains it after the ~CPushPinDIBSq body exactly like
// the original's 0x10001A50 -> 0x10001DC0 order.
CSourceStream::~CSourceStream() {
    CBasePin* pPin = static_cast<CBasePin*>(this);
    static_cast<CSource*>(MMDxShowStateAccess::FilterBackPointer(pPin))
        ->RemovePin(this); // 0x10001C20
    // 0x10002D50 (the original's CBasePin-layer dtor):
    ::operator delete(MMDxShowStateAccess::P_pNameW(pPin));   // +0x14
    MMDxShow_FreeMediaType(&MMDxShowStateAccess::P_mt(pPin)); // +0x34 (0x10004DB0)
    MMDxShow_UnlockModule();                                  // 0x10004FA0
    // ~CAMThread() (0x10005D50: thread close, critsecs, events) runs as the
    // implicit base destructor immediately after the dtor body in the
    // original ordering.
}

HRESULT CSourceStream::CheckMediaType(const AM_MEDIA_TYPE* type) {
    if (!type)
        return E_POINTER;
    AM_MEDIA_TYPE expected;
    MMDxShow_InitMediaType(&expected);
    HRESULT hr = GetMediaType(&expected);
    if (SUCCEEDED(hr) && !MMDxShow_MediaTypePartialEqual(&expected, type))
        hr = E_FAIL;
    MMDxShow_FreeMediaType(&expected);
    return hr;
}
