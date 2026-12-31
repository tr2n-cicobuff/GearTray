// Разбор ответов мышки. Тут нет Windows, поэтому это легко проверить тестами.
// Протокол донгла SinoWealth 258A:002F описан в открытых проектах OpenMouse, BatteryTray, BatteryHub.
#pragma once
#include <cstddef>

enum class Reply { Bad, Ok, Asleep, Charging };

// Ответ на "ты на связи?": 05 80 01 = да, 05 80 00 = спит или выключена
inline Reply parseLink(const unsigned char* r, size_t n) {
    if (n < 3 || r[0] != 0x05 || r[1] != 0x80) return Reply::Bad;
    return r[2] == 1 ? Reply::Ok : Reply::Asleep;
}

// Ответ на "сколько заряда?": 05 90 11 LL, где LL = проценты. 05 90 10 = подключён кабель
inline Reply parseBattery(const unsigned char* r, size_t n, int& percent) {
    if (n < 4 || r[0] != 0x05 || r[1] != 0x90) return Reply::Bad;
    if (r[2] == 0x10) return Reply::Charging;
    if (r[2] != 0x11 || r[3] > 100) return Reply::Bad;
    if (r[3] == 0) return Reply::Asleep;   // 0 означает "спит", а не 0%
    percent = r[3];
    return Reply::Ok;
}

// Предупреждаем один раз, пока мышку не зарядят выше 30%
struct LowAlert {
    bool shown = false;
    bool check(int percent) {
        if (percent > 30) shown = false;
        if (percent > 20 || shown) return false;
        shown = true;
        return true;
    }
};

// Наушники Hyperpunk 3 Wireless рассылают по Bluetooth 27 байт: 00 01 00 0C ... и байт 12 = заряд.
// Старший бит байта 12 = заряжаются, остальные 7 бит = проценты.
// Формат описан в открытом проекте VermilParsifal/my-devices.
inline bool parseHeadset(const unsigned char* d, size_t n, int& percent, bool& charging) {
    if (n != 27 || d[0] != 0 || d[1] != 1 || d[2] != 0 || d[3] != 12) return false;
    int p = d[12] & 0x7F;
    if (p > 100) return false;
    percent = p;
    charging = (d[12] & 0x80) != 0;
    return true;
}

// Мышка оценивает заряд по напряжению, и число плавает на несколько процентов.
// Берём середину из 5 последних ответов. Вверх идём, только если рост 5% и больше: значит, заряжали.
struct Smooth {
    int last[5] = {}, count = 0, shown = -1;
    void reset() { count = 0; shown = -1; }
    int add(int p) {
        if (count == 5) for (int i = 0; i < 4; i++) last[i] = last[i + 1];
        else count++;
        last[count - 1] = p;
        int s[5];
        for (int i = 0; i < count; i++) {               // сортируем копию вставками
            int j = i;
            for (; j > 0 && s[j - 1] > last[i]; j--) s[j] = s[j - 1];
            s[j] = last[i];
        }
        int mid = s[(count - 1) / 2];
        if (shown < 0 || mid < shown || mid >= shown + 5) shown = mid;
        return shown;
    }
};
