// Звук: настройки для Equalizer APO, поиск устройств Hator, запись и проверка микрофона.
#pragma once
#include <windows.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <endpointvolume.h>
#include <mmsystem.h>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <functional>
#include <string>
#include <vector>

namespace audio {

// ---------- Фильтры ----------
enum class Shape { Peak, Low, High };                   // горб, низкая полка, высокая полка
struct Band { Shape shape; double freq, q, gain; };

// Насколько фильтр меняет громкость на частоте f, в децибелах. Те же формулы, что внутри Equalizer APO
inline double response(const Band& b, double f, double rate = 48000) {
    const double pi = 3.14159265358979;
    double A = std::pow(10, b.gain / 40), w = 2 * pi * b.freq / rate, cs = std::cos(w), al = std::sin(w) / 2 / b.q;
    double b0, b1, b2, a0, a1, a2;
    if (b.shape == Shape::Peak) {
        b0 = 1 + al * A; b1 = -2 * cs; b2 = 1 - al * A; a0 = 1 + al / A; a1 = b1; a2 = 1 - al / A;
    } else {
        double s = b.shape == Shape::Low ? 1 : -1, t = 2 * std::sqrt(A) * al;
        b0 = A * ((A + 1) - s * (A - 1) * cs + t); b1 = s * 2 * A * ((A - 1) - s * (A + 1) * cs); b2 = A * ((A + 1) - s * (A - 1) * cs - t);
        a0 = (A + 1) + s * (A - 1) * cs + t; a1 = -s * 2 * ((A - 1) + s * (A + 1) * cs); a2 = (A + 1) + s * (A - 1) * cs - t;
    }
    double p = 2 * pi * f / rate, c1 = std::cos(p), c2 = std::cos(2 * p), s1 = std::sin(p), s2 = std::sin(2 * p);
    double nr = b0 + b1 * c1 + b2 * c2, ni = b1 * s1 + b2 * s2, dr = a0 + a1 * c1 + a2 * c2, di = a1 * s1 + a2 * s2;
    return 10 * std::log10((nr * nr + ni * ni) / (dr * dr + di * di));
}
inline double total(const std::vector<Band>& v, double f) {
    double s = 0;
    for (auto& b : v) s += response(b, f);
    return s;
}

// ---------- Настройки ----------
struct Settings {
    bool earsOn = false;                                // Громкость, Бас, Низ голоса, Голоса, Шипение, Воздух
    double ears[6] = {-6, 0, 0, 0, 0, 0};
    bool micOn = false, denoise = true;                 // Громкость, Тепло, Гул, Разборчивость, Шипение
    double mic[5] = {36, 5.3, -6.0, 4.7, -6.5};
    double width = 0;                                   // Простор, 0..100%
};
inline std::vector<Band> earsBands(const Settings& s) {
    return {{Shape::Peak, 20, 1, 4}, {Shape::Peak, 45, 1, 2},          // стартовая настройка Equalizer APO, она понравилась
            {Shape::Low, 105, 0.7, s.ears[1]}, {Shape::Peak, 300, 0.8, s.ears[2]}, {Shape::Peak, 2500, 0.8, s.ears[3]},
            {Shape::Peak, 7000, 0.9, s.ears[4]}, {Shape::High, 11000, 0.7, s.ears[5]}};
}
inline std::vector<Band> micBands(const Settings& s) {
    return {{Shape::Peak, 280, 0.9, s.mic[1]}, {Shape::Peak, 850, 0.9, s.mic[2]}, {Shape::Peak, 2700, 0.8, s.mic[3]}, {Shape::Peak, 6800, 1.0, s.mic[4]}};
}
// Если подняли частоты, общую громкость чуть опускаем, иначе звук захрипит
inline double earsPreamp(const Settings& s) {
    double top = 0;
    auto b = earsBands(s);
    for (double f = 30; f < 20000; f *= 1.06) top = std::fmax(top, total(b, f));
    return std::fmin(s.ears[0], std::fmin(0.0, 2 - top));             // 2 дБ запаса: пики на всех частотах сразу редки
}

inline std::string line(const Band& b) {
    char t[128];
    if (std::fabs(b.gain) < 0.05) return "";
    snprintf(t, sizeof t, "Filter: ON %s Fc %.0f Hz Gain %.1f dB Q %.2f\r\n",
             b.shape == Shape::Peak ? "PK" : b.shape == Shape::Low ? "LSC" : "HSC", b.freq, b.gain, b.q);
    return t;
}
inline std::string earsText(const Settings& s) {
    std::string o = "# GearTray: headphones\r\n";
    if (!s.earsOn) return o;
    char t[64];
    snprintf(t, sizeof t, "Preamp: %.1f dB\r\n", earsPreamp(s));
    o += t;
    for (auto& b : earsBands(s)) o += line(b);
    if (s.width >= 1) {                                 // усиливаем разницу левого и правого, центр (голоса) не трогаем
        double k = s.width / 100 * 0.5;
        snprintf(t, sizeof t, "Copy: L=%.3f*L+-%.3f*R R=%.3f*R+-%.3f*L\r\n", 1 + k, k, 1 + k, k);
        o += t;
    }
    return o;
}
// Громкость делим на две части: первые 17 дБ до шумодава (ему нужен нормальный уровень голоса),
// остальное в конце, через модуль geartray-level: он прибавляет тихое и держит пики
const double FIRST = 17;
inline std::string micText(const Settings& s, const std::string& plugin, const std::string& level, bool onlyGain = false) {
    std::string o = "# GearTray: microphone\r\n";
    if (!s.micOn && !onlyGain) return o;
    char t[64];
    snprintf(t, sizeof t, "Preamp: %.1f dB\r\n", std::fmin(s.mic[0], FIRST));
    o += t;
    if (onlyGain) return o;                             // для сравнения "до": та же громкость, но без обработки
    if (s.denoise && !plugin.empty())                   // шумодав понимает только 48000 Гц
        o += "If: sampleRate == 48000\r\nVSTPlugin: Library \"" + plugin + "\"\r\nEndIf:\r\n";
    o += "Filter: ON HPQ Fc 95 Hz Q 0.71\r\n";
    for (auto& b : micBands(s)) o += line(b);
    if (!level.empty()) {
        snprintf(t, sizeof t, "Boost %.4f\r\n", std::fmax(0.0, s.mic[0] - FIRST) / 40);
        o += "VSTPlugin: Library \"" + level + "\" " + t;
    }
    return o;
}

// ---------- Устройства ----------
struct Device { int kind; std::wstring id, name; };     // kind: 0 = воспроизведение, 1 = микрофон
struct Choice { wchar_t id[2][160], name[2][128]; };    // что выбрали в списке, пустой id = Hator автоматически
struct Endpoints {
    std::vector<std::wstring> ears, mic;                // номера {xxxxxxxx-...} наушников и микрофона
    std::wstring title[2];                              // названия для окна
    bool present[2] = {false, false};                   // подключено ли прямо сейчас
    std::wstring micId;
    DWORD micRate = 0;
    float micVolume = 1;                                // громкость микрофона в самой Windows, 0..1
};
const PROPERTYKEY KEY_Name = {{0xa45c254e, 0xdf1c, 0x4efd, {0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0}}, 14};
const PROPERTYKEY KEY_Adapter = {{0x026e516e, 0xb814, 0x414b, {0x83, 0xcd, 0x85, 0x6d, 0x6f, 0xef, 0x48, 0x22}}, 2};
const CLSID CLSID_Enum = {0xBCDE0395, 0xE52F, 0x467C, {0x8E, 0x3D, 0xC4, 0x57, 0x92, 0x91, 0x69, 0x2E}};
const IID IID_Enum = {0xA95664D2, 0x9614, 0x4F35, {0xA7, 0x46, 0xDE, 0x8D, 0xB6, 0x36, 0x17, 0xE6}};
const IID IID_Client = {0x1CB9AD4C, 0xDBFA, 0x4c32, {0xB1, 0x78, 0xC2, 0xF5, 0x68, 0xA7, 0x03, 0xB2}};
const IID IID_Capture = {0xC8ADBD64, 0xE71E, 0x48a0, {0xA4, 0xDE, 0x18, 0x5C, 0x39, 0x5C, 0xD3, 0x17}};

inline IMMDeviceEnumerator* enumerator() {
    IMMDeviceEnumerator* e = nullptr;
    CoCreateInstance(CLSID_Enum, nullptr, CLSCTX_ALL, IID_Enum, reinterpret_cast<void**>(&e));
    return e;
}
inline float micVolume(const std::wstring& id, float set = -1);

inline std::wstring property(IPropertyStore* ps, const PROPERTYKEY& k) {
    PROPVARIANT v{};
    std::wstring r;
    if (SUCCEEDED(ps->GetValue(k, &v)) && v.vt == VT_LPWSTR && v.pwszVal) r = v.pwszVal;
    PropVariantClear(&v);
    return r;
}
inline std::vector<Device> listDevices(std::vector<bool>* hator = nullptr) {    // всё, что подключено сейчас
    std::vector<Device> r;
    auto* e = enumerator();
    if (!e) return r;
    for (EDataFlow flow : {eRender, eCapture}) {
        IMMDeviceCollection* list = nullptr;
        if (FAILED(e->EnumAudioEndpoints(flow, DEVICE_STATE_ACTIVE, &list)) || !list) continue;
        UINT n = 0;
        list->GetCount(&n);
        for (UINT i = 0; i < n; i++) {
            IMMDevice* d = nullptr;
            IPropertyStore* ps = nullptr;
            LPWSTR id = nullptr;
            if (SUCCEEDED(list->Item(i, &d)) && SUCCEEDED(d->OpenPropertyStore(STGM_READ, &ps)) && SUCCEEDED(d->GetId(&id))) {
                std::wstring adapter = property(ps, KEY_Adapter);
                CharUpperBuffW(adapter.data(), DWORD(adapter.size()));
                r.push_back({flow == eCapture, id, property(ps, KEY_Name)});
                if (hator) hator->push_back(adapter.find(L"HYPERPUNK 3") != std::wstring::npos);
            }
            if (id) CoTaskMemFree(id);
            if (ps) ps->Release();
            if (d) d->Release();
        }
        list->Release();
    }
    e->Release();
    return r;
}
inline std::wstring guidOf(const std::wstring& id) { size_t p = id.rfind(L'{'); return p == std::wstring::npos ? L"" : id.substr(p); }

// Из списка и выбора получаем, с чем работать. Отдельно от Windows, поэтому легко проверить
inline Endpoints resolve(const std::vector<Device>& all, const std::vector<bool>& hator, Choice& c) {
    Endpoints r;
    for (int k = 0; k < 2; k++) {
        auto& out = k ? r.mic : r.ears;
        const Device* hit = nullptr;
        if (c.id[k][0]) {
            for (auto& d : all) if (d.kind == k && d.id == c.id[k]) hit = &d;
            if (!hit) for (auto& d : all) if (d.kind == k && d.name == c.name[k]) hit = &d;       // то же устройство в другом порту
            if (hit) { lstrcpynW(c.id[k], hit->id.c_str(), 160); lstrcpynW(c.name[k], hit->name.c_str(), 128); }
            out.push_back(guidOf(c.id[k]));             // настройки держим и для отключённого устройства
            r.title[k] = c.name[k];
        } else {
            for (size_t i = 0; i < all.size(); i++) if (all[i].kind == k && hator[i]) {
                out.push_back(guidOf(all[i].id));
                if (!hit) hit = &all[i];
            }
            if (hit) r.title[k] = hit->name;
        }
        r.present[k] = hit != nullptr;
        if (k && hit) r.micId = hit->id;
    }
    return r;
}
inline Endpoints findEndpoints(Choice& c) {
    std::vector<bool> hator;
    auto all = listDevices(&hator);
    Endpoints r = resolve(all, hator, c);
    auto* e = enumerator();
    IMMDevice* d = nullptr;
    IAudioClient* cl = nullptr;
    WAVEFORMATEX* f = nullptr;
    if (e && !r.micId.empty() && SUCCEEDED(e->GetDevice(r.micId.c_str(), &d)) &&
        SUCCEEDED(d->Activate(IID_Client, CLSCTX_ALL, nullptr, reinterpret_cast<void**>(&cl))) && SUCCEEDED(cl->GetMixFormat(&f)) && f) {
        r.micRate = f->nSamplesPerSec;
        CoTaskMemFree(f);
    }
    if (cl) cl->Release();
    if (d) d->Release();
    if (e) e->Release();
    r.micVolume = micVolume(r.micId);
    return r;
}

// Громкость микрофона в Windows: set < 0 = только прочитать
const IID IID_Volume = {0x5CDF2C82, 0x841E, 0x4546, {0x97, 0x22, 0x0C, 0xF7, 0x40, 0x78, 0x22, 0x9A}};
inline float micVolume(const std::wstring& id, float set) {
    float v = 1;
    auto* e = enumerator();
    IMMDevice* d = nullptr;
    IAudioEndpointVolume* vol = nullptr;
    if (e && !id.empty() && SUCCEEDED(e->GetDevice(id.c_str(), &d)) && SUCCEEDED(d->Activate(IID_Volume, CLSCTX_ALL, nullptr, reinterpret_cast<void**>(&vol)))) {
        if (set >= 0) vol->SetMasterVolumeLevelScalar(set, nullptr);
        vol->GetMasterVolumeLevelScalar(&v);
    }
    if (vol) vol->Release();
    if (d) d->Release();
    if (e) e->Release();
    return v;
}

// ---------- Equalizer APO ----------
const wchar_t* const APO_KEY = L"SOFTWARE\\EqualizerAPO";
inline std::wstring installDir() {
    wchar_t b[MAX_PATH]{};
    DWORD n = sizeof b;
    return RegGetValueW(HKEY_LOCAL_MACHINE, APO_KEY, L"InstallPath", RRF_RT_REG_SZ, nullptr, b, &n) == ERROR_SUCCESS ? b : L"";
}
inline std::wstring configDir() {
    wchar_t b[MAX_PATH]{};
    DWORD n = sizeof b;
    if (RegGetValueW(HKEY_LOCAL_MACHINE, APO_KEY, L"ConfigPath", RRF_RT_REG_SZ, nullptr, b, &n) != ERROR_SUCCESS) return L"";
    std::wstring s = b;
    while (!s.empty() && s.back() == L'\\') s.pop_back();
    return s;
}
inline bool installedOn(const std::vector<std::wstring>& ids) {     // отмечено ли устройство в Device Selector
    for (auto& id : ids) {
        HKEY k = nullptr;
        if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, (std::wstring(APO_KEY) + L"\\Child APOs\\" + id).c_str(), 0, KEY_READ, &k) == ERROR_SUCCESS) { RegCloseKey(k); return true; }
    }
    return false;
}
inline bool writeFile(const std::wstring& path, const void* data, size_t n) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD w = 0;
    bool ok = WriteFile(h, data, DWORD(n), &w, nullptr) && w == n;
    CloseHandle(h);
    return ok;
}
inline std::string readFile(const std::wstring& path) {
    std::string s;
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return s;
    char b[4096];
    DWORD n;
    while (ReadFile(h, b, sizeof b, &n, nullptr) && n) s.append(b, n);
    CloseHandle(h);
    return s;
}
inline std::string utf8(const std::wstring& w) {
    std::string s(w.size() * 4 + 1, 0);
    s.resize(size_t(WideCharToMultiByte(CP_UTF8, 0, w.c_str(), int(w.size()), s.data(), int(s.size()), nullptr, nullptr)));
    return s;
}
// Плагины лежат внутри exe, при первом включении кладём их рядом с настройками
inline std::string unpack(int resource, const wchar_t* file) {          // пустая строка = не получилось
    std::wstring path = configDir() + L"\\" + file;
    if (GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES) {
        HRSRC r = FindResourceW(nullptr, MAKEINTRESOURCEW(resource), MAKEINTRESOURCEW(10));
        HGLOBAL g = r ? LoadResource(nullptr, r) : nullptr;
        if (!g || !writeFile(path, LockResource(g), SizeofResource(nullptr, r))) return "";
    }
    return utf8(path);
}

