// Большое окно настроек: вкладки "Наушники" и "Микрофон".
#pragma once
#include <dwmapi.h>
#include <commdlg.h>
#include <shellapi.h>
#include <tlhelp32.h>
#include "audio.h"
#include "lang.h"
#include "mouse.h"
#include "ui.h"

namespace settings {
using namespace Gdiplus;
using audio::Settings;

const int W = 740, H = 642, SIDE = 176, L = SIDE + 28, R = W - 28;
enum Type { Tab, Toggle, Preset, Mine, Slider, Button };
struct Control {
    Type type;
    int id;
    RectF box;
    std::wstring name;
    double lo = 0, hi = 0;
    double* value = nullptr;
    bool* flag = nullptr;
    bool enabled = true;
};
enum { B_COMPARE = 1, B_BEFORE, B_AFTER, B_VOLUME, B_SAVE, B_MOUSE, B_REPORT, B_ADD, B_DEVICE, B_APO, B_RULE = 100 };
enum { T_EARS, T_MIC, T_MOUSE, T_AUTO };
enum class Phase { Idle, Before, Switch, After, Done, Failed };

inline HWND wnd, owner;                                 // owner = невидимое главное окно программы
inline void (*askMouse)() = [] {};
inline UINT reportCommand = 0;
inline HANDLE stop, worker;                             // stop = "программа закрывается"
inline Settings s;
inline audio::Endpoints ep;
inline audio::Choice choice{};                          // выбранные наушники и микрофон
inline int tab = 0, hot = -1, focus = -1, drag = -1;
inline bool keyboard = false, saveError = false, apoFound = false, onEars = false, onMic = false;
inline std::atomic<int> phase{int(Phase::Idle)};
inline std::atomic<ULONGLONG> phaseStart{0};
inline std::vector<BYTE> before, after, playing;
inline std::vector<Control> list;
inline float scale = 1;
inline void loadOnce();
const UINT WM_PHASE = WM_APP + 20;
const DWORD TAKE = 5000;                                // по 5 секунд на "до" и "после"

inline bool busy() { int p = phase; return p == int(Phase::Before) || p == int(Phase::Switch) || p == int(Phase::After); }

// ---------- Память настроек ----------
const wchar_t* const KEY = L"Software\\GearTray";
inline bool importOld() {                               // переносим настройки со времён, когда программа звалась HatorBattery
    HKEY from = nullptr, to = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, KEY, 0, KEY_READ, &to) == ERROR_SUCCESS) { RegCloseKey(to); return false; }
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\HatorBattery", 0, KEY_READ, &from) != ERROR_SUCCESS) return false;
    bool ok = RegCreateKeyExW(HKEY_CURRENT_USER, KEY, 0, nullptr, 0, KEY_ALL_ACCESS, nullptr, &to, nullptr) == ERROR_SUCCESS && RegCopyTreeW(from, nullptr, to) == ERROR_SUCCESS;
    RegCloseKey(from);
    if (to) RegCloseKey(to);
    return ok;
}
inline void save() {
    RegSetKeyValueW(HKEY_CURRENT_USER, KEY, L"Sound2", REG_BINARY, &s, sizeof s);
}
inline bool load() {                                    // true = настройки старой версии, их надо записать заново
    Settings t;
    DWORD n = sizeof t;
    bool old = false;
    if (RegGetValueW(HKEY_CURRENT_USER, KEY, L"Sound2", RRF_RT_REG_BINARY, nullptr, &t, &n) != ERROR_SUCCESS || n != sizeof t) {
        t = {};
        n = sizeof t;
        if (RegGetValueW(HKEY_CURRENT_USER, KEY, L"Sound", RRF_RT_REG_BINARY, nullptr, &t, &n) != ERROR_SUCCESS || n + sizeof t.width < sizeof t) return false;
        t.mic[0] += 19;                                 // раньше громкость была без модуля и потому ниже
        old = true;
    }
    for (double v : t.ears) if (!(v >= -50 && v <= 50)) return false;
    for (double v : t.mic) if (!(v >= -50 && v <= 50)) return false;
    if (!(t.width >= 0 && t.width <= 100)) t.width = 0;
    s = t;
    return old;
}

struct Named { const wchar_t* name; double v[7]; };     // последнее число у наушников = Простор
const Named EARS[] = {{T(L"Как сейчас"), {-6, 0, 0, 0, 0, 0, 0}}, {T(L"Глубина"), {0, 2, -2.5, 1.5, -4, 1.5, 30}},
                      {T(L"Без шипения"), {-6, 0, 0, 0, -4, -3, 0}}, {T(L"Бас"), {0, 5, 0, 0, 0, 0, 0}}, {T(L"Шаги"), {0, -3, -2, 4, 0, 1, 20}}};
const Named MIC[] = {{T(L"Тёплый"), {36, 5.3, -6.0, 4.7, -6.5}}, {T(L"Чёткий"), {38, 0, -7, 9, -6}}, {T(L"Только громче"), {36, 0, 0, 0, 0}}};
inline int valueCount() { return tab ? 5 : 7; }
inline double& value(int i) { return tab ? s.mic[i] : i < 6 ? s.ears[i] : s.width; }
inline bool isHator(int kind) { return !choice.id[kind][0] || std::wstring(choice.name[kind]).find(L"HYPERPUNK 3") != std::wstring::npos; }
// Микрофон Hator очень тихий, поэтому его пресеты прибавляют 36 дБ. Обычному столько нельзя
inline double presetValue(int kind, int preset, int i) {
    if (kind && !i && !isHator(1)) return preset == 2 ? 12 : 0;
    return (kind ? MIC : EARS)[preset].v[i];
}
inline bool isPreset(int preset) {
    for (int i = 0; i < valueCount(); i++) if (std::fabs(presetValue(tab, preset, i) - value(i)) > 0.05) return false;
    return true;
}

// ---------- Свои пресеты ----------
const int MAX_MINE = 4, MAX_NAME = 12;                  // по 4 на вкладку
struct Own { wchar_t name[MAX_NAME + 1]; int used, denoise; double v[7]; };
inline Own own[2][MAX_MINE];
inline int editing = -1;                                // какой пресет сейчас называют
inline bool editFresh = false, editNew = false;         // fresh = первая буква сотрёт старое имя
inline std::wstring editText;

inline void saveOwn() { RegSetKeyValueW(HKEY_CURRENT_USER, KEY, L"Presets", REG_BINARY, own, sizeof own); }
inline void loadOwn() {
    DWORD n = sizeof own;
    if (RegGetValueW(HKEY_CURRENT_USER, KEY, L"Presets", RRF_RT_REG_BINARY, nullptr, own, &n) != ERROR_SUCCESS || n != sizeof own) ZeroMemory(own, sizeof own);
    for (auto& t : own)
        for (auto& p : t) {
            p.name[MAX_NAME] = 0;
            for (double v : p.v) if (!(v >= -50 && v <= 100)) p.used = 0;      // испорченный пресет не показываем
        }
}
inline int ownCount() { int n = 0; while (n < MAX_MINE && own[tab][n].used) n++; return n; }
inline void remember(Own& p) {                          // записать в пресет текущие ползунки
    for (int i = 0; i < 7; i++) p.v[i] = i < valueCount() ? value(i) : 0;
    p.denoise = s.denoise;
    p.used = 1;
}
inline bool isOwn(const Own& p) {
    for (int i = 0; i < valueCount(); i++) if (std::fabs(p.v[i] - value(i)) > 0.05) return false;
    return !tab || bool(p.denoise) == s.denoise;
}
struct Rules;
inline void presetRemoved(int kind, int i);
inline void removeOwn(int i) {
    presetRemoved(tab, i);
    for (int k = i; k + 1 < MAX_MINE; k++) own[tab][k] = own[tab][k + 1];
    own[tab][MAX_MINE - 1] = {};
    saveOwn();
}
inline void finishEdit(bool keep) {
    if (editing < 0) return;
    int i = editing;
    editing = -1;
    while (!editText.empty() && editText.back() == L' ') editText.pop_back();
    if (!keep && editNew) { removeOwn(i); return; }
    if (keep && !editText.empty()) lstrcpynW(own[tab][i].name, editText.c_str(), MAX_NAME + 1);
    saveOwn();
}
inline void startEdit(int i, bool isNew) { editing = i; editText = own[tab][i].name; editFresh = true; editNew = isNew; }
inline void addOwn() {
    int i = ownCount();
    if (i == MAX_MINE) return;
    remember(own[tab][i]);
    swprintf(own[tab][i].name, MAX_NAME + 1, T(L"Мой %d"), i + 1);
    startEdit(i, true);
}

