// GearTray: заряд и настройки игровых устройств в трее. Сейчас: мышка Hator Pulsar и наушники Hyperpunk 3 Wireless.
// Программа ничего не настраивает: мышке шлёт только два вопроса, наушники только слушает по Bluetooth.
#ifndef UNICODE
#define UNICODE
#define _UNICODE
#endif
#include <windows.h>
#include <windowsx.h>
#include <shellapi.h>
#include <setupapi.h>
#include <string>
#include <vector>
#include <atomic>
#include <mutex>
#include <cstdio>
extern "C" {
#include <hidsdi.h>
}
#include "protocol.h"
#include "lang.h"
#include "ble.h"
#include "ui.h"
#include "mouse.h"
#include "settings.h"

static const wchar_t* APP = L"GearTray";
static const wchar_t* RUN_KEY = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
enum { WM_TRAY = WM_APP + 1, WM_UPDATE, WM_STAGE };
enum { ID_SETTINGS = 10 };
enum { ID_REFRESH = 1, ID_AUTORUN, ID_REPORT, ID_EXIT };
enum { TIMER_HOVER = 1, TIMER_PANEL, TIMER_AUTO };
enum class State { Searching, NoDongle, Asleep, Ok, Charging, NoAnswer };
enum class Ears { Searching, NoBluetooth, NotSeen, OtherFormat, Ok, Charging };

static HWND g_wnd;
static HANDLE g_wakeMouse, g_wakeEars, g_stop;   // "обновить сейчас" и "выходим"
static std::mutex g_lock;                 // защищает данные ниже: их пишут два потока
static State g_state = State::Searching;
static int g_percent = -1;                // последний известный заряд мышки
static BYTE g_mouseRaw[8];                // последний ответ мышки, для отчёта
static Ears g_ears = Ears::Searching;
static int g_earsPercent = -1;
static std::wstring g_logPath;
static UINT g_taskbarMsg;
static HICON g_icon;
static bool g_added;
static HWND g_pill, g_panel;               // полоска при наведении и окошко по клику
static ui::Hit g_hot = ui::None;          // кнопка под курсором
static ULONGLONG g_updated, g_panelClosed;
static bool g_refreshing;
static ULONGLONG g_doubleClick;
static POINT g_hoverPoint;

// ---------- HID: поиск устройств ----------
struct Hid { std::wstring path; HIDP_CAPS caps{}; };

static HANDLE openHid(const std::wstring& p, DWORD access, DWORD flags = 0) {
    return CreateFileW(p.c_str(), access, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, flags, nullptr);
}

static std::vector<Hid> findHid(USHORT vid, USHORT pid) {
    std::vector<Hid> out;
    GUID guid;
    HidD_GetHidGuid(&guid);
    HDEVINFO set = SetupDiGetClassDevsW(&guid, nullptr, nullptr, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    if (set == INVALID_HANDLE_VALUE) return out;
    SP_DEVICE_INTERFACE_DATA item{};
    item.cbSize = sizeof item;
    for (DWORD i = 0; SetupDiEnumDeviceInterfaces(set, nullptr, &guid, i, &item); i++) {
        DWORD need = 0;
        SetupDiGetDeviceInterfaceDetailW(set, &item, nullptr, 0, &need, nullptr);
        if (!need) continue;
        std::vector<BYTE> buf(need);
        auto* d = reinterpret_cast<SP_DEVICE_INTERFACE_DETAIL_DATA_W*>(buf.data());
        d->cbSize = sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W);
        if (!SetupDiGetDeviceInterfaceDetailW(set, &item, d, need, nullptr, nullptr)) continue;
        HANDLE h = openHid(d->DevicePath, 0);          // 0 = доступ только к описанию и feature-отчётам
        if (h == INVALID_HANDLE_VALUE) continue;
        HIDD_ATTRIBUTES a{};
        a.Size = sizeof a;
        PHIDP_PREPARSED_DATA pp = nullptr;
        if (HidD_GetAttributes(h, &a) && a.VendorID == vid && a.ProductID == pid && HidD_GetPreparsedData(h, &pp)) {
            Hid hid;
            hid.path = d->DevicePath;
            if (HidP_GetCaps(pp, &hid.caps) == HIDP_STATUS_SUCCESS) out.push_back(hid);
            HidD_FreePreparsedData(pp);
        }
        CloseHandle(h);
    }
    SetupDiDestroyDeviceInfoList(set);
    return out;
}