inline bool previousConfig() { return !configDir().empty() && readFile(configDir() + L"\\config.txt").compare(0, 14, "# HatorBattery") == 0; }

// Пишет настройки. Equalizer APO сама замечает новые файлы и сразу применяет
inline bool apply(const Settings& s, const Endpoints& ep, bool micOnlyGain = false) {
    std::wstring dir = configDir();
    if (dir.empty()) return false;
    const std::wstring main = dir + L"\\config.txt";
    std::string old = readFile(main);
    const std::string mark = "# GearTray";
    bool previous = old.compare(0, 14, "# HatorBattery") == 0;             // наши же файлы под прежним именем программы
    if (!old.empty() && !previous && old.compare(0, mark.size(), mark) != 0) {    // сохраняем то, что было до нас
        std::wstring copy = dir + L"\\config-before-geartray.txt";
        if (GetFileAttributesW(copy.c_str()) == INVALID_FILE_ATTRIBUTES && !writeFile(copy, old.data(), old.size())) return false;
    }
    std::string noise, level;
    if (s.micOn) {
        level = unpack(101, L"geartray-level-1.dll");
        if (s.denoise) noise = unpack(100, L"geartray-rnnoise.dll");
    }
    bool plugin = !s.micOn || (!level.empty() && (!s.denoise || !noise.empty()));
    std::string e = earsText(s), m = micText(s, noise, level, micOnlyGain);
    if (!writeFile(dir + L"\\geartray-headphones.txt", e.data(), e.size()) || !writeFile(dir + L"\\geartray-mic.txt", m.data(), m.size())) return false;
    std::string c = mark + "\r\n";
    auto section = [&](const std::vector<std::wstring>& ids, const char* file) {
        if (ids.empty()) return;
        c += "Device: ";
        for (size_t i = 0; i < ids.size(); i++) c += (i ? "; " : "") + utf8(ids[i]);
        c += std::string("\r\nInclude: ") + file + "\r\n";
    };
    section(ep.ears, "geartray-headphones.txt");
    section(ep.mic, "geartray-mic.txt");
    if (ep.ears.empty() && ep.mic.empty()) return false;
    if (c != old && !writeFile(main, c.data(), c.size())) return false;
    if (previous) {
        MoveFileW((dir + L"\\config-before-hator.txt").c_str(), (dir + L"\\config-before-geartray.txt").c_str());
        for (const wchar_t* f : {L"hator-headphones.txt", L"hator-mic.txt", L"hator-rnnoise.dll", L"hator-level-1.dll"}) DeleteFileW((dir + L"\\" + f).c_str());
    }
    return plugin;
}