// ---------- Автопереключение ----------
// Правило: пока запущена программа exe, включены эти пресеты. -1 = не менять, 0.. = готовый, 20.. = свой
const int MAX_RULES = 6, OWN = 20;
struct Rule { wchar_t exe[64]; int preset[2]; };
struct Rules { int on; Rule r[MAX_RULES]; };
inline Rules rules{1, {}};
inline bool autoOn = true;                              // копия rules.on для переключателя
inline int running = -1;                                // какое правило сейчас действует
inline Settings soundBefore, soundRule;                 // что было до игры и что включили мы

inline int ruleCount() { int n = 0; while (n < MAX_RULES && rules.r[n].exe[0]) n++; return n; }
inline void saveRules() { rules.on = autoOn; RegSetKeyValueW(HKEY_CURRENT_USER, KEY, L"Rules", REG_BINARY, &rules, sizeof rules); }
inline bool presetExists(int kind, int code) {
    if (code >= OWN) return code - OWN < MAX_MINE && own[kind][code - OWN].used;
    return code >= 0 && code < (kind ? 3 : 5);
}
inline void loadRules() {
    DWORD n = sizeof rules;
    if (RegGetValueW(HKEY_CURRENT_USER, KEY, L"Rules", RRF_RT_REG_BINARY, nullptr, &rules, &n) != ERROR_SUCCESS || n != sizeof rules) rules = {1, {}};
    autoOn = rules.on != 0;
    for (auto& r : rules.r) {
        r.exe[63] = 0;
        for (int k = 0; k < 2; k++) if (!presetExists(k, r.preset[k])) r.preset[k] = -1;
    }
}
inline std::wstring presetName(int kind, int code) {
    if (!presetExists(kind, code)) return T(L"не менять");
    return code >= OWN ? own[kind][code - OWN].name : (kind ? MIC : EARS)[code].name;
}
inline void putPreset(int kind, int code) {             // перенести пресет в ползунки, без записи
    if (!presetExists(kind, code)) return;
    auto v = [&](int i) { return code >= OWN ? own[kind][code - OWN].v[i] : presetValue(kind, code, i); };
    for (int i = 0; i < (kind ? 5 : 6); i++) (kind ? s.mic : s.ears)[i] = v(i);
    if (!kind) s.width = v(6);
    if (kind && code >= OWN) s.denoise = own[1][code - OWN].denoise != 0;
    (kind ? s.micOn : s.earsOn) = true;
}
inline bool sameSound(const Settings& a, const Settings& b) {
    for (int i = 0; i < 6; i++) if (std::fabs(a.ears[i] - b.ears[i]) > 0.01) return false;
    for (int i = 0; i < 5; i++) if (std::fabs(a.mic[i] - b.mic[i]) > 0.01) return false;
    return a.earsOn == b.earsOn && a.micOn == b.micOn && a.denoise == b.denoise && std::fabs(a.width - b.width) < 0.01;
}
struct Process { DWORD pid; std::wstring exe; };
inline std::vector<Process> processes() {               // только имена, в сами программы не заглядываем
    std::vector<Process> v;
    HANDLE h = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (h == INVALID_HANDLE_VALUE) return v;
    PROCESSENTRY32W p{};
    p.dwSize = sizeof p;
    for (BOOL ok = Process32FirstW(h, &p); ok; ok = Process32NextW(h, &p)) v.push_back({p.th32ProcessID, p.szExeFile});
    CloseHandle(h);
    return v;
}
inline std::wstring niceName(std::wstring exe) {
    for (const wchar_t* cut : {L".exe", L"-Win64-Shipping", L"-WinGDK-Shipping"}) {
        size_t n = wcslen(cut);
        if (exe.size() > n && !lstrcmpiW(exe.c_str() + exe.size() - n, cut)) exe.resize(exe.size() - n);
    }
    return exe.size() > 20 ? exe.substr(0, 19) + L"\x2026" : exe;
}
inline void applyNow();
inline void look();
inline void redraw();
inline void switchTo(int rule) {
    if (rule == running) return;
    look();
    if (running >= 0 && sameSound(s, soundRule)) s = soundBefore;           // сама ничего не меняла: возвращаем прежний звук
    running = rule;
    if (rule >= 0) {
        soundBefore = s;
        for (int k = 0; k < 2; k++) putPreset(k, rules.r[rule].preset[k]);
        soundRule = s;
    }
    applyNow();
}
inline void autoTick() {
    loadOnce();
    if (busy() || editing >= 0 || drag >= 0) return;
    int found = -1, n = autoOn ? ruleCount() : 0;
    if (n) {
        auto list = processes();
        for (int i = 0; i < n && found < 0; i++)        // если запущено несколько, главнее верхнее правило
            for (auto& p : list) if (!lstrcmpiW(p.exe.c_str(), rules.r[i].exe)) { found = i; break; }
    }
    if (found != running) { switchTo(found); redraw(); }
}
inline void presetRemoved(int kind, int i) {            // свой пресет удалили: правила не должны указывать на чужой
    for (auto& r : rules.r) {
        int& c = r.preset[kind];
        if (c == OWN + i) c = -1;
        else if (c > OWN + i) c--;
    }
    saveRules();
}
inline void rulesEdited() { switchTo(-1); saveRules(); autoTick(); redraw(); }
inline void addRule(const std::wstring& exe) {
    int n = ruleCount();
    if (n == MAX_RULES || exe.empty() || exe.size() > 63) return;
    for (int i = 0; i < n; i++) if (!lstrcmpiW(rules.r[i].exe, exe.c_str())) return;
    lstrcpyW(rules.r[n].exe, exe.c_str());
    rules.r[n].preset[0] = 4;                           // «Шаги», дальше можно выбрать другой
    rules.r[n].preset[1] = -1;
    rulesEdited();
}
inline void deleteRule(int i) {
    switchTo(-1);
    for (int k = i; k + 1 < MAX_RULES; k++) rules.r[k] = rules.r[k + 1];
    rules.r[MAX_RULES - 1] = {};
    rulesEdited();
}
inline void chooseProgram() {
    struct Row { std::wstring exe, title; };
    static std::vector<Row> rows;
    static std::vector<Process> all;
    rows = {{L"VALORANT-Win64-Shipping.exe", L"Valorant"}, {L"ProjectZomboid64.exe", L"Project Zomboid"}};
    all = processes();
    const size_t fixed = rows.size();
    EnumWindows([](HWND w, LPARAM) -> BOOL {            // программы, у которых есть окно
        wchar_t t[64]{};
        if (!IsWindowVisible(w) || GetWindow(w, GW_OWNER) || !GetWindowTextW(w, t, 64) || (GetWindowLongW(w, GWL_EXSTYLE) & WS_EX_TOOLWINDOW)) return TRUE;
        DWORD pid = 0;
        GetWindowThreadProcessId(w, &pid);
        if (pid == GetCurrentProcessId()) return TRUE;
        for (auto& p : all) if (p.pid == pid) {
            for (auto& r : rows) if (!lstrcmpiW(r.exe.c_str(), p.exe.c_str())) return TRUE;
            if (lstrcmpiW(p.exe.c_str(), L"explorer.exe") && lstrcmpiW(p.exe.c_str(), L"ApplicationFrameHost.exe") && lstrcmpiW(p.exe.c_str(), L"TextInputHost.exe")) rows.push_back({p.exe, t});
        }
        return TRUE;
    }, 0);
    HMENU m = CreatePopupMenu();
    for (size_t i = 0; i < rows.size() && i < 40; i++) {
        if (i == fixed) AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
        std::wstring t = rows[i].title + L"\t" + rows[i].exe;
        for (size_t p = 0; (p = t.find(L'&', p)) != std::wstring::npos; p += 2) t.insert(p, 1, L'&');
        AppendMenuW(m, 0, i + 1, t.c_str());
    }
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(m, 0, 100, T(L"Выбрать файл .exe..."));
    POINT p;
    GetCursorPos(&p);
    UINT id = TrackPopupMenu(m, TPM_RETURNCMD, p.x, p.y, 0, wnd, nullptr);
    DestroyMenu(m);
    if (id == 100) {
        wchar_t f[MAX_PATH]{};
        OPENFILENAMEW o{};
        o.lStructSize = sizeof o;
        o.hwndOwner = wnd;
        o.lpstrFilter = language() == 2 ? L"Programs\0*.exe\0" : language() == 1 ? L"Програми\0*.exe\0" : L"Программы\0*.exe\0";
        o.lpstrFile = f;
        o.nMaxFile = MAX_PATH;
        o.Flags = OFN_FILEMUSTEXIST | OFN_NOCHANGEDIR | OFN_HIDEREADONLY;
        if (GetOpenFileNameW(&o)) { std::wstring s2 = f; addRule(s2.substr(s2.rfind(L'\\') + 1)); }
    } else if (id) addRule(rows[id - 1].exe);
}
inline void choosePreset(int rule, int kind) {
    HMENU m = CreatePopupMenu();
    int now = rules.r[rule].preset[kind];
    AppendMenuW(m, now < 0 ? MF_CHECKED : 0, 1, T(L"Не менять"));
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    for (int c = 0; c < OWN + MAX_MINE; c++) {
        if (c == OWN && own[kind][0].used) AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
        if (presetExists(kind, c)) AppendMenuW(m, now == c ? MF_CHECKED : 0, UINT(c) + 2, presetName(kind, c).c_str());
    }
    POINT p;
    GetCursorPos(&p);
    UINT id = TrackPopupMenu(m, TPM_RETURNCMD, p.x, p.y, 0, wnd, nullptr);
    DestroyMenu(m);
    if (!id) return;
    switchTo(-1);
    rules.r[rule].preset[kind] = int(id) - 2;
    rulesEdited();
}