// ---------- Мышка ----------
static bool ask(HANDLE h, BYTE cmd, BYTE (&r)[8]) {
    BYTE q[8] = {0x05, cmd};
    if (!HidD_SetFeature(h, q, sizeof q)) return false;
    Sleep(100);                                         // донглу нужно время подготовить ответ
    ZeroMemory(r, sizeof r);
    r[0] = 0x05;
    return HidD_GetFeature(h, r, sizeof r);
}

// Читаем настройки мышки: вопросы 01 (код модели) и 21 (настройки). h = тот же канал, что и для заряда
static void readMouseInfo(HANDLE h) {
    mouse::Info n;
    BYTE r[8];
    for (int i = 0; i < 3 && !n.id[0]; i++) if (ask(h, 0x01, r)) mouse::parseId(r, 8, n.id);
    for (auto& d : findHid(0x258A, 0x002F)) {
        if (d.caps.UsagePage != 0xFF00 || d.caps.FeatureReportByteLength != 520) continue;
        HANDLE b = openHid(d.path, 0);
        if (b == INVALID_HANDLE_VALUE) continue;
        for (int i = 0; i < 3 && !n.rawSize; i++) {
            BYTE q[8] = {0x05, 0x21};
            std::vector<BYTE> a(520);
            a[0] = 0x08;
            if (!HidD_SetFeature(h, q, sizeof q)) continue;
            Sleep(100);
            if (HidD_GetFeature(b, a.data(), 520)) n.state = mouse::parseSettings(a.data(), 520, n) ? mouse::Info::Ok : mouse::Info::Unknown;
        }
        CloseHandle(b);
    }
    mouse::update(n);
}

// Слушаем кнопку DPI, чтобы сразу показать новую ступень
static DWORD WINAPI stageThread(void*) {
    for (;;) {
        HANDLE h = INVALID_HANDLE_VALUE;
        for (auto& d : findHid(0x258A, 0x002F))
            if (d.caps.UsagePage == 0xFF00 && d.caps.InputReportByteLength == 8 && h == INVALID_HANDLE_VALUE) h = openHid(d.path, GENERIC_READ, FILE_FLAG_OVERLAPPED);
        if (h != INVALID_HANDLE_VALUE) {
            OVERLAPPED ov{};
            ov.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
            HANDLE ev[] = {g_stop, ov.hEvent};
            BYTE b[8];
            DWORD n = 0;
            for (;;) {
                ResetEvent(ov.hEvent);
                if (!ReadFile(h, b, 8, nullptr, &ov) && GetLastError() != ERROR_IO_PENDING) break;
                if (WaitForMultipleObjects(2, ev, FALSE, INFINITE) == WAIT_OBJECT_0) { CancelIoEx(h, &ov); GetOverlappedResult(h, &ov, &n, TRUE); break; }
                if (!GetOverlappedResult(h, &ov, &n, FALSE)) break;               // донгл вынули
                bool hit;
                { std::lock_guard<std::mutex> l(mouse::lock); hit = mouse::parseStage(b, n, mouse::info); }
                if (hit) PostMessageW(g_wnd, WM_STAGE, 0, 0);
            }
            CloseHandle(ov.hEvent);
            CloseHandle(h);
        }
        if (WaitForSingleObject(g_stop, 5000) == WAIT_OBJECT_0) return 0;
    }
}

