#include "gtrfx.h"

#include <math.h>
#include <stdatomic.h>
#include <stdint.h>
#include <sys/stat.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cab_irs.h"
#include "params.h"
#include "userdir.h"

#define PI_F 3.14159265358979f

/* ------------------------------------------------------------------ */
/* Biquads (RBJ, forma transposta direta II)                           */
/* ------------------------------------------------------------------ */
enum { BQ_LP, BQ_HP, BQ_PEAK, BQ_LOWSHELF, BQ_HIGHSHELF };

/* muda só os coeficientes: o estado continua (sem estalo ao girar um botão) */
static void bq_set(Biquad *f, int type, float fc, float q, float db, float sr)
{
    if (fc > 0.45f * sr) fc = 0.45f * sr;
    float w = 2.0f * PI_F * fc / sr, c = cosf(w), s = sinf(w), alpha = s / (2.0f * q);
    float A = powf(10.0f, db / 40.0f), sa = 2.0f * sqrtf(A) * alpha;
    float b0, b1, b2, a0, a1, a2;
    switch (type) {
    case BQ_LP: b0 = (1 - c) / 2; b1 = 1 - c; b2 = (1 - c) / 2; a0 = 1 + alpha; a1 = -2 * c; a2 = 1 - alpha; break;
    case BQ_HP: b0 = (1 + c) / 2; b1 = -(1 + c); b2 = (1 + c) / 2; a0 = 1 + alpha; a1 = -2 * c; a2 = 1 - alpha; break;
    case BQ_PEAK: b0 = 1 + alpha * A; b1 = -2 * c; b2 = 1 - alpha * A; a0 = 1 + alpha / A; a1 = -2 * c; a2 = 1 - alpha / A; break;
    case BQ_LOWSHELF:
        b0 = A * ((A + 1) - (A - 1) * c + sa); b1 = 2 * A * ((A - 1) - (A + 1) * c); b2 = A * ((A + 1) - (A - 1) * c - sa);
        a0 = (A + 1) + (A - 1) * c + sa; a1 = -2 * ((A - 1) + (A + 1) * c); a2 = (A + 1) + (A - 1) * c - sa;
        break;
    default: /* BQ_HIGHSHELF */
        b0 = A * ((A + 1) + (A - 1) * c + sa); b1 = -2 * A * ((A - 1) + (A + 1) * c); b2 = A * ((A + 1) + (A - 1) * c - sa);
        a0 = (A + 1) - (A - 1) * c + sa; a1 = 2 * ((A - 1) - (A + 1) * c); a2 = (A + 1) - (A - 1) * c - sa;
        break;
    }
    f->b0 = b0 / a0; f->b1 = b1 / a0; f->b2 = b2 / a0; f->a1 = a1 / a0; f->a2 = a2 / a0;
}

static inline float bq(Biquad *f, float x)
{
    float y = f->b0 * x + f->z1;
    f->z1 = f->b1 * x - f->a1 * y + f->z2;
    f->z2 = f->b2 * x - f->a2 * y;
    return y;
}

static void bq_clear(Biquad *f) { f->z1 = f->z2 = 0; }

/* ------------------------------------------------------------------ */
/* Tipos de amp                                                        */
/* ------------------------------------------------------------------ */
enum { AMP_CLEAN, AMP_CRUNCH, AMP_LEAD, AMP_FUZZ };

typedef struct {
    float hp;               /* corte de graves antes da distorção (Hz) */
    float peak_hz, peak_db; /* realce de médios antes da distorção */
    float drive_min, drive_max; /* dB, ganho 0..100% */
    float trim;             /* acerto fino do volume (medido com guitarra) */
} AmpVoice;

static const AmpVoice VOICE[4] = {
    [AMP_CLEAN]  = {60.0f, 800.0f, 0.0f, 0.0f, 18.0f, 1.0f},
    [AMP_CRUNCH] = {90.0f, 800.0f, 4.0f, 12.0f, 40.0f, 0.71f},
    [AMP_LEAD]   = {110.0f, 900.0f, 6.0f, 18.0f, 46.0f, 0.6f},
    [AMP_FUZZ]   = {70.0f, 1000.0f, 0.0f, 24.0f, 52.0f, 0.6f},
};

/* nível típico de uma nota de guitarra (pico): a saída do amp é ajustada
   para essa nota sair com volume parecido com o da guitarra limpa */
#define REF_IN 0.25f