// ---------- Раскладка ----------
inline void layout() {
    list.clear();
    list.push_back({Tab, 0, RectF(12, 60, SIDE - 24, 40), T(L"Наушники")});
    list.push_back({Tab, 1, RectF(12, 104, SIDE - 24, 40), T(L"Микрофон")});
    list.push_back({Tab, 2, RectF(12, 148, SIDE - 24, 40), T(L"Мышка")});
    list.push_back({Tab, 3, RectF(12, 192, SIDE - 24, 40), T(L"По программе")});
    if (tab == T_MOUSE) {
        list.push_back({Button, B_MOUSE, RectF(L, H - 58, 112, 36), T(L"Обновить")});
        list.push_back({Button, B_REPORT, RectF(L + 120, H - 58, 150, 36), T(L"Сохранить отчёт")});
        return;
    }
    if (tab == T_AUTO) {
        list.push_back({Toggle, 2, RectF(R - 44, 26, 44, 24), T(L"Включено"), 0, 0, nullptr, &autoOn});
        int n = ruleCount();
        for (int i = 0; i < n; i++) {
            REAL y = 148.f + i * 48;
            for (int k = 0; k < 2; k++)
                list.push_back({Button, B_RULE + i * 10 + k, RectF(L + 186.f + k * 144, y, 136, 36), presetName(k, rules.r[i].preset[k]), 0, 0, nullptr, nullptr, autoOn});
            list.push_back({Button, B_RULE + i * 10 + 2, RectF(R - 32, y + 2, 32, 32), L"\x00D7"});
        }
        if (n < MAX_RULES) list.push_back({Button, B_ADD, RectF(L, (n ? 148.f : 160.f) + n * 48 + 8, 196, 36), T(L"+ Добавить программу"), 0, 0, nullptr, nullptr, autoOn});
        return;
    }
    bool on = tab ? s.micOn : s.earsOn;
    list.push_back({Toggle, 0, RectF(R - 44, 26, 44, 24), T(L"Обработка"), 0, 0, nullptr, tab ? &s.micOn : &s.earsOn, !busy()});
    bool needApo = !apoFound, needMark = apoFound && !(tab ? ep.mic : ep.ears).empty() && !(tab ? onMic : onEars);
    list.push_back({Button, B_DEVICE, RectF(L, 59, needApo || needMark ? 296.f : 380.f, 30), ep.title[tab].empty() ? T(L"Выбрать устройство") : ep.title[tab], 0, 0, nullptr, nullptr, !busy()});
    if (needApo || needMark) list.push_back({Button, B_APO, RectF(L + 304, 59, REAL(R - L - 304), 30), needApo ? T(L"Скачать Equalizer APO") : T(L"Открыть Device Selector")});
    REAL x = L;
    auto chips = [&](const Named* n, int count) {
        for (int i = 0; i < count; i++) {
            REAL w = 30 + 7.6f * REAL(wcslen(n[i].name));
            list.push_back({Preset, i, RectF(x, 118, w, 32), n[i].name, 0, 0, nullptr, nullptr, on && !busy()});
            x += w + 8;
        }
    };
    if (tab) chips(MIC, 3); else chips(EARS, 5);
    x = L;
    for (int i = 0; i < ownCount(); i++) {
        std::wstring n = editing == i ? editText : own[tab][i].name;
        REAL w = std::fmax(56.f, 28 + 7.7f * REAL(n.size() + (editing == i)));
        w = std::fmin(w, 121.f);
        list.push_back({Mine, i, RectF(x, 158, w, 32), n, 0, 0, nullptr, nullptr, on && !busy()});
        x += w + 8;
    }
    if (ownCount() < MAX_MINE) list.push_back({Button, B_SAVE, RectF(x, 158, ownCount() ? 116.f : 184.f, 32), ownCount() ? T(L"+ Сохранить") : T(L"+ Сохранить мой пресет"), 0, 0, nullptr, nullptr, on && !busy() && editing < 0});
    static const wchar_t* en[] = {T(L"Громкость"), T(L"Бас"), T(L"Низ голоса"), T(L"Голоса и шаги"), T(L"Шипение"), T(L"Воздух"), T(L"Простор")};
    static const wchar_t* mn[] = {T(L"Громкость"), T(L"Тепло"), T(L"Гул"), T(L"Разборчивость"), T(L"Шипение")};
    for (int i = 0; i < valueCount(); i++) {
        double lo = i == 6 ? 0 : i ? -12 : tab ? 0 : -20, hi = i == 6 ? 100 : i ? 12 : tab ? 50 : 0;
        list.push_back({Slider, i, RectF(L, 344.f + i * 34, REAL(R - L), 34), tab ? mn[i] : en[i], lo, hi, &value(i), nullptr, on && !busy()});
    }
    if (tab && ep.micVolume < 0.95f) list.push_back({Button, B_VOLUME, RectF(12, H - 58, SIDE - 24, 36), T(L"Поднять до 100%"), 0, 0, nullptr, nullptr, !busy()});
    if (tab) {
        list.push_back({Toggle, 1, RectF(R - 44, 519, 44, 24), T(L"Убирать фоновый шум"), 0, 0, nullptr, &s.denoise, on && !busy()});
        bool can = !ep.micId.empty() && ep.present[1] && on && !busy();
        list.push_back({Button, B_COMPARE, RectF(L, 584, 184, 36), T(L"Записать и сравнить"), 0, 0, nullptr, nullptr, can});
        list.push_back({Button, B_BEFORE, RectF(L + 196, 584, 104, 36), T(L"Слушать до"), 0, 0, nullptr, nullptr, !before.empty() && !busy()});
        list.push_back({Button, B_AFTER, RectF(L + 308, 584, 124, 36), T(L"Слушать после"), 0, 0, nullptr, nullptr, !after.empty() && !busy()});
    }
}