static State readMouse(int& percent) {
    bool dongle = false, asleep = false;
    for (USHORT pid : {USHORT(0x002F), USHORT(0x002E)}) {   // донгл, потом кабель
        for (auto& d : findHid(0x258A, pid)) {
            // Берём только нужный канал: он принимает вопросы о состоянии, но не настройки
            if (d.caps.UsagePage != 0xFF00 || d.caps.Usage != 1 || d.caps.FeatureReportByteLength != 8 ||
                d.caps.InputReportByteLength || d.caps.OutputReportByteLength) continue;
            dongle = true;
            HANDLE h = openHid(d.path, 0);
            if (h == INVALID_HANDLE_VALUE) continue;
            for (int i = 0; i < 3; i++) {
                BYTE r[8];
                if (pid == 0x002F) {
                    if (!ask(h, 0x80, r)) continue;
                    Reply link = parseLink(r, 8);
                    if (link == Reply::Asleep) { asleep = true; break; }
                    if (link == Reply::Bad) continue;
                }
                if (!ask(h, 0x90, r)) continue;
                { std::lock_guard<std::mutex> l(g_lock); CopyMemory(g_mouseRaw, r, 8); }
                Reply b = parseBattery(r, 8, percent);
                if (b == Reply::Bad) continue;
                if (b == Reply::Asleep) { asleep = true; break; }
                if (pid == 0x002F) readMouseInfo(h);
                CloseHandle(h);
                return b == Reply::Ok ? State::Ok : State::Charging;
            }
            CloseHandle(h);
        }
    }
    return asleep ? State::Asleep : dongle ? State::NoAnswer : State::NoDongle;
}

static DWORD WINAPI mouseThread(void*) {
    HANDLE ev[] = {g_stop, g_wakeMouse};
    Smooth smooth;
    for (;;) {
        int p = -1;
        State s = readMouse(p);
        {
            std::lock_guard<std::mutex> l(g_lock);
            g_state = s;
            if (p >= 0 && s == State::Ok) g_percent = smooth.add(p);
            if (s == State::Charging) smooth.reset();   // после зарядки начинаем заново
        }
        PostMessageW(g_wnd, WM_UPDATE, 0, 0);
        // Заряд меняется медленно: раз в минуту, а пока ответа нет, раз в 20 секунд
        if (WaitForMultipleObjects(2, ev, FALSE, s == State::Ok ? 60000 : 20000) == WAIT_OBJECT_0) return 0;
    }
}

// ---------- Наушники ----------
static DWORD WINAPI earsThread(void*) {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    HANDLE ev[] = {g_stop, g_wakeEars};
    int misses = 0;
    for (;;) {
        ble::Scan s = ble::listen(8000, g_stop);
        if (s == ble::Scan::Quit) break;
        int p; bool ch;
        { std::lock_guard<std::mutex> l(ble::lock); p = ble::percent; ch = ble::charging; }
        misses = s == ble::Scan::Found ? 0 : misses + 1;
        {
            std::lock_guard<std::mutex> l(g_lock);
            if (s == ble::Scan::Found) { g_ears = ch ? Ears::Charging : Ears::Ok; g_earsPercent = p; }
            else if (s == ble::Scan::NoBluetooth) g_ears = Ears::NoBluetooth;
            else if (s == ble::Scan::OtherFormat) g_ears = Ears::OtherFormat;
            else if (misses > 1 || g_earsPercent < 0) g_ears = Ears::NotSeen;   // один пропуск прощаем
        }
        PostMessageW(g_wnd, WM_UPDATE, 0, 0);
        if (WaitForMultipleObjects(2, ev, FALSE, misses ? 15000 : 60000) == WAIT_OBJECT_0) break;
    }
    CoUninitialize();
    return 0;
}

// ---------- Значок в трее ----------
static bool lightTaskbar() {
    DWORD v = 0, n = sizeof v;
    RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                 L"SystemUsesLightTheme", RRF_RT_REG_DWORD, nullptr, &v, &n);
    return v != 0;
}
static HICON makeIcon(const ui::Device& d, bool light) {
    int s = GetSystemMetrics(SM_CXSMICON);
    ui::Canvas c(s, s);
    ui::paint(c, s / 16.f, [&](Gdiplus::Graphics& g) { ui::drawTray(g, d, light); });
    for (int i = 0; i < s * s; i++) {                   // значкам нужен цвет без умножения на прозрачность
        DWORD p = c.px[i], a = p >> 24, out = a << 24;
        for (int k = 0; a && k < 3; k++) {
            DWORD v = ((p >> (k * 8)) & 255) * 255 / a;
            out |= (v > 255 ? 255 : v) << (k * 8);
        }
        c.px[i] = out;
    }
    std::vector<BYTE> zero(size_t((s + 15) / 16 * 2 * s), 0);
    HBITMAP mask = CreateBitmap(s, s, 1, 1, zero.data());
    ICONINFO ii{TRUE, 0, 0, mask, c.bmp};
    HICON ic = CreateIconIndirect(&ii);
    DeleteObject(mask);
    return ic;
}

