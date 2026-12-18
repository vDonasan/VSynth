/*
 * Testes sem placa de som: simula uma guitarra (Karplus-Strong), passa
 * pelo mesmo detector usado em tempo real e confere as notas. No fim,
 * testa efeitos, arpejador, looper e presets e gera demo.wav com o motor
 * completo (pad, arpejo e a "guitarra" simulada controlando o synth).
 *
 *   cmake --build build && ./build/test_dsp
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#if defined(__x86_64__) || defined(_M_X64)
#include <xmmintrin.h>
#endif

#include "arp.h"
#include "engine.h"
#include "fx.h"
#include "guitar.h"
#include "looper.h"
#include "params.h"
#include "undo.h"
#include "cab_irs.h"
#include "gtrfx.h"
#include "userdir.h"
#include "drums.h"
#include "tunings.h"
#include "recorder.h"
#include "synth.h"

#define SR SAMPLE_RATE

static int failures = 0;
#define CHECK(cond, ...) do { if (!(cond)) { failures++; printf("  FALHOU: "); printf(__VA_ARGS__); printf("\n"); } } while (0)

static unsigned rng = 12345;
static float frand(void) { rng = rng * 1664525u + 1013904223u; return (rng >> 8) / 8388608.0f - 1.0f; }

/* Corda dedilhada: ruído numa linha de atraso + média de 2 amostras */
typedef struct { float *buf; int len, pos; float decay; } Pluck;

static void pluck_init(Pluck *p, float hz, float amp)
{
    /* y[t+len] = (y[t] + y[t+1]) / 2  ->  período real = len - 0,5 amostra */
    p->len   = (int)lroundf(SR / hz + 0.5f);
    p->buf   = malloc(sizeof(float) * p->len);
    p->pos   = 0;
    p->decay = 0.996f;
    float mean = 0;
    for (int i = 0; i < p->len; i++) { p->buf[i] = frand() * amp; mean += p->buf[i]; }
    mean /= p->len; /* corda de verdade não tem nível contínuo (DC) */
    for (int i = 0; i < p->len; i++) p->buf[i] -= mean;
}

static float pluck_next(Pluck *p)
{
    int   nx  = (p->pos + 1) % p->len;
    float out = p->buf[p->pos];
    p->buf[p->pos] = p->decay * 0.5f * (p->buf[p->pos] + p->buf[nx]);
    p->pos = nx;
    return out;
}

static float midi_hz(int n) { return 440.0f * powf(2.0f, (n - 69) / 12.0f); }

/* Uma "partitura" para a guitarra simulada */
typedef struct { int note; float dur; float amp; } Pick; /* note < 0 = pausa */

static float *render_guitar(const Pick *picks, int count, int *out_len)
{
    float total = 0;
    for (int i = 0; i < count; i++) total += picks[i].dur;
    int    len = (int)(total * SR) + PITCH_HOP;
    float *x   = calloc(len, sizeof(float));
    int    pos = 0;
    for (int i = 0; i < count; i++) {
        int n = (int)(picks[i].dur * SR);
        if (picks[i].note >= 0) {
            Pluck p;
            pluck_init(&p, midi_hz(picks[i].note), picks[i].amp);
            for (int j = 0; j < n; j++) x[pos + j] = pluck_next(&p) + frand() * 0.0005f;
            free(p.buf);
        } else {
            for (int j = 0; j < n; j++) x[pos + j] = frand() * 0.0005f; /* chiado do amplificador */
        }
        pos += n;
    }
    *out_len = len;
    return x;
}

typedef struct { Event ev; int sample; } Timed;

/* Passa o sinal pelo detector e devolve os eventos de nota com o instante */
static int detect(const float *x, int len, Timed *out, int max)
{
    static Guitar g;
    static EventQueue q;
    evq_init(&q);
    if (guitar_init(&g, SR, &q) < 0) { printf("init falhou\n"); exit(1); }
    int n = 0;
    for (int pos = 0; pos + PITCH_HOP <= len; pos += PITCH_HOP) {
        guitar_process_hop(&g, x + pos);
        Event e;
        while (evq_pop(&q, &e))
            if (e.type != EV_PITCH_TRACK && e.type != EV_ONSET && n < max) out[n++] = (Timed){e, pos + PITCH_HOP};
    }
    guitar_free(&g);
    return n;
}

static void test_open_strings(void)
{
    printf("Teste 1: cada nota isolada é reconhecida\n");
    const int notes[] = {38, 40, 45, 50, 55, 59, 64, 69, 76, 81}; /* 38 = Ré grave (drop-D) */
    for (unsigned i = 0; i < sizeof notes / sizeof notes[0]; i++) {
        Pick  p[] = {{-1, 0.1f, 0}, {notes[i], 1.2f, 0.4f}, {-1, 0.5f, 0}};
        int   len;
        float *x = render_guitar(p, 3, &len);
        Timed ev[256];
        int   n = detect(x, len, ev, 256);
        int   ons = 0, first = -1, latency = -1, offs = 0;
        for (int k = 0; k < n; k++) {
            if (ev[k].ev.type == EV_NOTE_ON) {
                if (first < 0) { first = ev[k].ev.note; latency = ev[k].sample - (int)(0.1f * SR); }
                ons++;
            }
            if (ev[k].ev.type == EV_NOTE_OFF) offs++;
        }
        char nm[8];
        printf("  %-4s %7.1f Hz -> ", note_name(notes[i], nm, sizeof nm), midi_hz(notes[i]));
        if (first >= 0) printf("%-4s latência %4.1f ms, note-ons %d, note-offs %d\n",
                               note_name(first, nm, sizeof nm), latency * 1000.0f / SR, ons, offs);
        else printf("nada detectado\n");
        CHECK(first == notes[i], "esperado %d, veio %d", notes[i], first);
        CHECK(ons == 1, "esperado 1 note-on, vieram %d", ons);
        CHECK(offs >= 1, "a nota deveria terminar no silêncio");
        free(x);
    }
}

static void test_chromatic(void)
{
    printf("Teste 1b: escala cromática E2..E6, 49 notas x 5 ruídos diferentes\n");
    int total_ok = 0, total = 0;
    unsigned saved = rng;
    for (int seed = 1; seed <= 5; seed++) {
        rng = 1000u + 7919u * seed;
        Pick p[120];
        int k = 0, expected[60], ne = 0;
        p[k++] = (Pick){-1, 0.2f, 0};
        for (int n = 40; n <= 88; n++) {
            float amp = 0.15f + 0.35f * ((n * 7 + seed) % 5) / 4.0f; /* 0,15 a 0,5 */
            p[k++] = (Pick){n, 0.25f, amp};
            p[k++] = (Pick){-1, 0.08f, 0};
            expected[ne++] = n;
        }
        int len;
        float *x = render_guitar(p, k, &len);
        static Timed ev[4096];
        int n = detect(x, len, ev, 4096), got[120], ng = 0, ok = 0;
        for (int i = 0; i < n; i++) if (ev[i].ev.type == EV_NOTE_ON && ng < 120) got[ng++] = ev[i].ev.note;
        for (int i = 0; i < ne && i < ng; i++) ok += got[i] == expected[i];
        if (ng != ne || ok != ne) printf("  ruído %d: %d corretas, %d note-ons\n", seed, ok, ng);
        total_ok += (ng == ne) ? ok : 0;
        total += ne;
        free(x);
    }
    rng = saved;
    printf("  %d de %d notas corretas\n", total_ok, total);
    CHECK(total_ok == total, "escala cromática com erros");
}

static void test_silence(void)
{
    printf("Teste 2: só chiado não gera notas\n");
    Pick  p[] = {{-1, 2.0f, 0}};
    int   len;
    float *x = render_guitar(p, 1, &len);
    Timed ev[64];
    int   n = detect(x, len, ev, 64);
    CHECK(n == 0, "vieram %d eventos no silêncio", n);
    if (n == 0) printf("  ok\n");
    free(x);
}

static const Pick riff[] = {
    {-1, 0.2f, 0},
    {40, 0.5f, 0.45f}, {43, 0.5f, 0.40f}, {45, 0.7f, 0.45f},
    {-1, 0.3f, 0},
    {52, 0.4f, 0.35f}, {55, 0.4f, 0.35f}, {57, 0.4f, 0.35f}, {55, 0.4f, 0.30f}, {52, 1.0f, 0.40f},
    {-1, 0.6f, 0},
};
#define RIFF_LEN (int)(sizeof riff / sizeof riff[0])

static void test_riff(void)
{
    printf("Teste 3: sequência de notas (riff)\n");
    int   len;
    float *x = render_guitar(riff, RIFF_LEN, &len);
    Timed ev[2048];
    int   n = detect(x, len, ev, 2048);
    int   got[32], ng = 0, last_off = 0;
    for (int k = 0; k < n; k++) {
        if (ev[k].ev.type == EV_NOTE_ON && ng < 32) got[ng++] = ev[k].ev.note;
        last_off = ev[k].ev.type == EV_NOTE_OFF;
    }
    int expected[32], ne = 0;
    for (int i = 0; i < RIFF_LEN; i++) if (riff[i].note >= 0) expected[ne++] = riff[i].note;
    printf("  esperado:");
    for (int i = 0; i < ne; i++) printf(" %d", expected[i]);
    printf("\n  detectado:");
    for (int i = 0; i < ng; i++) printf(" %d", got[i]);
    printf("\n");
    CHECK(ng == ne && !memcmp(got, expected, sizeof(int) * ne), "sequência diferente");
    CHECK(last_off, "a última nota deveria ser solta");
    free(x);
}

static void test_octave_jumps(void)
{
    printf("Teste 3b: saltos de oitava tocados de propósito\n");
    const Pick p[] = {{-1, 0.2f, 0}, {45, 0.4f, 0.4f}, {57, 0.4f, 0.4f}, {45, 0.4f, 0.4f},
                      {57, 0.4f, 0.4f}, {69, 0.4f, 0.4f}, {64, 0.3f, 0.3f}, {76, 0.4f, 0.3f}, {-1, 0.4f, 0}};
    const int expected[] = {45, 57, 45, 57, 69, 64, 76};
    int len;
    float *x = render_guitar(p, 9, &len);
    Timed ev[512];
    int n = detect(x, len, ev, 512), got[32], ng = 0;
    for (int i = 0; i < n; i++) if (ev[i].ev.type == EV_NOTE_ON && ng < 32) got[ng++] = ev[i].ev.note;
    printf("  esperado: 45 57 45 57 69 64 76\n  detectado:");
    for (int i = 0; i < ng; i++) printf(" %d", got[i]);
    printf("\n");
    CHECK(ng == 7 && !memcmp(got, expected, sizeof expected), "salto de oitava perdido");
    free(x);
}

/* Hammer-on: o som continua e só a altura muda (sem palhetada nova) */
static void test_legato(void)
{
    printf("Teste 3c: legato (hammer-on, sem palhetada)\n");
    int len = (int)(1.3f * SR);
    float *x = calloc(len, sizeof(float));
    double ph = 0;
    for (int i = 0; i < len; i++) {
        float t = (float)i / SR;
        int note = t < 0.1f ? -1 : (t < 0.5f ? 52 : (t < 0.9f ? 55 : -1));
        float a = note < 0 ? 0 : 0.25f;
        if (note >= 0) ph += midi_hz(note) / SR;
        float v = 0;
        for (int h = 1; h <= 5; h++) v += sinf((float)(6.283185307 * h * ph)) / h; /* som "de corda": vários harmônicos */
        x[i] = a * v * 0.6f + frand() * 0.0005f;
    }
    Timed ev[512];
    int n = detect(x, len, ev, 512);
    char log[128] = "";
    for (int i = 0; i < n; i++) {
        char b[16];
        snprintf(b, sizeof b, " %s%d", ev[i].ev.type == EV_NOTE_ON ? "on" : "off", ev[i].ev.note);
        strncat(log, b, sizeof log - strlen(log) - 1);
    }
    printf("  eventos:%s\n  esperado: on52 on55 off55 (sem off entre as duas: o synth desliza)\n", log);
    CHECK(!strcmp(log, " on52 on55 off55"), "legato errado");
    free(x);
}

/* Ataque imediato: guitarra simulada passando pelo motor inteiro.
   Mede quando o som começa e quando a altura fica certa. */
static float zero_cross_hz(const float *x, int n, int *first_out)
{
    int first = -1, last = -1, count = 0;
    for (int i = 1; i < n; i++)
        if (x[i - 1] <= 0 && x[i] > 0) { if (first < 0) first = i; last = i; count++; }
    if (first_out) *first_out = first;
    return count > 1 ? (count - 1) * (float)SR / (last - first) : 0;
}

static void test_fast_attack(void)
{
    printf("Teste 3d: ataque imediato (som na palhetada, nota acertada depois)\n");
    static Engine e;
    const int notes[] = {40, 45, 50, 55, 64, 76};
    for (int fast = 0; fast <= 1; fast++) {
        double on_sum = 0, ok_sum = 0;
        int all_ok = 1;
        for (unsigned k = 0; k < sizeof notes / sizeof notes[0]; k++) {
            engine_init(&e, SR);
            params_init();
            param_set(P_INPUT_MODE, 2); param_set(P_GTR_BLEND, 0); param_set(P_REV_ON, 0);
            param_set(P_OSC1_WAVE, 0); param_set(P_OSC_MIX, 0); param_set(P_CUTOFF, 18000);
            param_set(P_GTR_FAST, (float)fast);
            params_smooth_snap();
            Pick p[] = {{-1, 0.1f, 0}, {notes[k], 0.6f, 0.4f}, {-1, 0.2f, 0}};
            int len;
            float *x = render_guitar(p, 3, &len);
            float *out = calloc(2 * len, sizeof(float)), *mono = calloc(len, sizeof(float));
            for (int pos = 0; pos + 64 <= len; pos += 64) engine_process(&e, x + pos, 1, out + 2 * pos, 64);
            for (int i = 0; i < len; i++) mono[i] = out[2 * i];
            int start = (int)(0.1f * SR), on = -1, ok = -1;
            for (int i = start; i < len; i++) if (fabsf(mono[i]) > 0.01f) { on = i; break; }
            /* altura certa: a partir de quando 3 ciclos seguidos da saída
               ficam a menos de 1/4 de semitom da nota tocada */
            float want = midi_hz(notes[k]);
            int win = (int)(3 * SR / want) + 2;
            for (int i = on > 0 ? on : start; i + 3 * win < start + (int)(0.5f * SR); i += 24) {
                int good = 1, first = 0; /* e continua certa nas 3 janelas seguintes */
                for (int r = 0; r < 3 && good; r++) {
                    int f;
                    float hz = zero_cross_hz(mono + i + r * win, win, &f);
                    if (r == 0) first = f;
                    good = hz > 0 && fabsf(12 * log2f(hz / want)) < 0.25f;
                }
                if (good) { ok = i + first; break; } /* conta do primeiro ciclo medido */
            }
            if (getenv("DBG3D")) printf("    nota %d: som %.1f ms, certa %.1f ms\n", notes[k], (on - start) * 1000.0 / SR, (ok - start) * 1000.0 / SR);
            if (on < 0 || ok < 0) all_ok = 0;
            else { on_sum += (on - start) * 1000.0 / SR; ok_sum += (ok - start) * 1000.0 / SR; }
            free(x); free(out); free(mono);
            engine_free(&e);
        }
        int cnt = sizeof notes / sizeof notes[0];
        printf("  ataque imediato %s: som em %.1f ms, nota certa em %.1f ms (médias)\n",
               fast ? "ligado " : "desligado", on_sum / cnt, ok_sum / cnt);
        CHECK(all_ok, "alguma nota não soou ou não chegou na altura certa");
        if (fast) CHECK(on_sum / cnt < 6.0, "o som deveria começar logo na palhetada");
    }
    params_init();
}

/* Batidas nas cordas abafadas (ruído, sem nota) com o ataque imediato
   ligado: o som provisório tem que sumir sozinho, sem ficar preso */
static void test_fast_attack_noise(void)
{
    printf("Teste 3e: batidas sem nota não deixam som preso\n");
    static Engine e;
    int len = (int)(3.2f * SR);
    float *x = calloc(len, sizeof(float)), *out = calloc(2 * len, sizeof(float));
    for (int b = 0; b < 10; b++) {
        int s0 = (int)(0.1f * SR) + b * (int)(0.3f * SR);
        for (int i = 0; i < (int)(0.02f * SR); i++) x[s0 + i] = frand() * 0.3f * expf(-i / 300.0f);
    }
    for (int i = 0; i < len; i++) x[i] += frand() * 0.0005f;
    float tails[2][10];
    for (int fast = 0; fast <= 1; fast++) {
        engine_init(&e, SR);
        params_init();
        param_set(P_INPUT_MODE, 2); param_set(P_GTR_BLEND, 0); param_set(P_REV_ON, 0);
        param_set(P_GTR_FAST, (float)fast);
        params_smooth_snap();
        memset(out, 0, 2 * len * sizeof(float));
        for (int pos = 0; pos + 64 <= len; pos += 64) engine_process(&e, x + pos, 1, out + 2 * pos, 64);
        for (int b = 0; b < 10; b++) {
            int s0 = (int)(0.1f * SR) + b * (int)(0.3f * SR);
            float t = 0;
            for (int i = s0 + (int)(0.1f * SR); i < s0 + (int)(0.29f * SR); i++) t = fmaxf(t, fabsf(out[2 * i]));
            tails[fast][b] = t;
        }
        engine_free(&e);
    }
    /* onde o modo normal ficou em silêncio, o ataque imediato também tem que ficar
       (às vezes uma batida vira nota de verdade nos dois modos: aí não conta) */
    int quiet = 0, stuck = 0;
    for (int b = 0; b < 10; b++)
        if (tails[0][b] < 0.001f) { quiet++; if (tails[1][b] >= 0.001f) stuck++; }
    printf("  %d batidas sem nota: %d deixaram som com o ataque imediato\n", quiet, stuck);
    CHECK(quiet >= 5 && stuck == 0, "ficou som preso depois de uma batida sem nota");
    free(x); free(out);
    params_init();
}


/* ------------------------------------------------------------------ */
/* Guitarra "suja", mais parecida com uma de verdade                   */
/* ------------------------------------------------------------------ */
/* Guitarra simulada "suja": harmônicos inarmônicos, posição da palheta,
   cada harmônico decai num ritmo, a corda começa um pouco aguda e assenta,
   ruído de palhetada, cordas soltas vibrando por simpatia, zumbido de 60 Hz
   e ruído. Acordes: cordas dedilhadas com alguns ms entre si. */