inline std::wstring status(bool& bad) {
    bad = true;
    if (!apoFound) return T(L"Не вижу Equalizer APO. Без неё настройки не заработают.");
    if (saveError) return T(L"Не получилось сохранить настройки в папку Equalizer APO.");
    if (tab ? ep.mic.empty() : ep.ears.empty()) return tab ? T(L"Сначала выбери микрофон в списке выше.") : T(L"Сначала выбери наушники в списке выше.");
    if (tab ? !onMic : !onEars) return tab ? T(L"Отметь микрофон в Device Selector, Equalizer APO.") : T(L"Отметь динамики в Device Selector, Equalizer APO.");
    if (!ep.present[tab]) return T(L"Сейчас не подключено. Настройки сохранятся и заработают позже.");
    if (tab && s.micOn && s.denoise && ep.micRate && ep.micRate != 48000)
        return T(L"Шумодав не работает: микрофон на ") + std::to_wstring(ep.micRate) + T(L" Гц, а нужно 48000.");
    bad = false;
    if (tab) return s.micOn ? T(L"Обработанный голос слышат Discord, игры и все программы.") : T(L"Обработка выключена, микрофон звучит как есть.");
    return s.earsOn ? T(L"Работает для всего звука в наушниках.") : T(L"Обработка выключена, звук идёт как есть.");
}
inline std::wstring compareText() {
    int left = int((TAKE + 999 - std::min<ULONGLONG>(TAKE, GetTickCount64() - phaseStart)) / 1000);
    switch (Phase(int(phase))) {
        case Phase::Before: return T(L"Говори, запись без обработки: ") + std::to_wstring(left);
        case Phase::Switch: return T(L"Включаю обработку...");
        case Phase::After: return T(L"Повтори ту же фразу: ") + std::to_wstring(left);
        case Phase::Done: return T(L"Готово, послушай до и после.");
        case Phase::Failed: return T(L"Не получилось записать. Проверь доступ к микрофону в Windows.");
        default: return L"";
    }
}

// ---------- Рисование ----------
inline Color accent(255, 111, 211, 155), dim(255, 128, 122, 127), panel(255, 51, 46, 50);

inline void label(Graphics& g, const std::wstring& t, REAL x, REAL y, REAL px, Color c, bool bold = false, int align = 0) { ui::text(g, t, x, y, px, bold, c, align); }

inline void drawGraph(Graphics& g) {
    const REAL x0 = L, y0 = 206, w = REAL(R - L), h = 124, mid = y0 + 56, unit = 3.6f;   // unit = точек на децибел
    ui::fillRound(g, Color(255, 30, 27, 29), x0, y0, w, h, 8);
    auto X = [&](double f) { return REAL(x0 + 12 + (w - 24) * std::log10(f / 30) / std::log10(20000.0 / 30)); };
    Pen grid(Color(255, 56, 51, 55), 1);
    static const struct { double f; const wchar_t* t; } marks[] = {{60, L"60"}, {200, L"200"}, {600, L"600"}, {2000, L"2k"}, {6000, L"6k"}, {15000, L"15k"}};
    for (auto& m : marks) {
        g.DrawLine(&grid, X(m.f), y0 + 8, X(m.f), y0 + h - 22);
        REAL tw = ui::text(g, m.t, 0, 0, 11, false, dim, 0, false);
        label(g, m.t, X(m.f) - tw / 2, y0 + h - 11, 11, Color(255, 160, 154, 159));
    }
    g.DrawLine(&grid, x0 + 12, mid, x0 + w - 12, mid);
    bool on = tab ? s.micOn : s.earsOn;
    auto bands = tab ? audio::micBands(s) : audio::earsBands(s);
    std::vector<PointF> p;
    for (int i = 0; i <= 160; i++) {
        double f = 30 * std::pow(20000.0 / 30, i / 160.0), d = on ? audio::total(bands, f) : 0;
        if (tab && on) d += -10 * std::log10(1 + std::pow(95 / f, 4));      // срез гула ниже 95 Гц
        d = d > 13 ? 13 : d < -12.5 ? -12.5 : d;
        p.push_back(PointF(X(f), mid - REAL(d) * unit));
    }
    Pen curve(on ? accent : dim, 2);
    curve.SetLineJoin(LineJoinRound);
    g.DrawLines(&curve, p.data(), int(p.size()));
}

inline Color rgb(const unsigned char* c) { return Color(255, c[0], c[1], c[2]); }
inline void drawMouse(Graphics& g) {
    mouse::Info m;
    { std::lock_guard<std::mutex> l(mouse::lock); m = mouse::info; }
    bool ok = m.state == mouse::Info::Ok;
    label(g, ok ? T(L"Только просмотр, в мышке ничего не меняется.") : m.state == mouse::Info::Unknown
              ? T(L"Настройки этой мышки в другом формате. Сохрани отчёт и пришли его.") : T(L"Жду ответа. Пошевели мышкой и нажми «Обновить»."),
          L, 68, 13, ok ? ui::soft : Color(255, 255, 176, 140));
    REAL y = 104;
    if (ok) {
        label(g, T(L"Ступени DPI"), L, y + 8, 13, ui::white, true);
        const REAL gap = 8, w = std::fmin(110.f, (R - L - gap * (m.count - 1)) / m.count);
        for (int i = 0; i < m.count; i++) {
            REAL x = L + i * (w + gap), top = y + 28;
            bool on = i == m.active;
            if (on) ui::fillRound(g, accent, x, top, w, 84, 8);
            ui::fillRound(g, on ? Color(255, 45, 52, 48) : panel, x + (on ? 2 : 0), top + (on ? 2 : 0), w - (on ? 4 : 0), 84 - (on ? 4 : 0), on ? 6 : 8);
            SolidBrush edge(Color(255, 110, 103, 108)), b(rgb(m.color[i]));
            g.FillEllipse(&edge, x + w / 2 - 9, top + 15, 18.f, 18.f);
            g.FillEllipse(&b, x + w / 2 - 8, top + 16, 16.f, 16.f);
            std::wstring t = std::to_wstring(m.dpi[i]);
            REAL tw = ui::text(g, t, 0, 0, 15, on, ui::white, 0, false);
            label(g, t, x + (w - tw) / 2, top + 58, 15, ui::white, on);
        }
        label(g, T(L"Кнопка DPI на мышке переключает их, рамка показывает текущую."), L, y + 130, 13, ui::soft);
        y += 160;
    }
    auto row = [&](const wchar_t* name, const std::wstring& v, const unsigned char* c = nullptr) {
        label(g, name, L, y + 14, 13, ui::soft);
        REAL x = L + 160;
        if (c) {
            SolidBrush edge(Color(255, 110, 103, 108)), b(rgb(c));
            g.FillEllipse(&edge, x, y + 5, 18.f, 18.f);
            g.FillEllipse(&b, x + 1, y + 6, 16.f, 16.f);
            x += 26;
        }
        label(g, v, x, y + 14, 14, ui::white);
        y += 34;
    };
    if (ok) {
        row(T(L"Частота опроса"), std::to_wstring(m.rate) + T(L" Гц"));
    }
    if (m.id[0]) row(T(L"Код модели"), std::wstring(m.id, m.id + 4));
    if (ok) {
        label(g, T(L"Донгл показывает свою копию настроек. Если менять что-то кнопками"), L, y + 20, 12, ui::soft);
        label(g, T(L"на самой мышке, копия может отстать, пока не нажмёшь кнопку DPI."), L, y + 37, 12, ui::soft);
    }
}
inline void drawAuto(Graphics& g) {
    int n = ruleCount();
    label(g, autoOn ? T(L"Запустила программу, включился её звук. Закрыла, вернулся прежний.") : T(L"Выключено, звук сам не меняется."), L, 68, 13, ui::soft);
    if (!n) { label(g, T(L"Пока пусто. Запусти игру, вернись сюда и добавь её."), L, 124, 14, ui::white); return; }
    label(g, T(L"Программа"), L, 124, 12, ui::soft);
    label(g, T(L"Наушники"), L + 186, 124, 12, ui::soft);
    label(g, T(L"Микрофон"), L + 330, 124, 12, ui::soft);
    for (int i = 0; i < n; i++) {
        REAL y = 148.f + i * 48 + 18;
        bool now = running == i;
        label(g, niceName(rules.r[i].exe), L, now ? y - 8 : y, 14, autoOn ? ui::white : dim);
        if (now) label(g, T(L"сейчас работает"), L, y + 9, 12, accent);
    }
}