// ---------- Запись с микрофона: 48000 Гц, моно, 16 бит ----------
inline bool record(const std::wstring& id, DWORD ms, HANDLE stop, std::vector<short>& out) {
    out.clear();
    auto* e = enumerator();
    IMMDevice* d = nullptr;
    IAudioClient* c = nullptr;
    IAudioCaptureClient* cap = nullptr;
    WAVEFORMATEX f{WAVE_FORMAT_PCM, 1, 48000, 96000, 2, 16, 0};
    const DWORD convert = 0x80000000 | 0x08000000;      // пусть Windows сама приведёт к нашему формату
    bool ok = e && SUCCEEDED(e->GetDevice(id.c_str(), &d)) &&
              SUCCEEDED(d->Activate(IID_Client, CLSCTX_ALL, nullptr, reinterpret_cast<void**>(&c))) &&
              SUCCEEDED(c->Initialize(AUDCLNT_SHAREMODE_SHARED, convert, 2000000, 0, &f, nullptr)) &&
              SUCCEEDED(c->GetService(IID_Capture, reinterpret_cast<void**>(&cap))) && SUCCEEDED(c->Start());
    const size_t want = size_t(48) * ms;
    ULONGLONG t0 = GetTickCount64();
    while (ok && out.size() < want && GetTickCount64() - t0 < ms + 1500) {
        if (WaitForSingleObject(stop, 15) == WAIT_OBJECT_0) { ok = false; break; }
        UINT32 n = 0;
        BYTE* p = nullptr;
        DWORD fl = 0;
        while (SUCCEEDED(cap->GetBuffer(&p, &n, &fl, nullptr, nullptr)) && n) {
            size_t at = out.size();
            out.resize(at + n, 0);
            if (!(fl & AUDCLNT_BUFFERFLAGS_SILENT)) CopyMemory(&out[at], p, n * 2);
            cap->ReleaseBuffer(n);
            n = 0;
        }
    }
    if (c) c->Stop();
    if (cap) cap->Release();
    if (c) c->Release();
    if (d) d->Release();
    if (e) e->Release();
    return ok && out.size() > want / 2;
}
inline std::vector<BYTE> wav(const std::vector<short>& s) {
    std::vector<BYTE> w(44 + s.size() * 2);
    DWORD n = DWORD(s.size() * 2);
    auto put = [&](size_t at, const void* p, size_t k) { CopyMemory(&w[at], p, k); };
    DWORD riff = n + 36, sixteen = 16, rate = 48000, bytes = 96000;
    WORD one = 1, two = 2, bits = 16;
    put(0, "RIFF", 4); put(4, &riff, 4); put(8, "WAVEfmt ", 8); put(16, &sixteen, 4); put(20, &one, 2); put(22, &one, 2);
    put(24, &rate, 4); put(28, &bytes, 4); put(32, &two, 2); put(34, &bits, 2); put(36, "data", 4); put(40, &n, 4);
    if (n) put(44, s.data(), n);
    return w;
}
}  // namespace audio
