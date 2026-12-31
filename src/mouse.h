// Настройки мышки: разбор ответа донгла. Только чтение, ни одной команды записи тут нет.
// Расположение данных описано в проектах OpenMouse, perihub и VermilParsifal/my-devices.
#pragma once
#include <cstring>
#include <mutex>

namespace mouse {
struct Info {
    enum { None, Ok, Unknown } state = None;            // Unknown = ответила, но расположение данных другое
    char id[5] = "";                                    // код модели, у Pulsar бывает 2610
    int pressed = -1;                                   // ступень, выбранная кнопкой: она точнее копии в донгле
    int count = 0, active = 0, rate = 0;                // ступеней DPI, текущая, частота опроса
    int dpi[7] = {};
    unsigned char color[7][3] = {};
    bool steady = false;                                // корпус светится одним цветом
    int effect = 0, brightness = 0;                     // brightness: 0..100, 0 = неизвестна
    unsigned char body[3] = {};
    unsigned char raw[154] = {};                        // весь ответ, для отчёта
    int rawSize = 0;
};
inline std::mutex lock;
inline Info info;

inline bool parseId(const unsigned char* r, size_t n, char (&id)[5]) {  // 05 01 и четыре символа
    if (n < 6 || r[0] != 5 || r[1] != 1) return false;
    for (int i = 0; i < 4; i++) if (r[2 + i] < '0' || r[2 + i] > 'z') return false;
    memcpy(id, r + 2, 4);
    id[4] = 0;
    return true;
}
// 08 21 ... 154 байта. Проверяем каждое поле: лучше ничего не показать, чем показать чушь
inline bool parseSettings(const unsigned char* b, size_t n, Info& o) {
    static const int rates[] = {125, 250, 500, 1000};
    if (n < 154 || b[0] != 8 || b[1] != 0x21) return false;
    memcpy(o.raw, b, 154);
    o.rawSize = 154;
    // Метка A5 00 в конце есть, только если настройки хоть раз записывали родной программой, иначе там нули
    bool tail = (b[152] == 0xA5 || !b[152]) && !b[153];
    int count = b[11] & 15, active = b[11] >> 4, rate = b[10] & 15;
    if (b[9] != 0x11 || !tail || count < 1 || count > 7 || active < 1 || active > count || rate < 1 || rate > 4) return false;
    for (int i = 0; i < count; i++) {
        int code = b[13 + 2 * i] | b[14 + 2 * i] << 8;
        if (code > 159) return false;
        o.dpi[i] = (code + 1) * 100;
        memcpy(o.color[i], b + 45 + 3 * i, 3);
    }
    o.count = count;
    o.active = active - 1;
    o.rate = rates[rate - 1];
    o.effect = b[69];
    o.steady = b[69] == 2;
    int level = b[72] >> 4;
    o.brightness = level >= 1 && level <= 4 ? level * 25 : 0;
    memcpy(o.body, b + 73, 3);
    return true;
}
// Нажали кнопку DPI: донгл сам присылает 07 11 .. ступень, код DPI
inline bool parseStage(const unsigned char* r, size_t n, Info& o) {
    if (n < 6 || r[0] != 7 || r[1] != 0x11 || r[3] < 1 || r[3] > o.count) return false;
    int i = r[3] - 1, code = r[4] | r[5] << 8;
    if ((code + 1) * 100 != o.dpi[i]) return false;
    o.active = o.pressed = i;
    return true;
}
inline void update(const Info& n) {                     // пришёл новый ответ донгла
    std::lock_guard<std::mutex> l(lock);
    if (n.state != Info::Ok && info.state == Info::Ok) return;          // удачный ответ неудачным не затираем
    int p = info.pressed;
    info = n;
    if (p >= 0 && p < n.count) info.active = info.pressed = p;
}
}  // namespace mouse