inline void draw(Graphics& g) {
    SolidBrush bg(Color(255, 39, 35, 38)), side(Color(255, 32, 28, 31));
    g.FillRectangle(&bg, 0, 0, W, H);
    g.FillRectangle(&side, 0, 0, SIDE, H);
    label(g, L"GearTray", 24, 34, 16, ui::white, true);
    static const wchar_t* titles[] = {T(L"Наушники"), T(L"Микрофон"), T(L"Мышка"), T(L"Звук по программе")};
    label(g, titles[tab], L, 36, 20, ui::white, true);
    if (tab == T_MOUSE) drawMouse(g);
    else if (tab == T_AUTO) drawAuto(g);
    else {
        bool bad = false;
        std::wstring st = status(bad);
        label(g, st, L, 104, 13, bad ? Color(255, 255, 176, 140) : ui::soft);
        drawGraph(g);
    }
    for (int i = 0; i < int(list.size()); i++) {
        const Control& c = list[size_t(i)];
        const RectF& b = c.box;
        bool over = hot == i && c.enabled;
        Color ink = c.enabled ? ui::white : dim;
        REAL my = b.Y + b.Height / 2;
        switch (c.type) {
            case Tab: {
                bool on = c.id == tab;
                if (on || over) ui::fillRound(g, on ? Color(255, 58, 52, 57) : Color(255, 46, 41, 45), b.X, b.Y, b.Width, b.Height, 6);
                if (on) ui::fillRound(g, accent, b.X, b.Y + 12, 3, 16, 1.5f);
                if (c.id == 0) ui::picture(g, ui::Kind::Ears, b.X + 14, b.Y + 11, 18, ui::white, 1.9f);
                else if (c.id == 2) ui::picture(g, ui::Kind::Mouse, b.X + 14, b.Y + 11, 18, ui::white, 1.9f);
                else if (c.id == 3) {                   // окошко программы
                    Pen pen(ui::white, 1.3f);
                    GraphicsPath p;
                    ui::roundPath(p, b.X + 15.5f, b.Y + 13.5f, 15, 13, 2.5f);
                    g.DrawPath(&pen, &p);
                    g.DrawLine(&pen, b.X + 15.5f, b.Y + 17.5f, b.X + 30.5f, b.Y + 17.5f);
                } else {
                    GraphicsState z = g.Save();
                    g.TranslateTransform(b.X + 14, b.Y + 11);
                    Pen pen(ui::white, 1.3f);
                    pen.SetLineCap(LineCapRound, LineCapRound, DashCapRound);
                    GraphicsPath body;
                    ui::roundPath(body, 6, 1.5f, 6, 9, 2.9f);
                    g.DrawPath(&pen, &body);
                    g.DrawArc(&pen, 3.5f, 2.5f, 11.f, 11.f, 0, 180);
                    g.DrawLine(&pen, 9.f, 13.5f, 9.f, 16.5f);
                    g.Restore(z);
                }
                label(g, c.name, b.X + 42, my, 14, ui::white);
                break;
            }
            case Toggle: {
                bool v = *c.flag;
                REAL tw = ui::text(g, c.name, 0, 0, 13, false, ink, 0, false);
                if (c.id == 1) label(g, c.name, L, my, 13, ink);
                else label(g, c.name, b.X - 12 - tw, my, 13, ink);
                ui::fillRound(g, !v ? Color(255, 88, 82, 87) : c.enabled ? accent : dim, b.X, b.Y, b.Width, b.Height, b.Height / 2 - .1f);
                SolidBrush k(v ? Color(255, 22, 40, 30) : ui::white);
                g.FillEllipse(&k, v ? b.X + b.Width - 20 : b.X + 4, b.Y + 4, 16.f, 16.f);
                break;
            }
            case Preset: {
                bool on = isPreset(c.id) && c.enabled;
                ui::fillRound(g, on ? accent : over ? Color(255, 68, 62, 67) : panel, b.X, b.Y, b.Width, b.Height, 15.9f);
                REAL tw = ui::text(g, c.name, 0, 0, 13, false, ink, 0, false);
                label(g, c.name, b.X + (b.Width - tw) / 2, my, 13, on ? Color(255, 18, 36, 26) : ink);
                break;
            }
            case Mine: {
                bool edit = editing == c.id, on = !edit && c.enabled && isOwn(own[tab][c.id]);
                ui::fillRound(g, edit ? ui::white : on ? accent : over ? Color(255, 120, 112, 118) : Color(255, 92, 85, 90), b.X, b.Y, b.Width, b.Height, 15.9f);
                if (!on) ui::fillRound(g, edit ? Color(255, 30, 27, 29) : over ? Color(255, 68, 62, 67) : Color(255, 39, 35, 38), b.X + 1.2f, b.Y + 1.2f, b.Width - 2.4f, b.Height - 2.4f, 14.7f);
                REAL tw = ui::text(g, c.name, 0, 0, 13, false, ink, 0, false), tx = b.X + (b.Width - tw) / 2;
                GraphicsState z = g.Save();
                g.SetClip(RectF(b.X + 8, b.Y, b.Width - 16, b.Height), CombineModeIntersect);
                if (tx < b.X + 10) tx = edit ? b.X + b.Width - 14 - tw : b.X + 10;
                if (edit && editFresh) { SolidBrush sel(Color(255, 45, 98, 70)); g.FillRectangle(&sel, tx - 2, b.Y + 7, tw + 4, 18.f); }
                label(g, c.name, tx, my, 13, on ? Color(255, 18, 36, 26) : ink);
                if (edit) { SolidBrush car(ui::white); g.FillRectangle(&car, tx + tw + 1, b.Y + 8, 1.2f, 16.f); }
                g.Restore(z);
                break;
            }
            case Slider: {
                label(g, c.name, b.X, my, 13, ink);
                REAL x0 = b.X + 124, x1 = b.X + b.Width - 64, w = x1 - x0;
                auto at = [&](double v) { return REAL(x0 + w * (v - c.lo) / (c.hi - c.lo)); };
                REAL x = at(*c.value), zero = at(c.id && c.id != 6 ? 0 : c.lo);
                ui::fillRound(g, Color(255, 78, 72, 77), x0, my - 2, w, 4, 1.9f);
                Color col = c.enabled ? accent : dim;
                if (std::fabs(x - zero) > 1) { SolidBrush f(col); g.FillRectangle(&f, std::fmin(x, zero), my - 2, std::fabs(x - zero), 4.f); }
                SolidBrush k(col);
                REAL r = over || drag == i ? 9.f : 8.f;
                g.FillEllipse(&k, x - r, my - r, r * 2, r * 2);
                wchar_t t[32];
                swprintf(t, 32, T(L"%+.1f дБ"), *c.value);
                if (std::fabs(*c.value) < 0.05) lstrcpyW(t, T(L"0 дБ"));
                if (c.id == 6) swprintf(t, 32, L"%.0f%%", *c.value);
                label(g, t, b.X + b.Width, my, 13, ink, false, 2);
                break;
            }
            case Button: {
                if (c.id == B_DEVICE) {                 // список: текст слева, стрелка справа
                    ui::fillRound(g, over ? Color(255, 68, 62, 67) : panel, b.X, b.Y, b.Width, b.Height, 6);
                    std::wstring t = c.name;
                    while (t.size() > 3 && ui::text(g, t, 0, 0, 13, false, ink, 0, false) > b.Width - 46) { t.resize(t.size() - (t.back() == 0x2026 ? 2 : 1)); t += L'\x2026'; }
                    label(g, t, b.X + 12, my, 13, ink);
                    Pen pen(ink, 1.4f);
                    PointF v[] = {{b.X + b.Width - 23, my - 2}, {b.X + b.Width - 18, my + 3}, {b.X + b.Width - 13, my - 2}};
                    g.DrawLines(&pen, v, 3);
                    break;
                }
                bool main = c.id == B_COMPARE;
                Color back = !c.enabled ? Color(255, 46, 42, 45) : main ? accent : over ? Color(255, 68, 62, 67) : panel;
                ui::fillRound(g, back, b.X, b.Y, b.Width, b.Height, c.id == B_SAVE ? 15.9f : 6);
                REAL tw = ui::text(g, c.name, 0, 0, 13, main, ink, 0, false);
                label(g, c.name, b.X + (b.Width - tw) / 2, my, 13, c.enabled && main ? Color(255, 18, 36, 26) : ink, main);
                break;
            }
        }
        if (keyboard && focus == i) {
            GraphicsPath p;
            ui::roundPath(p, b.X - 3, b.Y - (c.type == Slider ? -3 : 3), b.Width + 6, b.Height + (c.type == Slider ? -6 : 6), 7);
            Pen pen(ui::white, 1.5f);
            g.DrawPath(&pen, &p);
        }
    }
    if (tab == T_MIC && ep.micVolume < 0.95f) {
        label(g, T(L"Микрофон в Windows:"), 16, H - 94, 12, ui::soft);
        label(g, std::to_wstring(int(ep.micVolume * 100 + .5f)) + T(L"%, это тихо"), 16, H - 76, 12, ui::soft);
    }
    if (tab == T_MIC) label(g, compareText(), L, 564, 13, phase == int(Phase::Failed) ? Color(255, 255, 176, 140) : accent);
}