static inline float shape(int type, float x)
{
    switch (type) {
    case AMP_CLEAN:  return tanhf(x);
    case AMP_CRUNCH: return tanhf(x + 0.25f) - 0.244918662f;      /* assimétrica: harmônicos pares */
    case AMP_LEAD:   return tanhf(x + 0.1f) - 0.0996679946f;
    default:         return x / (1.0f + fabsf(x)) + 0.12f * fabsf(x) / (1.0f + fabsf(x)); /* fuzz: dura, retifica um pouco */
    }
}

/* ------------------------------------------------------------------ */

int gtrfx_init(GtrFx *g, float sr)
{
    memset(g, 0, sizeof *g);
    g->sr = sr;
    g->amp_type = -1;
    if (fx_init(&g->fx, sr) < 0) return -1;
    /* sobreamostragem 2x: passa-baixas de 4ª ordem (Butterworth) em
       0,45 da taxa original, antes e depois da distorção */
    for (int i = 0; i < 2; i++) {
        bq_set(&g->up[i], BQ_LP, 0.45f * sr, i ? 1.3066f : 0.5412f, 0, 2.0f * sr);
        bq_set(&g->down[i], BQ_LP, 0.45f * sr, i ? 1.3066f : 0.5412f, 0, 2.0f * sr);
    }
    for (int i = 0; i < 2; i++) {
        bq_set(&g->od_up[i], BQ_LP, 0.45f * sr, i ? 1.3066f : 0.5412f, 0, 2.0f * sr);
        bq_set(&g->od_down[i], BQ_LP, 0.45f * sr, i ? 1.3066f : 0.5412f, 0, 2.0f * sr);
    }
    g->od_tone_set = g->od_type_set = g->od_drive_set = -1;
    bq_set(&g->inter_hp, BQ_HP, 140.0f, 0.7f, 0, 2.0f * sr);
    bq_set(&g->inter_lp, BQ_LP, 6500.0f, 0.7f, 0, 2.0f * sr);
    g->ir = calloc(GTRFX_IR_MAX, sizeof(float));
    g->ir_hist = calloc(2 * GTRFX_IR_MAX, sizeof(float));
    g->user_ir = calloc(GTRFX_IR_MAX, sizeof(float));
    if (!g->ir || !g->ir_hist || !g->user_ir) return -1;
    g->ir_loaded = -1;
    /* a IR do usuário fica numa pasta só, compartilhada pelo app e plugins */
    gtrfx_user_ir_check(g);
    return 0;
}

void gtrfx_free(GtrFx *g)
{
    fx_free(&g->fx);
    free(g->ir); free(g->ir_hist); free(g->user_ir);
    g->ir = g->ir_hist = g->user_ir = NULL;
}

void gtrfx_reset(GtrFx *g)
{
    fx_reset(&g->fx);
    g->gate_env = g->gate_gain = g->gate_hold = 0;
    g->comp_env = 0;
    bq_clear(&g->pre_hp); bq_clear(&g->pre_peak); bq_clear(&g->inter_hp); bq_clear(&g->inter_lp);
    for (int i = 0; i < 2; i++) { bq_clear(&g->up[i]); bq_clear(&g->down[i]); }
    for (int i = 0; i < 3; i++) bq_clear(&g->tone[i]);
    for (int i = 0; i < 6; i++) bq_clear(&g->cab[i]);
    bq_clear(&g->od_hp); bq_clear(&g->od_tone);
    for (int i = 0; i < 2; i++) { bq_clear(&g->od_up[i]); bq_clear(&g->od_down[i]); }
    g->dc_x = g->dc_y = 0;
    g->trem_phase = 0;
    if (g->ir_hist) memset(g->ir_hist, 0, 2 * GTRFX_IR_MAX * sizeof(float));
}