static unsigned rg_seed = 12345;
static float rg_rand(void) { rg_seed = rg_seed * 1664525u + 1013904223u; return ((rg_seed >> 9) / 4194304.0f) - 1.0f; }
static float rg_hz(int n) { return 440.0f * powf(2.0f, (n - 69) / 12.0f); }
/* soma uma corda em x[start...] */
static void rg_string(float *x, int len, int start, int note, float amp, float dur_s, float sr, float pick_pos)
{
    float f0 = rg_hz(note), B = 0.00012f;
    int n = (int)(dur_s * sr);
    if (start + n > len) n = len - start;
    for (int k = 1; k <= 30; k++) {
        float fk = k * f0 * sqrtf(1 + B * k * k);
        if (fk > sr * 0.45f) break;
        float a = amp * fabsf(sinf(k * 3.14159f * pick_pos)) / (k * 0.9f);
        float decay = 1.2f + 0.35f * k + f0 / 300.0f; /* agudos e harmônicos altos morrem antes */
        float ph = rg_rand() * 3.14159f;
        for (int i = 0; i < n; i++) {
            float t = i / sr;
            float bend = 1.0f + 0.006f * expf(-t / 0.08f); /* ataque ~10 cents agudo, assenta */
            float env = expf(-decay * t) * (i < 48 ? i / 48.0f : 1.0f);
            int left = n - i, fade = (int)(0.015f * sr); /* abafada pela mão: some em 15 ms */
            if (left < fade) env *= (float)left / fade;
            x[start + i] += a * env * sinf(ph + 6.2831853f * fk * bend * t);
        }
    }
    /* ruído da palhetada: 4 ms */
    for (int i = 0; i < (int)(0.004f * sr) && start + i < len; i++) x[start + i] += amp * 0.5f * rg_rand() * (1 - i / (0.004f * sr));
}
static void rg_background(float *x, int len, float sr, float noise, float sympathetic)
{
    /* cordas soltas que ficam vibrando baixinho (Mi, Lá, Ré graves) + zumbido */
    const int open[3] = {40, 45, 50};
    for (int s = 0; s < 3; s++) {
        float f = rg_hz(open[s]);
        for (int i = 0; i < len; i++) x[i] += sympathetic * sinf(6.2831853f * f * i / sr + s) * (0.6f + 0.4f * sinf(i / sr * 0.7f + s));
    }
    for (int i = 0; i < len; i++) x[i] += noise * rg_rand() + 0.002f * sinf(6.2831853f * 60 * i / sr);
}

/* Roda o detector e devolve as notas reconhecidas em texto (" 52 54 55") */
static int real_notes(const float *x, int len, char *seq, int cap)
{
    Guitar g; EventQueue q; evq_init(&q);
    guitar_init(&g, SR, &q); guitar_reset(&g);
    int ons = 0; seq[0] = 0;
    for (int pos = 0; pos + PITCH_HOP <= len; pos += PITCH_HOP) {
        guitar_process_hop(&g, x + pos);
        Event e;
        while (evq_pop(&q, &e)) if (e.type == EV_NOTE_ON) {
            char t[8]; snprintf(t, sizeof t, " %d", e.note);
            if ((int)(strlen(seq) + strlen(t)) < cap) strcat(seq, t);
            ons++;
        }
    }
    guitar_free(&g);
    return ons;
}

/* Cordas deixadas soar: conta quantas notas saíram certas (uma vez, na sua
   vez) e quantas a mais ou erradas */
static void let_ring_case(const char *label, const float *x, int len, const int *starts, const int *notes, int nn, int min_ok, int max_extra)
{
    Guitar g; EventQueue q; evq_init(&q);
    guitar_init(&g, SR, &q); guitar_reset(&g);
    int got[16] = {0}, ok = 0, extra = 0;
    char seq[400] = "";
    for (int pos = 0; pos + PITCH_HOP <= len; pos += PITCH_HOP) {
        guitar_process_hop(&g, x + pos);
        Event e;
        while (evq_pop(&q, &e)) if (e.type == EV_NOTE_ON) {
            int k = -1;
            for (int i = 0; i < nn; i++) if (pos >= starts[i] && (i == nn - 1 || pos < starts[i + 1])) k = i;
            char t[8]; snprintf(t, sizeof t, " %d", e.note);
            if ((int)(strlen(seq) + strlen(t)) < (int)sizeof seq) strcat(seq, t);
            if (k >= 0 && e.note == notes[k] && !got[k]) { got[k] = 1; ok++; } else extra++;
        }
    }
    guitar_free(&g);
    int pass = ok >= min_ok && extra <= max_extra;
    printf("  %-44s %s  certas %d/%d, a mais %d  notas:%s\n", label, pass ? "ok  " : "ERRO", ok, nn, extra, seq);
    CHECK(pass, "cordas deixadas soar: notas faltando ou a mais");
}

static void real_case(const char *label, const float *x, int len, const char *expected)
{
    char seq[400];
    real_notes(x, len, seq, sizeof seq);
    int ok = !strcmp(seq, expected);
    printf("  %-44s %s  notas:%s\n", label, ok ? "ok  " : "ERRO", seq);
    CHECK(ok, "notas diferentes do esperado");
}

static void test_real_guitar(void)
{
    printf("Teste 1c: guitarra realista (harmônicos desafinados, cordas vibrando por simpatia, zumbido)\n");
    params_init();
    rg_seed = 12345;
    int len = SR * 9;
    float *x = calloc(len, sizeof(float));
    char ex[400] = "";
    const int notes[] = {40, 43, 45, 47, 50, 52, 55, 57, 59, 62, 64, 67, 69, 72, 76, 79};
    for (int i = 0; i < 16; i++) {
        rg_string(x, len, (int)((0.2f + i * 0.5f) * SR), notes[i], 0.25f, 0.48f, SR, 0.13f + 0.05f * (i % 3));
        char t[8]; snprintf(t, sizeof t, " %d", notes[i]); strcat(ex, t);
    }
    rg_background(x, len, SR, 0.002f, 0.004f);
    real_case("16 notas soltas, uma por palhetada", x, len, ex);

    for (int note = 40; note <= 64; note += 12) {
        memset(x, 0, len * sizeof(float));
        ex[0] = 0;
        for (int k = 0; k < 6; k++) {
            rg_string(x, len, (int)((0.1f + k * 0.15f) * SR), note, 0.22f, k == 5 ? 0.5f : 0.165f, SR, 0.15f);
            char t[8]; snprintf(t, sizeof t, " %d", note); strcat(ex, t);
        }
        rg_background(x, len, SR, 0.002f, 0.002f);
        char lab[64]; snprintf(lab, sizeof lab, "nota %d palhetada 6x seguidas", note);
        real_case(lab, x, len, ex);
    }

    memset(x, 0, len * sizeof(float));
    const int alt[8] = {52, 55, 52, 55, 57, 55, 52, 50};
    ex[0] = 0;
    for (int k = 0; k < 8; k++) {
        rg_string(x, len, (int)((0.1f + k * 0.12f) * SR), alt[k], 0.22f, 0.12f, SR, 0.15f);
        char t[8]; snprintf(t, sizeof t, " %d", alt[k]); strcat(ex, t);
    }
    rg_background(x, len, SR, 0.002f, 0.002f);
    real_case("frase rápida (120 ms por nota)", x, len, ex);

    memset(x, 0, len * sizeof(float));
    {
        float f0 = rg_hz(57), ph = 0;
        int s0 = (int)(0.1f * SR);
        for (int i = 0; i < SR * 2; i++) {
            float t = i / (float)SR;
            float f = f0 * powf(2, 0.3f / 12 * sinf(6.2831853f * 5.5f * t) * fminf(1, t / 0.3f));
            ph += 6.2831853f * f / SR;
            x[s0 + i] = 0.2f * expf(-1.2f * t) * (sinf(ph) + 0.5f * sinf(2 * ph) + 0.3f * sinf(3 * ph) + 0.2f * sinf(4 * ph));
        }
        for (int i = 0; i < 200; i++) x[s0 + i] += 0.1f * rg_rand() * (1 - i / 200.0f);
    }
    rg_background(x, len, SR, 0.002f, 0.002f);
    real_case("vibrato largo (+-30 cents) e corda abafada", x, len, " 57");

    memset(x, 0, len * sizeof(float));
    {
        float ph = 0;
        int s0 = (int)(0.1f * SR);
        const int hn[3] = {52, 54, 55};
        for (int i = 0; i < (int)(1.2f * SR); i++) {
            float t = i / (float)SR;
            int k = t < 0.3f ? 0 : (t < 0.6f ? 1 : 2);
            ph += 6.2831853f * rg_hz(hn[k]) / SR;
            x[s0 + i] = 0.2f * expf(-1.0f * t) * (sinf(ph) + 0.6f * sinf(2 * ph) + 0.3f * sinf(3 * ph));
        }
        for (int i = 0; i < 200; i++) x[s0 + i] += 0.1f * rg_rand() * (1 - i / 200.0f);
    }
    rg_background(x, len, SR, 0.002f, 0.002f);
    real_case("hammer-on (52 -> 54 -> 55 sem palhetar)", x, len, " 52 54 55");

    /* cordas deixadas soar: as notas anteriores continuam vibrando por baixo
       da nova (o caso da gravação real). Cada nota tem que sair uma vez, sem
       "sambar" entre a nova e as que ainda soam. */
    {
        const int open[6] = {40, 45, 50, 55, 59, 64};
        const int arp[12] = {40, 47, 52, 55, 59, 64, 45, 52, 57, 60, 64, 69};
        int st[12];
        memset(x, 0, len * sizeof(float));
        rg_seed = 3;
        for (int i = 0; i < 6; i++) { st[i] = (int)((0.3f + i * 1.1f) * SR); rg_string(x, len, st[i], open[i], 0.22f * (0.7f + 0.3f * (i % 2)), 3.0f, SR, 0.15f); }
        rg_background(x, len, SR, 0.001f, 0.0f);
        let_ring_case("6 cordas soltas deixando soar", x, len, st, open, 6, 6, 0);
        memset(x, 0, len * sizeof(float));
        for (int i = 0; i < 12; i++) { st[i] = (int)((0.3f + i * 0.45f) * SR); rg_string(x, len, st[i], arp[i], 0.2f * (0.7f + 0.3f * (i % 2)), 2.5f, SR, 0.15f); }
        rg_background(x, len, SR, 0.001f, 0.0f);
        let_ring_case("arpejo deixando soar (0,45 s por nota)", x, len, st, arp, 12, 10, 1);
    }

    /* zumbido forte acima do gate (gate baixo): sem ataque, não vira nota */
    memset(x, 0, len * sizeof(float));
    for (int i = 0; i < SR * 2; i++) {
        float t = i / (float)SR;
        x[i] = 0.006f * (sinf(6.2831853f * 60 * t) + 0.6f * sinf(6.2831853f * 120 * t + 1) + 0.4f * sinf(6.2831853f * 180 * t + 2)) +
               0.001f * rg_rand();
    }
    param_set(P_GTR_GATE, -66);
    real_case("zumbido forte, gate baixo: nenhuma nota", x, len, "");

    /* gate alto: a nota não pode cortar cedo enquanto ainda soa */
    {
        memset(x, 0, len * sizeof(float));
        rg_string(x, len, (int)(0.1f * SR), 52, 0.05f, 1.0f, SR, 0.15f);
        rg_background(x, len, SR, 0.0008f, 0.0006f);
        param_set(P_GTR_GATE, -30);
        Guitar g; EventQueue q; evq_init(&q);
        guitar_init(&g, SR, &q); guitar_reset(&g);
        int on_at = -1, off_at = -1;
        for (int pos = 0; pos + PITCH_HOP <= SR * 2; pos += PITCH_HOP) {
            guitar_process_hop(&g, x + pos);
            Event e;
            while (evq_pop(&q, &e)) {
                if (e.type == EV_NOTE_ON && on_at < 0) on_at = pos;
                if (e.type == EV_NOTE_OFF && on_at >= 0 && off_at < 0) off_at = pos;
            }
        }
        guitar_free(&g);
        float held = (off_at - (int)(0.1f * SR)) / (float)SR;
        printf("  %-44s %s  soou %.2f s de 1,00 s\n", "gate alto: nota não corta cedo", on_at >= 0 && held > 0.85f ? "ok  " : "ERRO", held);
        CHECK(on_at >= 0 && held > 0.85f, "nota cortada cedo com gate alto");
        params_init();
    }

    /* acordes: o detector toca uma nota só; ela não pode ficar trocando */
    memset(x, 0, len * sizeof(float));
    const int chords[6][6] = {{40, 47, 52, 56, 59, 64}, {45, 52, 57, 61, 64, -1}, {50, 57, 62, 66, -1, -1},
                              {43, 47, 50, 55, 59, 67}, {48, 52, 55, 60, 64, -1}, {40, 47, 52, 55, 59, 64}};
    for (int c = 0; c < 6; c++)
        for (int k = 0; k < 6 && chords[c][k] >= 0; k++)
            rg_string(x, len, (int)((0.2f + c * 1.2f) * SR) + k * (int)(0.012f * SR), chords[c][k], 0.15f, 1.15f, SR, 0.15f);
    rg_background(x, len, SR, 0.002f, 0.002f);
    char seq[400];
    int ons = real_notes(x, len, seq, sizeof seq);
    printf("  %-44s %s  notas:%s\n", "6 acordes dedilhados: no máximo 7 notas", ons <= 7 ? "ok  " : "ERRO", seq);
    CHECK(ons <= 7, "acordes trocando de nota");
    free(x);
    params_init();
}

/* Modo direto: o synth segue a onda da corda (direct.c) */
static void test_direct_mode(void)
{
    printf("Teste 1d: modo direto (synth segue a onda da corda)\n");
    static Engine e;
    int len = SR * 12;
    float *x = calloc(len, sizeof(float)), *out = calloc(2 * len, sizeof(float)), *mono = calloc(len, sizeof(float));
    const int notes[] = {40, 43, 45, 47, 50, 52, 55, 57, 59, 62, 64, 67, 69, 72, 76, 79};
    int starts[16];
    rg_seed = 100;
    for (int i = 0; i < 16; i++) {
        starts[i] = (int)((0.2f + i * 0.65f) * SR);
        rg_string(x, len, starts[i], notes[i], 0.25f, 0.4f, SR, 0.13f + 0.05f * (i % 3));
    }
    rg_background(x, len, SR, 0.002f, 0.012f); /* cordas ressoando forte */

    engine_init(&e, SR);
    params_init();
    param_set(P_INPUT_MODE, 2); param_set(P_GTR_DIRECT, 1); param_set(P_GTR_BLEND, 0); param_set(P_REV_ON, 0);
    param_set(P_OSC_MIX, 0); param_set(P_OSC1_WAVE, 2); param_set(P_CUTOFF, 5000); param_set(P_MOD0_AMT, 0);
    param_set(P_SUSTAIN, 1); param_set(P_RELEASE, 0.05f);
    params_smooth_snap();
    for (int pos = 0; pos + 64 <= len; pos += 64) engine_process(&e, x + pos, 1, out + 2 * pos, 64);
    for (int i = 0; i < len; i++) mono[i] = out[2 * i];
    engine_free(&e);

    /* altura ouvida a cada 1,3 ms (últimos 30 ms da saída) */
    Yin y;
    yin_init(&y, SR, 1440, 70, 2000, 0.15f);
    long wrong = 0, tot = 0;
    double sound_sum = 0;
    int sounded = 0, finite = 1;
    for (int k = 0; k < 16; k++) {
        int s0 = starts[k], sound = -1;
        for (int t = s0; t < s0 + (int)(0.05f * SR); t++) if (fabsf(mono[t]) > 0.01f) { sound = t; break; }
        if (sound >= 0) { sounded++; sound_sum += (sound - s0) * 1000.0 / SR; }
        for (int t = s0 + 64; t < s0 + (int)(0.4f * SR) - 1440; t += 64) {
            float c, hz = yin_detect(&y, mono + t - 1440 + 1, &c);
            int ok = hz > 0 && fabsf(69 + 12 * log2f(hz / 440) - notes[k]) < 0.5f;
            tot++;
            wrong += hz > 0 && c > 0.8f && !ok;
        }
    }
    for (int i = 0; i < len; i++) if (!isfinite(mono[i])) finite = 0;
    /* silêncio entre as notas: só ressonância e zumbido, sem palhetada */
    float quiet = 0;
    for (int k = 0; k < 15; k++)
        for (int t = starts[k] + (int)(0.5f * SR); t < starts[k + 1] - 200; t++) {
            if (getenv("DBG1D") && fabsf(mono[t]) > 0.01f && fabsf(mono[t]) > quiet) printf("    depois da nota %d, aos %.0f ms: %.3f\n", notes[k], (t - starts[k]) * 1000.0 / SR, fabsf(mono[t]));
            quiet = fmaxf(quiet, fabsf(mono[t]));
        }
    yin_free(&y);
    double wrong_pct = 100.0 * wrong / tot;
    printf("  som começa em %.1f ms (média, %d/16 notas) | altura errada audível %.1f%% do tempo | entre as notas: pico %.4f\n",
           sound_sum / (sounded ? sounded : 1), sounded, wrong_pct, quiet);
    CHECK(sounded == 16 && sound_sum / sounded < 3.0, "o som deveria começar logo na palhetada");
    CHECK(wrong_pct < 2.0, "altura errada audível demais no modo direto");
    CHECK(quiet < 0.01f, "ressonância sozinha não deveria fazer som");
    CHECK(finite, "saída inválida (NaN/inf)");

    /* acordes: viram fuzz, mas o som precisa sair e ser válido */
    memset(x, 0, len * sizeof(float));
    const int chord[6] = {40, 47, 52, 56, 59, 64};
    for (int k = 0; k < 6; k++) rg_string(x, len, (int)(0.1f * SR) + k * (int)(0.012f * SR), chord[k], 0.15f, 1.0f, SR, 0.15f);
    engine_init(&e, SR);
    params_init();
    param_set(P_INPUT_MODE, 2); param_set(P_GTR_DIRECT, 1); param_set(P_GTR_BLEND, 0);
    params_smooth_snap();
    float peak = 0;
    for (int pos = 0; pos + 64 <= SR * 2; pos += 64) {
        engine_process(&e, x + pos, 1, out, 64);
        for (int i = 0; i < 128; i++) { if (!isfinite(out[i])) finite = 0; peak = fmaxf(peak, fabsf(out[i])); }
    }
    engine_free(&e);
    printf("  acorde: pico %.2f, saída %s\n", peak, finite ? "válida" : "INVÁLIDA");
    CHECK(peak > 0.05f && finite, "acorde no modo direto sem som ou inválido");
    free(x); free(out); free(mono);
    params_init();
}

static void test_repick(void)
{
    printf("Teste 4: mesma nota palhetada de novo gera nova nota\n");
    Pick  p[] = {{-1, 0.2f, 0}, {50, 0.5f, 0.4f}, {50, 0.5f, 0.4f}, {50, 0.5f, 0.4f}, {-1, 0.5f, 0}};
    int   len;
    float *x = render_guitar(p, 5, &len);
    Timed ev[1024];
    int   n = detect(x, len, ev, 1024), ons = 0, offs = 0;
    for (int k = 0; k < n; k++) {
        ons  += ev[k].ev.type == EV_NOTE_ON && ev[k].ev.note == 50;
        offs += ev[k].ev.type == EV_NOTE_OFF;
    }
    printf("  note-ons %d (esperado 3), note-offs %d (esperado 3)\n", ons, offs);
    CHECK(ons == 3 && offs == 3, "redisparo incorreto");
    free(x);
}

static int finite_and_bounded(const float *x, int n, float lim)
{
    for (int i = 0; i < n; i++) if (!(x[i] == x[i]) || fabsf(x[i]) > lim) return 0;
    return 1;
}

static void test_fx(void)
{
    printf("Teste 5: efeitos estáveis (sem NaN, sem explodir) com os botões no máximo\n");
    static Fx fx;
    fx_init(&fx, SR);
    static float l[SR * 3], r[SR * 3];
    for (int t = 0; t < FX_COUNT; t++) {
        params_init();
        param_set(P_REV_ON, 0);
        param_set(fx_param_on(t), 1);
        /* pior caso: realimentação e mix no máximo */
        param_set(P_DLY_FB, 0.95f); param_set(P_DLY_MIX, 1); param_set(P_PHA_FB, 0.9f);
        param_set(P_REV_SIZE, 1); param_set(P_DIST_DRIVE, 40); param_set(P_CHO_DEPTH, 1);
        params_smooth_snap();
        fx_reset(&fx);
        for (int i = 0; i < SR * 3; i++) {
            float x = i < SR ? 0.8f * sinf(i * 0.05f) + 0.2f * frand() : 0.0f; /* som e depois silêncio */
            l[i] = r[i] = x;
        }
        for (int i = 0; i < SR * 3; i += 128) fx_process(&fx, l + i, r + i, 128, 120);
        float tail = 0;
        for (int i = SR * 3 - 4800; i < SR * 3; i++) tail = fmaxf(tail, fabsf(l[i]));
        int ok = finite_and_bounded(l, SR * 3, 8.0f) && finite_and_bounded(r, SR * 3, 8.0f);
        printf("  %-10s %s  (cauda após 2 s de silêncio: %.3f)\n", fx_name(t), ok ? "ok" : "INSTÁVEL", tail);
        CHECK(ok, "%s instável", fx_name(t));
    }
    fx_free(&fx);
    params_init();
}

