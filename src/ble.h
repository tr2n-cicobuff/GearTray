// Слушаем Bluetooth-объявления наушников. Не подключаемся и ничего не отправляем.
// Интерфейсы Windows описаны вручную, чтобы не тащить большие библиотеки: порядок функций менять нельзя.
#pragma once
#include <windows.h>
#include <inspectable.h>
#include <atomic>
#include <mutex>
#include <vector>
#include "protocol.h"

namespace ble {

const USHORT HATOR = 0xE422;                            // номер производителя в объявлении
#define NOT_USED(n) virtual HRESULT STDMETHODCALLTYPE n() = 0;

struct IBuf : IInspectable {
    NOT_USED(Capacity)
    virtual HRESULT STDMETHODCALLTYPE Length(UINT32*) = 0;
};
struct IBytes : IUnknown { virtual HRESULT STDMETHODCALLTYPE Buffer(BYTE**) = 0; };
struct IMaker : IInspectable {
    NOT_USED(CompanyId) NOT_USED(SetCompanyId)
    virtual HRESULT STDMETHODCALLTYPE Data(IBuf**) = 0;
};
struct IMakerList : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE GetAt(UINT32, IMaker**) = 0;
    virtual HRESULT STDMETHODCALLTYPE Size(UINT32*) = 0;
};
struct IAdvert : IInspectable {
    NOT_USED(Flags) NOT_USED(SetFlags) NOT_USED(LocalName) NOT_USED(SetLocalName)
    NOT_USED(ServiceUuids) NOT_USED(ManufacturerData) NOT_USED(DataSections)
    virtual HRESULT STDMETHODCALLTYPE ByCompany(UINT16, IMakerList**) = 0;
};
struct IArgs : IInspectable {
    NOT_USED(Rssi) NOT_USED(Address) NOT_USED(Type) NOT_USED(Timestamp)
    virtual HRESULT STDMETHODCALLTYPE Advertisement(IAdvert**) = 0;
};
struct IHandler : IUnknown { virtual HRESULT STDMETHODCALLTYPE Invoke(IInspectable*, IArgs*) = 0; };
struct IWatcher : IInspectable {
    NOT_USED(MinSampling) NOT_USED(MaxSampling) NOT_USED(MinRange) NOT_USED(MaxRange)
    virtual HRESULT STDMETHODCALLTYPE Status(INT32*) = 0;
    NOT_USED(ScanningMode)
    virtual HRESULT STDMETHODCALLTYPE SetScanningMode(INT32) = 0;
    NOT_USED(Signal) NOT_USED(SetSignal) NOT_USED(Filter) NOT_USED(SetFilter)
    virtual HRESULT STDMETHODCALLTYPE Start() = 0;
    virtual HRESULT STDMETHODCALLTYPE Stop() = 0;
    virtual HRESULT STDMETHODCALLTYPE AddReceived(IHandler*, INT64*) = 0;
    virtual HRESULT STDMETHODCALLTYPE RemoveReceived(INT64) = 0;
};
#undef NOT_USED

const IID IID_Watcher = {0xa6ac336f, 0xf3d3, 0x4297, {0x8d, 0x6c, 0xc8, 0x1e, 0xa6, 0x62, 0x3f, 0x40}};
const IID IID_Handler = {0x90eb4eca, 0xd465, 0x5ea0, {0xa6, 0x1c, 0x03, 0x3c, 0x8c, 0x5e, 0xce, 0xf2}};
const IID IID_Bytes = {0x905a0fef, 0xbc53, 0x11df, {0x8c, 0x49, 0x00, 0x1e, 0x4f, 0xc6, 0x86, 0xda}};
const IID IID_Agile = {0x94ea2b94, 0xe9cc, 0x49e0, {0xc0, 0xff, 0xee, 0x64, 0xca, 0x8f, 0x5b, 0x90}};
const IID IID_Unk = {0, 0, 0, {0xc0, 0, 0, 0, 0, 0, 0, 0x46}};

// Общие данные: сюда пишет Windows из своего потока, а читает наша программа
inline std::mutex lock;
inline std::vector<BYTE> lastRaw;                       // последнее объявление HATOR, для отчёта
inline int percent = -1;
inline bool charging = false;
inline std::atomic<unsigned> total{0};                  // сколько всего объявлений услышали
inline std::atomic<bool> gotRaw{false};
inline HANDLE found = CreateEventW(nullptr, FALSE, FALSE, nullptr);

inline void take(const BYTE* d, UINT32 n) {
    std::lock_guard<std::mutex> l(lock);
    lastRaw.assign(d, d + n);
    gotRaw = true;
    if (parseHeadset(d, n, percent, charging)) SetEvent(found);
}