// Переводим состояния на язык картинки
static void getDevices(ui::Device (&d)[2]) {
    std::lock_guard<std::mutex> l(g_lock);
    d[0] = {ui::Kind::Mouse, T(L"Мышка"), g_percent, g_state == State::Ok || g_state == State::Asleep, g_state == State::Charging, L""};
    switch (g_state) {
        case State::Charging: d[0].note = T(L"заряжается"); break;
        case State::Asleep: d[0].note = T(L"спит"); break;
        case State::NoDongle: d[0].note = T(L"донгл не найден"); break;
        case State::NoAnswer: d[0].note = T(L"не отвечает"); break;
        case State::Searching: d[0].note = T(L"ищу..."); break;
        default: break;
    }
    d[1] = {ui::Kind::Ears, T(L"Наушники"), g_earsPercent, g_ears == Ears::Ok, g_ears == Ears::Charging, L""};
    switch (g_ears) {
        case Ears::Charging: d[1].note = T(L"заряжаются"); break;
        case Ears::NoBluetooth: d[1].note = T(L"включи Bluetooth"); break;
        case Ears::NotSeen: d[1].note = T(L"нет сигнала"); break;
        case Ears::OtherFormat: d[1].note = T(L"другой формат"); break;
        case Ears::Searching: d[1].note = T(L"ищу..."); break;
        default: break;
    }
}
static std::wstring describe(const ui::Device& d) {
    std::wstring t = std::wstring(d.name) + L": " + (d.percent < 0 ? L"?" : std::to_wstring(d.percent) + L"%");
    return d.note.empty() ? t : t + L", " + d.note;
}

static NOTIFYICONDATAW trayData() {
    NOTIFYICONDATAW n{};
    n.cbSize = sizeof n;
    n.hWnd = g_wnd;
    n.uID = 1;
    return n;
}

// Один значок: показывает то устройство, которое разрядится раньше
static void updateTray() {
    ui::Device d[2];
    getDevices(d);
    const ui::Device* best = nullptr;
    auto rank = [](const ui::Device& x) { return x.percent < 0 ? 3 : x.live ? 0 : x.charging ? 1 : 2; };
    for (auto& x : d)
        if (!best || rank(x) < rank(*best) || (rank(x) == rank(*best) && x.percent < best->percent)) best = &x;
    HICON ic = makeIcon(*best, lightTaskbar());
    auto n = trayData();
    // Подсказку Windows не показывает (вместо неё наша полоска), но её читают экранные дикторы
    n.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    n.uCallbackMessage = WM_TRAY;
    n.hIcon = ic;
    lstrcpynW(n.szTip, (describe(d[0]) + L"\n" + describe(d[1])).c_str(), ARRAYSIZE(n.szTip));
    if (!g_added || !Shell_NotifyIconW(NIM_MODIFY, &n)) {
        g_added = Shell_NotifyIconW(NIM_ADD, &n);
        n.uVersion = NOTIFYICON_VERSION_4;              // этот режим сообщает о наведении
        Shell_NotifyIconW(NIM_SETVERSION, &n);
    }
    if (g_icon) DestroyIcon(g_icon);
    g_icon = ic;
}

static void balloon(const wchar_t* title, const std::wstring& text, DWORD kind) {
    auto n = trayData();
    n.uFlags = NIF_INFO;
    n.dwInfoFlags = kind;
    lstrcpynW(n.szInfoTitle, title, ARRAYSIZE(n.szInfoTitle));
    lstrcpynW(n.szInfo, text.c_str(), ARRAYSIZE(n.szInfo));
    Shell_NotifyIconW(NIM_MODIFY, &n);
}