// ---------- Действия ----------
inline void redraw() { layout(); if (wnd) InvalidateRect(wnd, nullptr, FALSE); }
inline void saveChoice() { RegSetKeyValueW(HKEY_CURRENT_USER, KEY, L"Devices", REG_BINARY, &choice, sizeof choice); }
inline void loadChoice() {
    DWORD n = sizeof choice;
    if (RegGetValueW(HKEY_CURRENT_USER, KEY, L"Devices", RRF_RT_REG_BINARY, nullptr, &choice, &n) != ERROR_SUCCESS || n != sizeof choice) choice = {};
    for (int k = 0; k < 2; k++) choice.id[k][159] = choice.name[k][127] = 0;
}
inline void look() {                                    // что сейчас подключено
    audio::Choice was = choice;
    ep = audio::findEndpoints(choice);
    if (memcmp(&was, &choice, sizeof choice)) saveChoice();
    apoFound = !audio::configDir().empty();
    onEars = audio::installedOn(ep.ears);
    onMic = audio::installedOn(ep.mic);
}
inline void applyNow() {
    if (wnd) KillTimer(wnd, 1);
    save();
    saveError = apoFound && !(ep.ears.empty() && ep.mic.empty()) && !audio::apply(s, ep);
    redraw();
}
inline void changed() { SetTimer(wnd, 1, 100, nullptr); redraw(); }     // пока тянут ползунок, пишем не чаще 10 раз в секунду

inline void setPhase(Phase p) { phaseStart = GetTickCount64(); phase = int(p); PostMessageW(wnd, WM_PHASE, 0, 0); }