/* refaz os filtros do amp quando o tipo, o equalizador ou a caixa mudam */
static void amp_filters(GtrFx *g, int type, float bass, float mid, float treble, int cab)
{
    if (type != g->amp_type) {
        const AmpVoice *v = &VOICE[type];
        bq_set(&g->pre_hp, BQ_HP, v->hp, 0.7f, 0, g->sr);
        bq_set(&g->pre_peak, BQ_PEAK, v->peak_hz, 0.8f, v->peak_db, g->sr);
    }
    if (type != g->amp_type || fabsf(bass - g->bass) > 0.01f || fabsf(mid - g->mid) > 0.01f || fabsf(treble - g->treble) > 0.01f) {
        bq_set(&g->tone[0], BQ_LOWSHELF, 120.0f, 0.7f, bass, g->sr);
        bq_set(&g->tone[1], BQ_PEAK, 750.0f, 0.8f, mid, g->sr);
        bq_set(&g->tone[2], BQ_HIGHSHELF, 3000.0f, 0.7f, treble, g->sr);
        g->bass = bass; g->mid = mid; g->treble = treble;
    }
    if (cab && !g->cab_on) {
        /* caixa 4x12: graves apertados com um leve corpo em 110 Hz, vale em
           500 Hz, presença em 2,3 kHz e quase nada acima de 5 kHz */
        bq_set(&g->cab[0], BQ_HP, 75.0f, 0.7f, 0, g->sr);
        bq_set(&g->cab[1], BQ_PEAK, 110.0f, 1.2f, 2.5f, g->sr);
        bq_set(&g->cab[2], BQ_PEAK, 500.0f, 1.0f, -3.5f, g->sr);
        bq_set(&g->cab[3], BQ_PEAK, 2300.0f, 1.5f, 3.0f, g->sr);
        bq_set(&g->cab[4], BQ_LP, 5200.0f, 0.6f, 0, g->sr);
        bq_set(&g->cab[5], BQ_LP, 6000.0f, 0.9f, 0, g->sr);
        for (int i = 0; i < 6; i++) bq_clear(&g->cab[i]);
    }
    g->cab_on = cab;
    g->amp_type = type;
}

/* gate de ruído (fecha devagar, abre na hora) e compressor */
static void dynamics(GtrFx *g, float *x, int n)
{
    const float sr = g->sr;
    const float gate_db = param_s(P_GFX_GATE), gate_on = gate_db > param_def(P_GFX_GATE)->min + 0.5f;
    const float thr_open = powf(10.0f, gate_db / 20.0f), thr_close = thr_open * 0.5f; /* 6 dB de histerese */
    const float env_rel = expf(-1.0f / (0.030f * sr)), g_att = 1.0f - expf(-1.0f / (0.0005f * sr)),
                g_rel = 1.0f - expf(-1.0f / (0.060f * sr));
    const float sus = param_s(P_GFX_COMP);
    const float T = -12.0f - 30.0f * sus, R = 2.0f + 8.0f * sus; /* limiar (dB) e razão */
    const float makeup = -T * (1.0f - 1.0f / R) * (0.17f + 0.43f * sus); /* ~ mesmo volume, nota mais longa */
    const float c_att = 1.0f - expf(-1.0f / (0.003f * sr)), c_rel = 1.0f - expf(-1.0f / (0.150f * sr));
    for (int i = 0; i < n; i++) {
        float v = x[i], a = fabsf(v);
        if (gate_on) {
            g->gate_env = a > g->gate_env ? a : g->gate_env * env_rel;
            if (g->gate_env > thr_open) g->gate_hold = 0.04f * sr;          /* aberto (e segura 40 ms) */
            else if (g->gate_env < thr_close && g->gate_hold > 0) g->gate_hold -= 1;
            float target = (g->gate_env > thr_close || g->gate_hold > 0) ? 1.0f : 0.0f;
            g->gate_gain += (target - g->gate_gain) * (target > g->gate_gain ? g_att : g_rel);
            v *= g->gate_gain;
        }
        /* compressor: nível em dB, joelho macio de 6 dB */
        float e2 = v * v;
        g->comp_env += (e2 - g->comp_env) * (e2 > g->comp_env ? c_att : c_rel);
        float lev = 10.0f * log10f(g->comp_env + 1e-12f), over = lev - T, gr;
        if (over <= -3.0f) gr = 0.0f;
        else if (over < 3.0f) gr = (1.0f - 1.0f / R) * (over + 3.0f) * (over + 3.0f) / 12.0f;
        else gr = (1.0f - 1.0f / R) * over;
        x[i] = v * powf(10.0f, (makeup - gr) / 20.0f);
    }
}

/* ------------------------------------------------------------------ */
/* Caixa por IR                                                        */
/* ------------------------------------------------------------------ */
#define PI_D 3.14159265358979323846

int gtrfx_resample_ir(const float *in, int n, float sr_in, float *out, int max, float sr_out)
{
    if (n <= 0 || max <= 0) return 0;
    if (fabsf(sr_in - sr_out) < 0.5f) {
        int m = n < max ? n : max;
        memcpy(out, in, sizeof(float) * (size_t)m);
        return m;
    }
    const double ratio = (double)sr_in / sr_out;            /* amostras de entrada por saída */
    const double fc = ratio > 1.0 ? 1.0 / ratio : 1.0;      /* ao baixar a taxa, filtra antes */
    const int W = 16;                                       /* cruzamentos de zero de cada lado */
    const double half = W / fc;
    int m = (int)ceil(n / ratio);
    if (m > max) m = max;
    for (int i = 0; i < m; i++) {
        double t = i * ratio, acc = 0;
        int k0 = (int)ceil(t - half), k1 = (int)floor(t + half);
        if (k0 < 0) k0 = 0;
        if (k1 > n - 1) k1 = n - 1;
        for (int k = k0; k <= k1; k++) {
            double d = (t - k) * fc, s = fabs(d) < 1e-9 ? 1.0 : sin(PI_D * d) / (PI_D * d);
            double w = 0.5 + 0.5 * cos(PI_D * (t - k) / half); /* Hann */
            acc += in[k] * fc * s * w;
        }
        out[i] = (float)(acc * ratio); /* mesmo ganho em frequência */
    }
    return m;
}