// ---------- Полоска и окошко ----------
static float uiScale() {                                // 1.0 = 100%, 1.5 = 150% в настройках экрана
    HDC dc = GetDC(nullptr);
    float s = GetDeviceCaps(dc, LOGPIXELSY) / 96.f;
    ReleaseDC(nullptr, dc);
    return s;
}
static RECT iconRect() {
    NOTIFYICONIDENTIFIER id{};
    id.cbSize = sizeof id;
    id.hWnd = g_wnd;
    id.uID = 1;
    RECT r{};
    if (FAILED(Shell_NotifyIconGetRect(&id, &r))) r = {g_hoverPoint.x - 12, g_hoverPoint.y - 12, g_hoverPoint.x + 12, g_hoverPoint.y + 12};
    return r;
}
static RECT workArea(const RECT& near_) {
    MONITORINFO mi{};
    mi.cbSize = sizeof mi;
    GetMonitorInfoW(MonitorFromRect(&near_, MONITOR_DEFAULTTONEAREST), &mi);
    return mi.rcWork;
}
static int clampInt(int v, int lo, int hi) { return v > hi ? hi : v < lo ? lo : v; }

static void hidePill() {
    KillTimer(g_wnd, TIMER_HOVER);
    ShowWindow(g_pill, SW_HIDE);
}
static void showPill() {
    if (IsWindowVisible(g_panel)) return;
    ui::Device d[2];
    getDevices(d);
    float k = uiScale();
    float w = 0;
    { ui::Canvas tmp(1, 1); ui::paint(tmp, 1, [&](Gdiplus::Graphics& g) { w = float(int(ui::drawPill(g, d, 0, false) + 1)); }); }
    ui::Canvas c(int(w * k + 0.5f), int(ui::PILL_H * k + 0.5f));
    ui::paint(c, k, [&](Gdiplus::Graphics& g) { ui::drawPill(g, d, w, true); });
    RECT r = iconRect(), a = workArea(r);
    int gap = int(10 * k), x = clampInt((r.left + r.right - c.w) / 2, a.left + gap, a.right - c.w - gap);
    int y = r.top - c.h - gap;
    if (y < a.top) y = r.bottom + gap;                  // панель задач сверху
    c.show(g_pill, x, y);
    SetWindowPos(g_pill, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
    SetTimer(g_wnd, TIMER_HOVER, 120, nullptr);
}

static std::wstring footerText() {
    if (g_refreshing || !g_updated) return T(L"Обновляю...");
    ULONGLONG min = (GetTickCount64() - g_updated) / 60000;
    return min ? T(L"Обновлено ") + std::to_wstring(min) + T(L" мин назад") : T(L"Обновлено только что");
}
static void paintPanel(int x, int y) {
    ui::Device d[2];
    getDevices(d);
    float k = uiScale();
    ui::Canvas c(int(ui::PANEL_W * k + 0.5f), int(ui::PANEL_H * k + 0.5f));
    ui::paint(c, k, [&](Gdiplus::Graphics& g) { ui::drawPanel(g, d, footerText(), g_hot); });
    c.show(g_panel, x, y);
}
static void repaintPanel() {
    if (!IsWindowVisible(g_panel)) return;
    RECT r;
    GetWindowRect(g_panel, &r);
    paintPanel(r.left, r.top);
}
static void hidePanel() {
    if (!IsWindowVisible(g_panel)) return;
    KillTimer(g_wnd, TIMER_PANEL);
    ShowWindow(g_panel, SW_HIDE);
    g_panelClosed = GetTickCount64();
}
static void showPanel() {
    if (IsWindowVisible(g_panel)) { hidePanel(); return; }
    if (GetTickCount64() - g_panelClosed < 300) return; // этот же клик только что закрыл окошко
    hidePill();
    g_hot = ui::None;
    float k = uiScale();
    int w = int(ui::PANEL_W * k + 0.5f), h = int(ui::PANEL_H * k + 0.5f), gap = int(12 * k);
    RECT r = iconRect(), a = workArea(r);
    int x = a.right - w - gap;                          // там же, где открывается панель Windows
    int y = r.top > (a.top + a.bottom) / 2 ? a.bottom - h - gap : a.top + gap;
    paintPanel(x, y);
    SetWindowPos(g_panel, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_SHOWWINDOW);
    SetForegroundWindow(g_panel);
    SetTimer(g_wnd, TIMER_PANEL, 10000, nullptr);       // обновляем надпись "N мин назад"
}

// ---------- Автозапуск (выключен, пока не включишь в меню) ----------
static std::wstring exePath() {
    std::wstring b(32768, 0);
    b.resize(GetModuleFileNameW(nullptr, b.data(), DWORD(b.size())));
    return b;
}
static bool autorunOn() {
    return RegGetValueW(HKEY_CURRENT_USER, RUN_KEY, APP, RRF_RT_REG_SZ, nullptr, nullptr, nullptr) == ERROR_SUCCESS;
}
static void writeAutorun() {
    std::wstring v = L"\"" + exePath() + L"\"";
    RegSetKeyValueW(HKEY_CURRENT_USER, RUN_KEY, APP, REG_SZ, v.c_str(), DWORD((v.size() + 1) * sizeof(wchar_t)));
}
static void toggleAutorun() {
    if (autorunOn()) RegDeleteKeyValueW(HKEY_CURRENT_USER, RUN_KEY, APP);
    else writeAutorun();
}

// Отчёт нужен, только если что-то не показывается
static void saveReport() {
    FILE* f = _wfopen(g_logPath.c_str(), L"wb");
    if (!f) { balloon(T(L"Не удалось сохранить"), T(L"Перенеси программу в обычную папку."), NIIF_ERROR); return; }
    auto line = [&](const std::wstring& t) {
        char u[512];
        WideCharToMultiByte(CP_UTF8, 0, t.c_str(), -1, u, sizeof u, nullptr, nullptr);
        fprintf(f, "%s\r\n", u);
    };
    line(L"GearTray 1.1.0");
    ui::Device d[2];
    getDevices(d);
    line(describe(d[0]));
    { std::lock_guard<std::mutex> l(g_lock); for (BYTE b : g_mouseRaw) fprintf(f, "%02X ", b); }
    fprintf(f, "\r\n");
    {
        std::lock_guard<std::mutex> l(mouse::lock);
        fprintf(f, "Mouse id %s state %d block:", mouse::info.id, int(mouse::info.state));
        for (int i = 0; i < mouse::info.rawSize; i++) fprintf(f, " %02X", mouse::info.raw[i]);
        fprintf(f, "\r\n");
    }
    line(describe(d[1]));
    fprintf(f, "Bluetooth: %u, error %08lX, HATOR:", ble::total.load(), (unsigned long)ble::lastError);
    { std::lock_guard<std::mutex> l(ble::lock); 
        for (size_t i = 0; i < ble::lastRaw.size(); i++)        // байты 5..10 похожи на адрес наушников, в отчёт их не пишем
            if (i >= 5 && i <= 10) fprintf(f, " **"); else fprintf(f, " %02X", ble::lastRaw[i]);
    }
    fprintf(f, "\r\n");
    fclose(f);
    balloon(T(L"Отчёт сохранён"), T(L"Файл geartray-log.txt рядом с программой."), NIIF_INFO);
}

static void refresh() {
    g_refreshing = true;
    SetEvent(g_wakeMouse);
    SetEvent(g_wakeEars);
    repaintPanel();
}

static void showMenu(HWND owner) {
    hidePill();
    HMENU m = CreatePopupMenu();
    AppendMenuW(m, 0, ID_SETTINGS, T(L"Настройки звука"));
    settings::addMenus(m);
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(m, 0, ID_REFRESH, T(L"Обновить заряд"));
    AppendMenuW(m, autorunOn() ? MF_CHECKED : 0, ID_AUTORUN, T(L"Запускать вместе с Windows"));
    AppendMenuW(m, 0, ID_REPORT, T(L"Сохранить отчёт об ошибке"));
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(m, 0, ID_EXIT, T(L"Выход"));
    POINT p;
    GetCursorPos(&p);
    SetForegroundWindow(owner);                         // иначе меню не закроется кликом мимо
    UINT id = TrackPopupMenu(m, TPM_RIGHTBUTTON | TPM_RETURNCMD, p.x, p.y, 0, owner, nullptr);
    PostMessageW(owner, WM_NULL, 0, 0);
    DestroyMenu(m);
    if (id) PostMessageW(g_wnd, WM_COMMAND, id, 0);
}

static LRESULT CALLBACK pillProc(HWND w, UINT msg, WPARAM wp, LPARAM lp) { return DefWindowProcW(w, msg, wp, lp); }

static LRESULT CALLBACK panelProc(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
    auto hit = [&] { float k = uiScale(); return ui::hitTest(GET_X_LPARAM(lp) / k, GET_Y_LPARAM(lp) / k); };
    auto setHot = [&](ui::Hit h) { if (h != g_hot) { g_hot = h; repaintPanel(); } };
    switch (msg) {
        case WM_ACTIVATE:
            if (LOWORD(wp) == WA_INACTIVE) hidePanel(); // кликнули мимо
            return 0;
        case WM_KEYDOWN:
            if (wp == VK_ESCAPE) hidePanel();
            if (wp == VK_F5) refresh();
            return 0;
        case WM_MOUSEMOVE: {
            TRACKMOUSEEVENT t{sizeof t, TME_LEAVE, w, 0};
            TrackMouseEvent(&t);
            setHot(hit());
            return 0;
        }
        case WM_MOUSELEAVE: setHot(ui::None); return 0;
        case WM_LBUTTONUP:
            if (hit() == ui::Refresh) refresh();
            if (hit() == ui::More) showMenu(w);
            return 0;
    }
    return DefWindowProcW(w, msg, wp, lp);
}

static LRESULT CALLBACK wndProc(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
    static LowAlert alert, earsAlert;
    if (msg == g_taskbarMsg && msg) { g_added = false; updateTray(); return 0; }   // проводник перезапустился
    switch (msg) {
        case WM_TRAY:
            switch (LOWORD(lp)) {
                case NIN_POPUPOPEN:
                case WM_MOUSEMOVE:
                    GetCursorPos(&g_hoverPoint);
                    if (!IsWindowVisible(g_pill)) showPill();
                    break;
                case NIN_POPUPCLOSE: hidePill(); break;
                case WM_LBUTTONDBLCLK:                  // двойной клик: большое окно настроек
                    g_doubleClick = GetTickCount64();
                    hidePanel();
                    hidePill();
                    settings::open(GetModuleHandleW(nullptr), uiScale());
                    break;
                case NIN_SELECT:                        // после двойного клика приходит ещё один обычный
                    if (GetTickCount64() - g_doubleClick > 600) showPanel();
                    break;
                case NIN_KEYSELECT: showPanel(); break;
                case WM_CONTEXTMENU: showMenu(w); break;
            }
            return 0;
        case WM_SETTINGCHANGE: updateTray(); return 0;  // могли сменить тему Windows
        case WM_TIMER:
            if (wp == TIMER_HOVER) {                    // курсор ушёл со значка: прячем полоску
                POINT p;
                GetCursorPos(&p);
                RECT r = iconRect();
                if (!PtInRect(&r, p)) hidePill();
            } else if (wp == TIMER_PANEL) repaintPanel();
            else if (wp == TIMER_AUTO) settings::autoTick();
            return 0;
        case WM_STAGE: settings::mouseChanged(); return 0;
        case WM_UPDATE: {
            settings::mouseChanged();
            g_refreshing = false;
            g_updated = GetTickCount64();
            updateTray();
            repaintPanel();
            if (IsWindowVisible(g_pill)) showPill();
            ui::Device d[2];
            getDevices(d);
            if (d[0].live && d[0].note.empty() && alert.check(d[0].percent))
                balloon(T(L"Мышка садится"), T(L"Осталось ") + std::to_wstring(d[0].percent) + T(L"%, пора на зарядку."), NIIF_WARNING);
            if (d[1].live && earsAlert.check(d[1].percent))
                balloon(T(L"Наушники садятся"), T(L"Осталось ") + std::to_wstring(d[1].percent) + T(L"%, пора на зарядку."), NIIF_WARNING);
            return 0;
        }
        case WM_COMMAND:
            if (settings::menuCommand(LOWORD(wp))) return 0;
            switch (LOWORD(wp)) {
                case ID_SETTINGS: hidePanel(); settings::open(GetModuleHandleW(nullptr), uiScale()); break;
                case ID_REFRESH: refresh(); break;
                case ID_AUTORUN: toggleAutorun(); break;
                case ID_REPORT: saveReport(); break;
                case ID_EXIT: DestroyWindow(w); break;
            }
            return 0;
        case WM_DESTROY: {
            auto n = trayData();
            Shell_NotifyIconW(NIM_DELETE, &n);
            PostQuitMessage(0);
            return 0;
        }
    }
    return DefWindowProcW(w, msg, wp, lp);
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR, int) {
    HANDLE one = CreateMutexW(nullptr, TRUE, L"GearTray.single");
    bool twice = GetLastError() == ERROR_ALREADY_EXISTS;
    if (HANDLE old = OpenMutexW(SYNCHRONIZE, FALSE, L"HatorBattery.single")) { twice = true; CloseHandle(old); }   // прежнее имя программы
    if (twice) {
        MessageBoxW(nullptr, T(L"Программа уже запущена. Её значок в трее, возле часов."), APP, MB_ICONINFORMATION);
        return 0;
    }
    SetProcessDPIAware();
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    Gdiplus::GdiplusStartupInput gi;
    ULONG_PTR gdip = 0;
    if (Gdiplus::GdiplusStartup(&gdip, &gi, nullptr) != Gdiplus::Ok) return 1;
    g_logPath = exePath();
    g_logPath = g_logPath.substr(0, g_logPath.find_last_of(L'\\') + 1) + L"geartray-log.txt";
    g_wakeMouse = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    g_wakeEars = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    g_stop = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    settings::stop = g_stop;
    g_taskbarMsg = RegisterWindowMessageW(L"TaskbarCreated");
    WNDCLASSW wc{};
    wc.lpfnWndProc = wndProc;
    wc.hInstance = inst;
    wc.lpszClassName = APP;
    RegisterClassW(&wc);
    g_wnd = CreateWindowW(APP, APP, WS_OVERLAPPED, 0, 0, 0, 0, nullptr, nullptr, inst, nullptr);
    wc.hCursor = LoadCursorW(nullptr, reinterpret_cast<LPCWSTR>(IDC_ARROW));
    wc.lpfnWndProc = pillProc;
    wc.lpszClassName = L"GearTrayPill";
    RegisterClassW(&wc);
    g_pill = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT,
                             L"GearTrayPill", APP, WS_POPUP, 0, 0, 1, 1, nullptr, nullptr, inst, nullptr);
    wc.lpfnWndProc = panelProc;
    wc.lpszClassName = L"GearTrayPanel";
    RegisterClassW(&wc);
    g_panel = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_TOPMOST, L"GearTrayPanel", APP, WS_POPUP,
                              0, 0, 1, 1, nullptr, nullptr, inst, nullptr);
    if (!g_wnd || !g_pill || !g_panel) return 1;
    if (settings::importOld() && RegDeleteKeyValueW(HKEY_CURRENT_USER, RUN_KEY, L"HatorBattery") == ERROR_SUCCESS) writeAutorun();
    if (autorunOn()) writeAutorun();                    // если файл перенесли, запоминаем новое место
    updateTray();
    settings::owner = g_wnd;
    settings::askMouse = [] { SetEvent(g_wakeMouse); };
    settings::reportCommand = ID_REPORT;
    SetTimer(g_wnd, TIMER_AUTO, 3000, nullptr);          // автопереключение: какие программы запущены
    HANDLE th[] = {CreateThread(nullptr, 0, mouseThread, nullptr, 0, nullptr), CreateThread(nullptr, 0, stageThread, nullptr, 0, nullptr),
                   CreateThread(nullptr, 0, earsThread, nullptr, 0, nullptr)};
    MSG m;
    while (GetMessageW(&m, nullptr, 0, 0) > 0) { TranslateMessage(&m); DispatchMessageW(&m); }
    SetEvent(g_stop);
    settings::finish();
    WaitForMultipleObjects(3, th, TRUE, 3000);           // даём потокам спокойно закончить
    CloseHandle(one);
    return 0;
}
