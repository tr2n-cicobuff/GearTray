// Внешний вид: полоска при наведении и окошко по клику. Рисуем через GDI+, он встроен в Windows.
#pragma once
#include <windows.h>
#include <objidl.h>
#include <gdiplus.h>
#include <string>

namespace ui {
using namespace Gdiplus;

enum class Kind { Mouse, Ears };
struct Device {                                         // всё, что нужно знать для рисования
    Kind kind;
    const wchar_t* name;
    int percent = -1;                                   // -1 = ещё неизвестно
    bool live = false, charging = false;                // live = данные свежие
    std::wstring note;                                  // "спит", "не вижу сигнал"...
};

inline Color white(255, 255, 255, 255), soft(255, 170, 167, 173), red(255, 255, 143, 122), blue(255, 140, 200, 255);

inline Color level(const Device& d) {                   // цвет полосы заряда
    if (d.charging) return blue;
    if (!d.live || d.percent < 0) return Color(255, 125, 122, 130);
    if (d.percent <= 20) return red;
    if (d.percent <= 40) return Color(255, 245, 184, 95);
    return Color(255, 111, 211, 155);
}
inline Color pillColor(const Device& d) {               // в полоске цветом выделяем только важное
    if (d.charging) return blue;
    if (!d.live || d.percent < 0) return Color(255, 150, 146, 156);
    return d.percent <= 20 ? red : white;
}

inline void roundPath(GraphicsPath& p, REAL x, REAL y, REAL w, REAL h, REAL r) {
    REAL d = r * 2;
    p.AddArc(x, y, d, d, 180, 90);
    p.AddArc(x + w - d, y, d, d, 270, 90);
    p.AddArc(x + w - d, y + h - d, d, d, 0, 90);
    p.AddArc(x, y + h - d, d, d, 90, 90);
    p.CloseFigure();
}
inline void fillRound(Graphics& g, Color c, REAL x, REAL y, REAL w, REAL h, REAL r) {
    GraphicsPath p;
    roundPath(p, x, y, w, h, r);
    SolidBrush b(c);
    g.FillPath(&b, &p);
}

// Картинка устройства в квадрате size на size
inline void picture(Graphics& g, Kind k, REAL x, REAL y, REAL size, Color c, REAL stroke) {
    GraphicsState st = g.Save();
    g.TranslateTransform(x, y);
    g.ScaleTransform(size / 28, size / 28);
    Pen pen(c, stroke);
    pen.SetLineCap(LineCapRound, LineCapRound, DashCapRound);
    pen.SetLineJoin(LineJoinRound);
    if (k == Kind::Mouse) {
        GraphicsPath p;
        roundPath(p, 7, 3, 14, 22, 6.9f);
        g.DrawPath(&pen, &p);
        g.DrawLine(&pen, 14.f, 8.f, 14.f, 12.f);
    } else {
        GraphicsPath p, l, r;
        p.AddLine(4.f, 18.f, 4.f, 15.f);
        p.AddArc(4.f, 5.f, 20.f, 20.f, 180.f, 180.f);
        p.AddLine(24.f, 15.f, 24.f, 18.f);
        g.DrawPath(&pen, &p);
        roundPath(l, 4, 16, 5, 8, 2);
        roundPath(r, 19, 16, 5, 8, 2);
        g.DrawPath(&pen, &l);
        g.DrawPath(&pen, &r);
    }
    g.Restore(st);
}

inline const FontFamily* family() {
    static FontFamily segoe(L"Segoe UI");
    return segoe.IsAvailable() ? &segoe : FontFamily::GenericSansSerif();
}
// align: 0 = слева от x, 2 = справа до x. Возвращает ширину текста
inline REAL text(Graphics& g, const std::wstring& t, REAL x, REAL midY, REAL px, bool bold, Color c, int align = 0, bool draw = true) {
    Font f(family(), px, bold ? FontStyleBold : FontStyleRegular, UnitPixel);
    StringFormat sf(StringFormat::GenericTypographic());
    sf.SetFormatFlags(sf.GetFormatFlags() | StringFormatFlagsMeasureTrailingSpaces | StringFormatFlagsNoWrap);
    RectF box;
    g.MeasureString(t.c_str(), -1, &f, PointF(0, 0), &sf, &box);
    if (draw) {
        SolidBrush b(c);
        g.DrawString(t.c_str(), -1, &f, PointF(align == 2 ? x - box.Width : x, midY - box.Height / 2), &sf, &b);
    }
    return box.Width;
}
inline void prepare(Graphics& g, REAL scale) {
    g.SetSmoothingMode(SmoothingModeAntiAlias);
    g.SetTextRenderingHint(TextRenderingHintAntiAlias);
    g.SetPixelOffsetMode(PixelOffsetModeHalf);
    g.ScaleTransform(scale, scale);
}

// ---------- Полоска при наведении ----------
const int PILL_H = 30;
inline std::wstring number(const Device& d) { return d.percent < 0 ? L"?" : std::to_wstring(d.percent); }

inline REAL drawPill(Graphics& g, const Device* d, REAL width, bool draw) {   // возвращает нужную ширину
    const REAL mid = PILL_H / 2.f;
    if (draw) {
        fillRound(g, Color(255, 74, 67, 78), 0, 0, width, PILL_H, mid - .01f);
        fillRound(g, Color(255, 32, 28, 31), 1, 1, width - 2, PILL_H - 2, mid - 1.01f);
    }
    REAL x = 12;
    for (int i = 0; i < 2; i++) {
        Color c = pillColor(d[i]);
        if (draw) picture(g, d[i].kind, x, mid - 7, 14, c, 2.3f);
        x += 19;
        x += text(g, number(d[i]), x, mid, 12, false, c, 0, draw);
        if (d[i].charging) {
            if (draw) {
                PointF z[] = {{x + 8, mid - 6}, {x + 3, mid + 1}, {x + 6.5f, mid + 1}, {x + 6, mid + 6}, {x + 11, mid - 1.5f}, {x + 8, mid - 1.5f}};
                SolidBrush b(c);
                g.FillPolygon(&b, z, 6);
            }
            x += 11;
        }
        if (i == 0) {
            x += 9;
            if (draw) { SolidBrush b(Color(255, 74, 67, 78)); g.FillRectangle(&b, x, mid - 6, 1.f, 12.f); }
            x += 10;
        }
    }
    return x + 12;
}

// ---------- Окошко по клику ----------
// Размеры сняты с панели быстрых настроек Windows 11: ширина 360, низ 48, скругление 8
const int PANEL_W = 360, PANEL_H = 148, FOOT = 100;
enum Hit { None, Refresh, More };
inline RectF button(Hit h) { return RectF(h == Refresh ? 272.f : 312.f, FOOT + 4.f, 40, 40); }
inline Hit hitTest(REAL x, REAL y) {
    if (button(Refresh).Contains(x, y)) return Refresh;
    if (button(More).Contains(x, y)) return More;
    return None;
}

inline void drawPanel(Graphics& g, const Device* d, const std::wstring& footer, Hit hot) {
    fillRound(g, Color(255, 66, 61, 65), 0, 0, PANEL_W, PANEL_H, 8);
    fillRound(g, Color(255, 34, 30, 33), 1, 1, PANEL_W - 2, PANEL_H - 2, 7);
    {   // верхняя часть светлее нижней
        GraphicsState st = g.Save();
        g.SetClip(RectF(0, 0, PANEL_W, FOOT));
        fillRound(g, Color(255, 43, 39, 42), 1, 1, PANEL_W - 2, PANEL_H - 2, 7);
        g.Restore(st);
        SolidBrush line(Color(255, 28, 25, 27));
        g.FillRectangle(&line, 1.f, REAL(FOOT), REAL(PANEL_W - 2), 1.f);
    }
    const REAL left = 60, right = PANEL_W - 24;
    for (int i = 0; i < 2; i++) {
        REAL y = 14.f + i * 40;
        picture(g, d[i].kind, 24, y + 6, 20, white, 1.6f);
        REAL w = text(g, d[i].name, left, y + 8, 12, false, white);
        if (!d[i].note.empty()) text(g, d[i].note, left + w + 7, y + 8, 12, false, soft);
        text(g, d[i].percent < 0 ? L"?" : std::to_wstring(d[i].percent) + L"%", right, y + 8, 12, false, white, 2);
        fillRound(g, Color(255, 84, 79, 83), left, y + 22, right - left, 4, 2);
        if (d[i].percent > 0) {
            REAL len = (right - left) * d[i].percent / 100;
            fillRound(g, level(d[i]), left, y + 22, len < 4 ? 4 : len, 4, 2);
        }
    }
    text(g, footer, 24, FOOT + 24, 12, false, Color(255, 190, 185, 189));
    if (hot != None) { RectF r = button(hot); fillRound(g, Color(255, 56, 51, 55), r.X + 2, r.Y + 2, 36, 36, 4); }
    Pen pen(white, 1.2f);
    pen.SetLineCap(LineCapRound, LineCapRound, DashCapRound);
    pen.SetLineJoin(LineJoinRound);
    RectF r = button(Refresh);
    REAL cx = r.X + 20, cy = r.Y + 20;
    g.DrawArc(&pen, cx - 5.5f, cy - 5.5f, 11.f, 11.f, 0, 312);
    PointF tip[] = {{cx + 5.5f, cy - 6.3f}, {cx + 5.5f, cy - 2.8f}, {cx + 2, cy - 2.8f}};
    g.DrawLines(&pen, tip, 3);
    r = button(More);
    SolidBrush b(white);
    for (int i = -1; i <= 1; i++) g.FillEllipse(&b, r.X + 20 + i * 5 - 1.2f, r.Y + 18.8f, 2.4f, 2.4f);
}

// ---------- Значок возле часов ----------
// Тонкая батарейка на сетке 16x16, как соседние значки Windows. light = светлая панель задач
inline void drawTray(Graphics& g, const Device& d, bool light) {
    bool known = d.percent >= 0, faded = !known || (!d.live && !d.charging);
    BYTE v = light ? 25 : 255;
    Color line(faded ? 140 : 255, v, v, v), fill = line;
    if (!faded && !d.charging && d.percent <= 20) fill = light ? Color(255, 196, 43, 28) : Color(255, 255, 110, 95);
    Pen pen(line, 1);
    GraphicsPath body;
    roundPath(body, 0.5f, 3.5f, 13, 9, 2);
    g.DrawPath(&pen, &body);
    fillRound(g, line, 14, 6, 1.5f, 4, 0.7f);
    if (d.charging) {                                   // молния вместо полосы
        PointF z[] = {{7.9f, 4.4f}, {4.2f, 8.5f}, {6.7f, 8.5f}, {6.1f, 11.6f}, {9.8f, 7.5f}, {7.3f, 7.5f}};
        SolidBrush b(line);
        g.FillPolygon(&b, z, 6);
    } else if (known) {
        REAL w = 10.f * d.percent / 100;
        fillRound(g, fill, 2, 5, w < 1.5f ? 1.5f : w, 6, 0.7f);
    }
}

// ---------- Показ окна с гладкими краями ----------
struct Canvas {                                         // картинка в памяти с прозрачностью
    int w, h;
    DWORD* px = nullptr;
    HDC dc;
    HBITMAP bmp;
    HGDIOBJ old;
    Canvas(int w_, int h_) : w(w_), h(h_) {
        BITMAPINFO bi{};
        bi.bmiHeader = {sizeof(BITMAPINFOHEADER), w, -h, 1, 32, BI_RGB};
        dc = CreateCompatibleDC(nullptr);
        bmp = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, reinterpret_cast<void**>(&px), nullptr, 0);
        old = SelectObject(dc, bmp);
    }
    ~Canvas() { SelectObject(dc, old); DeleteObject(bmp); DeleteDC(dc); }
    Canvas(const Canvas&) = delete;
    void show(HWND wnd, int x, int y) {
        POINT pos{x, y}, zero{0, 0};
        SIZE size{w, h};
        BLENDFUNCTION f{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
        UpdateLayeredWindow(wnd, nullptr, &pos, &size, dc, &zero, 0, &f, ULW_ALPHA);
    }
};
// Рисуем в 4 раза крупнее и усредняем каждые 16 точек в одну: края получаются гладкими
template <class F> void paint(Canvas& c, REAL scale, F draw, const int N = 4) {
    Canvas big(c.w * N, c.h * N);
    {
        Bitmap b(big.w, big.h, big.w * 4, PixelFormat32bppPARGB, reinterpret_cast<BYTE*>(big.px));
        Graphics g(&b);
        prepare(g, scale * N);
        draw(g);
        g.Flush(FlushIntentionSync);
    }
    for (int y = 0; y < c.h; y++)
        for (int x = 0; x < c.w; x++) {
            unsigned sum[4] = {};
            for (int j = 0; j < N; j++)
                for (int i = 0; i < N; i++) {
                    DWORD p = big.px[(y * N + j) * big.w + x * N + i];
                    for (int k = 0; k < 4; k++) sum[k] += (p >> (k * 8)) & 255;
                }
            DWORD out = 0;
            for (int k = 0; k < 4; k++) out |= DWORD((sum[k] + N * N / 2) / (N * N)) << (k * 8);
            c.px[y * c.w + x] = out;
        }
}
}  // namespace ui