struct Job { Settings s; audio::Endpoints ep; std::vector<short> a, b; };
inline Job job;
inline DWORD WINAPI compareThread(void*) {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    bool ok = audio::apply(job.s, job.ep, true) && WaitForSingleObject(stop, 700) == WAIT_TIMEOUT;
    if (ok) { setPhase(Phase::Before); ok = audio::record(job.ep.micId, TAKE, stop, job.a); }
    if (ok) setPhase(Phase::Switch);
    bool back = audio::apply(job.s, job.ep);            // обработку возвращаем в любом случае
    ok = ok && back && WaitForSingleObject(stop, 1200) == WAIT_TIMEOUT;
    if (ok) { setPhase(Phase::After); ok = audio::record(job.ep.micId, TAKE, stop, job.b); }
    CoUninitialize();
    setPhase(ok ? Phase::Done : Phase::Failed);
    return 0;
}
inline void compare() {
    if (busy()) return;
    applyNow();
    if (saveError) return;
    if (worker) { WaitForSingleObject(worker, 2000); CloseHandle(worker); worker = nullptr; }
    PlaySoundW(nullptr, nullptr, 0);
    before.clear();
    after.clear();
    job = {s, ep, {}, {}};
    phaseStart = GetTickCount64();
    phase = int(Phase::Switch);
    worker = CreateThread(nullptr, 0, compareThread, nullptr, 0, nullptr);
    if (!worker) phase = int(Phase::Failed);
    SetTimer(wnd, 2, 200, nullptr);
    redraw();
}
inline void play(const std::vector<BYTE>& w) {
    PlaySoundW(nullptr, nullptr, 0);
    playing = w;
    if (!playing.empty()) PlaySoundW(reinterpret_cast<LPCWSTR>(playing.data()), nullptr, SND_MEMORY | SND_ASYNC | SND_NODEFAULT);
}
inline void useOwn(int i) {
    const Own p = own[tab][i];
    for (int k = 0; k < valueCount(); k++) value(k) = p.v[k];
    if (tab) s.denoise = p.denoise != 0;
    applyNow();
}
inline void usePreset(int i) {
    for (int k = 0; k < valueCount(); k++) value(k) = presetValue(tab, i, k);
    applyNow();
}
inline void ownMenu(int i) {                            // правая кнопка по своему пресету
    HMENU m = CreatePopupMenu();
    AppendMenuW(m, 0, 1, T(L"Переименовать"));
    AppendMenuW(m, isOwn(own[tab][i]) ? MF_GRAYED : 0, 2, T(L"Записать сюда текущие ползунки"));
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(m, 0, 3, T(L"Удалить"));
    POINT p;
    GetCursorPos(&p);
    UINT id = TrackPopupMenu(m, TPM_RETURNCMD | TPM_RIGHTBUTTON, p.x, p.y, 0, wnd, nullptr);
    DestroyMenu(m);
    if (id == 1) startEdit(i, false);
    if (id == 2) { remember(own[tab][i]); saveOwn(); }
    if (id == 3) removeOwn(i);
    hot = -1;
    redraw();
}
inline void pickDevice(int kind, const audio::Device* d) {              // nullptr = Hator автоматически
    bool was = isHator(kind);
    choice.id[kind][0] = choice.name[kind][0] = 0;
    if (d) { lstrcpynW(choice.id[kind], d->id.c_str(), 160); lstrcpynW(choice.name[kind], d->name.c_str(), 128); }
    if (kind && was != isHator(1)) s.mic[0] = was ? 0 : 36;               // громкость под новый микрофон
    saveChoice();
    look();
    applyNow();
}
inline void chooseDevice() {
    auto all = audio::listDevices();
    HMENU m = CreatePopupMenu();
    AppendMenuW(m, choice.id[tab][0] ? 0 : MF_CHECKED, 1, T(L"Hator Hyperpunk 3, найти автоматически"));
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    for (size_t i = 0; i < all.size(); i++) {
        if (all[i].kind != tab) continue;
        std::wstring t = all[i].name;
        for (size_t p = 0; (p = t.find(L'&', p)) != std::wstring::npos; p += 2) t.insert(p, 1, L'&');
        if (apoFound && !audio::installedOn({audio::guidOf(all[i].id)})) t += std::wstring(L"\t") + T(L"не отмечено в Equalizer APO");
        AppendMenuW(m, all[i].id == choice.id[tab] ? MF_CHECKED : 0, i + 2, t.c_str());
    }
    POINT p{LONG(L * scale), LONG(91 * scale)};
    ClientToScreen(wnd, &p);
    UINT id = TrackPopupMenu(m, TPM_RETURNCMD, p.x, p.y, 0, wnd, nullptr);
    DestroyMenu(m);
    if (id) pickDevice(tab, id == 1 ? nullptr : &all[id - 2]);
}
inline void openApo() {
    if (!apoFound) { ShellExecuteW(wnd, L"open", L"https://sourceforge.net/projects/equalizerapo/", nullptr, nullptr, SW_SHOWNORMAL); return; }
    std::wstring dir = audio::installDir();
    for (const wchar_t* f : {L"\\DeviceSelector.exe", L"\\Configurator.exe"})
        if (GetFileAttributesW((dir + f).c_str()) != INVALID_FILE_ATTRIBUTES) { ShellExecuteW(wnd, L"open", (dir + f).c_str(), nullptr, dir.c_str(), SW_SHOWNORMAL); return; }
}
inline void activate(const Control& c) {
    if (!c.enabled) return;
    switch (c.type) {
        case Tab: tab = c.id; hot = -1; if (focus >= 0) focus = c.id; if (tab == T_MOUSE) askMouse(); redraw(); break;
        case Toggle: *c.flag = !*c.flag; if (c.id == 2) rulesEdited(); else applyNow(); break;
        case Preset: usePreset(c.id); break;
        case Mine: useOwn(c.id); break;
        case Button: if (c.id >= B_RULE) { int i = (c.id - B_RULE) / 10, k = (c.id - B_RULE) % 10; if (k == 2) deleteRule(i); else choosePreset(i, k); }
            else if (c.id == B_ADD) chooseProgram();
            else if (c.id == B_MOUSE) askMouse();
            else if (c.id == B_REPORT) PostMessageW(owner, WM_COMMAND, reportCommand, 0);
            else if (c.id == B_SAVE) { addOwn(); redraw(); }
            else if (c.id == B_DEVICE) chooseDevice();
            else if (c.id == B_APO) openApo(); else if (c.id == B_COMPARE) compare(); else if (c.id == B_VOLUME) { ep.micVolume = audio::micVolume(ep.micId, 1); redraw(); } else play(c.id == B_BEFORE ? before : after); break;
        default: break;
    }
}
inline void setValue(const Control& c, double v) {
    v = c.id == 6 ? std::round(v / 5) * 5 : std::round(v * 2) / 2;
    *c.value = v < c.lo ? c.lo : v > c.hi ? c.hi : v;
    changed();
}
inline int hit(REAL x, REAL y) {
    for (int i = 0; i < int(list.size()); i++) {
        RectF b = list[size_t(i)].box;
        if (list[size_t(i)].type == Slider) { b.X += 108; b.Width -= 156; }
        if (list[size_t(i)].type == Toggle) b.Inflate(4, 6);
        if (b.Contains(x, y)) return i;
    }
    return -1;
}
inline void dragTo(REAL x) {
    const Control c = list[size_t(drag)];
    REAL x0 = c.box.X + 124, x1 = c.box.X + c.box.Width - 64;
    setValue(c, c.lo + (c.hi - c.lo) * (x - x0) / (x1 - x0));
}