/* potência média da resposta de 100 Hz a 5 kHz (48 pontos em escala log) */
static double ir_power(const float *h, int n, float sr)
{
    double acc = 0;
    for (int j = 0; j < 48; j++) {
        double f = 100.0 * pow(50.0, j / 47.0), w = 2 * PI_D * f / sr, re = 0, im = 0;
        for (int k = 0; k < n; k++) { re += h[k] * cos(w * k); im -= h[k] * sin(w * k); }
        acc += re * re + im * im;
    }
    return acc / 48;
}

/* coloca a IR (já na taxa do áudio) no convolvedor, de trás para frente */
static void ir_install(GtrFx *g, const float *h, int n)
{
    for (int i = 0; i < n; i++) g->ir[n - 1 - i] = h[i];
    g->ir_len = n;
}

/* escolhe a IR de acordo com P_GFX_CAB_TYPE; devolve 1 se a caixa é por IR */
static int cab_prepare(GtrFx *g)
{
    const int type = param_geti(P_GFX_CAB_TYPE);
    if (type <= 0 || !g->ir) return 0;
    if (type <= CAB_IR_COUNT) {
        if (g->ir_loaded != type) {
            const CabIr *c = &CAB_IRS[type - 1];
            /* reamostra direto no buffer do convolvedor e depois inverte */
            int n = gtrfx_resample_ir(c->v, c->len, CAB_IR_RATE, g->ir_hist + GTRFX_IR_MAX, GTRFX_IR_MAX, g->sr);
            ir_install(g, g->ir_hist + GTRFX_IR_MAX, n);
            memset(g->ir_hist, 0, 2 * GTRFX_IR_MAX * sizeof(float));
            g->ir_loaded = type;
        }
        return 1;
    }
    /* Sua IR */
    int v = atomic_load_explicit(&g->user_ver, memory_order_acquire);
    if (g->ir_loaded == 1000 && v == g->user_seen) return 1;
    if (v & 1) return g->ir_loaded == 1000; /* sendo escrita: tenta no próximo bloco */
    int n = g->user_len;
    if (n <= 0) { /* nenhuma carregada: usa a 4x12 */
        if (g->ir_loaded != 1) {
            int m = gtrfx_resample_ir(CAB_IRS[0].v, CAB_IRS[0].len, CAB_IR_RATE, g->ir_hist + GTRFX_IR_MAX, GTRFX_IR_MAX, g->sr);
            ir_install(g, g->ir_hist + GTRFX_IR_MAX, m);
            memset(g->ir_hist, 0, 2 * GTRFX_IR_MAX * sizeof(float));
            g->ir_loaded = 1;
        }
        g->user_seen = v;
        return 1;
    }
    float *tmp = g->ir_hist + GTRFX_IR_MAX; /* área livre até zerar o histórico */
    memcpy(tmp, g->user_ir, sizeof(float) * (size_t)n);
    if (atomic_load_explicit(&g->user_ver, memory_order_acquire) != v) return g->ir_loaded > 0;
    ir_install(g, tmp, n);
    memset(g->ir_hist, 0, 2 * GTRFX_IR_MAX * sizeof(float));
    g->ir_loaded = 1000;
    g->user_seen = v;
    return 1;
}

static inline float ir_run(GtrFx *g, float x)
{
    const int L = g->ir_len, p = g->ir_pos;
    g->ir_hist[p] = g->ir_hist[p + GTRFX_IR_MAX] = x;
    const float *h = g->ir, *s = g->ir_hist + p + GTRFX_IR_MAX - L + 1;
    float a0 = 0, a1 = 0, a2 = 0, a3 = 0, a4 = 0, a5 = 0, a6 = 0, a7 = 0;
    int i = 0;
    for (; i + 8 <= L; i += 8) {
        a0 += h[i] * s[i];         a1 += h[i + 1] * s[i + 1];
        a2 += h[i + 2] * s[i + 2]; a3 += h[i + 3] * s[i + 3];
        a4 += h[i + 4] * s[i + 4]; a5 += h[i + 5] * s[i + 5];
        a6 += h[i + 6] * s[i + 6]; a7 += h[i + 7] * s[i + 7];
    }
    for (; i < L; i++) a0 += h[i] * s[i];
    g->ir_pos = p + 1 == GTRFX_IR_MAX ? 0 : p + 1;
    return ((a0 + a1) + (a2 + a3)) + ((a4 + a5) + (a6 + a7));
}