/* roda o motor com a guitarra x (mono) e devolve a saída esquerda */
static void run_engine_gtr(const float *x, int len, float *outl)
{
    static Engine e;
    static float out[2 * 64];
    engine_init(&e, SR);
    for (int pos = 0; pos + 64 <= len; pos += 64) {
        engine_process(&e, x + pos, 1, out, 64);
        for (int i = 0; i < 64; i++) outl[pos + i] = out[2 * i];
    }
    engine_free(&e);
}

static void test_guitar_fx(void)
{
    printf("Teste 5c: efeitos da guitarra (guitarra + synth)\n");
    int len = SR * 3;
    float *x = calloc(len, sizeof(float)), *a = calloc(len, sizeof(float)), *b = calloc(len, sizeof(float));
    rg_seed = 7;
    const int start = SR / 5;
    rg_string(x, len, start, 45, 0.18f, 2.0f, SR, 0.25f);  /* pico parecido com o de uma guitarra de verdade */
    rg_string(x, len, start + SR, 52, 0.18f, 1.0f, SR, 0.25f);
    float in_peak = 0;
    for (int i = 0; i < len; i++) in_peak = fmaxf(in_peak, fabsf(x[i]));

    /* só synth: os efeitos da guitarra não entram */
    params_init(); param_set(P_GTR_AUTO, 0); /* nível manual: volumes exatos */
    param_set(P_INPUT_MODE, 2); param_set(P_GTR_BLEND, 0);
    params_smooth_snap();
    run_engine_gtr(x, len, a);
    params_init(); param_set(P_GTR_AUTO, 0); /* nível manual: volumes exatos */
    param_set(P_INPUT_MODE, 2); param_set(P_GTR_BLEND, 0);
    param_set(P_GFX_AMP_ON, 1); param_set(P_GFX_DLY_ON, 1); param_set(P_GFX_REV_ON, 1);
    params_smooth_snap();
    run_engine_gtr(x, len, b);
    float d = 0;
    for (int i = 0; i < len; i++) d = fmaxf(d, fabsf(a[i] - b[i]));
    printf("  só synth: diferença com os efeitos da guitarra ligados %.6f\n", d);
    CHECK(d < 1e-6f, "em \"só synth\" a guitarra não deveria aparecer");

    /* só guitarra, efeitos desligados: a guitarra sai limpa, sem atraso */
    params_init(); param_set(P_GTR_AUTO, 0); /* nível manual: volumes exatos */
    param_set(P_INPUT_MODE, 2); param_set(P_GTR_BLEND, 1);
    params_smooth_snap();
    run_engine_gtr(x, len, a);
    float master = param_get(P_MASTER);
    d = 0;
    for (int i = 0; i < len; i++) d = fmaxf(d, fabsf(a[i] - x[i] * master));
    printf("  só guitarra, sem efeitos: diferença com a guitarra limpa %.6f\n", d);
    CHECK(d < 1e-5f, "sem efeitos, a guitarra deveria sair limpa e sem atraso");

    /* cada tipo de amp: volume parecido com o da guitarra limpa, sem atraso */
    static const char *types[] = {"Limpo", "Crunch", "Lead", "Fuzz"};
    for (int t = 0; t < 4; t++) {
        params_init(); param_set(P_GTR_AUTO, 0); /* nível manual: volumes exatos */
        param_set(P_INPUT_MODE, 2); param_set(P_GTR_BLEND, 1);
        param_set(P_GFX_AMP_ON, 1); param_set(P_GFX_AMP_TYPE, (float)t); param_set(P_GFX_DYN_ON, 1); param_set(P_GFX_GATE, -70);
        params_smooth_snap();
        run_engine_gtr(x, len, a);
        float pk = 0, rms_in = 0, rms_out = 0;
        int finite = 1, onset = -1;
        double mean = 0;
        for (int i = 0; i < len; i++) {
            if (!isfinite(a[i])) finite = 0;
            pk = fmaxf(pk, fabsf(a[i]));
            mean += a[i];
            if (onset < 0 && fabsf(a[i]) > 0.02f) onset = i;
        }
        for (int i = start; i < start + SR / 2; i++) { rms_in += x[i] * x[i]; rms_out += a[i] * a[i]; }
        float rel = 10.0f * log10f(rms_out / rms_in);
        float late = (onset - start) * 1000.0f / SR;
        printf("  amp %-6s pico %.2f (entrada %.2f), volume %+5.1f dB da limpa, som começa em %.2f ms, média %.4f\n",
               types[t], pk, in_peak, rel, late, mean / len);
        CHECK(finite && pk > 0.08f && pk <= 1.0f, "amp %s: volume fora do normal", types[t]);
        CHECK(rel > -9 && rel < 12, "amp %s: volume muito diferente da guitarra limpa", types[t]);
        CHECK(late < 1.0f, "amp %s: o som deveria começar na palhetada", types[t]);
        CHECK(fabs(mean / len) < 0.01, "amp %s: nível contínuo (DC) na saída", types[t]);
    }

    /* tudo no máximo: estável, e a cauda acaba */
    static GtrFx g;
    gtrfx_init(&g, SR);
    params_init(); param_set(P_GTR_AUTO, 0); /* nível manual: volumes exatos */
    param_set(P_GFX_DYN_ON, 1); param_set(P_GFX_COMP, 1); param_set(P_GFX_AMP_ON, 1); param_set(P_GFX_AMP_TYPE, 3);
    param_set(P_GFX_AMP_GAIN, 1); param_set(P_GFX_AMP_BASS, 12); param_set(P_GFX_AMP_MID, 12); param_set(P_GFX_AMP_TREBLE, 12);
    param_set(P_GFX_AMP_VOL, 12); param_set(P_GFX_MOD_ON, 1); param_set(P_GFX_MOD_DEPTH, 1); param_set(P_GFX_MOD_MIX, 1);
    param_set(P_GFX_DLY_ON, 1); param_set(P_GFX_DLY_FB, 0.95f); param_set(P_GFX_DLY_MIX, 1);
    param_set(P_GFX_REV_ON, 1); param_set(P_GFX_REV_SIZE, 1); param_set(P_GFX_REV_MIX, 1);
    int ok = 1;
    for (int type = 0; type < 3; type++) {
        param_set(P_GFX_MOD_TYPE, (float)type);
        params_smooth_snap();
        gtrfx_reset(&g);
        static float l[64], r[64], in[64];
        float worst = 0;
        for (int pos = 0; pos < SR * 4; pos += 64) {
            for (int i = 0; i < 64; i++) in[i] = pos + i < SR ? 0.9f * sinf((pos + i) * 0.03f) : 0.0f;
            gtrfx_process(&g, in, l, r, 64, 120);
            for (int i = 0; i < 64; i++) {
                if (!isfinite(l[i]) || !isfinite(r[i])) ok = 0;
                worst = fmaxf(worst, fmaxf(fabsf(l[i]), fabsf(r[i])));
            }
        }
        printf("  tudo no máximo (modulação %d): pico %.2f\n", type, worst);
        if (worst > 40.0f) ok = 0;
    }
    CHECK(ok, "efeitos da guitarra instáveis no máximo");

    /* gate de ruído: chiado abaixo do limite some; a nota passa */
    params_init(); param_set(P_GTR_AUTO, 0); /* nível manual: volumes exatos */
    param_set(P_GFX_DYN_ON, 1); param_set(P_GFX_GATE, -50); param_set(P_GFX_COMP, 0);
    params_smooth_snap();
    gtrfx_reset(&g);
    float noise_out = 0, note_out = 0;
    static float l[64], r[64], in[64];
    for (int pos = 0; pos < SR * 2; pos += 64) {
        for (int i = 0; i < 64; i++) {
            int t = pos + i;
            in[i] = 0.0003f * frand() + (t >= SR ? 0.2f * sinf(t * 0.04f) : 0.0f); /* -70 dB de chiado; depois uma nota */
        }
        gtrfx_process(&g, in, l, r, 64, 120);
        for (int i = 0; i < 64; i++) {
            int t = pos + i;
            if (t > SR / 2 && t < SR) noise_out = fmaxf(noise_out, fabsf(l[i]));
            if (t > SR + SR / 10) note_out = fmaxf(note_out, fabsf(l[i]));
        }
    }
    printf("  gate a -50 dB: chiado %.0f dB na saída, nota %.0f dB\n", 20 * log10f(noise_out + 1e-9f), 20 * log10f(note_out + 1e-9f));
    CHECK(noise_out < 0.0001f && note_out > 0.1f, "gate de ruído não fecha no chiado ou corta a nota");
    gtrfx_free(&g);
    free(x); free(a); free(b);
    params_init(); param_set(P_GTR_AUTO, 0); /* nível manual: volumes exatos */
}

/* lista de eventos de nota da análise da guitarra para um sinal */
static int gtr_events(const float *x, int len, Event *ev, int max)
{
    static Guitar g;
    EventQueue q;
    evq_init(&q);
    guitar_init(&g, SR, &q);
    guitar_reset(&g);
    int n = 0;
    Event e;
    for (int p = 0; p + PITCH_HOP <= len; p += PITCH_HOP) {
        guitar_process_hop(&g, x + p);
        while (evq_pop(&q, &e))
            if ((e.type == EV_NOTE_ON || e.type == EV_NOTE_OFF) && n < max) ev[n++] = e;
    }
    guitar_free(&g);
    return n;
}

static void test_gain_and_bends(void)
{
    printf("Teste 5d: ganho não muda a detecção; synth firme ao abafar a corda\n");
    /* 1. subir o ganho (para empurrar os pedais) não pode criar notas: o
          gate é medido no nível que chega da interface */
    int len = SR * 4;
    float *x = calloc(len, sizeof(float));
    rg_seed = 99;
    int notes[] = {40, 52, 55, 59, 64, 67};
    for (int k = 0; k < 6; k++) rg_string(x, len, SR / 4 + k * SR / 2, notes[k], 0.03f, 0.45f, SR, 0.2f);
    rg_background(x, len, SR, 0.0004f, 0.0006f);
    static Event a[256], b[256];
    params_init();
    param_set(P_GTR_GATE, -60); param_set(P_GTR_GAIN, 1);
    params_smooth_snap();
    int na = gtr_events(x, len, a, 256);
    param_set(P_GTR_GAIN, 6);
    params_smooth_snap();
    int nb = gtr_events(x, len, b, 256);
    int same = na == nb;
    for (int i = 0; same && i < na; i++) same = a[i].type == b[i].type && a[i].note == b[i].note;
    printf("  ganho 1x: %d eventos, ganho 6x: %d eventos, %s\n", na, nb, same ? "iguais" : "DIFERENTES");
    CHECK(same, "o ganho mudou as notas detectadas");

    /* 2. corda abafada: a afinação sobe enquanto o volume despenca; o
          synth (bends seguidos) não pode subir junto */
    memset(x, 0, sizeof(float) * len);
    float f0 = rg_hz(64), ph = 0;
    int mute = SR + SR / 2, end = mute + SR / 20;
    for (int i = SR / 4; i < end; i++) {
        float t = (i - SR / 4) / (float)SR, amp = 0.1f * expf(-1.5f * t), cents = 0;
        if (i >= mute) { float u = (i - mute) / (float)(end - mute); amp *= powf(10.0f, -2.5f * u); cents = 45.0f * u; }
        ph += 6.2831853f * f0 * powf(2.0f, cents / 1200.0f) / SR;
        x[i] = amp * (sinf(ph) + 0.4f * sinf(2 * ph) + 0.2f * sinf(3 * ph));
    }
    static Guitar g;
    EventQueue q;
    evq_init(&q);
    params_init();
    param_set(P_GTR_GATE, -60);
    params_smooth_snap();
    guitar_init(&g, SR, &q);
    guitar_reset(&g);
    float worst = 0, worst_attack = 0;
    int on_at = -1;
    Event e;
    for (int p = 0; p + PITCH_HOP <= len; p += PITCH_HOP) {
        guitar_process_hop(&g, x + p);
        while (evq_pop(&q, &e)) {
            if (e.type == EV_NOTE_ON) { on_at = p; worst_attack = fmaxf(worst_attack, fabsf(e.value - e.note) * 100); }
            if (e.type == EV_PITCH_TRACK) {
                float c = fabsf(e.value - e.note) * 100;
                if (p >= mute) worst = fmaxf(worst, c);
                else if (on_at >= 0 && p < on_at + SR / 10) worst_attack = fmaxf(worst_attack, c);
            }
        }
    }
    guitar_free(&g);
    printf("  desvio mandado ao synth: no ataque até %.1f cents, abafando até %.1f cents (a corda subiu 45)\n", worst_attack, worst);
    CHECK(worst < 10.0f, "o synth subiu junto com a corda abafada");
    CHECK(worst_attack < 10.0f, "o synth começou fora da nota");
    free(x);
    params_init();
}

/* Nível automático da guitarra: interface baixa (-25 dBFS) ou alta (-3 dBFS),
   a palhetada forte chega aos pedais perto do mesmo nível; no silêncio o
   ruído não sobe */
/* Pedal de drive: com Nível 0 dB o volume fica perto do pedal desligado
   (no máximo, o sustain da distorção sobe a média um pouco),
   e a distorção aparece (o pico cai em relação ao RMS: a onda achata).
   Boost no máximo antes do amp Crunch deixa o amp distorcer mais. */
static float od_run(int od_on, int od_type, float drive, int amp_on, float *crest)
{
    int len = SR * 4;
    float *x = calloc(len, sizeof(float)), *o = calloc(len, sizeof(float));
    rg_seed = 7;
    for (int t = 0; t < 4; t++) rg_string(x, len, t * SR, 45 + 5 * t, 0.18f, 1.0f, SR, 0.25f);
    float pk = 0;
    for (int i = 0; i < len; i++) pk = fmaxf(pk, fabsf(x[i]));
    for (int i = 0; i < len; i++) x[i] *= 0.35f / pk;
    params_init();
    param_set(P_INPUT_MODE, 2); param_set(P_GTR_BLEND, 1); param_set(P_MASTER, 1);
    param_set(P_GTR_AUTO, 0); param_set(P_GTR_GAIN, 1);
    param_set(P_GFX_DYN_ON, 0); param_set(P_GFX_MOD_ON, 0); param_set(P_GFX_DLY_ON, 0); param_set(P_GFX_REV_ON, 0);
    param_set(P_GFX_AMP_ON, (float)amp_on); param_set(P_GFX_AMP_TYPE, 1); param_set(P_GFX_AMP_GAIN, 0.3f);
    param_set(P_GFX_OD_ON, (float)od_on); param_set(P_GFX_OD_TYPE, (float)od_type); param_set(P_GFX_OD_DRIVE, drive);
    params_smooth_snap();
    run_engine_gtr(x, len, o);
    double e = 0; float p2 = 0;
    for (int i = SR / 2; i < len; i++) { e += (double)o[i] * o[i]; p2 = fmaxf(p2, fabsf(o[i])); }
    float rms = (float)sqrt(e / (len - SR / 2));
    if (crest) *crest = 20.0f * log10f(p2 / fmaxf(rms, 1e-9f));
    free(x); free(o);
    return rms;
}

static void test_overdrive(void)
{
    printf("Teste 5h: pedal de drive/boost\n");
    float c_off, c_on, c_hi;
    float r_off = od_run(0, 0, 0.5f, 0, &c_off);
    float r_on = od_run(1, 0, 0.5f, 0, &c_on);
    float r_hi = od_run(1, 0, 1.0f, 0, &c_hi);
    float lv = 20.0f * log10f(r_on / r_off), lv_hi = 20.0f * log10f(r_hi / r_off);
    int ok = fabsf(lv) < 3.0f && lv_hi < 7.0f && lv_hi > -3.0f && c_on < c_off - 3.0f && c_hi < c_on;
    printf("  overdrive: volume %+.1f dB (drive 50%%), %+.1f dB (100%%); pico/RMS %.1f -> %.1f -> %.1f dB %s\n",
           lv, lv_hi, c_off, c_on, c_hi, ok ? "ok" : "ERRO");
    CHECK(ok, "overdrive: volume ou distorção fora do esperado");
    float ca, cb;
    od_run(0, 1, 1.0f, 1, &ca);
    od_run(1, 1, 1.0f, 1, &cb);
    ok = cb < ca - 1.0f;
    printf("  boost +20 dB antes do Crunch: pico/RMS %.1f -> %.1f dB (mais distorção) %s\n", ca, cb, ok ? "ok" : "ERRO");
    CHECK(ok, "boost não fez o amp distorcer mais");
}

/* Caixa por IR. Para cada caixa que vem com o programa: o volume fica
   perto da caixa clássica (filtros). A reamostragem mantém a resposta.
   Sua IR: um .wav (44,1 kHz, 24 bits, estéreo, com silêncio no começo) na
   pasta de dados é lido ao iniciar e soa igual à mesma IR embutida. */
static float cab_run(int type, float *o_copy)
{
    int len = SR * 2;
    float *x = calloc(len, sizeof(float)), *o = calloc(len, sizeof(float));
    rg_seed = 3;
    rg_string(x, len, SR / 10, 45, 0.18f, 1.0f, SR, 0.25f);
    rg_string(x, len, SR, 57, 0.18f, 1.0f, SR, 0.25f);
    params_init();
    param_set(P_INPUT_MODE, 2); param_set(P_GTR_BLEND, 1); param_set(P_MASTER, 1);
    param_set(P_GFX_DYN_ON, 0); param_set(P_GFX_MOD_ON, 0); param_set(P_GFX_DLY_ON, 0); param_set(P_GFX_REV_ON, 0);
    param_set(P_GFX_AMP_ON, 1); param_set(P_GFX_AMP_TYPE, 1); param_set(P_GFX_CAB, 1);
    param_set(P_GFX_CAB_TYPE, (float)type);
    params_smooth_snap();
    run_engine_gtr(x, len, o);
    double e = 0;
    int bad = 0;
    for (int i = 0; i < len; i++) { e += (double)o[i] * o[i]; if (!isfinite(o[i])) bad = 1; }
    if (o_copy) memcpy(o_copy, o, sizeof(float) * len);
    free(x); free(o);
    return bad ? -1.0f : (float)sqrt(e / len);
}

static double resp_db(const float *h, int n, double f, double sr)
{
    double re = 0, im = 0;
    for (int k = 0; k < n; k++) { re += h[k] * cos(2 * M_PI * f * k / sr); im -= h[k] * sin(2 * M_PI * f * k / sr); }
    return 10 * log10(re * re + im * im + 1e-20);
}

static void wav24_write(const char *path, const float *v, int n, int rate)
{
    FILE *f = fopen(path, "wb");
    if (!f) return;
    unsigned data = (unsigned)n * 6;
    unsigned char h[44] = {'R','I','F','F'};
    unsigned riff = 36 + data;
    memcpy(h + 4, &riff, 4); memcpy(h + 8, "WAVEfmt ", 8);
    unsigned v16 = 16; memcpy(h + 16, &v16, 4);
    h[20] = 1; h[22] = 2;
    memcpy(h + 24, &rate, 4);
    unsigned br = (unsigned)rate * 6; memcpy(h + 28, &br, 4);
    h[32] = 6; h[34] = 24;
    memcpy(h + 36, "data", 4); memcpy(h + 40, &data, 4);
    fwrite(h, 1, 44, f);
    for (int i = 0; i < n; i++) {
        int q = (int)lrintf(v[i] * 8388607.0f);
        unsigned char b[6] = {(unsigned char)q, (unsigned char)(q >> 8), (unsigned char)(q >> 16), 0, 0, 0}; /* direita em silêncio */
        fwrite(b, 1, 6, f);
    }
    fclose(f);
}