struct Handler : IHandler {                             // Windows вызывает Invoke на каждое объявление
    std::atomic<ULONG> refs{1};
    virtual ~Handler() = default;
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void** out) override {
        if (id == IID_Unk || id == IID_Handler || id == IID_Agile) { *out = this; AddRef(); return S_OK; }
        *out = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++refs; }
    ULONG STDMETHODCALLTYPE Release() override { ULONG r = --refs; if (!r) delete this; return r; }
    HRESULT STDMETHODCALLTYPE Invoke(IInspectable*, IArgs* args) override {
        total++;
        IAdvert* ad = nullptr;
        IMakerList* list = nullptr;
        UINT32 count = 0;
        if (args && SUCCEEDED(args->Advertisement(&ad)) && ad) {
            if (SUCCEEDED(ad->ByCompany(HATOR, &list)) && list && SUCCEEDED(list->Size(&count)))
                for (UINT32 i = 0; i < count; i++) {
                    IMaker* m = nullptr; IBuf* b = nullptr; IBytes* raw = nullptr;
                    BYTE* p = nullptr; UINT32 n = 0;
                    if (SUCCEEDED(list->GetAt(i, &m)) && m && SUCCEEDED(m->Data(&b)) && b && SUCCEEDED(b->Length(&n)) &&
                        SUCCEEDED(b->QueryInterface(IID_Bytes, reinterpret_cast<void**>(&raw))) && raw &&
                        SUCCEEDED(raw->Buffer(&p)) && p) take(p, n);
                    if (raw) raw->Release();
                    if (b) b->Release();
                    if (m) m->Release();
                }
            if (list) list->Release();
            ad->Release();
        }
        return S_OK;
    }
};

enum class Scan { NoBluetooth, Nothing, OtherFormat, Found, Quit };
inline HRESULT lastError = S_OK;

// Одно прослушивание: до ms миллисекунд или пока не услышим заряд
inline Scan listen(DWORD ms, HANDLE stop) {
    using Make = HRESULT(WINAPI*)(HSTRING, IInspectable**);
    using NewStr = HRESULT(WINAPI*)(PCWSTR, UINT32, HSTRING*);
    using DelStr = HRESULT(WINAPI*)(HSTRING);
    HMODULE dll = LoadLibraryExW(L"combase.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!dll) return Scan::NoBluetooth;
    auto make = reinterpret_cast<Make>(reinterpret_cast<void*>(GetProcAddress(dll, "RoActivateInstance")));
    auto newStr = reinterpret_cast<NewStr>(reinterpret_cast<void*>(GetProcAddress(dll, "WindowsCreateString")));
    auto delStr = reinterpret_cast<DelStr>(reinterpret_cast<void*>(GetProcAddress(dll, "WindowsDeleteString")));
    if (!make || !newStr || !delStr) return Scan::NoBluetooth;
    static const wchar_t cls[] = L"Windows.Devices.Bluetooth.Advertisement.BluetoothLEAdvertisementWatcher";
    HSTRING name = nullptr;
    IInspectable* obj = nullptr;
    IWatcher* w = nullptr;
    lastError = newStr(cls, ARRAYSIZE(cls) - 1, &name);
    if (SUCCEEDED(lastError)) { lastError = make(name, &obj); delStr(name); }
    if (SUCCEEDED(lastError)) { lastError = obj->QueryInterface(IID_Watcher, reinterpret_cast<void**>(&w)); obj->Release(); }
    if (FAILED(lastError)) return Scan::NoBluetooth;

    gotRaw = false;
    ResetEvent(found);
    auto* h = new Handler;
    INT64 token = 0;
    Scan res = Scan::Nothing;
    w->SetScanningMode(0);                              // 0 = пассивно: только слушать
    lastError = w->AddReceived(h, &token);
    bool subscribed = SUCCEEDED(lastError);
    if (subscribed) lastError = w->Start();
    if (FAILED(lastError)) res = Scan::NoBluetooth;
    else {
        HANDLE ev[] = {stop, found};
        DWORD r = WaitForMultipleObjects(2, ev, FALSE, ms);
        INT32 st = 0;
        w->Status(&st);
        if (r == WAIT_OBJECT_0) res = Scan::Quit;
        else if (r == WAIT_OBJECT_0 + 1) res = Scan::Found;
        else if (st == 4) res = Scan::NoBluetooth;      // 4 = Windows прервала поиск, Bluetooth выключен
        else if (gotRaw) res = Scan::OtherFormat;
        w->Stop();
    }
    if (subscribed) w->RemoveReceived(token);
    w->Release();
    h->Release();
    return res;
}
}  // namespace ble