/* lê um .wav simples: devolve as amostras do 1º canal (malloc) e a taxa */
static float *wav_read(const char *path, int max_frames, int *frames, float *rate)
{
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    unsigned char hd[12];
    float *out = NULL;
    int fmt = 0, ch = 0, bits = 0;
    unsigned sr = 0;
    if (fread(hd, 1, 12, f) != 12 || memcmp(hd, "RIFF", 4) || memcmp(hd + 8, "WAVE", 4)) goto done;
    for (;;) {
        unsigned char c[8];
        if (fread(c, 1, 8, f) != 8) break;
        unsigned len = c[4] | c[5] << 8 | c[6] << 16 | (unsigned)c[7] << 24;
        if (!memcmp(c, "fmt ", 4)) {
            unsigned char b[40] = {0};
            unsigned rd = len < 40 ? len : 40;
            if (fread(b, 1, rd, f) != rd) break;
            if (len > rd) fseek(f, (long)(len - rd), SEEK_CUR);
            fmt = b[0] | b[1] << 8;
            ch = b[2] | b[3] << 8;
            sr = b[4] | b[5] << 8 | b[6] << 16 | (unsigned)b[7] << 24;
            bits = b[14] | b[15] << 8;
            if (fmt == 0xFFFE && rd >= 26) fmt = b[24] | b[25] << 8; /* WAVE_FORMAT_EXTENSIBLE */
        } else if (!memcmp(c, "data", 4)) {
            if (!ch || !sr || (fmt != 1 && fmt != 3)) break;
            int bps = bits / 8;
            if (bps < 1 || bps > 4 || (fmt == 3 && bps != 4)) break;
            int n = (int)(len / (unsigned)(bps * ch));
            if (n > max_frames) n = max_frames;
            out = malloc(sizeof(float) * (size_t)(n > 0 ? n : 1));
            unsigned char *raw = malloc((size_t)bps * ch);
            if (!out || !raw) { free(out); free(raw); out = NULL; break; }
            int got = 0;
            for (; got < n; got++) {
                if (fread(raw, (size_t)bps, (size_t)ch, f) != (size_t)ch) break;
                float v;
                if (fmt == 3) memcpy(&v, raw, 4);
                else if (bps == 1) v = (raw[0] - 128) / 128.0f;
                else if (bps == 2) v = (int16_t)(raw[0] | raw[1] << 8) / 32768.0f;
                else if (bps == 3) v = (float)((int32_t)((unsigned)raw[0] << 8 | (unsigned)raw[1] << 16 | (unsigned)raw[2] << 24) >> 8) / 8388608.0f;
                else v = (float)(int32_t)((unsigned)raw[0] | (unsigned)raw[1] << 8 | (unsigned)raw[2] << 16 | (unsigned)raw[3] << 24) / 2147483648.0f;
                out[got] = v;
            }
            free(raw);
            *frames = got;
            *rate = (float)sr;
            break;
        } else {
            fseek(f, (long)(len + (len & 1)), SEEK_CUR);
        }
    }
done:
    fclose(f);
    return out;
}

int gtrfx_load_user_ir(GtrFx *g, const char *path)
{
    if (!g->user_ir) return -1;
    int n = 0;
    float rate = 0;
    float *raw = wav_read(path, 192000, &n, &rate); /* no máximo 1 s do arquivo */
    if (!raw) return -2;
    /* tira o silêncio do começo (atrasaria o som), deixando 8 amostras */
    float pk = 0;
    for (int i = 0; i < n; i++) pk = fmaxf(pk, fabsf(raw[i]));
    if (n < 8 || pk < 1e-6f) { free(raw); return -3; }
    int start = 0;
    while (start < n && fabsf(raw[start]) < 0.01f * pk) start++;
    start = start > 8 ? start - 8 : 0;
    float *h = malloc(sizeof(float) * GTRFX_IR_MAX);
    if (!h) { free(raw); return -1; }
    int m = gtrfx_resample_ir(raw + start, n - start, rate, h, GTRFX_IR_MAX, g->sr);
    free(raw);
    /* corta as pontas longas com um fade curto e iguala o volume */
    int fade = m / 16 < 64 ? m / 16 : 64;
    for (int i = 0; i < fade; i++) h[m - 1 - i] *= (float)i / fade;
    double pw = ir_power(h, m, g->sr);
    if (pw < 1e-12) { free(h); return -3; }
    float k = (float)(1.0 / sqrt(pw));
    for (int i = 0; i < m; i++) h[i] *= k;
    /* entrega ao áudio: versão ímpar enquanto escreve */
    atomic_fetch_add_explicit(&g->user_ver, 1, memory_order_acq_rel);
    memcpy(g->user_ir, h, sizeof(float) * (size_t)m);
    g->user_len = m;
    atomic_fetch_add_explicit(&g->user_ver, 1, memory_order_acq_rel);
    free(h);
    return m;
}

