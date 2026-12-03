#include "chord.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#define NOTE_LO   40    /* Mi grave (E2) */
#define NOTE_HI   81    /* Lá (A5) */
#define HARM_MAX  10
#define F_TOP     2400.0f /* harmônicos acima disso quase não chegam (passa-baixa da entrada) */
#define NEXT_MIN  0.30f /* nota seguinte: força mínima relativa à primeira */
#define PEAK_MIN  0.04f /* um harmônico "existe" acima disto do pico mais forte */

int chord_init(ChordDet *c, float sr)
{
    memset(c, 0, sizeof *c);
    c->sr = sr;
    c->n = sr > 50000.0f ? 8192 : 4096; /* ~85 ms: separa notas vizinhas no grave */
    c->log2n = c->n == 8192 ? 13 : 12;
    int n = c->n;
    c->win = malloc(n * sizeof(float));
    c->re  = malloc(n * sizeof(float));
    c->im  = malloc(n * sizeof(float));
    c->mag = malloc(n / 2 * sizeof(float));
    c->cs  = malloc(n / 2 * sizeof(float));
    c->sn  = malloc(n / 2 * sizeof(float));
    c->rev = malloc(n * sizeof(int));
    c->at  = malloc(n / 2 * sizeof(int));
    if (!c->win || !c->re || !c->im || !c->mag || !c->cs || !c->sn || !c->rev || !c->at) { chord_free(c); return -1; }
    for (int i = 0; i < n; i++) c->win[i] = 0.5f - 0.5f * cosf(6.28318531f * i / n);
    for (int i = 0; i < n / 2; i++) { c->cs[i] = cosf(6.28318531f * i / n); c->sn[i] = -sinf(6.28318531f * i / n); }
    for (int i = 0; i < n; i++) {
        int r = 0;
        for (int b = 0; b < c->log2n; b++) if (i & (1 << b)) r |= 1 << (c->log2n - 1 - b);
        c->rev[i] = r;
    }
    return 0;
}

void chord_free(ChordDet *c)
{
    free(c->win); free(c->re); free(c->im); free(c->mag);
    free(c->cs); free(c->sn); free(c->rev); free(c->at);
    memset(c, 0, sizeof *c);
}

static void fft(ChordDet *c)
{
    int n = c->n;
    float *re = c->re, *im = c->im;
    for (int i = 0; i < n; i++) {
        int j = c->rev[i];
        if (j > i) { float t = re[i]; re[i] = re[j]; re[j] = t; t = im[i]; im[i] = im[j]; im[j] = t; }
    }
    for (int len = 2; len <= n; len <<= 1) {
        int half = len >> 1, step = n / len;
        for (int i = 0; i < n; i += len)
            for (int k = 0; k < half; k++) {
                float wr = c->cs[k * step], wi = c->sn[k * step];
                float xr = re[i + k + half] * wr - im[i + k + half] * wi;
                float xi = re[i + k + half] * wi + im[i + k + half] * wr;
                re[i + k + half] = re[i + k] - xr; im[i + k + half] = im[i + k] - xi;
                re[i + k] += xr; im[i + k] += xi;
            }
    }
}

static int harmonics(float f0)
{
    int h = (int)(F_TOP / f0);
    return h > HARM_MAX ? HARM_MAX : (h < 1 ? 1 : h);
}

/* Picos do espectro com a frequência interpolada (parábola no log): dá
   para separar Mi e Fá no grave, onde as raias ficam a menos de um bin. */
static void find_peaks(ChordDet *c, float gmax)
{
    int half = c->n / 2;
    float df = c->sr / c->n;
    c->np = 0;
    for (int k = 0; k < half; k++) c->at[k] = -1;
    for (int k = 2; k < half - 1 && c->np < CHORD_PEAKS; k++) {
        float b = c->mag[k];
        if (b <= c->mag[k - 1] || b < c->mag[k + 1] || b < 0.003f * gmax) continue;
        float la = logf(c->mag[k - 1] + 1e-12f), lb = logf(b + 1e-12f), lc = logf(c->mag[k + 1] + 1e-12f);
        float den = la - 2.0f * lb + lc, p = den < 0.0f ? 0.5f * (la - lc) / den : 0.0f;
        if (p > 0.5f) p = 0.5f;
        if (p < -0.5f) p = -0.5f;
        c->pf[c->np] = (k + p) * df;
        c->pa[c->np] = expf(lb - 0.25f * (la - lc) * p);
        c->at[k] = c->np++;
    }
}

/* pico perto de f (a tolerância cresce com o harmônico: a corda real é um
   pouco inarmônica, as raias de cima saem um pouco acima) */