static void test_cab_ir(void)
{
    printf("Teste 5i: caixa por IR\n");
    char dir[256];
    const char *tmp = getenv("TMPDIR");
    if (!tmp) tmp = getenv("TEMP");
    if (!tmp) tmp = getenv("TMP");
    if (!tmp) tmp = ".";
    snprintf(dir, sizeof dir, "%s/vsynth_teste_ir", tmp);
#ifdef _WIN32
    _putenv_s("VSYNTH_DADOS", dir);
#else
    setenv("VSYNTH_DADOS", dir, 1);
#endif
    char path[400];
    user_ir_path(path, sizeof path);
    remove(path);

    /* reamostragem: 48 -> 44,1 e 96 kHz mantém a resposta até 8 kHz */
    static float r44[GTRFX_IR_MAX], r96[GTRFX_IR_MAX];
    const CabIr *c = &CAB_IRS[0];
    int n44 = gtrfx_resample_ir(c->v, c->len, 48000, r44, GTRFX_IR_MAX, 44100);
    int n96 = gtrfx_resample_ir(c->v, c->len, 48000, r96, GTRFX_IR_MAX, 96000);
    double worst = 0;
    for (double f = 100; f <= 8000; f *= 1.25) {
        double a = resp_db(c->v, c->len, f, 48000);
        worst = fmax(worst, fabs(resp_db(r44, n44, f, 44100) - a));
        worst = fmax(worst, fabs(resp_db(r96, n96, f, 96000) - a));
    }
    int ok = worst < 0.5;
    printf("  reamostragem 48 -> 44,1 / 96 kHz: maior diferença até 8 kHz %.2f dB %s\n", worst, ok ? "ok" : "ERRO");
    CHECK(ok, "reamostragem da IR mudou a resposta");

    static const char *NAMES[] = {"Clássica", "4x12", "Twin", "AC30", "Bassman", "Marshall", "Mesa", "1x12"};
    float ref = cab_run(0, NULL);
    printf("  volume em relação à clássica:");
    ok = ref > 0;
    for (int t = 1; t <= CAB_IR_COUNT; t++) {
        float r = cab_run(t, NULL);
        float db = r > 0 ? 20.0f * log10f(r / ref) : -99.0f;
        printf(" %s %+.1f", NAMES[t], db);
        ok &= r > 0 && fabsf(db) < 4.0f;
    }
    printf(" dB %s\n", ok ? "ok" : "ERRO");
    CHECK(ok, "alguma caixa por IR com volume muito diferente (ou NaN)");

    /* Sua IR: a AC30 gravada em 44,1 kHz/24 bits com 120 amostras de silêncio */
    static float w[GTRFX_IR_MAX + 200];
    int nw = gtrfx_resample_ir(CAB_IRS[2].v, CAB_IRS[2].len, 48000, w + 120, GTRFX_IR_MAX, 44100);
    memset(w, 0, 120 * sizeof(float));
    for (int i = 120; i < 120 + nw; i++) w[i] *= 0.3f; /* outro volume: é igualado ao carregar */
    wav24_write(path, w, 120 + nw, 44100);
    FILE *chk = fopen(path, "rb");
    CHECK(chk != NULL, "não deu para gravar o .wav de teste na pasta de dados");
    if (chk) fclose(chk);
    int len = SR * 2;
    float *a = calloc(len, sizeof(float)), *b = calloc(len, sizeof(float));
    cab_run(3, a);
    cab_run(8, b);
    /* o corte do silêncio deixa 8 amostras antes do som: procura o atraso */
    double snr = -99;
    int lag_best = 0;
    for (int lag = 0; lag <= 16; lag++) {
        double ea = 0, ed = 0;
        for (int i = 0; i + lag < len; i++) { ea += (double)a[i] * a[i]; ed += (double)(a[i] - b[i + lag]) * (a[i] - b[i + lag]); }
        double v = 10 * log10(ea / fmax(ed, 1e-20));
        if (v > snr) { snr = v; lag_best = lag; }
    }
    ok = snr > 25 && lag_best <= 10;
    printf("  sua IR (.wav 44,1 kHz 24 bits, silêncio no começo) = AC30 embutida: diferença %.0f dB abaixo, atraso %d amostras %s\n",
           snr, lag_best, ok ? "ok" : "ERRO");
    CHECK(ok, "IR do usuário não soou como a mesma IR embutida");
    free(a); free(b);

    /* outra janela (app ou outro plugin) troca o arquivo: quem está aberto percebe */
    static GtrFx gx;
    gtrfx_init(&gx, SR);
    int ok2 = gtrfx_user_ir_len(&gx) > 0 && gtrfx_user_ir_check(&gx) == 0;
    int before = gtrfx_user_ir_len(&gx);
    wav24_write(path, w, 120 + nw / 2, 44100); /* outra IR (metade do tamanho) */
    ok2 &= gtrfx_user_ir_check(&gx) == 1 && gtrfx_user_ir_len(&gx) != before && gtrfx_user_ir_check(&gx) == 0;
    gtrfx_free(&gx);
    printf("  IR trocada por outra janela é relida %s\n", ok2 ? "ok" : "ERRO");
    CHECK(ok2, "IR trocada no disco não foi relida");
    remove(path);
}

/* roda só os pedais da guitarra (sem amp nem efeitos) num GtrFx próprio */
static void gfx_only(GtrFx *gx, const float *in, float *out, int len, float hint)
{
    static float l[64], r[64];
    for (int p = 0; p < len; p += 64) {
        int m = len - p < 64 ? len - p : 64;
        gx->pitch_hint = hint;
        gtrfx_process(gx, in + p, l, r, m, 120);
        memcpy(out + p, l, sizeof(float) * m);
    }
}

static void gfx_base_params(void)
{
    params_init();
    param_set(P_GTR_AUTO, 0); param_set(P_GTR_GAIN, 1);
    param_set(P_GFX_DYN_ON, 0); param_set(P_GFX_AMP_ON, 0); param_set(P_GFX_MOD_ON, 0);
    param_set(P_GFX_DLY_ON, 0); param_set(P_GFX_REV_ON, 0); param_set(P_GFX_OD_ON, 0);
}

static double band_energy(const float *x, int a, int b, double f)
{
    double re = 0, im = 0;
    for (int i = a; i < b; i++) { re += x[i] * cos(2 * M_PI * f * i / SR); im -= x[i] * sin(2 * M_PI * f * i / SR); }
    return (re * re + im * im) / ((double)(b - a) * (b - a));
}

static double rms_of(const float *x, int a, int b)
{
    double e = 0;
    for (int i = a; i < b; i++) e += (double)x[i] * x[i];
    return sqrt(e / (b - a));
}

static void test_wah(void)
{
    printf("Teste 5j: wah\n");
    static GtrFx gx;
    int len = SR;
    float *x = calloc(len, sizeof(float)), *o = calloc(len, sizeof(float));
    unsigned seed = 1;
    for (int i = 0; i < len; i++) { seed = seed * 1664525u + 1013904223u; x[i] = 0.2f * ((seed >> 9) / 4194304.0f - 1.0f); }
    double heel_lo, heel_hi, toe_lo, toe_hi;
    gfx_base_params();
    param_set(P_GFX_WAH_ON, 1); param_set(P_GFX_WAH_MODE, 2); param_set(P_GFX_WAH_POS, 0);
    params_smooth_snap(); gtrfx_init(&gx, SR); gfx_only(&gx, x, o, len, 0);
    heel_lo = band_energy(o, SR / 4, len, 400); heel_hi = band_energy(o, SR / 4, len, 2400);
    gtrfx_free(&gx);
    param_set(P_GFX_WAH_POS, 1);
    params_smooth_snap(); gtrfx_init(&gx, SR); gfx_only(&gx, x, o, len, 0);
    toe_lo = band_energy(o, SR / 4, len, 400); toe_hi = band_energy(o, SR / 4, len, 2400);
    gtrfx_free(&gx);
    double heel = 10 * log10(heel_lo / heel_hi), toe = 10 * log10(toe_hi / toe_lo);
    int ok = heel > 10 && toe > 10;
    printf("  pedal no calcanhar: 400 Hz %.0f dB acima de 2,4 kHz; na ponta: 2,4 kHz %.0f dB acima de 400 Hz %s\n", heel, toe, ok ? "ok" : "ERRO");
    CHECK(ok, "wah não varre do grave ao agudo");

    /* Auto: abre na palhetada e fecha quando a nota morre; volume parecido com desligado */
    memset(x, 0, len * sizeof(float));
    rg_seed = 5;
    rg_string(x, len, SR / 10, 52, 0.18f, 1.0f, SR, 0.25f);
    float pk = 0;
    for (int i = 0; i < len; i++) pk = fmaxf(pk, fabsf(x[i]));
    for (int i = 0; i < len; i++) x[i] *= 0.35f / pk;
    gfx_base_params();
    param_set(P_GFX_WAH_ON, 1); param_set(P_GFX_WAH_MODE, 0);
    params_smooth_snap(); gtrfx_init(&gx, SR);
    float pos_attack = 0, pos_end = 0;
    static float l[64], r[64];
    for (int p = 0; p + 64 <= len; p += 64) {
        gtrfx_process(&gx, x + p, l, r, 64, 120);
        memcpy(o + p, l, sizeof l);
        if (p > SR / 10 && p < SR / 10 + SR / 20) pos_attack = fmaxf(pos_attack, gtrfx_wah_pos(&gx));
        if (p >= len - 128) pos_end = gtrfx_wah_pos(&gx);
    }
    gtrfx_free(&gx);
    double lv = 20 * log10(rms_of(o, SR / 10, len) / rms_of(x, SR / 10, len));
    ok = pos_attack > 0.5f && pos_end < pos_attack * 0.6f && fabs(lv) < 6;
    printf("  auto: abre até %.0f%% na palhetada, fecha para %.0f%% no fim; volume %+.1f dB %s\n", pos_attack * 100, pos_end * 100, lv, ok ? "ok" : "ERRO");
    CHECK(ok, "wah automático não segue a palhetada (ou volume errado)");
    free(x); free(o);
}

static void test_octave(void)
{
    printf("Teste 5k: oitava e whammy\n");
    static GtrFx gx;
    int len = SR;
    float *x = calloc(len, sizeof(float)), *o = calloc(len, sizeof(float));
    struct { const char *name; int mode; float s2, s1, u1, dry; int wi; float wp; double f_in, f_out; float hint; } C[] = {
        {"-1 oitava (220 -> 110 Hz)", 0, 0, 1, 0, 0, 0, 0, 220, 110, 220},
        {"-2 oitavas (220 -> 55 Hz)", 0, 1, 0, 0, 0, 0, 0, 220, 55, 220},
        {"+1 oitava (220 -> 440 Hz)", 0, 0, 0, 1, 0, 0, 0, 220, 440, 220},
        {"-1 oitava sem saber a nota", 0, 0, 1, 0, 0, 0, 0, 220, 110, 0},
        {"whammy +5ª no fim (220 -> 329,6 Hz)", 1, 0, 0, 0, 0, 2, 1, 220, 329.63, 220},
    };
    int all = 1;
    for (int c = 0; c < 5; c++) {
        for (int i = 0; i < len; i++) x[i] = 0.3f * sinf(2 * M_PI * C[c].f_in * i / SR);
        gfx_base_params();
        param_set(P_GFX_OCT_ON, 1); param_set(P_GFX_OCT_MODE, C[c].mode);
        param_set(P_GFX_OCT_SUB2, C[c].s2); param_set(P_GFX_OCT_SUB1, C[c].s1); param_set(P_GFX_OCT_UP1, C[c].u1); param_set(P_GFX_OCT_DRY, C[c].dry);
        param_set(P_GFX_WHAM_INT, C[c].wi); param_set(P_GFX_WHAM_POS, C[c].wp);
        params_smooth_snap(); gtrfx_init(&gx, SR); gfx_only(&gx, x, o, len, C[c].hint); gtrfx_free(&gx);
        double want = band_energy(o, SR / 4, len, C[c].f_out), orig = band_energy(o, SR / 4, len, C[c].f_in);
        double tot = rms_of(o, SR / 4, len), share = sqrt(2 * want) / fmax(tot, 1e-9);
        double lv = 20 * log10(tot / 0.212);
        int ok = 10 * log10(want / fmax(orig, 1e-12)) > 15 && share > 0.8 && fabs(lv) < 6;
        printf("  %s: nota nova %.0f%% do som, original %.0f dB abaixo, volume %+.1f dB %s\n", C[c].name, share * 100,
               10 * log10(want / fmax(orig, 1e-12)), lv, ok ? "ok" : "ERRO");
        all &= ok;
    }
    CHECK(all, "oitava/whammy não levou a nota para onde devia");

    /* acorde (sol + si): cada nota ganha a sua oitava abaixo */
    for (int i = 0; i < len; i++) x[i] = 0.2f * sinf(2 * M_PI * 196.0 * i / SR) + 0.2f * sinf(2 * M_PI * 246.94 * i / SR);
    gfx_base_params();
    param_set(P_GFX_OCT_ON, 1); param_set(P_GFX_OCT_MODE, 0); param_set(P_GFX_OCT_SUB1, 1); param_set(P_GFX_OCT_DRY, 0);
    param_set(P_GFX_OCT_SUB2, 0); param_set(P_GFX_OCT_UP1, 0);
    params_smooth_snap(); gtrfx_init(&gx, SR); gfx_only(&gx, x, o, len, 0); gtrfx_free(&gx);
    double a = band_energy(o, SR / 4, len, 98.0), b = band_energy(o, SR / 4, len, 123.47), c0 = band_energy(o, SR / 4, len, 196.0);
    int ok = 10 * log10(a / c0) > 10 && 10 * log10(b / c0) > 10;
    printf("  acorde sol+si: 98 e 123 Hz aparecem (%.0f e %.0f dB acima da nota original) %s\n", 10 * log10(a / c0), 10 * log10(b / c0), ok ? "ok" : "ERRO");
    CHECK(ok, "oitava abaixo não funcionou com duas notas");

    /* corda tocada (com harmônicos, decaindo): atraso da voz nova e
       "trepidação" (quanto o volume oscila, em janelas de 50 ms) */
    {
        struct { const char *name; float f1, f2, hint; int sub; float max_ms, max_wob; } P[] = {
            {"-1 oitava, nota conhecida (A3)", 220, 0, 220, 1, 10, 3},
            {"-1 oitava, nota grave (E2)", 82.4f, 0, 82.4f, 1, 10, 3},
            {"-1 oitava, acorde (sol+si)", 196, 246.9f, 0, 1, 15, 3},
        };
        int okp = 1;
        for (int c = 0; c < 3; c++) {
            memset(x, 0, len * sizeof(float));
            for (int k = 0; k < 2; k++) {
                float f = k ? P[c].f2 : P[c].f1;
                if (f <= 0) continue;
                for (int i = SR / 10; i < len; i++) {
                    float t = (i - SR / 10) / (float)SR, e = expf(-t * 1.5f) * fminf(1, (i - SR / 10) / 48.0f), v = 0;
                    for (int hh = 1; hh <= 8; hh++) v += sinf(2 * M_PI * f * hh * t) / (hh * 1.3f);
                    x[i] += 0.4f * e * v;
                }
            }
            gfx_base_params();
            param_set(P_GFX_OCT_ON, 1); param_set(P_GFX_OCT_MODE, 0); param_set(P_GFX_OCT_SUB1, 1); param_set(P_GFX_OCT_DRY, 0);
            param_set(P_GFX_OCT_SUB2, 0); param_set(P_GFX_OCT_UP1, 0);
            params_smooth_snap(); gtrfx_init(&gx, SR); gfx_only(&gx, x, o, len, P[c].hint); gtrfx_free(&gx);
            float px = 0, py = 0;
            for (int i = 0; i < len; i++) { px = fmaxf(px, fabsf(x[i])); py = fmaxf(py, fabsf(o[i])); }
            int ix = 0, iy = 0;
            while (ix < len && fabsf(x[ix]) < 0.2f * px) ix++;
            while (iy < len && fabsf(o[iy]) < 0.2f * py) iy++;
            double ms = (iy - ix) * 1000.0 / SR;
            const int W = 2400, a = SR / 5, nw = (len - a) / W;
            double env[64], wob = 0;
            int cnt = 0;
            for (int k = 0; k < nw; k++) env[k] = rms_of(o, a + k * W, a + (k + 1) * W);
            for (int k = 3; k < nw - 3; k++) {
                double m = 0;
                for (int j = -3; j <= 3; j++) m += env[k + j];
                m /= 7;
                wob += fabs(env[k] - m) / m;
                cnt++;
            }
            wob = 100 * wob / cnt;
            int okc = ms < P[c].max_ms && wob < P[c].max_wob;
            printf("  %s: voz nova %.1f ms depois, trepidação %.1f%% %s\n", P[c].name, ms, wob, okc ? "ok" : "ERRO");
            okp &= okc;
        }
        CHECK(okp, "oitava atrasada ou trepidando");
    }

    /* whammy com o pedal no começo: igual ao som original */
    for (int i = 0; i < len; i++) x[i] = 0.3f * sinf(2 * M_PI * 220.0 * i / SR);
    gfx_base_params();
    param_set(P_GFX_OCT_ON, 1); param_set(P_GFX_OCT_MODE, 1); param_set(P_GFX_WHAM_POS, 0);
    params_smooth_snap(); gtrfx_init(&gx, SR); gfx_only(&gx, x, o, len, 220); gtrfx_free(&gx);
    double d = 0;
    for (int i = 0; i < len; i++) d = fmax(d, fabs(o[i] - x[i]));
    ok = d < 1e-4;
    printf("  whammy com o pedal em 0: som original (diferença %.6f) %s\n", d, ok ? "ok" : "ERRO");
    CHECK(ok, "whammy em 0 mudou o som");
    free(x); free(o);
}

/* ordem dos pedais: todas as ordens vão e voltam do número guardado; a
   ordem muda o som (wah antes ou depois do drive); a de sempre é a 0 */
static void test_pedal_order(void)
{
    printf("Teste 5l: ordem dos pedais\n");
    int ok = 1;
    for (int n = 3; n <= 4; n++) {
        int total = n == 3 ? 6 : 24, seen[24] = {0};
        for (int c = 0; c < total; c++) {
            int o[4];
            gtrfx_order_decode(c, n, o);
            int used = 0;
            for (int i = 0; i < n; i++) used |= 1 << o[i];
            ok &= used == (1 << n) - 1 && gtrfx_order_encode(o, n) == c;
            seen[c] = 1;
        }
        int id[4];
        gtrfx_order_decode(0, n, id);
        for (int i = 0; i < n; i++) ok &= id[i] == i;
        (void)seen;
    }
    printf("  as 24 + 6 ordens vão e voltam do número; a 0 é a de sempre %s\n", ok ? "ok" : "ERRO");
    CHECK(ok, "código das ordens errado");

    static GtrFx gx;
    int len = SR / 2;
    float *x = calloc(len, sizeof(float)), *a = calloc(len, sizeof(float)), *b = calloc(len, sizeof(float));
    rg_seed = 9;
    rg_string(x, len, 1000, 52, 0.18f, 1.0f, SR, 0.25f);
    for (int k = 0; k < 2; k++) {
        gfx_base_params();
        param_set(P_GFX_WAH_ON, 1); param_set(P_GFX_WAH_MODE, 2); param_set(P_GFX_WAH_POS, 0.2f); param_set(P_GFX_WAH_RESO, 1);
        param_set(P_GFX_OD_ON, 1); param_set(P_GFX_OD_DRIVE, 1);
        int o[4] = {GFX_PRE_DYN, GFX_PRE_OCT, k ? GFX_PRE_DRIVE : GFX_PRE_WAH, k ? GFX_PRE_WAH : GFX_PRE_DRIVE};
        param_set(P_GFX_ORDER_PRE, (float)gtrfx_order_encode(o, 4));
        params_smooth_snap(); gtrfx_init(&gx, SR); gfx_only(&gx, x, k ? b : a, len, 0); gtrfx_free(&gx);
    }
    double d = 0, e = 0;
    for (int i = 0; i < len; i++) { d += (double)(a[i] - b[i]) * (a[i] - b[i]); e += (double)a[i] * a[i]; }
    double diff_db = 10 * log10(d / e);
    ok = diff_db > -20;
    printf("  wah antes x depois do drive: som diferente (diferença %.0f dB) %s\n", diff_db, ok ? "ok" : "ERRO");
    CHECK(ok, "trocar a ordem não mudou o som");
    free(x); free(a); free(b);
}