int gtrfx_user_ir_len(GtrFx *g) { return g->user_len; }

static long long ir_file_stamp(char *path, size_t cap)
{
    struct stat st;
    if (user_ir_path(path, cap) < 0 || stat(path, &st) != 0) return 0;
    return (long long)st.st_mtime * 1000003LL + (long long)st.st_size;
}

int gtrfx_user_ir_check(GtrFx *g)
{
    char path[1024];
    long long s = ir_file_stamp(path, sizeof path);
    if (!s || s == g->user_stamp) return 0;
    g->user_stamp = s;
    return gtrfx_load_user_ir(g, path) > 0;
}

void gtrfx_user_ir_mark(GtrFx *g)
{
    char path[1024];
    g->user_stamp = ir_file_stamp(path, sizeof path);
}

static void amp(GtrFx *g, float *x, int n)
{
    const int type = param_geti(P_GFX_AMP_TYPE) & 3;
    amp_filters(g, type, param_s(P_GFX_AMP_BASS), param_s(P_GFX_AMP_MID), param_s(P_GFX_AMP_TREBLE), param_geti(P_GFX_CAB));
    const AmpVoice *v = &VOICE[type];
    const float drive = powf(10.0f, (v->drive_min + (v->drive_max - v->drive_min) * param_s(P_GFX_AMP_GAIN)) / 20.0f);
    /* volume de saída: uma senoide do nível de uma nota típica sai com o
       mesmo volume médio (RMS), com qualquer tipo e ganho */
    float acc = 0;
    for (int k = 0; k < 16; k++) {
        float s = shape(type, drive * REF_IN * sinf(2.0f * PI_F * (k + 0.5f) / 16.0f)) - shape(type, 0);
        if (type == AMP_LEAD) s = tanhf(3.0f * s);
        acc += s * s;
    }
    const float ref_rms = sqrtf(acc / 16.0f), want = REF_IN * 0.7071f * VOICE[type].trim;
    const float makeup = want / fmaxf(ref_rms, 1e-4f) * powf(10.0f, param_s(P_GFX_AMP_VOL) / 20.0f);
    const float dc = 1.0f - 2.0f * PI_F * 10.0f / g->sr;
    const int use_ir = g->cab_on && cab_prepare(g);
    for (int i = 0; i < n; i++) {
        float in = bq(&g->pre_peak, bq(&g->pre_hp, x[i])) * drive;
        float y = 0;
        for (int k = 0; k < 2; k++) { /* 2x: a amostra e um zero, filtrados */
            float u = bq(&g->up[1], bq(&g->up[0], k ? 0.0f : 2.0f * in));
            float s = shape(type, u);
            if (type == AMP_LEAD) s = tanhf(3.0f * bq(&g->inter_lp, bq(&g->inter_hp, s))); /* segundo estágio */
            float d = bq(&g->down[1], bq(&g->down[0], s));
            if (k == 0) y = d;
        }
        /* tira o nível contínuo que a distorção assimétrica cria */
        float out = y - g->dc_x + dc * g->dc_y;
        g->dc_x = y;
        g->dc_y = out;
        out = bq(&g->tone[2], bq(&g->tone[1], bq(&g->tone[0], out)));
        if (use_ir) out = ir_run(g, out);
        else if (g->cab_on)
            for (int c = 0; c < 6; c++) out = bq(&g->cab[c], out);
        x[i] = out * makeup;
    }
}

/* Drive / boost, antes do amp.
   Overdrive (no espírito do pedal verde clássico): os graves mais fundos
   saem antes de distorcer (passa-alta em 220 Hz), então a distorção fica
   nos médios e não embola; ceifa suave (tanh), 2x sobreamostrado; um pouco
   do sinal limpo volta somado (define a nota); depois um passa-baixa de tom.
   O volume é medido numa nota grave típica (110 Hz com harmônicos, já
   caindo: metade do nível REF_IN) sempre que o
   Drive muda, para sair igual ao pedal desligado com Nível 0 dB.
   Boost: ganho limpo de 0 a +20 dB, com o tom como prateleira de agudos. */