static int peak_near(const ChordDet *c, float f, int h)
{
    float df = c->sr / c->n, tol = fmaxf(0.25f * df, 0.004f * f * (1.0f + 0.08f * h));
    int k0 = (int)lroundf(f / df), best = -1;
    float ba = 0.0f;
    int span = (int)(tol / df) + 1;
    for (int k = k0 - span; k <= k0 + span; k++) {
        if (k < 1 || k >= c->n / 2) continue;
        int i = c->at[k];
        if (i < 0 || c->used[i] || fabsf(c->pf[i] - f) > tol) continue;
        if (c->pa[i] > ba) { ba = c->pa[i]; best = i; }
    }
    return best;
}

/* força da nota: soma ponderada dos harmônicos achados (pesos de Klapuri) */
static float salience(const ChordDet *c, float f0)
{
    float s = 0.0f;
    int H = harmonics(f0);
    for (int h = 1; h <= H; h++) {
        int i = peak_near(c, h * f0, h);
        if (i >= 0) s += (f0 + 27.0f) / (h * f0 + 320.0f) * c->pa[i];
    }
    return s;
}

static float midi_hz(float m) { return 440.0f * exp2f((m - 69.0f) / 12.0f); }

/* f e g têm razão inteira (2..6) entre si? (oitava, oitava + quinta...) */
static int harmonic_relation(float f, float g)
{
    float r = f > g ? f / g : g / f;
    int k = (int)lroundf(r);
    return k >= 2 && k <= 6 && fabsf(r - k) < 0.02f * k;
}

int chord_analyze(ChordDet *c, const float *x, int *notes, float *strength)
{
    int n = c->n, half = n / 2;
    for (int i = 0; i < n; i++) { c->re[i] = x[i] * c->win[i]; c->im[i] = 0.0f; }
    fft(c);
    float gmax = 0.0f;
    for (int k = 0; k < half; k++) {
        c->mag[k] = sqrtf(c->re[k] * c->re[k] + c->im[k] * c->im[k]);
        if (k > 0 && c->mag[k] > gmax) gmax = c->mag[k];
    }
    if (gmax <= 0.0f) return 0;
    find_peaks(c, gmax);
    memset(c->used, 0, sizeof c->used);

    int nf = 0, nb = 0;
    float found_hz[CHORD_MAX + 4], ban[8], s1 = 0.0f;
    for (int it = 0; it < CHORD_MAX + 6 && nf < CHORD_MAX; it++) {
        /* a nota mais forte no que sobrou: grade de 10 cents, depois acerta
           em 5 cents em volta da melhor */
        float best = 0.0f, bf = 0.0f;
        for (int m = NOTE_LO; m <= NOTE_HI; m++)
            for (int ct = -4; ct <= 4; ct++) {
                float f0 = midi_hz(m + 0.1f * ct), s = salience(c, f0);
                if (s <= best) continue;
                int banned = 0;
                for (int b = 0; b < nb; b++) if (fabsf(12.0f * log2f(f0 / ban[b])) < 0.6f) banned = 1;
                if (!banned) { best = s; bf = f0; }
            }
        if (bf > 0.0f)
            for (int sgn = -1; sgn <= 1; sgn += 2) {
                float f0 = bf * exp2f(sgn * 0.05f / 12.0f), s = salience(c, f0);
                if (s > best) { best = s; bf = f0; }
            }
        if (bf <= 0.0f || best <= 0.0f) break;
        if (s1 > 0.0f && best < NEXT_MIN * s1) break;

        /* A fundamental tem que estar lá: a nota uma oitava (ou duodécima)
           abaixo de outras soando junta os harmônicos delas e ganharia a
           soma. Sem fundamental ela é descartada sem tirar nada do espectro
           (os picos são das notas de verdade). */
        float a[5] = {0};
        for (int h = 1; h <= 4; h++) {
            int i = peak_near(c, h * bf, h);
            a[h] = i >= 0 ? c->pa[i] : 0.0f;
        }
        float amax = fmaxf(fmaxf(a[1], a[2]), fmaxf(a[3], a[4]));
        if (a[1] < 0.08f * amax) {
            if (nb < 8) ban[nb++] = bf;
            continue;
        }
        if (s1 <= 0.0f) s1 = best;

        /* aceita? oitavas e parentes inteiros de uma nota achada, não */
        int ok = 1;
        for (int j = 0; j < nf && ok; j++)
            if (harmonic_relation(bf, found_hz[j]) || fabsf(12.0f * log2f(bf / found_hz[j])) < 0.6f) ok = 0;
        /* precisa ter pelo menos 2 dos 4 primeiros harmônicos de verdade */
        int present = 0;
        for (int h = 1; h <= 4; h++) if (a[h] > PEAK_MIN * gmax) present++;
        if (present < 2) ok = 0;
        if (ok) {
            notes[nf] = (int)lroundf(12.0f * log2f(bf / 440.0f) + 69.0f);
            strength[nf] = best;
            found_hz[nf++] = bf;
        }
        /* tira os picos dela do que sobrou, aceita ou não: senão ela volta */
        int H = harmonics(bf);
        for (int h = 1; h <= H; h++) {
            int i = peak_near(c, h * bf, h);
            if (i >= 0) c->used[i] = 1;
        }
    }
    return nf;
}