static void test_auto_level(void)
{
    printf("Teste 5g: nível automático da guitarra\n");
    const float levels[2] = {0.056f, 0.7f}; /* picos de -25 e -3 dBFS */
    float outpk[2];
    for (int k = 0; k < 2; k++) {
        int len = SR * 8;
        float *x = calloc(len, sizeof(float)), *o = calloc(len, sizeof(float));
        rg_seed = 11;
        for (int t = 0; t < 8; t++) rg_string(x, len, t * SR, 40 + 5 * (t % 4), 0.18f, 1.0f, SR, 0.25f);
        float pk = 0;
        for (int i = 0; i < len; i++) pk = fmaxf(pk, fabsf(x[i]));
        for (int i = 0; i < len; i++) x[i] *= levels[k] / pk;
        params_init();
        param_set(P_INPUT_MODE, 2); param_set(P_GTR_BLEND, 1); param_set(P_MASTER, 1);
        params_smooth_snap();
        run_engine_gtr(x, len, o);
        float p2 = 0;
        for (int i = SR * 5; i < len; i++) p2 = fmaxf(p2, fabsf(o[i])); /* depois de se acertar */
        outpk[k] = p2;
        free(x); free(o);
    }
    float diff = 20.0f * log10f(outpk[1] / outpk[0]);
    int ok = fabsf(diff) < 3.0f && outpk[0] > 0.15f;
    printf("  entrada -25 dBFS -> pico %.2f; entrada -3 dBFS -> pico %.2f (diferença %.1f dB, era 22 dB) %s\n",
           outpk[0], outpk[1], diff, ok ? "ok" : "ERRO");
    CHECK(ok, "nível automático não igualou interfaces baixa e alta");

    /* só chiado (abaixo do gate) depois de tocar baixo: o ganho não sobe */
    int len = SR * 6;
    float *x = calloc(len, sizeof(float)), *o = calloc(len, sizeof(float));
    rg_seed = 5;
    rg_string(x, len, 0, 45, 0.18f, 1.0f, SR, 0.25f);
    float pk = 0;
    for (int i = 0; i < SR; i++) pk = fmaxf(pk, fabsf(x[i]));
    for (int i = 0; i < len; i++) x[i] *= 0.056f / pk;
    for (int i = SR * 2; i < len; i++) x[i] = 0.0003f * rg_rand(); /* -70 dBFS */
    params_init();
    param_set(P_INPUT_MODE, 2); param_set(P_GTR_BLEND, 1); param_set(P_MASTER, 1);
    params_smooth_snap();
    run_engine_gtr(x, len, o);
    float n1 = 0, n2 = 0;
    for (int i = SR * 3; i < SR * 4; i++) n1 = fmaxf(n1, fabsf(o[i]));
    for (int i = SR * 5; i < len; i++) n2 = fmaxf(n2, fabsf(o[i]));
    ok = n2 <= n1 * 1.05f;
    printf("  chiado depois da nota: %.1f dB e, 2 s depois, %.1f dB (não sobe) %s\n", 20 * log10f(n1 + 1e-9f), 20 * log10f(n2 + 1e-9f), ok ? "ok" : "ERRO");
    CHECK(ok, "nível automático levantou o chiado");
    free(x); free(o);
}

static void test_limiter(void)
{
    printf("Teste 5e: limitador da saída\n");
    static Engine e;
    static float out[2 * 256];
    params_init();
    param_set(P_MASTER, 1.0f); param_set(P_OSC1_WAVE, 1); param_set(P_OSC2_WAVE, 1); param_set(P_CUTOFF, 12000);
    param_set(P_DIST_ON, 1); param_set(P_REV_MIX, 0.8f);
    param_set(P_METRO_ON, 1); param_set(P_METRO_VOL, 1.0f); /* o clique também fica abaixo do teto */
    params_smooth_snap();
    engine_init(&e, SR);
    int chord[] = {48, 52, 55, 60, 64, 67};
    for (int i = 0; i < 6; i++) engine_ui_event(&e, EV_NOTE_ON, chord[i], 127);
    float pk = 0;
    int finite = 1;
    for (int b = 0; b < SR * 3 / 256; b++) {
        engine_process(&e, NULL, 0, out, 256);
        for (int i = 0; i < 512; i++) { if (!isfinite(out[i])) finite = 0; pk = fmaxf(pk, fabsf(out[i])); }
    }
    unsigned lim = atomic_load(&e.diag.limited);
    printf("  acorde de 6 notas no volume máximo, com metrônomo: pico %.3f (limite 0,891), limitador atuou em %u amostras\n", pk, lim);
    CHECK(finite && pk <= 0.8915f, "o limitador deixou passar acima de -1 dBFS");
    CHECK(lim > 0, "o diagnóstico não contou o limitador");
    engine_free(&e);

    /* som baixo: o limitador não mexe */
    params_init();
    param_set(P_MASTER, 0.3f);
    params_smooth_snap();
    engine_init(&e, SR);
    engine_ui_event(&e, EV_NOTE_ON, 60, 60);
    for (int b = 0; b < SR / 256; b++) engine_process(&e, NULL, 0, out, 256);
    printf("  nota baixa: limitador atuou em %u amostras\n", atomic_load(&e.diag.limited));
    CHECK(atomic_load(&e.diag.limited) == 0, "o limitador mexeu num som baixo");
    engine_free(&e);
    params_init();
}

static void test_smoothing(void)
{
    printf("Teste 5b: knobs suavizados (sem degraus)\n");
    params_init();
    params_smooth_snap();
    float coef = 1.0f - expf(-(float)ENGINE_CHUNK / (0.03f * SR));
    param_set(P_CUTOFF, 8000); /* salto de 900 Hz para 8 kHz de uma vez */
    float prev = param_s(P_CUTOFF), max_step = 0, at_30ms = 0;
    int steps_30ms = (int)(0.03f * SR / ENGINE_CHUNK);
    for (int i = 1; i <= 1000; i++) { /* ~0,7 s */
        params_smooth_step(coef);
        float v = param_s(P_CUTOFF);
        float oct = log2f(v / prev); /* passo em oitavas */
        if (oct > max_step) max_step = oct;
        prev = v;
        if (i == steps_30ms) at_30ms = v;
    }
    float frac = log2f(at_30ms / 900.0f) / log2f(8000.0f / 900.0f);
    printf("  maior passo entre pedaços de 32 amostras: %.3f oitava (o salto total é 3,15)\n", max_step);
    printf("  depois de 30 ms já percorreu %.0f%% do caminho; no fim: %.0f Hz\n", frac * 100, prev);
    CHECK(max_step < 0.1f, "passos grandes demais");
    CHECK(frac > 0.55f && frac < 0.75f && fabsf(prev - 8000) < 1, "tempo de suavização errado");
    params_init();
    params_smooth_snap();
}

static double time_reverb_tail(void)
{
    static Fx fx;
    fx_init(&fx, SR);
    params_init();
    param_set(P_REV_ON, 1); param_set(P_REV_SIZE, 1); param_set(P_REV_MIX, 1);
    param_set(P_DLY_ON, 1); param_set(P_DLY_FB, 0.6f);
    params_smooth_snap();
    static float l[256], r[256];
    for (int i = 0; i < 256; i++) l[i] = r[i] = (i % 32 == 0) ? 0.8f : 0.0f;
    fx_process(&fx, l, r, 256, 120);
    clock_t t0 = clock();
    for (int b = 0; b < SR * 40 / 256; b++) { /* 40 s de cauda sumindo no silêncio */
        memset(l, 0, sizeof l); memset(r, 0, sizeof r);
        fx_process(&fx, l, r, 256, 120);
    }
    double s = (double)(clock() - t0) / CLOCKS_PER_SEC;
    fx_free(&fx);
    params_init();
    return s;
}

static void test_denormals(void)
{
    printf("Teste 5c: proteção contra denormais (cauda de reverb + delay, 40 s)\n");
#if defined(__x86_64__) || defined(_M_X64)
    _mm_setcsr(_mm_getcsr() & ~0x8040u); /* desliga FTZ/DAZ para comparar */
    double without = time_reverb_tail();
    engine_disable_denormals();
    double with = time_reverb_tail();
    printf("  sem proteção: %.2f s   com proteção: %.2f s   (%.1fx mais rápido)\n", without, with, without / with);
    CHECK(with <= without * 1.1, "a proteção deveria ajudar ou ao menos não atrapalhar");
#else
    engine_disable_denormals();
    printf("  (comparação só em x86; proteção ligada)\n");
#endif
}

static void synth_sink(void *user, const Event *e) { synth_handle_event((Synth *)user, e); }

/* Diagnóstico: o plugin recebe o bloco picado nos eventos (às vezes 1
   amostra). O custo fixo de uma chamada não pode virar "processador cheio". */
static void test_diag_tiny_blocks(void)
{
    printf("Teste 5f: processador medido com blocos picados\n");
    /* até 3 tentativas: o teste mede tempo, e o sistema pode parar o
       processo no meio de uma (o erro antigo dava 100% em todas) */
    static Engine en;
    static float in[256], out[512];
    float pk = 1.0f;
    int ov = 1;
    for (int attempt = 0; attempt < 3 && !(pk < 0.5f && ov == 0); attempt++) {
        params_init();
        engine_init(&en, SR);
        for (int k = 0; k < 2000; k++) {
            engine_process(&en, in, 1, out, 1);
            engine_process(&en, in, 1, out, 255);
        }
        pk = atomic_load(&en.diag.cpu_peak);
        ov = atomic_load(&en.diag.overloads);
        engine_free(&en);
    }
    printf("  pico %.0f%%, blocos atrasados %d %s\n", pk * 100, ov, pk < 0.5f && ov == 0 ? "ok" : "ERRO");
    CHECK(pk < 0.5f && ov == 0, "blocos picados parecem processador cheio");
}

/* LFO no tempo, LFO 2 na matriz e uníssono */
static float corr_at(const float *x, int n, int lag)
{
    double xy = 0, xx = 0, yy = 0;
    for (int i = 0; i + lag < n; i++) { xy += x[i] * x[i + lag]; xx += x[i] * x[i]; yy += x[i + lag] * x[i + lag]; }
    return (float)(xy / sqrt(xx * yy + 1e-12));
}

/* Tipos de filtro: ganho de um seno duas oitavas abaixo, no corte e duas
   oitavas acima (corte 1 kHz, sem ressonância) */
static float filt_gain_db(int type, float f)
{
    float st[4] = {0}, k = 2.0f - 1.95f * 0.0f;
    FiltCoef c;
    filt_coef(&c, tanf(3.14159265f * 1000.0f / SR), k, type);
    double in = 0, out = 0;
    for (int i = 0; i < SR / 2; i++) {
        float x = sinf(6.2831853f * f * i / SR), y = filt_run(st, x, &c, type);
        if (i > SR / 10) { in += x * x; out += y * y; }
    }
    return (float)(10.0 * log10(out / in));
}

static void test_filter_types(void)
{
    printf("Teste 6f: tipos de filtro (corte 1 kHz)\n");
    const char *nm[4] = {"passa-baixa 12 dB", "passa-baixa 24 dB", "passa-alta", "passa-banda"};
    float g[4][3];
    for (int t = 0; t < 4; t++) {
        g[t][0] = filt_gain_db(t, 250); g[t][1] = filt_gain_db(t, 1000); g[t][2] = filt_gain_db(t, 4000);
        printf("  %-18s 250 Hz %6.1f dB | 1 kHz %6.1f dB | 4 kHz %6.1f dB\n", nm[t], g[t][0], g[t][1], g[t][2]);
    }
    int ok = g[0][0] > -1 && g[0][2] < -20 && g[0][2] > -28 &&   /* 12 dB/oitava */
             g[1][0] > -1 && g[1][2] < -40 &&                     /* 24 dB/oitava */
             g[2][2] > -1 && g[2][0] < -20 &&                     /* passa-alta: ao contrário */
             fabsf(g[3][1]) < 1 && g[3][0] < -5 && g[3][2] < -5;  /* passa-banda: pico no corte (6 dB/oitava) */
    printf("  %s\n", ok ? "ok" : "ERRO");
    CHECK(ok, "tipo de filtro com resposta errada");
}

static void test_lfo_unison(void)
{
    printf("Teste 6e: LFO no tempo, LFO 2 e uníssono\n");
    /* 120 BPM: 1/4 = 2 Hz, 1 compasso = 0,5 Hz, 1/8 tercina = 6 Hz */
    float a = lfo_rate_hz(5, 5, 120), b = lfo_rate_hz(5, 3, 120), c = lfo_rate_hz(5, 9, 120), d = lfo_rate_hz(5, 0, 120);
    int ok = fabsf(a - 2) < 1e-4f && fabsf(b - 0.5f) < 1e-4f && fabsf(c - 6) < 1e-3f && d == 5;
    printf("  1/4 %.2f Hz, 1 comp. %.2f Hz, 1/8 tercina %.2f Hz, livre %.1f Hz %s\n", a, b, c, d, ok ? "ok" : "ERRO");
    CHECK(ok, "velocidade do LFO no tempo errada");
    Lfo l = {0};
    lfo_align(&l, 5, 10.25); /* 1/4: um ciclo por tempo -> fase 0,25 */
    ok = fabsf(l.ph - 0.25f) < 1e-4f;
    printf("  fase presa à grade da DAW: %.3f (esperado 0,250) %s\n", l.ph, ok ? "ok" : "ERRO");
    CHECK(ok, "LFO não acompanhou a posição da música");

    /* LFO 2 quadrado em 1/4 a 120 BPM no volume: liga e desliga 2x por segundo */
    params_init();
    param_set(P_BPM, 120);
    param_set(P_LFO2_SHAPE, LFO_SQUARE); param_set(P_LFO2_SYNC, 5);
    param_set(P_MOD_SRC(4), MOD_LFO2); param_set(P_MOD_VIA(4), MOD_NONE);
    param_set(P_MOD_DST(4), DST_AMP); param_set(P_MOD_AMT(4), 0.9f);
    param_set(P_SUSTAIN, 1.0f);
    params_smooth_snap();
    static Synth s;
    synth_init(&s, SR);
    s.bpm = 120;
    synth_load_params(&s);
    Event e = {EV_NOTE_ON, SRC_KEYS, 57, 100, 0};
    synth_handle_event(&s, &e);
    static float buf[SR];
    synth_render(&s, buf, SR);
    float r[4];
    for (int k = 0; k < 4; k++) { /* quartos de segundo: meio ciclo cada */
        double acc = 0;
        for (int i = k * SR / 4; i < (k + 1) * SR / 4; i++) acc += buf[i] * buf[i];
        r[k] = (float)sqrt(acc / (SR / 4));
    }
    int alt = r[0] > 5 * r[1] && r[2] > 5 * r[1] && r[2] > 5 * r[3];
    printf("  LFO 2 no volume (RMS por 1/4 s): %.3f %.3f %.3f %.3f %s\n", r[0], r[1], r[2], r[3], alt ? "ok" : "ERRO");
    CHECK(alt, "LFO 2 não modulou o volume no tempo");

    /* uníssono: 7 cópias desafinadas deixam de repetir o período, com volume parecido */
    float rms[2], cor[2];
    for (int u = 0; u < 2; u++) {
        params_init();
        param_set(P_OSC1_WAVE, WAVE_SAW); param_set(P_OSC_MIX, 0); param_set(P_CUTOFF, 8000);
        param_set(P_SUSTAIN, 1.0f); param_set(P_MOD_AMT(0), 0); param_set(P_MOD_AMT(1), 0); param_set(P_MOD_AMT(2), 0);
        param_set(P_UNI_VOICES, u ? 7 : 1); param_set(P_UNI_SPREAD, 0.5f);
        params_smooth_snap();
        synth_init(&s, SR);
        synth_load_params(&s);
        Event on = {EV_NOTE_ON, SRC_KEYS, 57, 100, 0}; /* 220 Hz */
        synth_handle_event(&s, &on);
        synth_render(&s, buf, SR);
        double acc = 0;
        for (int i = SR / 4; i < SR; i++) acc += buf[i] * buf[i];
        rms[u] = (float)sqrt(acc / (SR * 3 / 4));
        /* 200 ms depois: com as cópias girando, a forma já mudou */
        cor[u] = corr_at(buf + SR / 4, SR / 2, (int)lroundf(SR / 220.0f * 44));
    }
    float db = 20 * log10f(rms[1] / rms[0]);
    ok = cor[0] > 0.95f && cor[1] < 0.8f && fabsf(db) < 4.0f;
    printf("  sem uníssono: repete %.2f; 7 cópias: repete %.2f, volume %+.1f dB %s\n", cor[0], cor[1], db, ok ? "ok" : "ERRO");
    CHECK(ok, "uníssono não espalhou ou mudou demais o volume");

    /* uníssono estéreo: com largura, os dois lados diferem (e têm volume
       parecido); largura 0, os dois lados iguais */
    static float bl[SR / 2], br[SR / 2];
    float corr_lr[2], bal = 0;
    int same_lr = 1;
    for (int w = 0; w < 2; w++) {
        params_init();
        param_set(P_OSC1_WAVE, WAVE_SAW); param_set(P_OSC_MIX, 0); param_set(P_CUTOFF, 8000); param_set(P_SUSTAIN, 1.0f);
        param_set(P_UNI_VOICES, 7); param_set(P_UNI_SPREAD, 0.5f); param_set(P_UNI_WIDTH, w ? 1.0f : 0.0f);
        params_smooth_snap();
        synth_init(&s, SR);
        synth_load_params(&s);
        Event on = {EV_NOTE_ON, SRC_KEYS, 57, 100, 0};
        synth_handle_event(&s, &on);
        synth_render_stereo(&s, bl, br, SR / 2);
        double xy = 0, xx = 0, yy = 0;
        for (int i = SR / 10; i < SR / 2; i++) {
            xy += bl[i] * br[i]; xx += bl[i] * bl[i]; yy += br[i] * br[i];
            if (!w && bl[i] != br[i]) same_lr = 0;
        }
        corr_lr[w] = (float)(xy / sqrt(xx * yy + 1e-12));
        if (w) bal = 10.0f * log10f((float)(xx / (yy + 1e-12)));
    }
    ok = same_lr && corr_lr[1] < 0.7f && fabsf(bal) < 3.0f;
    printf("  estéreo: largura 0 -> lados iguais: %s; largura 100%% -> semelhança %.2f, equilíbrio %+.1f dB %s\n",
           same_lr ? "sim" : "não", corr_lr[1], bal, ok ? "ok" : "ERRO");
    CHECK(ok, "uníssono estéreo errado");

    /* LFO que reinicia: a nota nova começa do começo da onda */
    float ph_on = -1, ph_off = -1;
    for (int r = 0; r < 2; r++) {
        params_init();
        param_set(P_LFO_RETRIG, (float)r);
        params_smooth_snap();
        synth_init(&s, SR);
        synth_load_params(&s);
        synth_render(&s, buf, SR / 3); /* o LFO anda sozinho antes da nota */
        Event on = {EV_NOTE_ON, SRC_KEYS, 60, 100, 0};
        synth_handle_event(&s, &on);
        if (r) ph_on = s.lfo[0].ph; else ph_off = s.lfo[0].ph;
    }
    ok = ph_on == 0.0f && ph_off > 0.0f;
    printf("  LFO reinicia: fase na nota nova %.3f (ligado), %.3f (desligado) %s\n", ph_on, ph_off, ok ? "ok" : "ERRO");
    CHECK(ok, "LFO não reiniciou na nota");
}