inline LRESULT CALLBACK proc(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
    REAL mx = REAL(short(LOWORD(lp))) / scale, my = REAL(short(HIWORD(lp))) / scale;
    switch (msg) {
        case WM_ERASEBKGND: return 1;
        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC dc = BeginPaint(w, &ps);
            RECT r;
            GetClientRect(w, &r);
            if (r.right > 0 && r.bottom > 0) {
                ui::Canvas c(r.right, r.bottom);
                ui::paint(c, scale, [&](Graphics& g) { draw(g); }, 2);
                BitBlt(dc, 0, 0, c.w, c.h, c.dc, 0, 0, SRCCOPY);
            }
            EndPaint(w, &ps);
            return 0;
        }
        case WM_LBUTTONDOWN: {
            keyboard = false;
            if (editing >= 0) { finishEdit(true); layout(); }                // клик мимо сохраняет имя
            int i = hit(mx, my);
            focus = i;
            if (i >= 0 && list[size_t(i)].type == Slider && list[size_t(i)].enabled) { drag = i; SetCapture(w); dragTo(mx); }
            redraw();
            return 0;
        }
        case WM_LBUTTONUP:
            if (drag >= 0) { drag = -1; ReleaseCapture(); applyNow(); return 0; }
            { int i = hit(mx, my); if (i >= 0 && i == focus) { Control c = list[size_t(i)]; activate(c); } }
            return 0;
        case WM_RBUTTONUP: {
            if (editing >= 0) finishEdit(true);
            layout();
            int i = hit(mx, my);
            if (i >= 0 && list[size_t(i)].type == Mine && !busy()) ownMenu(list[size_t(i)].id);
            else redraw();
            return 0;
        }
        case WM_CHAR:
            if (editing >= 0 && wp >= 32 && wp != 127) {
                if (editFresh) editText.clear();
                editFresh = false;
                if (int(editText.size()) < MAX_NAME && !(editText.empty() && wp == L' ')) editText += wchar_t(wp);
                redraw();
            }
            return 0;
        case WM_CAPTURECHANGED: drag = -1; return 0;
        case WM_LBUTTONDBLCLK: {                        // двойной клик по ползунку возвращает его в ноль
            int i = hit(mx, my);
            if (i >= 0 && list[size_t(i)].type == Slider && list[size_t(i)].id && list[size_t(i)].enabled) setValue(list[size_t(i)], 0);
            else SendMessageW(w, WM_LBUTTONDOWN, wp, lp);
            return 0;
        }
        case WM_MOUSEMOVE: {
            if (drag >= 0) { dragTo(mx); return 0; }
            TRACKMOUSEEVENT t{sizeof t, TME_LEAVE, w, 0};
            TrackMouseEvent(&t);
            int i = hit(mx, my);
            if (i != hot) { hot = i; InvalidateRect(w, nullptr, FALSE); }
            return 0;
        }
        case WM_MOUSELEAVE: hot = -1; InvalidateRect(w, nullptr, FALSE); return 0;
        case WM_KEYDOWN: {
            if (editing >= 0) {
                if (wp == VK_ESCAPE || wp == VK_RETURN || wp == VK_TAB) finishEdit(wp != VK_ESCAPE);
                if (wp == VK_BACK) { if (editFresh) editText.clear(); else if (!editText.empty()) editText.pop_back(); editFresh = false; }
                redraw();
                return 0;
            }
            if (wp == VK_ESCAPE) { SendMessageW(w, WM_CLOSE, 0, 0); return 0; }
            int n = int(list.size());
            if (wp == VK_TAB) {
                int step = GetKeyState(VK_SHIFT) < 0 ? n - 1 : 1;
                for (int k = 0; k < n; k++) { focus = focus < 0 ? (step == 1 ? 0 : n - 1) : (focus + step) % n; if (list[size_t(focus)].enabled) break; }
                keyboard = true;
                redraw();
            } else if (focus >= 0 && focus < n && list[size_t(focus)].enabled) {
                const Control c = list[size_t(focus)];
                if (c.type == Mine && wp == VK_DELETE) { removeOwn(c.id); redraw(); }
                else if (c.type == Mine && wp == VK_F2) { startEdit(c.id, false); redraw(); }
                else if (wp == VK_SPACE || wp == VK_RETURN) activate(c);
                else if (c.type == Slider && (wp == VK_LEFT || wp == VK_DOWN)) setValue(c, *c.value - (c.id == 6 ? 5 : 0.5));
                else if (c.type == Slider && (wp == VK_RIGHT || wp == VK_UP)) setValue(c, *c.value + (c.id == 6 ? 5 : 0.5));
            }
            return 0;
        }
        case WM_TIMER:
            if (wp == 1) applyNow();
            if (wp == 2) { if (!busy()) KillTimer(w, 2); redraw(); }
            return 0;
        case WM_PHASE:
            if (phase == int(Phase::Done)) { before = audio::wav(job.a); after = audio::wav(job.b); }
            redraw();
            return 0;
        case WM_ACTIVATE:
            if (LOWORD(wp) == WA_INACTIVE && editing >= 0) { finishEdit(true); redraw(); }
            if (LOWORD(wp) != WA_INACTIVE && !busy()) { look(); redraw(); }
            return 0;
        case WM_CLOSE:
            finishEdit(true);
                                          // прячем, а не закрываем: программа живёт в трее
            PlaySoundW(nullptr, nullptr, 0);
            ShowWindow(w, SW_HIDE);
            return 0;
    }
    return DefWindowProcW(w, msg, wp, lp);
}

inline bool loaded = false;
inline void loadOnce() {                                // первый вызов читает настройки и, если надо, переносит старые
    if (loaded) return;
    loaded = true;
    bool old = load();
    loadOwn();
    loadRules();
    loadChoice();
    look();
    if (old || audio::previousConfig()) applyNow();
}
inline void mouseChanged() { if (wnd && IsWindowVisible(wnd) && tab == T_MOUSE) redraw(); }

// Меню значка возле часов: те же пресеты в один клик
const UINT MENU_FIRST = 100;                            // номер = 100 + вкладка * 50 + (свой ? 20 : 0) + пресет
inline void addMenus(HMENU menu) {
    loadOnce();
    int keep = tab;
    for (tab = 0; tab < 2; tab++) {
        HMENU sub = CreatePopupMenu();
        bool on = tab ? s.micOn : s.earsOn;
        UINT base = MENU_FIRST + UINT(tab) * 50;
        auto add = [&](UINT id, const wchar_t* name, bool now) { AppendMenuW(sub, now && on ? MF_CHECKED : 0, id, name); };
        for (int i = 0; i < (tab ? 3 : 5); i++) add(base + UINT(i), (tab ? MIC : EARS)[i].name, isPreset(i));
        if (ownCount()) AppendMenuW(sub, MF_SEPARATOR, 0, nullptr);
        for (int i = 0; i < ownCount(); i++) add(base + 20 + UINT(i), own[tab][i].name, isOwn(own[tab][i]));
        AppendMenuW(menu, MF_POPUP | (busy() || editing >= 0 ? MF_GRAYED : 0), reinterpret_cast<UINT_PTR>(sub), tab ? T(L"Микрофон") : T(L"Наушники"));
    }
    tab = keep;
}
inline bool menuCommand(UINT id) {
    if (id < MENU_FIRST || id >= MENU_FIRST + 100 || busy()) return false;
    int keep = tab, i = int(id - MENU_FIRST) % 50;
    tab = int(id - MENU_FIRST) / 50;
    (tab ? s.micOn : s.earsOn) = true;                  // выбрали пресет, значит, обработка нужна
    look();
    if (i >= 20) { if (i - 20 < ownCount()) useOwn(i - 20); } else if (i < (tab ? 3 : 5)) usePreset(i);
    tab = keep;
    redraw();
    return true;
}

inline void open(HINSTANCE inst, float k) {
    loadOnce();
    if (!wnd) {
        scale = k;
        WNDCLASSW wc{};
        wc.style = CS_DBLCLKS;
        wc.lpfnWndProc = proc;
        wc.hInstance = inst;
        wc.lpszClassName = L"GearTraySettings";
        wc.hIcon = LoadIconW(inst, MAKEINTRESOURCEW(1));
        wc.hCursor = LoadCursorW(nullptr, reinterpret_cast<LPCWSTR>(IDC_ARROW));
        RegisterClassW(&wc);
        const DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
        RECT r{0, 0, LONG(W * k), LONG(H * k)}, a;
        AdjustWindowRectEx(&r, style, FALSE, 0);
        SystemParametersInfoW(SPI_GETWORKAREA, 0, &a, 0);
        int w = r.right - r.left, h = r.bottom - r.top;
        wnd = CreateWindowExW(0, L"GearTraySettings", T(L"GearTray: настройки"), style, (a.left + a.right - w) / 2, (a.top + a.bottom - h) / 2, w, h,
                              nullptr, nullptr, inst, nullptr);
        if (!wnd) return;
        auto icon = [&](int m) { return reinterpret_cast<LPARAM>(LoadImageW(inst, MAKEINTRESOURCEW(1), IMAGE_ICON, GetSystemMetrics(m), GetSystemMetrics(m), LR_SHARED)); };
        SendMessageW(wnd, WM_SETICON, ICON_BIG, icon(SM_CXICON));
        SendMessageW(wnd, WM_SETICON, ICON_SMALL, icon(SM_CXSMICON));
        BOOL dark = TRUE;
        DwmSetWindowAttribute(wnd, 20, &dark, sizeof dark);                 // тёмный заголовок
    }
    look();
    layout();
    ShowWindow(wnd, IsIconic(wnd) ? SW_RESTORE : SW_SHOW);
    SetForegroundWindow(wnd);
    if (tab == T_MOUSE) askMouse();
}
inline void finish() {
    if (loaded) switchTo(-1);                           // выходим во время игры: возвращаем обычный звук
    if (worker) { WaitForSingleObject(worker, 3000); CloseHandle(worker); worker = nullptr; }
    PlaySoundW(nullptr, nullptr, 0);
}
}  // namespace settings