static float od_core(GtrFx *g, Biquad *hp, Biquad *up, Biquad *down, float x, float drive)
{
    float h = bq(hp, x) * drive, y = 0;
    for (int k = 0; k < 2; k++) {
        float u = bq(&up[1], bq(&up[0], k ? 0.0f : 2.0f * h));
        float d = bq(&down[1], bq(&down[0], tanhf(u)));
        if (k == 0) y = d;
    }
    (void)g;
    return y + 0.3f * x;
}

static void overdrive(GtrFx *g, float *x, int n)
{
    const int type = param_geti(P_GFX_OD_TYPE);
    const float tone = param_s(P_GFX_OD_TONE), drv = param_s(P_GFX_OD_DRIVE);
    const float level = powf(10.0f, param_s(P_GFX_OD_LEVEL) / 20.0f);
    if (fabsf(tone - g->od_tone_set) > 0.005f || (float)type != g->od_type_set) {
        if (type == 0) bq_set(&g->od_tone, BQ_LP, 900.0f * powf(7.0f, tone), 0.7f, 0, g->sr); /* 0,9 .. 6,3 kHz */
        else bq_set(&g->od_tone, BQ_HIGHSHELF, 2500.0f, 0.7f, -6.0f + 12.0f * tone, g->sr);  /* -6 .. +6 dB */
        bq_set(&g->od_hp, BQ_HP, 220.0f, 0.6f, 0, g->sr);
        g->od_tone_set = tone;
        g->od_type_set = (float)type;
    }
    if (type == 1) { /* boost */
        const float gain = powf(10.0f, 20.0f * drv / 20.0f) * level;
        for (int i = 0; i < n; i++) x[i] = bq(&g->od_tone, x[i]) * gain;
        return;
    }
    const float drive = powf(10.0f, (6.0f + 30.0f * drv) / 20.0f); /* +6 .. +36 dB */
    if (fabsf(drv - g->od_drive_set) > 0.002f) {
        /* mede o volume com cópias dos filtros (o estado de verdade não muda) */
        Biquad hp = g->od_hp, up[2] = {g->od_up[0], g->od_up[1]}, down[2] = {g->od_down[0], g->od_down[1]};
        bq_clear(&hp);
        for (int i = 0; i < 2; i++) { bq_clear(&up[i]); bq_clear(&down[i]); }
        const int N = (int)(g->sr * 0.08f), skip = N / 2;
        double ei = 0, eo = 0;
        for (int i = 0; i < N; i++) {
            const float ph = 2.0f * PI_F * 110.0f * (float)i / g->sr; /* nota grave com harmônicos */
            float s = REF_IN * 0.3f * (sinf(ph) + 0.6f * sinf(2 * ph) + 0.35f * sinf(3 * ph) + 0.2f * sinf(4 * ph));
            float y = od_core(g, &hp, up, down, s, drive);
            if (i >= skip) { ei += (double)s * s; eo += (double)y * y; }
        }
        g->od_makeup = (float)sqrt(ei / fmax(eo, 1e-12));
        g->od_drive_set = drv;
    }
    const float m = g->od_makeup * level;
    for (int i = 0; i < n; i++) x[i] = bq(&g->od_tone, od_core(g, &g->od_hp, g->od_up, g->od_down, x[i], drive) * m);
}

static void tremolo(GtrFx *g, float *l, float *r, int n, float rate, float depth, float mix)
{
    for (int i = 0; i < n; i++) {
        float lfo = 0.5f + 0.5f * sinf(2.0f * PI_F * g->trem_phase);
        g->trem_phase += rate / g->sr;
        if (g->trem_phase >= 1) g->trem_phase -= 1;
        float k = 1.0f - mix * depth * lfo;
        l[i] *= k;
        r[i] *= k;
    }
}

/* Nível automático. A guitarra chega da interface com volumes muito
   diferentes (−25 dBFS ou −6 dBFS no pico, conforme o botão de ganho dela),
   e com pouco sinal o amp não distorce e os pedais quase não aparecem ao
   lado do synth. Aqui o nível das palhetadas fortes é seguido devagar e
   levado a LVL_TARGET:
   - env: pico de cada palhetada (sobe na hora, desce em ~200 ms);
   - ref: o nível típico das palhetadas: sobe rápido com uma nota forte
     (~0,25 s) e desce devagar (~8 s) se você passa a tocar mais leve, e só
     enquanto toca (no silêncio fica onde está: nada de levantar o ruído).
     No primeiro 1,5 s tocando ele aprende rápido nos dois sentidos (a
     interface pode estar 20 dB abaixo do esperado);
   - o ganho muda suave (~0,3 s), então a dinâmica de uma frase continua.
   Com ele ligado, o botão Ganho não vale (fica apagado na tela). */