static void test_arp(void)
{
    printf("Teste 6: arpejador no tempo certo\n");
    params_init();
    param_set(P_ARP_ON, 1); param_set(P_ARP_MODE, 0); param_set(P_ARP_RATE, 3); /* 1/16 */
    param_set(P_BPM, 120); param_set(P_ARP_OCT, 2);
    static Synth s;
    synth_init(&s, SR);
    Arp a;
    arp_init(&a);
    arp_note_on(&a, 60, 100); arp_note_on(&a, 64, 100); arp_note_on(&a, 67, 100);
    int seq[64], ns = 0, last_count = 0;
    float buf[32];
    for (int i = 0; i < SR; i += 32) { /* 1 segundo */
        arp_process(&a, synth_sink, &s, 32, SR, 120);
        synth_render(&s, buf, 32);
        if (a.step != last_count && ns < 64) { seq[ns++] = a.playing; last_count = a.step; }
    }
    /* 120 BPM, 1/16 = 8 notas por segundo; sobe 2 oitavas: 60 64 67 72 76 79 60 64 */
    const int expect[8] = {60, 64, 67, 72, 76, 79, 60, 64};
    printf("  notas em 1 s: %d (esperado 8):", ns);
    for (int i = 0; i < ns; i++) printf(" %d", seq[i]);
    printf("\n");
    CHECK(ns == 8 && !memcmp(seq, expect, sizeof expect), "sequência do arpejador errada");
    params_init();
}

static int sounding(Engine *e, int *notes, int max)
{
    int n = 0;
    for (int i = 0; i < MAX_VOICES; i++) {
        const Voice *v = &e->synth.voices[i];
        if (v->active && v->amp_env.stage != ENV_RELEASE && n < max) notes[n++] = v->note;
    }
    for (int i = 1; i < n; i++) for (int j = i; j > 0 && notes[j - 1] > notes[j]; j--) { int t = notes[j]; notes[j] = notes[j - 1]; notes[j - 1] = t; }
    return n;
}

static void test_harmonizer(void)
{
    printf("Teste 6b: harmonizador\n");
    params_init();
    /* intervalos diatônicos em Dó maior: 3ª acima */
    param_set(P_HARM_KEY, 0); param_set(P_HARM_SCALE, 0); param_set(P_HARM_INTERVAL, 0);
    const int in[7]  = {60, 62, 64, 65, 67, 69, 71};
    const int exp3[7] = {64, 65, 67, 69, 71, 72, 74}; /* C->E, D->F, E->G, F->A, G->B, A->C, B->D */
    int ok = 1, h[2];
    for (int i = 0; i < 7; i++) { engine_harmony_notes(in[i], h); ok &= h[0] == exp3[i]; }
    printf("  3ª em Dó maior: %s\n", ok ? "ok (C->E, D->F, E->G, F->A, G->B, A->C, B->D)" : "ERRADO");
    CHECK(ok, "3ª diatônica errada");
    param_set(P_HARM_KEY, 9); param_set(P_HARM_SCALE, 1);  /* Lá menor */
    engine_harmony_notes(57, h); int a_min = h[0];          /* A -> C */
    param_set(P_HARM_INTERVAL, 5); engine_harmony_notes(60, h); int below = h[0]; /* 3ª abaixo de C em Lá menor = A */
    param_set(P_HARM_INTERVAL, 7); param_set(P_HARM_SCALE, 0); param_set(P_HARM_KEY, 0);
    int nc = engine_harmony_notes(60, h);                   /* acorde: C -> E + G */
    printf("  Lá menor: A->%d (60), 3ª abaixo de C -> %d (57); acorde de C -> %d e %d (64, 67)\n", a_min, below, h[0], h[1]);
    CHECK(a_min == 60 && below == 57 && nc == 2 && h[0] == 64 && h[1] == 67, "harmonia errada");

    /* no motor: guitarra toca E (52), harmonia de 3ª em Dó maior = G (55) */
    static Engine e;
    engine_init(&e, SR);
    params_init();
    param_set(P_HARM_ON, 1); param_set(P_HARM_INTERVAL, 0); param_set(P_HARM_SCALE, 0);
    static float out[2 * 512];
    Event on = {EV_NOTE_ON, SRC_AUDIO, 52, 100, 52.0f};
    evq_push(&e.q_gtr, on);
    engine_process(&e, NULL, 0, out, 256);
    int notes[8], n = sounding(&e, notes, 8);
    printf("  guitarra E3 -> soando:");
    for (int i = 0; i < n; i++) printf(" %d", notes[i]);
    printf(" (esperado 52 55)\n");
    CHECK(n == 2 && notes[0] == 52 && notes[1] == 55, "harmonia da guitarra");
    /* bend de meio tom: a voz de harmonia acompanha */
    Event bend = {EV_PITCH_TRACK, SRC_AUDIO, 52, 0, 52.5f};
    evq_push(&e.q_gtr, bend);
    engine_process(&e, NULL, 0, out, 256);
    float target = 0;
    for (int i = 0; i < MAX_VOICES; i++)
        if (e.synth.voices[i].active && e.synth.voices[i].source == SRC_HARM) target = e.synth.voices[i].target_freq;
    float semis = 12 * log2f(target / 440.0f) + 69;
    printf("  bend de +0,5 st na guitarra -> harmonia vai para %.2f (esperado 55,50)\n", semis);
    CHECK(fabsf(semis - 55.5f) < 0.01f, "harmonia não acompanhou o bend");
    /* legato para A (57): harmonia troca para C (60) */
    Event leg = {EV_NOTE_ON, SRC_AUDIO, 57, 100, 57.0f};
    evq_push(&e.q_gtr, leg);
    engine_process(&e, NULL, 0, out, 256);
    n = sounding(&e, notes, 8);
    printf("  legato para A3 -> soando:");
    for (int i = 0; i < n; i++) printf(" %d", notes[i]);
    printf(" (esperado 57 60)\n");
    CHECK(n == 2 && notes[0] == 57 && notes[1] == 60, "legato da harmonia");
    Event off = {EV_NOTE_OFF, SRC_AUDIO, 57, 0, 0};
    evq_push(&e.q_gtr, off);
    engine_process(&e, NULL, 0, out, 256);
    n = sounding(&e, notes, 8);
    CHECK(n == 0, "notas presas depois do note-off (%d)", n);
    printf("  note-off solta guitarra e harmonia: %s\n", n == 0 ? "ok" : "NOTAS PRESAS");

    /* teclado: só harmoniza com "Aplicar em: Tudo" */
    engine_ui_event(&e, EV_NOTE_ON, 60, 100);
    engine_process(&e, NULL, 0, out, 256);
    int only = sounding(&e, notes, 8);
    engine_ui_event(&e, EV_NOTE_OFF, 60, 0);
    param_set(P_HARM_SRC, 1);
    param_set(P_HARM_INTERVAL, 7); /* acorde */
    engine_ui_event(&e, EV_NOTE_ON, 62, 100); /* D -> F + A em Dó maior */
    engine_process(&e, NULL, 0, out, 256);
    n = sounding(&e, notes, 8);
    printf("  teclado com \"Só guitarra\": %d nota; com \"Tudo\" e acorde, D4 ->", only);
    for (int i = 0; i < n; i++) printf(" %d", notes[i]);
    printf(" (esperado 62 65 69)\n");
    CHECK(only == 1 && n == 3 && notes[0] == 62 && notes[1] == 65 && notes[2] == 69, "harmonia do teclado");
    engine_ui_event(&e, EV_NOTE_OFF, 62, 0);
    engine_process(&e, NULL, 0, out, 256);
    CHECK(sounding(&e, notes, 8) == 0, "teclado deixou harmonia presa");
    engine_free(&e);
    params_init();
}

static void test_midi_out(void)
{
    printf("Teste 6c: guitarra -> MIDI (o que vai para a DAW)\n");
    static Engine e;
    engine_init(&e, SR);
    params_init();
    param_set(P_MOUT_SRC, 1);
    param_set(P_HARM_ON, 1); /* harmonia e arpejo NÃO saem no modo "Guitarra" */
    param_set(P_ARP_ON, 1);
    static float out[2 * 256];
    Event in[] = {
        {EV_NOTE_ON, SRC_AUDIO, 52, 90, 52.1f},
        {EV_PITCH_TRACK, SRC_AUDIO, 52, 0, 52.8f},
        {EV_NOTE_ON, SRC_AUDIO, 55, 80, 55.0f}, /* legato: precisa de note-off do 52 */
        {EV_NOTE_OFF, SRC_AUDIO, 55, 0, 0},
    };
    char log[256] = "";
    Event ev;
    engine_process(&e, NULL, 0, out, 256);
    while (evq_pop(&e.q_mout, &ev)) {} /* ignora o "solta tudo" inicial */
    for (unsigned k = 0; k < sizeof in / sizeof in[0]; k++) {
        evq_push(&e.q_gtr, in[k]);
        engine_process(&e, NULL, 0, out, 256);
        while (evq_pop(&e.q_mout, &ev)) {
            char b[32];
            if (ev.type == EV_NOTE_ON) snprintf(b, sizeof b, " on%d", ev.note);
            else if (ev.type == EV_NOTE_OFF) snprintf(b, sizeof b, " off%d", ev.note);
            else if (ev.type == EV_PITCH_TRACK) snprintf(b, sizeof b, " bend%+.1f", ev.value - ev.note);
            else snprintf(b, sizeof b, " ?%d", ev.type);
            strncat(log, b, sizeof log - strlen(log) - 1);
        }
    }
    printf("  enviado:%s\n  esperado: on52 bend+0.8 off52 on55 off55\n", log);
    CHECK(!strcmp(log, " on52 bend+0.8 off52 on55 off55"), "sequência MIDI errada");
    engine_free(&e);
    params_init();
}

/* Simula um cabo da saída na entrada, com atraso conhecido */
static void test_latency_meter(void)
{
    printf("Teste 6d: medidor de latência (cabo simulado da saída na entrada)\n");
    static Engine e;
    engine_init(&e, SR);
    params_init();
    const int delays[3] = {300, 731, 2048}; /* 6,3 / 15,2 / 42,7 ms */
    for (int k = 0; k < 3; k++) {
        int D = delays[k];
        static float line[SR * 2];
        memset(line, 0, sizeof line);
        static float out[2 * 128], in[128];
        long long t = 0;
        engine_latency_start(&e);
        for (int b = 0; b < 600 && atomic_load(&e.lat_state) != LAT_DONE && atomic_load(&e.lat_state) != LAT_FAIL; b++) {
            for (int i = 0; i < 128; i++) { /* entrada = saída atrasada D amostras + chiado */
                long long src = t + i - D;
                in[i] = (src >= 0 ? line[src % (SR * 2)] : 0) * 0.5f + frand() * 0.002f;
            }
            engine_process(&e, in, 1, out, 128);
            for (int i = 0; i < 128; i++) line[(t + i) % (SR * 2)] = out[2 * i];
            t += 128;
        }
        int r = atomic_load(&e.lat_result);
        printf("  atraso real %4d amostras (%.1f ms) -> medido %4d (%.1f ms)\n", D, D * 1000.0f / SR, r, r * 1000.0f / SR);
        CHECK(atomic_load(&e.lat_state) == LAT_DONE && abs(r - D) <= 2, "medição errada");
        atomic_store(&e.lat_state, LAT_IDLE);
    }
    /* sem nada ligado: tem que desistir, não inventar um número */
    engine_latency_start(&e);
    static float out2[2 * 128], silence[128];
    for (int b = 0; b < 600 && atomic_load(&e.lat_state) != LAT_FAIL && atomic_load(&e.lat_state) != LAT_DONE; b++) {
        for (int i = 0; i < 128; i++) silence[i] = frand() * 0.002f;
        engine_process(&e, silence, 1, out2, 128);
    }
    printf("  sem cabo: %s\n", atomic_load(&e.lat_state) == LAT_FAIL ? "desistiu (certo)" : "MEDIU ALGO ERRADO");
    CHECK(atomic_load(&e.lat_state) == LAT_FAIL, "deveria desistir sem sinal de volta");
    engine_free(&e);
    params_init();
}

static void test_looper(void)
{
    printf("Teste 7: looper grava, repete e desfaz o overdub\n");
    static Looper lp;
    looper_init(&lp, SR, 5);
    float l[100], r[100];
    looper_command(&lp, LCMD_REC);
    for (int k = 0; k < 10; k++) { /* grava 1000 amostras de rampa */
        for (int i = 0; i < 100; i++) l[i] = r[i] = (k * 100 + i) / 1000.0f;
        looper_process(&lp, l, r, 100, 1);
    }
    looper_command(&lp, LCMD_REC); /* fecha o loop: passa a tocar */
    for (int i = 0; i < 100; i++) l[i] = r[i] = 0;
    looper_process(&lp, l, r, 100, 1);
    CHECK(lp.len == 1000 && fabsf(l[50] - 0.05f) < 1e-6f, "reprodução errada (len %d, l[50]=%f)", lp.len, l[50]);
    looper_command(&lp, LCMD_REC); /* overdub de 1 em tudo */
    for (int k = 0; k < 10; k++) { for (int i = 0; i < 100; i++) l[i] = r[i] = 1; looper_process(&lp, l, r, 100, 1); }
    float after = lp.l[150];
    looper_command(&lp, LCMD_UNDO);
    for (int i = 0; i < 100; i++) l[i] = r[i] = 0;
    looper_process(&lp, l, r, 100, 1);
    printf("  comprimento %d, amostra 150: %.3f -> overdub %.3f -> desfeito %.3f\n", lp.len, 0.15f, after, lp.l[150]);
    CHECK(fabsf(after - 1.15f) < 1e-5f && fabsf(lp.l[150] - 0.15f) < 1e-6f, "overdub/desfazer errado");
    looper_free(&lp);
}

static void test_presets(void)
{
    printf("Teste 8: presets salvam e carregam\n");
    params_init();
    for (int i = 0; i < factory_preset_count(); i++) factory_preset_apply(i); /* todos aplicam sem erro */
    /* todas as chaves existem e as categorias vêm em ordem (as setas ‹ ›
       passam por uma categoria de cada vez) */
    int bad_keys = 0, order_ok = 1;
    for (int i = 0; i < factory_preset_count(); i++) {
        int b = factory_preset_unknown_keys(i);
        if (b) printf("  preset \"%s\": %d chave(s) desconhecida(s)\n", factory_preset_name(i), b);
        bad_keys += b;
        if (i > 0 && factory_preset_category(i) < factory_preset_category(i - 1)) order_ok = 0;
    }
    printf("  %d presets de fábrica, chaves desconhecidas: %d\n", factory_preset_count(), bad_keys);
    CHECK(bad_keys == 0, "preset de fábrica com chave errada");
    CHECK(order_ok, "presets de fábrica fora da ordem das categorias");

    /* cada preset faz som válido: nota no teclado; nos de guitarra, uma
       guitarra entrando */
    {
        int glen = SR * 2, quiet = 0, broken = 0;
        float *gx = calloc(glen, sizeof(float)), *gl = calloc(glen, sizeof(float));
        rg_seed = 3;
        rg_string(gx, glen, SR / 10, 52, 0.18f, 1.5f, SR, 0.25f);
        for (int i = 0; i < factory_preset_count(); i++) {
            int cat = factory_preset_category(i);
            static Engine e;
            static float out[128];
            params_init();
            factory_preset_apply(i);
            if (cat >= 7) param_set(P_INPUT_MODE, 2);
            params_smooth_snap();
            engine_init(&e, SR);
            if (cat < 7) engine_ui_event(&e, EV_NOTE_ON, 60, 100);
            float pk = 0;
            for (int pos = 0; pos + 64 <= glen; pos += 64) {
                engine_process(&e, cat >= 7 ? gx + pos : NULL, cat >= 7 ? 1 : 0, out, 64);
                for (int k = 0; k < 128; k++) { if (!isfinite(out[k])) broken = 1; pk = fmaxf(pk, fabsf(out[k])); }
            }
            engine_free(&e);
            if (pk < 0.03f) { printf("  preset \"%s\": quase sem som (pico %.3f)\n", factory_preset_name(i), pk); quiet++; }
        }
        free(gx); free(gl);
        CHECK(!broken, "preset de fábrica com saída inválida");
        CHECK(quiet == 0, "preset de fábrica sem som");
    }
    params_init();
    factory_preset_apply(1);
    float cut = param_get(P_CUTOFF), drive = param_get(P_DIST_DRIVE);
    param_set(P_MASTER, 0.33f); /* não faz parte do preset */
    CHECK(preset_save("teste_preset.txt", 2) == 0, "não salvou");
    params_init();
    param_set(P_MASTER, 0.66f);
    CHECK(preset_load("teste_preset.txt") == 0, "não carregou");
    printf("  corte %.0f/%.0f, drive %.0f/%.0f, volume geral preservado %.2f\n",
           param_get(P_CUTOFF), cut, param_get(P_DIST_DRIVE), drive, param_get(P_MASTER));
    CHECK(fabsf(param_get(P_CUTOFF) - cut) < 0.5f && param_get(P_DIST_DRIVE) == drive, "valores diferentes");
    CHECK(fabsf(param_get(P_MASTER) - 0.66f) < 1e-6f, "preset não deveria mudar o volume geral");
    params_init();
    remove("teste_preset.txt");
}

/* Toca o motor completo (sem placa de som) e grava demo.wav */
static void render_demo(void)
{
    printf("Teste 9: motor completo -> demo.wav\n");
    params_init();
    static Engine e;
    if (engine_init(&e, SR) < 0) { CHECK(0, "engine_init"); return; }
    int total = SR * 20, pos = 0, glen;
    float *out = calloc((size_t)total * 2, sizeof(float));
    float *gtr = render_guitar(riff, RIFF_LEN, &glen);
    float in[PITCH_HOP];

#define RUN(seconds) do { int n_ = (int)((seconds) * SR); \
        for (int k_ = 0; k_ < n_ && pos + 256 <= total; k_ += 256, pos += 256) \
            engine_process(&e, NULL, 0, out + 2 * pos, 256); } while (0)

    /* 1) acorde com o preset "Pad espacial" */
    factory_preset_apply(2);
    engine_ui_event(&e, EV_NOTE_ON, 48, 90); engine_ui_event(&e, EV_NOTE_ON, 55, 90);
    engine_ui_event(&e, EV_NOTE_ON, 60, 90); engine_ui_event(&e, EV_NOTE_ON, 64, 90);
    RUN(2.5);
    engine_ui_event(&e, EV_ALL_OFF, 0, 0);
    RUN(1.5);
    /* 2) arpejador */
    factory_preset_apply(6);
    engine_ui_event(&e, EV_NOTE_ON, 57, 100); engine_ui_event(&e, EV_NOTE_ON, 60, 100); engine_ui_event(&e, EV_NOTE_ON, 64, 100);
    RUN(3.5);
    engine_ui_event(&e, EV_NOTE_OFF, 57, 0); engine_ui_event(&e, EV_NOTE_OFF, 60, 0); engine_ui_event(&e, EV_NOTE_OFF, 64, 0);
    RUN(1.0);
    /* 3) guitarra simulada controlando o preset "Lead de guitarra" */
    factory_preset_apply(1);
    param_set(P_INPUT_MODE, 2);
    for (int p = 0; p + PITCH_HOP <= glen && pos + PITCH_HOP <= total; p += PITCH_HOP, pos += PITCH_HOP) {
        memcpy(in, gtr + p, sizeof in);
        engine_process(&e, in, 1, out + 2 * pos, PITCH_HOP);
    }
    RUN(1.0);

    int ok = finite_and_bounded(out, pos * 2, 1.0f);
    float peak = 0;
    for (int i = 0; i < pos * 2; i++) peak = fmaxf(peak, fabsf(out[i]));
    CHECK(ok && peak > 0.05f, "saída inválida (pico %f)", peak);
    wav_write_stereo("demo.wav", out, (unsigned)pos, SR);
    printf("  demo.wav: %.1f s, pico %.2f\n", (float)pos / SR, peak);
    free(out);
    free(gtr);
    engine_free(&e);
}

