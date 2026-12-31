// geartray-level: подтягивает тихую речь и не даёт пикам хрипеть. Плагин VST2 для Equalizer APO, моно.
// Порядок: усиление -> компрессор (громкое тише) -> лимитер (потолок -1.5 дБ).
#include <windows.h>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <new>
#include "vst2.h"

struct Level {
    vst_effect_t fx{};
    float boost = 0;                                    // 0..1 = 0..40 дБ
    double rate = 48000;
    double env = 0, gr = 0;                             // уровень голоса и текущее приглушение, дБ
    static const int MAXD = 1024;
    double line[MAXD]{};                                // задержка 2 мс: лимитер видит пик заранее
    int pos = 0, look = 96, hold = 0;
    double lim = 1;

    void reset() {
        look = int(rate * 0.002);
        look = look < 1 ? 1 : look >= MAXD ? MAXD - 1 : look;
        memset(line, 0, sizeof line);
        env = gr = 0; lim = 1; hold = 0; pos = 0;
    }
    template <class T> void run(const T* in, T* out, int n) {
        const double k = std::pow(10.0, boost * 40 / 20), top = 0.841;
        const double rmsA = 1 - std::exp(-1 / (0.010 * rate)), at = 1 - std::exp(-1 / (0.005 * rate)), rel = 1 - std::exp(-1 / (0.150 * rate));
        const double limAt = 1 - std::exp(-5.0 / look), limRel = 1 - std::exp(-1 / (0.080 * rate));
        for (int i = 0; i < n; i++) {
            double x = double(in[i]) * k;
            if (!(x > -1e6 && x < 1e6)) x = 0;          // защита от мусора на входе
            env += rmsA * (x * x - env);
            double db = 10 * std::log10(env + 1e-12), over = db + 22, want = 0;     // порог -22 дБ, 3:1, мягкий перегиб
            if (over > 4) want = over * (1 - 1 / 3.0);
            else if (over > -4) want = (over + 4) * (over + 4) / 16 * (1 - 1 / 3.0);
            gr += (want > gr ? at : rel) * (want - gr);
            x *= std::pow(10.0, -gr / 20);
            line[pos] = x;
            double a = std::fabs(x), need = a > top ? top / a : 1;
            if (need < target) { target = need; hold = look; }
            else if (hold > 0) hold--;
            else target += limRel * (1 - target);
            lim += (target < lim ? limAt : 1.0) * (target - lim);
            pos = (pos + 1) % (look + 1);
            double y = line[pos] * lim;
            out[i] = T(y > top ? top : y < -top ? -top : y);
        }
    }
    double target = 1;
};
static Level* self(vst_effect_t* e) { return static_cast<Level*>(e->effect_internal); }

static intptr_t VST_FUNCTION_INTERFACE control(vst_effect_t* e, int32_t op, int32_t, intptr_t, void* p, float v) {
    Level* l = self(e);
    switch (op) {
        case VST_EFFECT_OPCODE_DESTROY: delete l; return 1;
        case VST_EFFECT_OPCODE_SET_SAMPLE_RATE: if (v >= 8000 && v <= 384000) l->rate = v; l->reset(); return 0;
        case VST_EFFECT_OPCODE_SUSPEND: l->reset(); return 0;
        case VST_EFFECT_OPCODE_PARAM_GET_NAME: if (p) lstrcpyA(static_cast<char*>(p), "Boost"); return 0;
        case VST_EFFECT_OPCODE_EFFECT_NAME: if (p) lstrcpyA(static_cast<char*>(p), "GearTray Level"); return 1;
        case VST_EFFECT_OPCODE_VST_VERSION: return 2400;
    }
    return 0;
}
static void VST_FUNCTION_INTERFACE runFloat(vst_effect_t* e, const float* const* in, float** out, int32_t n) { self(e)->run(in[0], out[0], n); }
static void VST_FUNCTION_INTERFACE runDouble(vst_effect_t* e, const double* const* in, double** out, int32_t n) { self(e)->run(in[0], out[0], n); }
static void VST_FUNCTION_INTERFACE setParam(vst_effect_t* e, uint32_t, float v) { self(e)->boost = v < 0 ? 0 : v > 1 ? 1 : v; }
static float VST_FUNCTION_INTERFACE getParam(vst_effect_t* e, uint32_t) { return self(e)->boost; }

extern "C" __declspec(dllexport) vst_effect_t* VSTPluginMain(vst_host_callback_t) {
    Level* l = new (std::nothrow) Level;
    if (!l) return nullptr;
    vst_effect_t& f = l->fx;
    f.magic_number = VST_MAGICNUMBER;
    f.control = reinterpret_cast<decltype(f.control)>(control);
    f.process = reinterpret_cast<decltype(f.process)>(runFloat);
    f.process_float = reinterpret_cast<decltype(f.process_float)>(runFloat);
    f.process_double = reinterpret_cast<decltype(f.process_double)>(runDouble);
    f.set_parameter = reinterpret_cast<decltype(f.set_parameter)>(setParam);
    f.get_parameter = reinterpret_cast<decltype(f.get_parameter)>(getParam);
    f.num_params = 1;
    f.num_inputs = f.num_outputs = 1;
    f.flags = VST_EFFECT_FLAG_SUPPORTS_FLOAT;
    f.effect_internal = l;
    f.unique_id = VST_FOURCC('H', 't', 'L', 'v');
    f.version = 100;
    l->reset();
    return &f;
}