#define LVL_TARGET 0.35f
static void auto_level(GtrFx *g, const float *in, float *x, int n)
{
    const float rel  = expf(-1.0f / (0.2f * g->sr));
    const float up   = 1.0f - expf(-1.0f / (0.25f * g->sr));
    const float down = 1.0f - expf(-1.0f / (8.0f * g->sr));
    const float learn = 1.0f - expf(-1.0f / (0.3f * g->sr));
    const float smo  = 1.0f - expf(-1.0f / (0.3f * g->sr));
    /* "tocando": acima do gate da guitarra (com o mesmo ganho), com folga */
    const float floor = powf(10.0f, (param_s(P_GTR_GATE) + 6.0f) / 20.0f);
    if (g->lvl_ref <= 0.0f) { g->lvl_ref = LVL_TARGET; g->lvl_gain = 1.0f; g->lvl_learn = (int)(1.5f * g->sr); }
    for (int i = 0; i < n; i++) {
        float a = fabsf(in[i]);
        g->lvl_env = a > g->lvl_env ? a : g->lvl_env * rel;
        if (g->lvl_env > floor) {
            if (g->lvl_learn > 0) { /* aprendendo: segue o pico, sobe e desce rápido */
                g->lvl_learn--;
                g->lvl_ref += (g->lvl_env - g->lvl_ref) * (g->lvl_env > g->lvl_ref ? up * 4.0f : learn);
            } else if (g->lvl_env > g->lvl_ref) g->lvl_ref += (g->lvl_env - g->lvl_ref) * up;
            else g->lvl_ref += (g->lvl_env - g->lvl_ref) * down;
        }
        float want = LVL_TARGET / fmaxf(g->lvl_ref, 1e-4f);
        want = want < 0.25f ? 0.25f : (want > 24.0f ? 24.0f : want);
        g->lvl_gain += (want - g->lvl_gain) * smo;
        x[i] = in[i] * g->lvl_gain;
    }
    atomic_store_explicit(&g->lvl_view, g->lvl_gain, memory_order_relaxed);
}

float gtrfx_auto_gain(const GtrFx *g)
{
    return atomic_load_explicit((_Atomic float *)&g->lvl_view, memory_order_relaxed);
}

void gtrfx_process(GtrFx *g, const float *in, float *l, float *r, int n, float bpm)
{
    if (n > 64) n = 64;
    float *x = g->mono;
    if (param_geti(P_GTR_AUTO)) auto_level(g, in, x, n);
    else {
        const float gain = param_s(P_GTR_GAIN); /* manual */
        for (int i = 0; i < n; i++) x[i] = in[i] * gain;
        atomic_store_explicit(&g->lvl_view, gain, memory_order_relaxed);
    }
    if (param_geti(P_GFX_DYN_ON)) dynamics(g, x, n);
    if (param_geti(P_GFX_OD_ON)) overdrive(g, x, n);
    if (param_geti(P_GFX_AMP_ON)) amp(g, x, n);
    else g->amp_type = -1, g->cab_on = 0; /* ao religar, refaz os filtros */
    memcpy(l, x, sizeof(float) * (size_t)n);
    memcpy(r, x, sizeof(float) * (size_t)n);
    if (param_geti(P_GFX_MOD_ON)) {
        float rate = param_s(P_GFX_MOD_RATE), depth = param_s(P_GFX_MOD_DEPTH), mix = param_s(P_GFX_MOD_MIX);
        switch (param_geti(P_GFX_MOD_TYPE)) {
        case 0: fx_chorus(&g->fx, l, r, n, rate, depth, mix); break;
        case 1: fx_phaser(&g->fx, l, r, n, rate, depth, 0.35f, mix); break;
        default: tremolo(g, l, r, n, rate, depth, mix); break;
        }
    }
    if (param_geti(P_GFX_DLY_ON))
        fx_delay(&g->fx, l, r, n, fx_delay_seconds(param_geti(P_GFX_DLY_SYNC), param_s(P_GFX_DLY_TIME), bpm),
                 param_s(P_GFX_DLY_FB), param_s(P_GFX_DLY_MIX), 0);
    if (param_geti(P_GFX_REV_ON)) fx_reverb(&g->fx, l, r, n, param_s(P_GFX_REV_SIZE), 0.45f, param_s(P_GFX_REV_MIX));
}