/* Gate automático: ruído conhecido (com uns estalos soltos) -> gate 10 dB acima */
static void test_gate_calibration(void)
{
    printf("Teste 1e: calibrar gate\n");
    const float levels[3] = {-55.0f, -38.0f, -130.0f};
    for (int k = 0; k < 3; k++) {
        params_init();
        Guitar g; EventQueue q; evq_init(&q);
        guitar_init(&g, SR, &q); guitar_reset(&g);
        guitar_calib_start(&g, 2.0f);
        float rms = powf(10.0f, levels[k] / 20.0f), buf[PITCH_HOP];
        rg_seed = 11;
        int hops = 0;
        while (guitar_calib_running(&g) && hops < 5000) {
            for (int i = 0; i < PITCH_HOP; i++) {
                float t = (hops * PITCH_HOP + i) / (float)SR;
                /* zumbido de 60 Hz + chiado, no nível pedido */
                buf[i] = rms * (1.2f * sinf(6.2831853f * 60.0f * t) + 0.6f * rg_rand());
                if (hops % 700 == 350 && i < 8) buf[i] += 0.3f; /* dois estalos soltos */
            }
            guitar_process_hop(&g, buf);
            Event e; while (evq_pop(&q, &e)) {}
            hops++;
        }
        float n = 0, gt = 0;
        int ok = guitar_calib_result(&g, &n, &gt);
        float want = levels[k] + 10.0f < -70.0f ? -70.0f : levels[k] + 10.0f;
        int pass = ok && fabsf(gt - want) <= 3.5f;
        printf("  ruído %6.0f dB -> medido %6.0f dB, gate %6.0f dB (esperado %.0f) %s\n", levels[k], n, gt, want, pass ? "ok" : "ERRO");
        CHECK(pass, "calibração do gate fora do esperado");
        guitar_free(&g);
    }
}

/* Calibrar o ganho: palhetadas com pico conhecido (e silêncio entre elas,
   que não pode contar) -> pico medido perto do real */
static void test_gain_calibration(void)
{
    printf("Teste 1g: calibrar ganho\n");
    const float peaks[3] = {-6.0f, -18.0f, -30.0f};
    for (int k = 0; k < 3; k++) {
        params_init();
        param_set(P_GTR_GAIN, 4.0f); /* o ganho não pode mudar a medida */
        Guitar g; EventQueue q; evq_init(&q);
        guitar_init(&g, SR, &q); guitar_reset(&g);
        guitar_peak_start(&g, 4.0f, -60.0f);
        float amp = powf(10.0f, peaks[k] / 20.0f), buf[PITCH_HOP];
        int hops = 0;
        while (guitar_peak_running(&g) && hops < 5000) {
            for (int i = 0; i < PITCH_HOP; i++) {
                int n = hops * PITCH_HOP + i, pos = n % SR; /* uma nota por segundo */
                float t = pos / (float)SR;
                buf[i] = t < 0.6f ? amp * expf(-3.0f * t) * sinf(6.2831853f * 196.0f * n / SR) : 0.0f;
            }
            guitar_process_hop(&g, buf);
            Event e; while (evq_pop(&q, &e)) {}
            hops++;
        }
        float pk = 0; int nh = 0;
        int ok = guitar_peak_result(&g, &pk, &nh);
        int pass = ok && nh > 40 && fabsf(pk - peaks[k]) <= 3.0f;
        printf("  palhetada %5.0f dB -> medida %5.1f dB (%d trechos) %s\n", peaks[k], pk, nh, pass ? "ok" : "ERRO");
        CHECK(pass, "calibração do ganho fora do esperado");
        guitar_free(&g);
    }
}

/* Acordes (experimental): acordes batidos (cordas com 12 ms entre si) e uma
   frase de notas soltas deixadas soar, que não pode virar acorde */
static void chord_string(float *x, int len, float midi, float amp, unsigned seed)
{
    float f0 = 440.0f * exp2f((midi - 69.0f) / 12.0f);
    rg_seed = seed;
    for (int h = 1; h <= 16; h++) {
        float fh = h * f0 * sqrtf(1.0f + 0.0001f * h * h); /* corda um pouco inarmônica */
        if (fh > 8000.0f) break;
        float a = amp / h * (0.5f + 0.5f * fabsf(rg_rand())) * (h == 1 ? 0.7f : 1.0f), ph = rg_rand() * 3.14f;
        for (int i = 0; i < len; i++) {
            float t = i / (float)SR;
            x[i] += (i < 24 ? i / 24.0f : 1.0f) * a * expf(-(1.2f + 0.5f * h) * t) * sinf(6.2831853f * fh * t + ph);
        }
    }
    for (int i = 0; i < 200 && i < len; i++) x[i] += 0.15f * amp * rg_rand() * (1.0f - i / 200.0f); /* palheta */
}

static int chord_run(const float *x, int len, int chords, int check_every, unsigned short *sets, int *n_chord, int *mono, int nmono)
{
    params_init();
    param_set(P_GTR_CHORDS, (float)chords);
    Guitar g; EventQueue q; evq_init(&q);
    guitar_init(&g, SR, &q); guitar_reset(&g);
    int on[128] = {0}, nm = 0;
    *n_chord = 0;
    for (int i = 0; i + PITCH_HOP <= len; i += PITCH_HOP) {
        if (sets && i % check_every == check_every * 3 / 5 / PITCH_HOP * PITCH_HOP) { /* no meio de cada acorde */
            unsigned short pcs = 0;
            for (int m = 0; m < 128; m++) if (on[m]) pcs |= 1 << (m % 12);
            sets[i / check_every] = pcs;
        }
        guitar_process_hop(&g, x + i);
        Event e;
        while (evq_pop(&q, &e)) {
            if (e.type == EV_NOTE_ON) {
                if (e.source == SRC_AUDIO) {
                    for (int m = 0; m < 128; m++) if (on[m] == 2) on[m] = 0; /* legato */
                    if (mono && nm < nmono) mono[nm++] = e.note;
                } else (*n_chord)++;
                on[e.note] = e.source == SRC_AUDIO ? 2 : 1;
            } else if (e.type == EV_NOTE_OFF) on[e.note] = 0;
        }
    }
    guitar_free(&g);
    return nm;
}

static void test_chords(void)
{
    printf("Teste 3i: acordes (experimental)\n");
    static const float ch[8][3] = {{40, 47, 52}, {45, 52, 57}, {48, 52, 55}, {43, 47, 50},
                                   {50, 57, 62}, {45, 48, 52}, {52, 56, 59}, {55, 59, 62}};
    static const char *names[8] = {"E5", "A5", "C", "G", "D5", "Am", "E", "G"};
    int len = SR * 8;
    float *x = calloc(len + SR, sizeof(float));
    for (int k = 0; k < 8; k++)
        for (int j = 0; j < 3; j++) chord_string(x + k * SR + j * 576, SR - j * 576 - 2400, ch[k][j], 0.25f, k * 7 + j);
    unsigned short sets[9] = {0};
    int nch = 0, good = 0;
    chord_run(x, len, 1, SR, sets, &nch, NULL, 0);
    printf("  ");
    for (int k = 0; k < 8; k++) {
        unsigned short want = 0;
        for (int j = 0; j < 3; j++) want |= 1 << ((int)ch[k][j] % 12);
        int ok = sets[k] == want;
        good += ok;
        printf("%s %s  ", names[k], ok ? "ok" : "ERRO");
    }
    printf("\n  %d de 8 acordes com as notas certas %s\n", good, good >= 7 ? "ok" : "ERRO");
    CHECK(good >= 7, "acordes não reconhecidos");

    /* cordas soltas uma a uma, deixadas soar: notas soltas, nenhum acorde, e
       as mesmas notas que com os acordes desligados */
    static const int open_str[6] = {40, 45, 50, 55, 59, 64};
    memset(x, 0, (len + SR) * sizeof(float));
    for (int k = 0; k < 6; k++) chord_string(x + k * SR * 6 / 10, len - k * SR * 6 / 10 - SR, open_str[k], 0.25f, 90 + k);
    int m_on[16], m_off[16], n1 = 0, n0, nc0 = 0;
    n1 = chord_run(x, SR * 5, 1, SR, NULL, &nch, m_on, 16);
    n0 = chord_run(x, SR * 5, 0, SR, NULL, &nc0, m_off, 16);
    int same = n1 == n0;
    for (int i = 0; i < n1 && same; i++) same = m_on[i] == m_off[i];
    printf("  notas soltas deixadas soar: %d notas, %d de acorde, iguais ao modo Notas: %s %s\n", n1, nch, same ? "sim" : "não",
           nch == 0 && same ? "ok" : "ERRO");
    CHECK(nch == 0 && same, "notas soltas viraram acorde");

    /* o mesmo acorde batido 3 vezes e outro 2 vezes: cada batida ataca as
       notas de novo, e nenhuma nota de fora do acorde toca no meio */
    static const float rep_ch[5][3] = {{48, 52, 55}, {48, 52, 55}, {48, 52, 55}, {43, 47, 50}, {43, 47, 50}};
    memset(x, 0, (len + SR) * sizeof(float));
    for (int k = 0; k < 5; k++)
        for (int j = 0; j < 3; j++) chord_string(x + k * SR + j * 576, SR - j * 576 - 2400, rep_ch[k][j], 0.25f, 40 + k * 7 + j);
    params_init();
    param_set(P_GTR_CHORDS, 1);
    Guitar g; EventQueue q; evq_init(&q);
    guitar_init(&g, SR, &q); guitar_reset(&g);
    int attacks[5] = {0}, wrong = 0;
    for (int i = 0; i + PITCH_HOP <= SR * 5; i += PITCH_HOP) {
        guitar_process_hop(&g, x + i);
        Event e;
        while (evq_pop(&q, &e)) {
            if (e.type != EV_NOTE_ON) continue;
            int k = i / SR, in = 0;
            for (int j = 0; j < 3; j++) in |= (int)rep_ch[k][j] % 12 == e.note % 12;
            if (!in && (i % SR) > SR / 5) wrong++; /* fora do ataque */
            if (e.source == SRC_CHORD) attacks[k]++;
        }
    }
    guitar_free(&g);
    int ok = wrong == 0;
    for (int k = 0; k < 5; k++) ok &= attacks[k] >= (k == 0 || k == 3 ? 2 : 3);
    printf("  batidas repetidas, ataques de acorde por batida: %d %d %d | %d %d, notas de fora: %d %s\n",
           attacks[0], attacks[1], attacks[2], attacks[3], attacks[4], wrong, ok ? "ok" : "ERRO");
    CHECK(ok, "batida repetida não atacou de novo, ou nota errada no meio do acorde");
    free(x);

    /* nota solta logo depois de um acorde: chega tão rápido quanto no modo
       Notas (antes esperava o acorde se soltar: ~110 ms) */
    {
        int ln = SR * 2;
        float *y = calloc(ln, sizeof(float));
        for (int j = 0; j < 3; j++) chord_string(y + j * 576, SR - 2000, (float[]){48, 52, 55}[j], 0.25f, 70 + j);
        for (int i = SR - 480; i < SR; i++) y[i] *= 0.02f;
        for (int i = SR; i < ln; i++) y[i] = 0.0f;
        chord_string(y + SR, SR - 600, 57, 0.25f, 80);
        float lat[2];
        for (int mode = 0; mode < 2; mode++) {
            params_init();
            param_set(P_GTR_CHORDS, (float)mode);
            Guitar gg; EventQueue qq; evq_init(&qq);
            guitar_init(&gg, SR, &qq); guitar_reset(&gg);
            lat[mode] = -1;
            for (int i = 0; i + PITCH_HOP <= ln && lat[mode] < 0; i += PITCH_HOP) {
                guitar_process_hop(&gg, y + i);
                Event e;
                while (evq_pop(&qq, &e))
                    if (e.type == EV_NOTE_ON && i >= SR && lat[mode] < 0) lat[mode] = (i + PITCH_HOP - SR) * 1000.0f / SR;
            }
            guitar_free(&gg);
        }
        int ok2 = lat[1] >= 0 && lat[1] <= lat[0] + 5.0f;
        printf("  nota solta depois de um acorde: %.0f ms (no modo Notas: %.0f ms) %s\n", lat[1], lat[0], ok2 ? "ok" : "ERRO");
        CHECK(ok2, "nota solta depois de acorde atrasada");
        free(y);
    }

    /* trocar a Oitava com o acorde soando não pode deixar nota presa */
    params_init();
    param_set(P_RELEASE, 0.05f);
    static Engine en;
    engine_init(&en, SR);
    static float out[2 * 256];
    Event on = {EV_NOTE_ON, SRC_CHORD, 52, 100, 52.0f}, off = {EV_NOTE_OFF, SRC_CHORD, 52, 0, 52.0f};
    evq_push(&en.q_gtr, on);
    engine_process(&en, NULL, 0, out, 256);
    int during = synth_active_voices(&en.synth);
    param_set(P_GTR_OCTAVE, 1);
    evq_push(&en.q_gtr, off);
    for (int k = 0; k < SR / 2 / 256; k++) engine_process(&en, NULL, 0, out, 256);
    int after = synth_active_voices(&en.synth);
    printf("  Oitava trocada com o acorde soando: vozes %d -> %d %s\n", during, after, during == 1 && after == 0 ? "ok" : "ERRO");
    CHECK(during == 1 && after == 0, "nota de acorde presa ao trocar a oitava");
    engine_free(&en);
}

/* Nota que chega de meio tom abaixo (slide curto, palhetada forte): o
   tempo na nota errada tem que ser curto, e a nota final, a certa */
static void test_scoop(void)
{
    printf("Teste 3f: nota chegando de meio tom abaixo\n");
    params_init();
    const int notes[8] = {45, 50, 52, 55, 57, 59, 62, 64};
    int len = (int)(8 * 0.6f * SR) + SR;
    float *x = calloc(len, sizeof(float));
    rg_seed = 5;
    for (int k = 0; k < 8; k++) {
        int st = (int)((0.3f + k * 0.6f) * SR), dur = (int)(0.5f * SR);
        float ph[12] = {0};
        for (int i = 0; i < dur && st + i < len; i++) {
            float t = i / (float)SR;
            float m = notes[k] - 0.8f * expf(-t / 0.015f); /* chega em ~40 ms */
            float f0 = 440.0f * exp2f((m - 69.0f) / 12.0f), env = expf(-2.5f * t) * (i < 48 ? i / 48.0f : 1.0f);
            for (int h = 1; h <= 10; h++) {
                ph[h] += 6.2831853f * f0 * h / SR;
                x[st + i] += 0.2f * env * sinf(ph[h]) / h;
            }
            if (i < 200) x[st + i] += 0.1f * rg_rand() * (1.0f - i / 200.0f);
        }
    }
    Guitar g; EventQueue q; evq_init(&q);
    guitar_init(&g, SR, &q); guitar_reset(&g);
    int k = -1, ok = 0; float wrong_ms = 0, worst = 0; int first_pos = -1, cur = -1;
    for (int pos = 0; pos + PITCH_HOP <= len; pos += PITCH_HOP) {
        int kk = (int)((pos / (float)SR - 0.3f) / 0.6f);
        if (kk != k) {
            if (k >= 0 && k < 8 && cur == notes[k]) ok++;
            k = kk; first_pos = -1; cur = -1;
        }
        guitar_process_hop(&g, x + pos);
        Event e;
        while (evq_pop(&q, &e)) if (e.type == EV_NOTE_ON && k >= 0 && k < 8) {
            if (first_pos < 0) first_pos = pos;
            if (e.note == notes[k] && cur != notes[k] && first_pos >= 0) {
                float w = (pos - first_pos) * 1000.0f / SR;
                wrong_ms += w;
                if (w > worst) worst = w;
            }
            cur = e.note;
        }
    }
    if (k >= 0 && k < 8 && cur == notes[k]) ok++;
    guitar_free(&g);
    free(x);
    printf("  nota final certa: %d/8 | tempo na nota errada: média %.1f ms, pior %.1f ms\n", ok, wrong_ms / 8, worst);
    CHECK(ok == 8, "nota final errada depois de chegar de meio tom abaixo");
    CHECK(worst <= 25.0f, "nota errada por tempo demais no começo");
}

/* Ponte entre dois aparelhos com relógios diferentes: sem faltar nem
   sobrar amostra depois de acomodar, e o seno continua limpo */
#include "../src/drift.h"
static void test_drift(void)
{
    printf("Teste 8b: entrada e saída em aparelhos diferentes (relógios diferentes)\n");
    const double ppms[5] = {0.0, 300.0, -300.0, 1000.0, -1000.0};
    for (int k = 0; k < 5; k++) {
        Drift d;
        drift_init(&d, 2, 480 + 128 + 64);
        double sr = 48000.0, cap_sr = sr * (1.0 + ppms[k] * 1e-6);
        double t_cap = 0, t_play = 0, ph = 0;
        int secs = 60, nout = (int)(secs * sr), got = 0;
        float *y = malloc(sizeof(float) * nout), in[480 * 2], out[128 * 2];
        int minf = 1 << 30, maxf = 0;
        unsigned under_after = 0, over_after = 0;
        while (got + 128 <= nout) {
            if (t_cap <= t_play) {
                for (int i = 0; i < 480; i++) { float v = 0.5f * (float)sin(ph); in[2 * i] = v; in[2 * i + 1] = -v; ph += 6.283185307179586 * 997.0 / cap_sr; }
                drift_push(&d, in, 480);
                t_cap += 480.0 / cap_sr;
            } else {
                unsigned u0 = d.underruns, o0 = d.overruns;
                drift_pull(&d, out, 128);
                for (int i = 0; i < 128; i++) y[got + i] = out[2 * i];
                got += 128;
                t_play += 128.0 / sr;
                if (t_play > 30.0) {
                    under_after += d.underruns - u0;
                    over_after += d.overruns - o0;
                    int f = drift_fill(&d);
                    if (f < minf) minf = f;
                    if (f > maxf) maxf = f;
                }
            }
        }
        /* pureza do seno no último segundo: DFT com janela Blackman-Harris;
           energia fora de ±20 Hz do seno = estalos/distorção */
        int n = 16384, a0 = nout - n - 256;
        double sig = 0, res = 0;
        for (int b = 1; b < n / 2; b += 1) {
            double f = (double)b * sr / n;
            if (f > 4000.0 && b % 4) continue; /* agudos: amostra 1 a cada 4 casas */
            double re = 0, im = 0;
            for (int i = 0; i < n; i++) {
                double x = 2 * 3.141592653589793 * i / (n - 1);
                double w = 0.35875 - 0.48829 * cos(x) + 0.14128 * cos(2 * x) - 0.01168 * cos(3 * x);
                double ang = 2 * 3.141592653589793 * b * i / n;
                re += w * y[a0 + i] * cos(ang); im -= w * y[a0 + i] * sin(ang);
            }
            double p2 = (re * re + im * im) * (f > 4000.0 ? 4 : 1);
            if (fabs(f - 997.0) < 20.0) sig += p2; else res += p2;
        }
        double snr = 10 * log10(sig / (res + 1e-30));
        int pass = under_after == 0 && over_after == 0 && snr > 60.0;
        printf("  relógio da entrada %+6.0f ppm: falhas depois de 30 s %u/%u, fila %d..%d quadros (alvo %d), passo %.6f, seno limpo %.0f dB %s\n",
               ppms[k], under_after, over_after, minf, maxf, d.target, d.ratio, snr, pass ? "ok" : "ERRO");
        CHECK(pass, "ponte entre aparelhos: falhas ou som sujo");
        free(y);
        drift_free(&d);
    }
}

/* Modo Direto com harmonizador e arpejador: a corda continua sendo a voz
   principal (nenhuma voz do synth com a nota da guitarra), a harmonia sai
   do synth; com o arpejador, ele toca e a voz direta fica quieta */
static void test_direct_harm_arp(void)
{
    printf("Teste 1f: modo Direto com harmonizador e arpejador\n");
    for (int mode = 0; mode < 2; mode++) {
        static Engine e;
        engine_init(&e, SR);
        params_init();
        param_set(P_INPUT_MODE, 2);
        param_set(P_GTR_DIRECT, 1);
        param_set(P_GTR_BLEND, 0);
        if (mode == 0) param_set(P_HARM_ON, 1);
        else { param_set(P_ARP_ON, 1); param_set(P_HARM_ON, 0); }
        params_smooth_snap();
        int len = (int)(1.2f * SR);
        float *x = calloc(len, sizeof(float)), out[128];
        rg_seed = 9;
        rg_string(x, len, (int)(0.1f * SR), 52, 0.25f, 1.0f, SR, 0.15f);
        int harm_v = 0, audio_v = 0, arp_v = 0;
        double direct_e = 0;
        for (int h = 0; h + 64 <= len; h += 64) {
            engine_process(&e, x + h, 1, out, 64);
            if (h > (int)(0.4f * SR) && h < (int)(0.9f * SR)) {
                for (int i = 0; i < MAX_VOICES; i++) {
                    const Voice *v = &e.synth.voices[i];
                    if (!v->active || v->amp_env.stage == ENV_RELEASE) continue;
                    if (v->source == SRC_HARM) harm_v++;
                    else if (v->source == SRC_AUDIO) audio_v++;
                    else arp_v++;
                }
                direct_e += e.direct.gate;
            }
        }
        engine_free(&e);
        free(x);
        if (mode == 0) {
            int pass = harm_v > 0 && audio_v == 0 && direct_e > 0;
            printf("  harmonizador: vozes de harmonia %s, voz da guitarra no synth %s, corda tocando %s  %s\n",
                   harm_v ? "sim" : "não", audio_v ? "sim" : "não", direct_e > 0 ? "sim" : "não", pass ? "ok" : "ERRO");
            CHECK(pass, "Direto + harmonizador: a harmonia não saiu ou a nota foi dobrada");
        } else {
            int pass = (arp_v + audio_v) > 0 && direct_e == 0;
            printf("  arpejador: notas do arpejador %s, voz direta quieta %s  %s\n",
                   (arp_v + audio_v) ? "sim" : "não", direct_e == 0 ? "sim" : "não", pass ? "ok" : "ERRO");
            CHECK(pass, "Direto + arpejador: o arpejador não tocou ou a corda tocou junto");
        }
    }
}

/* desfazer/refazer: um arraste vira um passo; configuração não entra */
static Undo undo_t;
static void test_undo(void)
{
    printf("Teste 10: desfazer / refazer\n");
    params_init();
    Undo *u = &undo_t;
    float c0 = param_get(P_CUTOFF), r0 = param_get(P_RESONANCE);
    undo_init(u, "Inicial", 0);
    /* arrastando o corte em vários quadros: um passo só, ao soltar */
    double t = 0;
    for (int i = 1; i <= 10; i++) { param_set(P_CUTOFF, c0 + 100.0f * i); undo_track(u, t += 0.016, true, "Inicial", 0); }
    for (int i = 0; i < 40; i++) undo_track(u, t += 0.016, false, "Inicial", 0);
    float c1 = param_get(P_CUTOFF);
    /* um preset carregado (vários parâmetros e o nome de uma vez) */
    param_set(P_RESONANCE, r0 + 0.3f);
    param_set(P_CUTOFF, 300.0f);
    for (int i = 0; i < 40; i++) undo_track(u, t += 0.016, false, "Baixo", 3);
    /* configuração do equipamento: não vira passo */
    param_set(P_GTR_GAIN, 3.0f);
    for (int i = 0; i < 40; i++) undo_track(u, t += 0.016, false, "Baixo", 3);
    int ok = 1;
    const UndoSnap *s = undo_undo(u, "Baixo", 3);
    ok &= s && !strcmp(s->name, "Inicial") && param_get(P_CUTOFF) == c1 && param_get(P_RESONANCE) == r0;
    ok &= param_get(P_GTR_GAIN) == 3.0f; /* configuração fica como está */
    s = undo_undo(u, "Inicial", 0);
    ok &= s && param_get(P_CUTOFF) == c0;
    ok &= undo_undo(u, "Inicial", 0) == NULL;
    s = undo_redo(u, "Inicial", 0);
    ok &= s && param_get(P_CUTOFF) == c1;
    s = undo_redo(u, "Inicial", 0);
    ok &= s && !strcmp(s->name, "Baixo") && s->preset == 3 && param_get(P_CUTOFF) == 300.0f;
    ok &= undo_redo(u, "Baixo", 3) == NULL;
    /* mudar algo depois de desfazer apaga o refazer */
    undo_undo(u, "Baixo", 3);
    param_set(P_RESONANCE, r0 + 0.1f);
    ok &= undo_redo(u, "Inicial", 0) == NULL && fabsf(param_get(P_RESONANCE) - (r0 + 0.1f)) < 1e-4f;
    s = undo_undo(u, "Inicial", 0);
    ok &= s && param_get(P_RESONANCE) == r0 && param_get(P_CUTOFF) == c1;
    printf("  arraste = 1 passo, preset = 1 passo com o nome, configuração fora, refazer some depois de mexer %s\n", ok ? "ok" : "ERRO");
    CHECK(ok, "desfazer/refazer não voltou os valores certos");
}

/* som de teste do assistente: toca mesmo com o synth mudo, e para sozinho */
static void test_test_tone(void)
{
    printf("Teste 11: som de teste da saída\n");
    static Engine e;
    engine_init(&e, SR);
    params_init();
    param_set(P_INPUT_MODE, 2); param_set(P_GTR_BLEND, 1); /* só guitarra: synth mudo */
    params_smooth_snap();
    static float in[64], out[128];
    engine_test_tone(&e);
    float pk_on = 0, pk_after = 0;
    for (int b = 0; b < (int)(SR * 1.6f) / 64; b++) {
        engine_process(&e, in, 1, out, 64);
        for (int i = 0; i < 128; i++) {
            if (b * 64 < SR * 1.1f) pk_on = fmaxf(pk_on, fabsf(out[i]));
            else if (b * 64 > SR * 1.4f) pk_after = fmaxf(pk_after, fabsf(out[i]));
        }
    }
    engine_free(&e);
    int ok = pk_on > 0.08f && pk_after < 1e-4f;
    printf("  pico tocando %.2f, depois %.5f %s\n", pk_on, pk_after, ok ? "ok" : "ERRO");
    CHECK(ok, "som de teste não tocou ou não parou");
}

/* Bateria: o kit descompacta; cada groove toca todos os golpes num ciclo,
   em qualquer BPM; viradas a cada 4 compassos; o looper fecha no compasso
   e a bateria não entra no loop. */
static void test_drums(void)
{
    printf("Teste 12: bateria\n");
    int ok = drums_prepare();
    printf("  kit descompactado %s\n", ok ? "ok" : "ERRO");
    CHECK(ok, "kit da bateria não descompactou");
    if (!ok) return;
    static Drums d;
    static float l[256], r[256];
    int all = 1, bad = -1;
    for (int gi = 0; gi < DRUM_GROOVE_COUNT && all; gi++) {
        for (int k = 0; k < 2; k++) {
            float bpm = k ? 140.0f : 75.0f;
            params_init();
            param_set(P_DRUM_ON, 1); param_set(P_DRUM_STYLE, gi); param_set(P_DRUM_FILL_EVERY, 0);
            params_smooth_snap();
            drums_init(&d, SR);
            long long frames = (long long)llround(DRUM_GROOVES[gi].bars * 4 * 60.0 / bpm * SR);
            for (long long p = 0; p < frames; p += 256) {
                int m = frames - p < 256 ? (int)(frames - p) : 256;
                memset(l, 0, sizeof l); memset(r, 0, sizeof r);
                drums_process(&d, l, r, m, bpm);
            }
            if (d.hits != DRUM_GROOVES[gi].n) { all = 0; bad = gi; }
        }
    }
    printf("  %d grooves: cada ciclo toca todos os golpes, a 75 e a 140 BPM %s\n", DRUM_GROOVE_COUNT, all ? "ok" : "ERRO");
    if (!all) printf("  (falhou: %s)\n", DRUM_GROOVES[bad].name);
    CHECK(all, "groove perdeu ou repetiu golpes");

    /* onde cai o primeiro bumbo: no tempo 1 (com o jeito do baterista, a menos de 40 ms) */
    params_init();
    param_set(P_DRUM_ON, 1); param_set(P_DRUM_STYLE, 0); param_set(P_DRUM_FILL_EVERY, 0); param_set(P_DRUM_VOL, 0);
    params_smooth_snap();
    drums_init(&d, SR);
    int first = -1;
    for (int p = 0; p < SR && first < 0; p += 256) {
        memset(l, 0, sizeof l); memset(r, 0, sizeof r);
        drums_process(&d, l, r, 256, 120);
        for (int i = 0; i < 256; i++) if (fabsf(l[i]) > 0.01f) { first = p + i; break; }
    }
    float lead_ms = (first - 0.12 * 60.0 / 120 * SR) * 1000.0f / SR;
    ok = first >= 0 && fabsf(lead_ms) < 40;
    printf("  primeiro golpe %.1f ms do tempo 1 %s\n", lead_ms, ok ? "ok" : "ERRO");
    CHECK(ok, "primeiro golpe fora do tempo");

    /* plugin: segue a DAW. Parada: nada. Tocando do começo: um ciclo = todos os
       golpes. Pulou para o meio da música: continua do ponto certo. */
    {
        params_init();
        param_set(P_DRUM_ON, 1); param_set(P_DRUM_STYLE, 0); param_set(P_DRUM_FILL_EVERY, 0);
        params_smooth_snap();
        drums_init(&d, SR);
        for (int b = 0; b < 100; b++) drums_process_host(&d, l, r, 256, 120, -1);
        int ok1 = d.hits == 0;
        const DrumGroove *g = &DRUM_GROOVES[0];
        double beats = 0, bpb = 256 * 120.0 / 60.0 / SR;
        double end = g->bars * 4.0;
        while (beats + bpb <= end + 1e-9) {
            memset(l, 0, sizeof l); memset(r, 0, sizeof r);
            drums_process_host(&d, l, r, 256, 120, beats);
            beats += bpb;
        }
        long long hits_cycle = d.hits;
        drums_process_host(&d, l, r, 256, 120, 37.3); /* pulo */
        double want = fmod(37.3 + 0.12, end) + bpb;
        int ok3 = fabs(d.beat - want) < 1e-6;
        long long before = d.hits;
        for (int b = 0; b < 200; b++) drums_process_host(&d, l, r, 256, 120, -1); /* parou */
        int ok4 = d.hits == before;
        ok = ok1 && llabs(hits_cycle - g->n) <= 1 && ok3 && ok4;
        printf("  plugin: parada não toca, um ciclo = %lld de %d golpes, pulo para o tempo 37,3 segue dali, parou parou %s\n",
               hits_cycle, g->n, ok ? "ok" : "ERRO");
        CHECK(ok, "bateria não segue a DAW");
    }

    /* viradas a cada 4 compassos: 8 compassos = 2 viradas e 2 pratos depois */
    params_init();
    param_set(P_DRUM_ON, 1); param_set(P_DRUM_STYLE, 8); param_set(P_DRUM_FILL_EVERY, 1);
    params_smooth_snap();
    drums_init(&d, SR);
    int fills = 0, prev = 0;
    long long frames = (long long)(8 * 4 * 60.0 / 120 * SR);
    for (long long p = 0; p < frames; p += 256) {
        memset(l, 0, sizeof l); memset(r, 0, sizeof r);
        drums_process(&d, l, r, 256, 120);
        int f = atomic_load(&d.st_fill);
        if (f && !prev) fills++;
        prev = f;
    }
    ok = fills == 2;
    printf("  viradas a cada 4 compassos: %d em 8 compassos %s\n", fills, ok ? "ok" : "ERRO");
    CHECK(ok, "viradas fora do lugar");

    /* looper junto: fecha no compasso; a bateria não é gravada no loop */
    static Engine e;
    engine_init(&e, SR);
    params_init();
    param_set(P_DRUM_ON, 1); param_set(P_DRUM_STYLE, 0); param_set(P_DRUM_LOOP_SYNC, 1); param_set(P_BPM, 120);
    param_set(P_INPUT_MODE, 0);
    params_smooth_snap();
    static float in[256], out[512];
    const int bar = (int)lrint(4 * 60.0 / 120 * SR);
    int results[2] = {0, 0};
    float press[2] = {2.3f, 2.1f};
    for (int c = 0; c < 2; c++) {
        looper_command(&e.looper, LCMD_CLEAR);
        engine_process(&e, in, 1, out, 256);
        looper_command(&e.looper, LCMD_REC);
        int t = 0;
        int pressed = 0;
        while (t < bar * 5) {
            if (!pressed && t >= (int)(press[c] * bar)) { looper_command(&e.looper, LCMD_REC); pressed = 1; }
            engine_process(&e, in, 1, out, 256);
            t += 256;
        }
        results[c] = e.looper.len;
    }
    /* metrônomo ligado com a bateria tocando: não clica */
    param_set(P_METRO_ON, 1);
    float clicks = 0;
    for (int b = 0; b < (int)(SR * 2) / 256; b++) { engine_process(&e, in, 1, out, 256); clicks = fmaxf(clicks, e.click_env); }
    int quiet = clicks == 0;
    param_set(P_DRUM_ON, 0);
    for (int b = 0; b < (int)(SR * 2) / 256; b++) { engine_process(&e, in, 1, out, 256); clicks = fmaxf(clicks, e.click_env); }
    quiet &= clicks > 0;
    param_set(P_METRO_ON, 0);
    printf("  metrônomo quieto com a bateria, volta sem ela %s\n", quiet ? "ok" : "ERRO");
    CHECK(quiet, "metrônomo e bateria juntos");
    double peak = 0;
    for (int i = 0; i < e.looper.len; i++) peak = fmax(peak, fabs(e.looper.l[i]));
    engine_free(&e);
    ok = results[0] == 3 * bar && results[1] == 2 * bar && peak < 1e-6;
    printf("  looper: fechado em 2,3 compassos -> %.2f; em 2,1 -> %.2f compassos; bateria fora do loop (pico %.6f) %s\n",
           (double)results[0] / bar, (double)results[1] / bar, peak, ok ? "ok" : "ERRO");
    CHECK(ok, "looper não fechou no compasso (ou gravou a bateria)");
}

/* lá de referência e afinações: com A4 = 432 Hz a nota 69 do synth sai em
   432 Hz e uma corda em 432 Hz é a nota 69; a corda mais perto da afinação */
static void test_tuning_ref(void)
{
    printf("Teste 13: lá de referência e afinações\n");
    static Engine e;
    engine_init(&e, SR);
    params_init();
    param_set(P_TUNE_REF, 432); param_set(P_INPUT_MODE, 0);
    param_set(P_OSC1_WAVE, 0); param_set(P_OSC_MIX, 0); param_set(P_DETUNE, 0);
    param_set(P_DIST_ON, 0); param_set(P_CHO_ON, 0); param_set(P_PHA_ON, 0); param_set(P_DLY_ON, 0); param_set(P_REV_ON, 0);
    params_smooth_snap();
    static float out[2 * 256];
    float *mono = calloc(SR + 256, sizeof(float));
    engine_ui_event(&e, EV_NOTE_ON, 69, 100);
    for (int p = 0; p < SR; p += 256) {
        engine_process(&e, NULL, 0, out, 256);
        for (int i = 0; i < 256; i++) mono[p + i] = out[2 * i];
    }
    engine_free(&e);
    /* frequência pelos cruzamentos de zero (subindo) da segunda metade */
    int first = -1, last = -1, n = 0;
    for (int i = SR / 2; i < SR; i++)
        if (mono[i - 1] < 0 && mono[i] >= 0) { if (first < 0) first = i; last = i; n++; }
    double hz = n > 1 ? (n - 1) * (double)SR / (last - first) : 0;
    free(mono);
    float m = hz_to_midi(432.0f);
    pitch_set_a4(440);
    int ok = fabs(hz - 432) < 1.0 && fabsf(m - 69) < 0.01f;
    printf("  A4 = 432 Hz: synth toca %.1f Hz; 432 Hz vira a nota %.2f %s\n", hz, m, ok ? "ok" : "ERRO");
    CHECK(ok, "lá de referência não vale para o synth ou a detecção");
    const Tuning *dd = &TUNINGS[3]; /* DADGAD */
    ok = dd->n == 6 && tuning_nearest_string(dd, 38.2f) == 0 && tuning_nearest_string(dd, 56.6f) == 4 &&
         tuning_nearest_string(&TUNINGS[0], 50) == -1 && TUNING_COUNT == TUNING_N;
    int names = 1;
    for (const char *c = TUNING_NAMES; *c; c++) names += *c == ';';
    ok &= names == TUNING_COUNT;
    printf("  %d afinações; DADGAD acha a corda mais perto; cromático não tem cordas %s\n", TUNING_COUNT, ok ? "ok" : "ERRO");
    CHECK(ok, "tabela de afinações errada");
}

int main(void)
{
    params_init();
    test_open_strings();
    test_chromatic();
    test_silence();
    test_riff();
    test_octave_jumps();
    test_legato();
    test_real_guitar();
    test_direct_mode();
    test_direct_harm_arp();
    test_gate_calibration();
    test_gain_calibration();
    test_chords();
    test_drift();
    test_fast_attack();
    test_fast_attack_noise();
    test_repick();
    test_scoop();
    test_fx();
    test_guitar_fx();
    test_gain_and_bends();
    test_limiter();
    test_auto_level();
    test_overdrive();
    test_cab_ir();
    test_wah();
    test_octave();
    test_pedal_order();
    test_diag_tiny_blocks();
    test_lfo_unison();
    test_filter_types();
    test_smoothing();
    test_denormals();
    test_arp();
    test_harmonizer();
    test_midi_out();
    test_latency_meter();
    test_looper();
    test_presets();
    test_undo();
    test_test_tone();
    test_drums();
    test_tuning_ref();
    render_demo();
    printf(failures ? "\n%d falha(s)\n" : "\nTodos os testes passaram.\n", failures);
    return failures ? 1 : 0;
}
