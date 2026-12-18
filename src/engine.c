#include "engine.h"
#ifdef HAVE_ASIO
#include "audio_asio.h"
#endif

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>

#include "miniaudio.h"
#include "drift.h"
#include "params.h"

/* ------------------------------------------------------------------ */
/* Denormais: quando a cauda de um reverb/delay vai sumindo, os números */
/* ficam tão pequenos que alguns processadores passam a calculá-los    */
/* dezenas de vezes mais devagar -> picos de CPU e estalos. FTZ/DAZ    */
/* manda o processador tratá-los como zero.                            */
/* ------------------------------------------------------------------ */
#if defined(__x86_64__) || defined(_M_X64) || defined(__SSE__)
#include <xmmintrin.h>
void engine_disable_denormals(void) { _mm_setcsr(_mm_getcsr() | 0x8040); } /* FTZ | DAZ */
#elif defined(__aarch64__)
#include <stdint.h>
void engine_disable_denormals(void)
{
    uint64_t fpcr;
    __asm__ __volatile__("mrs %0, fpcr" : "=r"(fpcr));
    fpcr |= (1ULL << 24); /* FZ */
    __asm__ __volatile__("msr fpcr, %0" : : "r"(fpcr));
}
#else
void engine_disable_denormals(void) {}
#endif

struct EngineAudio {
    ma_context   ctx;
    int          ctx_ok;
    ma_device    dev;
    ma_device_id play_id[MAX_AUDIO_DEVS], cap_id[MAX_AUDIO_DEVS];
    /* entrada e saída em aparelhos diferentes: duas conexões e uma ponte
       que absorve a diferença entre os relógios */
    int          split;
    ma_device    cap_dev;
    Drift        drift;
    float       *bridge_in;   /* entrada já acertada ao relógio da saída */
    int          bridge_cap;  /* quadros que cabem em bridge_in */
};

#define LIM_THRESH 0.891f /* -1 dBFS */
#define TWO_PI_F 6.28318530717959f

int engine_init(Engine *e, float sr)
{
    memset(e, 0, sizeof *e);
    e->sr = sr;
    e->host_beats = -1.0;
    for (int i = 0; i < 128; i++) e->chord_map[i] = -1;
    evq_init(&e->q_ui);
    evq_init(&e->q_midi);
    evq_init(&e->q_gtr);
    synth_init(&e->synth, sr);
    arp_init(&e->arp);
    e->gtr_arp_note = -1;
    e->gtr_last_note = 52.0f; /* Mi da corda Ré: meio do braço */
    evq_init(&e->q_mout);
    e->mout_audio_note = -1;
    for (int i = 0; i < 2 * 128 * 2; i++) (&e->harm_map[0][0][0])[i] = -1;
    e->harm_audio[0] = e->harm_audio[1] = -1;
    if (fx_init(&e->fx, sr) < 0) return -1;
    if (gtrfx_init(&e->gfx, sr) < 0) return -1;
    if (looper_init(&e->looper, sr, 60.0f) < 0) return -1;
    drums_init(&e->drums, sr);
    /* análise da guitarra perto de 48 kHz */
    e->gtr_dec = sr > 66000.0f ? (int)lroundf(sr / 48000.0f) : 1;
    {
        /* passa-baixa Butterworth de 4ª ordem (2 biquads) em 0,45 da nova taxa */
        float fc = 0.45f * (sr / e->gtr_dec) / 2.0f, w = 2.0f * 3.14159265f * fc / sr, cw = cosf(w), sw = sinf(w);
        const float qs[2] = {0.5411961f, 1.3065630f};
        for (int k = 0; k < 2; k++) {
            float al = sw / (2.0f * qs[k]), a0 = 1.0f + al;
            e->gtr_dec_b[k][0] = (1.0f - cw) / 2.0f / a0;
            e->gtr_dec_b[k][1] = (1.0f - cw) / a0;
            e->gtr_dec_b[k][2] = (1.0f - cw) / 2.0f / a0;
            e->gtr_dec_b[k][3] = -2.0f * cw / a0;
            e->gtr_dec_b[k][4] = (1.0f - al) / a0;
        }
    }
    if (guitar_init(&e->guitar, sr / e->gtr_dec, &e->q_gtr) < 0) return -1;
    direct_init(&e->direct, sr);
    e->direct_on = -1;
    if (fring_init(&e->rec_ring, REC_RING_SIZE) < 0) return -1;
    if (fring_init(&e->rec_gtr_ring, REC_RING_SIZE) < 0) return -1;
    e->audio = calloc(1, sizeof *e->audio);
    if (!e->audio) return -1;
    atomic_init(&e->scope_pos, 0);
    atomic_init(&e->peak, 0.0f);
    e->lim_gain = 1.0f;
    e->lim_rel = 1.0f - expf(-1.0f / (0.12f * sr));
    engine_diag_reset(e);
    atomic_init(&e->beat, 0);
    atomic_init(&e->rec_on, false);
    atomic_init(&e->lat_state, LAT_IDLE);
    atomic_init(&e->test_tone, 0);
    atomic_init(&e->lat_result, -1);
    for (int i = 0; i < 128; i++) atomic_init(&e->notes_on[i], 0);
    for (int i = 0; i < SCOPE_SIZE; i++) atomic_init(&e->scope[i], 0.0f);
    return 0;
}

void engine_free(Engine *e)
{
    engine_close(e);
#ifdef HAVE_ASIO
    asio_shutdown();
#endif
    if (e->audio && e->audio->ctx_ok) ma_context_uninit(&e->audio->ctx);
    free(e->audio);
    e->audio = NULL;
    guitar_free(&e->guitar);
    looper_free(&e->looper);
    fx_free(&e->fx);
    gtrfx_free(&e->gfx);
    fring_free(&e->rec_ring);
    fring_free(&e->rec_gtr_ring);
}

void engine_latency_start(Engine *e)
{
    atomic_store(&e->lat_result, -1);
    atomic_store(&e->lat_state, LAT_NOISE);
}

/* Roda no fim de cada bloco do callback */

/* relógio monotônico (s), para o diagnóstico */
#ifdef _WIN32
#include <windows.h>
static double mono_now(void)
{
    static LARGE_INTEGER f;
    LARGE_INTEGER c;
    if (!f.QuadPart) QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&c);
    return (double)c.QuadPart / (double)f.QuadPart;
}
#else
#include <time.h>
static double mono_now(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec + t.tv_nsec * 1e-9;
}
#endif

void engine_diag_reset(Engine *e)
{
    EngineDiag *d = &e->diag;
    atomic_store(&d->cpu_avg, 0.0f);
    atomic_store(&d->cpu_peak, 0.0f);
    atomic_store(&d->overloads, 0);
    atomic_store(&d->dropouts, 0);
    atomic_store(&d->in_clips, 0);
    atomic_store(&d->limited, 0);
    atomic_fetch_add(&d->resets, 1);
    /* a interface chama isto com o áudio rodando: o que só a thread de áudio
       mexe (o relógio da conta de picotes) ela mesma zera, ao ver o pedido */
    const EngineAudio *a = e->audio;
    atomic_store(&d->bridge_base, a && a->split ? a->drift.underruns + a->drift.overruns : 0u);
    atomic_store(&d->reset_req, 1);
}

/* Chamada de áudio do app. O sistema entrega em rajadas (várias chamadas
   seguidas e uma pausa maior, conforme o período interno do aparelho), então
   uma pausa sozinha não quer dizer nada. O que denuncia um picote: o áudio
   entregue fica para trás do relógio de vez. Compara o relógio com o total
   entregue; o menor atraso de cada meio segundo só sobe num picote (a
   diferença de relógio entre aparelho e computador é de centésimos de ms). */
static void diag_callback(Engine *e, int frames)
{
    EngineDiag *d = &e->diag;
    if (!d->gaps_on) return;
    double t = mono_now();
    if (d->warm_until > 0) {
        if (t < d->warm_until) return;
        d->warm_until = 0;
        engine_diag_reset(e); /* começa a contar com o áudio já estável */
    }
    if (atomic_exchange_explicit(&d->reset_req, 0, memory_order_acq_rel)) d->t0 = 0;
    if (d->t0 == 0) {
        d->t0 = d->win_start = t;
        d->frames_total = 0;
        d->win_min = 1e9;
        d->prev_min = -1;
    }
    double lag = (t - d->t0) - d->frames_total / e->sr;
    if (lag < d->win_min) d->win_min = lag;
    if (t - d->win_start >= 0.5) {
        if (d->prev_min >= -0.5 && d->win_min - d->prev_min > 0.003) atomic_fetch_add_explicit(&d->dropouts, 1, memory_order_relaxed);
        d->prev_min = d->win_min;
        d->win_min = 1e9;
        d->win_start = t;
    }
    d->frames_total += frames;
}

static void latency_step(Engine *e, const float *in, int ch, float *out, int frames)
{
    int st = atomic_load_explicit(&e->lat_state, memory_order_relaxed);
    if (st == LAT_IDLE || st == LAT_DONE || st == LAT_FAIL) return;
    if (!in) { atomic_store(&e->lat_state, LAT_FAIL); return; } /* sem entrada aberta */
    float peak = 0;
    for (int i = 0; i < frames * ch; i++) peak = fmaxf(peak, fabsf(in[i]));
    switch (st) {
    case LAT_NOISE: /* 150 ms ouvindo o ruído de fundo */
        if (e->lat_deadline == 0) { e->lat_deadline = e->sample_clock + (long long)(0.15f * e->sr); e->lat_noise = 0; }
        e->lat_noise = fmaxf(e->lat_noise, peak);
        if (e->sample_clock >= e->lat_deadline) atomic_store(&e->lat_state, LAT_CLICK);
        break;
    case LAT_CLICK: { /* clique curto e forte, por cima do som */
        int n = frames < 48 ? frames : 48;
        for (int i = 0; i < n; i++) {
            float v = ((i / 4) % 2 ? -0.7f : 0.7f) * (1.0f - i / 48.0f);
            out[2 * i] = v;
            out[2 * i + 1] = v;
        }
        e->lat_t0 = e->sample_clock;
        e->lat_deadline = e->sample_clock + (long long)e->sr; /* desiste depois de 1 s */
        atomic_store(&e->lat_state, LAT_LISTEN);
        break;
    }
    case LAT_LISTEN: {
        float thr = fmaxf(0.04f, e->lat_noise * 4.0f);
        for (int i = 0; i < frames; i++) {
            for (int c = 0; c < ch; c++) {
                if (fabsf(in[i * ch + c]) > thr) {
                    atomic_store(&e->lat_result, (int)(e->sample_clock + i - e->lat_t0));
                    atomic_store(&e->lat_state, LAT_DONE);
                    e->lat_deadline = 0;
                    return;
                }
            }
        }
        if (e->sample_clock + frames > e->lat_deadline) { atomic_store(&e->lat_state, LAT_FAIL); e->lat_deadline = 0; }
        break;
    }
    default: break;
    }
}

void engine_test_tone(Engine *e)
{
    e->tt_total = (int)(1.2f * e->sr);
    atomic_store(&e->test_tone, e->tt_total);
}

static void test_tone_step(Engine *e, float *out, int frames)
{
    int left = atomic_load_explicit(&e->test_tone, memory_order_relaxed);
    if (left <= 0) return;
    static const double HZ[3] = {440.0, 554.37, 659.26};
    const int total = e->tt_total, seg = total / 3;
    int n = frames < left ? frames : left;
    for (int i = 0; i < n; i++) {
        int pos = total - left + i, k = pos / seg;
        if (k > 2) k = 2;
        int ps = pos - k * seg;
        float env = fminf(1.0f, ps / (0.005f * e->sr)) * expf(-3.0f * ps / (float)seg);
        e->tt_phase += HZ[k] / e->sr;
        if (e->tt_phase >= 1) e->tt_phase -= 1;
        float v = 0.18f * env * sinf(2.0f * 3.14159265f * (float)e->tt_phase);
        out[2 * i] += v;
        out[2 * i + 1] += v;
    }
    atomic_store_explicit(&e->test_tone, left - n, memory_order_relaxed);
}

void engine_ui_event(Engine *e, EventType type, int note, int vel)
{
    Event ev = {(uint8_t)type, SRC_KEYS, (uint8_t)note, (uint8_t)vel, (float)note};
    evq_push(&e->q_ui, ev);
}

/* ------------------------------------------------------------------ */
/* Caminho das notas                                                   */
/*                                                                     */
/*  entrada -> [oitava da guitarra] -> [harmonizador] -> [arpejador]   */
/*          -> to_synth(): synth + saída MIDI                          */
/* ------------------------------------------------------------------ */

/* Saída MIDI: copia para a fila que a thread do MIDI envia */
/* "Guitarra": a nota detectada sai direto da entrada (route), antes de
   harmonizador e arpejador. "Tudo": sai o que chega ao synth (to_synth). */
static void midi_out_emit(Engine *e, const Event *ev)
{
    switch (ev->type) {
    case EV_NOTE_ON:
        if (ev->velocity == 0) break;
        if (ev->source == SRC_AUDIO) {
            /* o synth faz legato, mas no MIDI cada nota precisa de note-off */
            if (e->mout_audio_note >= 0) {
                Event off = {EV_NOTE_OFF, SRC_AUDIO, (uint8_t)e->mout_audio_note, 0, 0};
                evq_push(&e->q_mout, off);
            }
            e->mout_audio_note = ev->note;
        }
        evq_push(&e->q_mout, *ev);
        return;
    case EV_NOTE_OFF:
        if (ev->source == SRC_AUDIO) {
            if (e->mout_audio_note < 0) return;
            Event off = {EV_NOTE_OFF, SRC_AUDIO, (uint8_t)e->mout_audio_note, 0, 0};
            evq_push(&e->q_mout, off);
            e->mout_audio_note = -1;
            return;
        }
        break;
    case EV_PITCH_TRACK:
        if (ev->source != SRC_AUDIO) return; /* bend MIDI vale pro canal todo */
        break;
    case EV_CC:
        if (ev->note != 64 && ev->note != 123 && ev->note != 120) return;
        break;
    case EV_ALL_OFF:
        e->mout_audio_note = -1;
        break;
    default:
        break;
    }
    evq_push(&e->q_mout, *ev);
}

static void to_synth(Engine *e, const Event *ev)
{
    synth_handle_event(&e->synth, ev);
    if (param_geti(P_MOUT_SRC) == 2) midi_out_emit(e, ev);
}

static void sink_to_synth(void *user, const Event *ev) { to_synth((Engine *)user, ev); }

/* Arpejador (se ligado) ou direto para o synth */
static void deliver(Engine *e, Event ev, int arp_on)
{
    if (arp_on && (ev.type == EV_NOTE_ON || ev.type == EV_NOTE_OFF)) {
        if (ev.source == SRC_AUDIO) {
            /* guitarra faz legato sem note-off: solta a anterior no arpejador */
            if (e->gtr_arp_note >= 0) arp_note_off(&e->arp, e->gtr_arp_note);
            e->gtr_arp_note = -1;
            if (ev.type == EV_NOTE_ON) { arp_note_on(&e->arp, ev.note, ev.velocity); e->gtr_arp_note = ev.note; }
        } else if (ev.type == EV_NOTE_ON && ev.velocity > 0) {
            arp_note_on(&e->arp, ev.note, ev.velocity);
        } else {
            arp_note_off(&e->arp, ev.note);
        }
        return;
    }
    if (arp_on && ev.type == EV_PITCH_TRACK) return;
    if (ev.type == EV_ALL_OFF) { arp_clear(&e->arp, sink_to_synth, e); e->gtr_arp_note = -1; }
    to_synth(e, &ev);
}

/* ---------- harmonizador ---------- */
static const int SCALES[2][7] = {{0, 2, 4, 5, 7, 9, 11},  /* maior */
                                 {0, 2, 3, 5, 7, 8, 10}}; /* menor natural */

/* Sobe/desce `steps` graus na escala, mantendo notas fora dela paralelas */
static int diatonic(int note, int key, const int *sc, int steps)
{
    int rel  = ((note - key) % 12 + 12) % 12;
    int base = note - rel;
    int d = 6;
    while (d > 0 && sc[d] > rel) d--;
    int chroma = rel - sc[d];
    int t   = d + steps;
    int oct = t >= 0 ? t / 7 : -((-t + 6) / 7);
    return base + 12 * oct + sc[t - 7 * oct] + chroma;
}

int engine_harmony_notes(int note, int out[2])
{
    static const int steps[8][2] = {{2, 0}, {3, 0}, {4, 0}, {5, 0}, {7, 0}, {-2, 0}, {-7, 0}, {2, 4}};
    static const int semis[8][2] = {{4, 0}, {5, 0}, {7, 0}, {9, 0}, {12, 0}, {-3, 0}, {-12, 0}, {4, 7}};
    int iv = param_geti(P_HARM_INTERVAL), sc = param_geti(P_HARM_SCALE), key = param_geti(P_HARM_KEY);
    int count = iv == 7 ? 2 : 1, n = 0;
    for (int i = 0; i < count; i++) {
        int h = sc == 2 ? note + semis[iv][i] : diatonic(note, key, SCALES[sc], steps[iv][i]);
        if (h >= 0 && h <= 127 && h != note) out[n++] = h;
    }
    return n;
}

static void harm_release(Engine *e, int *slot, int arp_on)
{
    for (int i = 0; i < 2; i++) {
        if (slot[i] < 0) continue;
        Event off = {EV_NOTE_OFF, SRC_HARM, (uint8_t)slot[i], 0, 0};
        deliver(e, off, arp_on);
        slot[i] = -1;
    }
}

static int *harm_slot(Engine *e, const Event *ev)
{
    if (ev->source == SRC_AUDIO) return e->harm_audio;
    if (ev->source == SRC_MIDI || ev->source == SRC_KEYS) return e->harm_map[ev->source][ev->note];
    return NULL;
}

static void route(Engine *e, Event ev, int arp_on)
{
    /* Modo direto: a voz principal é a própria corda (gtr_direct.c). As
       notas reconhecidas vão para a saída MIDI, para o harmonizador (as
       vozes da harmonia saem do synth, junto com a corda) e, com o
       arpejador ligado, para ele (aí quem toca é o arpejador e a voz
       direta fica quieta). */
    int direct = e->direct_on == 1 && (ev.source == SRC_AUDIO || ev.type == EV_ONSET);
    if (direct) {
        if (ev.type == EV_ONSET) return;
        if (!arp_on && !param_geti(P_HARM_ON)) {
            if (param_geti(P_MOUT_SRC) != 0 && ev.type != EV_ALL_OFF) {
                int nn = ev.note + 12 * param_geti(P_GTR_OCTAVE);
                if (nn >= 0 && nn <= 127 && (ev.type != EV_PITCH_TRACK || param_geti(P_GTR_BENDS))) {
                    ev.value += (float)(nn - ev.note);
                    ev.note = (uint8_t)nn;
                    midi_out_emit(e, &ev);
                }
            }
            return;
        }
    }
    /* a nota da guitarra em si vai para o synth? (no Direto, só se o
       arpejador estiver tocando por ela) */
    int root = !direct || arp_on;
    if (ev.type == EV_ONSET) {
        /* Ataque imediato: o som começa na palhetada, abafado, na altura da
           última nota; o NOTE_ON que vem em seguida acerta a altura. Com o
           arpejador ligado não faz sentido (ele precisa da nota certa). */
        if (!param_geti(P_GTR_FAST) || arp_on) return;
        Event o = ev;
        o.value = e->gtr_last_note;
        synth_handle_event(&e->synth, &o);
        e->gtr_pending = 1;
        e->gtr_pending_age = 0;
        return;
    }
    if (ev.source == SRC_AUDIO) {
        int shift = 12 * param_geti(P_GTR_OCTAVE);
        int n = ev.note + shift;
        if (n < 0 || n > 127) return;
        ev.note = (uint8_t)n;
        ev.value += (float)shift;
        if (ev.type == EV_PITCH_TRACK && !param_geti(P_GTR_BENDS)) return;
        if (!param_geti(P_GTR_BENDS) && ev.type == EV_NOTE_ON) ev.value = (float)ev.note;
        if (ev.type == EV_NOTE_ON) { e->gtr_last_note = ev.value; e->gtr_pending = 0; }
        if (param_geti(P_MOUT_SRC) == 1 || (direct && param_geti(P_MOUT_SRC) != 0)) midi_out_emit(e, &ev);
    }
    if (ev.source == SRC_CHORD) { /* notas do acorde: seguem a oitava da guitarra */
        /* o note-off vai para a mesma nota que o note-on tocou, mesmo que a
           Oitava tenha mudado no meio (senão a nota ficava presa) */
        int n;
        if (ev.type == EV_NOTE_ON) {
            n = ev.note + 12 * param_geti(P_GTR_OCTAVE);
            e->chord_map[ev.note] = (n < 0 || n > 127) ? -1 : n;
        } else if (ev.type == EV_NOTE_OFF) {
            n = e->chord_map[ev.note];
            e->chord_map[ev.note] = -1;
        } else n = ev.note + 12 * param_geti(P_GTR_OCTAVE);
        if (n < 0 || n > 127) return;
        ev.note = (uint8_t)n;
        ev.value = (float)n;
        if (param_geti(P_MOUT_SRC) == 1 || (e->direct_on == 1 && param_geti(P_MOUT_SRC) != 0)) midi_out_emit(e, &ev);
    }

    int *slot = harm_slot(e, &ev);
    int is_on = ev.type == EV_NOTE_ON && ev.velocity > 0;
    int is_off = ev.type == EV_NOTE_OFF || (ev.type == EV_NOTE_ON && ev.velocity == 0);

    if (ev.type == EV_ALL_OFF) {
        for (int i = 0; i < 2 * 128 * 2; i++) (&e->harm_map[0][0][0])[i] = -1;
        for (int i = 0; i < 128; i++) e->chord_map[i] = -1;
        e->harm_audio[0] = e->harm_audio[1] = -1;
        deliver(e, ev, arp_on);
        return;
    }
    if (is_on) {
        if (slot) harm_release(e, slot, arp_on); /* legato da guitarra / mesma tecla de novo */
        if (root) deliver(e, ev, arp_on);
        int want = param_geti(P_HARM_ON) && slot && (param_geti(P_HARM_SRC) == 1 || ev.source == SRC_AUDIO);
        if (want) {
            int hs[2], n = engine_harmony_notes(ev.note, hs);
            int vel = (int)(ev.velocity * param_get(P_HARM_LEVEL));
            float bend = ev.value - (float)ev.note; /* guitarra: fração de semitom */
            for (int i = 0; i < n; i++) {
                Event h = {EV_NOTE_ON, SRC_HARM, (uint8_t)hs[i], (uint8_t)(vel < 1 ? 1 : vel), hs[i] + bend};
                deliver(e, h, arp_on);
                slot[i] = hs[i];
            }
        }
        return;
    }
    if (is_off) {
        if (root) deliver(e, ev, arp_on);
        if (slot) harm_release(e, slot, arp_on);
        return;
    }
    if (ev.type == EV_PITCH_TRACK && slot) {
        if (root) deliver(e, ev, arp_on);
        float bend = ev.value - (float)ev.note;
        for (int i = 0; i < 2; i++) {
            if (slot[i] < 0) continue;
            Event h = {EV_PITCH_TRACK, SRC_HARM, (uint8_t)slot[i], 0, slot[i] + bend};
            deliver(e, h, arp_on);
        }
        return;
    }
    if (root) deliver(e, ev, arp_on);
}

/* entrega a entrada à análise da guitarra (reduzida em projetos de taxa alta) */
static int gtr_feed(Engine *e, const float *in, int n)
{
    if (e->gtr_dec <= 1) return guitar_feed(&e->guitar, in, n);
    int k = 0;
    for (int i = 0; i < n; i++) {
        float x = in[i];
        for (int s = 0; s < 2; s++) {
            const float *b = e->gtr_dec_b[s];
            float *z = e->gtr_dec_z[s];
            float y = b[0] * x + z[0];
            z[0] = b[1] * x - b[3] * y + z[1];
            z[1] = b[2] * x - b[4] * y;
            x = y;
        }
        if (++e->gtr_dec_phase >= e->gtr_dec) { e->gtr_dec_phase = 0; e->gtr_dec_buf[k++] = x; }
    }
    return k ? guitar_feed(&e->guitar, e->gtr_dec_buf, k) : 0;
}

static void metronome(Engine *e, float *l, float *r, int n, float bpm, float master)
{
    double spb = 60.0 / bpm * e->sr;
    /* com a bateria tocando, o metrônomo fica quieto (ela já marca o tempo) */
    int on = param_geti(P_METRO_ON) && !e->drums.playing;
    float vol = param_s(P_METRO_VOL) * 0.5f;
    float decay = expf(-1.0f / (0.025f * e->sr));
    for (int i = 0; i < n; i++) {
        if (e->metro_counter <= 0) {
            e->metro_counter += spb;
            e->metro_beat = (e->metro_beat + 1) % 4;
            atomic_store_explicit(&e->beat, e->metro_beat, memory_order_relaxed);
            if (on) { e->click_env = 1; e->click_phase = 0; e->click_freq = e->metro_beat == 0 ? 1760.0f : 1100.0f; }
        }
        e->metro_counter -= 1;
        if (e->click_env > 0.001f) {
            float c = sinf(TWO_PI_F * e->click_phase) * e->click_env * vol * master;
            e->click_phase += e->click_freq / e->sr;
            e->click_env *= decay;
            l[i] += c;
            r[i] += c;
        }
    }
}

static void engine_process_inner(Engine *e, const float *in, int in_channels, float *out, int frames);

void engine_process(Engine *e, const float *in, int in_channels, float *out, int frames)
{
    double t0 = mono_now();
    engine_process_inner(e, in, in_channels, out, frames);
    /* quanto do tempo do bloco foi gasto processando */
    EngineDiag *d = &e->diag;
    if (d->warm_until > 0) return; /* o áudio ainda está se acomodando */
    /* Mede em trechos de pelo menos 64 amostras: o plugin recebe o bloco da
       DAW picado nos eventos (às vezes 1 amostra), e o custo fixo de uma
       chamada sobre um pedaço minúsculo parecia "100% do processador". */
    d->acc_time += mono_now() - t0;
    d->acc_frames += frames;
    if (d->acc_frames >= 64) {
        float load = (float)(d->acc_time / (d->acc_frames / (double)e->sr));
        d->acc_time = 0.0;
        d->acc_frames = 0;
        float avg = atomic_load_explicit(&d->cpu_avg, memory_order_relaxed);
        atomic_store_explicit(&d->cpu_avg, avg + (load - avg) * 0.02f, memory_order_relaxed);
        if (load > atomic_load_explicit(&d->cpu_peak, memory_order_relaxed)) atomic_store_explicit(&d->cpu_peak, load, memory_order_relaxed);
        if (load > 0.9f) atomic_fetch_add_explicit(&d->overloads, 1, memory_order_relaxed);
    }
    if (in && param_geti(P_INPUT_MODE) == 2) { /* entrada saturada: a distorção já vem da interface */
        int ch = in_channels > 0 ? in_channels : 1, chan = atomic_load_explicit(&e->cap_channel, memory_order_relaxed);
        if (chan < 0 || chan >= ch) chan = 0;
        for (int i = 0; i < frames; i++)
            if (fabsf(in[i * ch + chan]) >= 0.98f) { atomic_fetch_add_explicit(&d->in_clips, 1, memory_order_relaxed); break; }
    }
}

static void engine_process_inner(Engine *e, const float *in, int in_channels, float *out, int frames)
{
    engine_disable_denormals(); /* vale para esta thread; é barato repetir */
    pitch_set_a4(param_get(P_TUNE_REF)); /* lá de referência: detecção, afinador e synth */
    const int   mode   = param_geti(P_INPUT_MODE);
    const int   gtr    = mode == 2 && in != NULL;
    /* troca entre "notas" e "direto": solta o que estava soando */
    int dir = param_geti(P_GTR_DIRECT);
    if (dir != e->direct_on) {
        if (e->direct_on != -1) {
            Event off = {EV_ALL_OFF, SRC_AUDIO, 0, 0, 0.0f};
            synth_handle_event(&e->synth, &off);
        }
        direct_reset(&e->direct);
        e->gtr_pending = 0;
        e->direct_on = dir;
    }
    const int   arp_on = param_geti(P_ARP_ON);
    const float bpm    = param_get(P_BPM);
    const int   recording  = atomic_load_explicit(&e->rec_on, memory_order_relaxed);
    Event ev;

    /* 1. estado do arpejador */
    if (e->arp_was_on && !arp_on) { arp_clear(&e->arp, sink_to_synth, e); e->gtr_arp_note = -1; }
    if (!e->arp_was_on && arp_on) {
        Event off = {EV_ALL_OFF, SRC_KEYS, 0, 0, 0};
        to_synth(e, &off);
    }
    e->arp_was_on = arp_on;

    /* saída MIDI desligada ou trocada no meio de uma nota: solta tudo lá */
    int mout = param_geti(P_MOUT_SRC);
    if (mout != e->mout_prev) {
        Event off = {EV_ALL_OFF, SRC_KEYS, 0, 0, 0};
        evq_push(&e->q_mout, off);
        e->mout_audio_note = -1;
        e->mout_prev = mout;
    }

    /* 2. eventos que chegaram desde o último bloco */
    while (evq_pop(&e->q_ui, &ev))   route(e, ev, arp_on);
    while (evq_pop(&e->q_midi, &ev)) route(e, ev, arp_on);
    while (evq_pop(&e->q_gtr, &ev))  route(e, ev, arp_on);

    /* 3. entrada da guitarra: mono do canal escolhido -> detector */
    int ch = atomic_load_explicit(&e->cap_channel, memory_order_relaxed);
    if (ch >= in_channels) ch = 0;
    if (gtr) {
        int n = frames < 4096 ? frames : 4096;
        for (int i = 0; i < n; i++) e->gtr_in[i] = in[i * in_channels + ch];
    } else {
        e->synth.input_level = 0;
    }

    /* LFOs no tempo presos à grade da DAW (a cada bloco: sem deriva) */
    if (e->host_beats >= 0.0) {
        /* um LFO que reinicia a cada nota segue a nota, não a grade */
        int s1 = param_geti(P_LFO_RETRIG) ? 0 : param_geti(P_LFO_SYNC);
        int s2 = param_geti(P_LFO2_RETRIG) ? 0 : param_geti(P_LFO2_SYNC);
        lfo_align(&e->synth.lfo[0], s1, e->host_beats);
        lfo_align(&e->synth.lfo[1], s2, e->host_beats);
        lfo_align(&e->direct.lfo[0], s1, e->host_beats);
        lfo_align(&e->direct.lfo[1], s2, e->host_beats);
    }
    /* 4. gera o som em pedaços pequenos (arpejador e metrônomo precisos) */
    float peak = atomic_load_explicit(&e->peak, memory_order_relaxed) * 0.9f;
    unsigned sp = atomic_load_explicit(&e->scope_pos, memory_order_relaxed);
    for (int done = 0; done < frames; done += ENGINE_CHUNK) {
        int n = frames - done < ENGINE_CHUNK ? frames - done : ENGINE_CHUNK;
        /* parâmetros suavizados a cada pedaço de 32 amostras: sem "zíper" */
        /* pelo tamanho do pedaço: o plugin pica o bloco nos eventos, e um
           pedaço curto contando como um inteiro mudava a suavização */
        params_smooth_step(1.0f - expf(-(float)n / (0.03f * e->sr)));
        e->synth.bpm = bpm;
        synth_load_params(&e->synth);
        const float master   = param_s(P_MASTER);
        const float blend    = param_s(P_GTR_BLEND);
        const float synth_gain = gtr ? fminf(1.0f, 2.0f * (1.0f - blend)) : 1.0f;
        const float gtr_gain   = gtr ? fminf(1.0f, 2.0f * blend) : 0.0f;
        const float loop_vol   = param_s(P_LOOP_VOL);
        /* guitarra: analisa este pedaço da entrada e, se uma nota foi
           reconhecida, ela já começa neste mesmo pedaço da saída */
        if (gtr && done < 4096) {
            int m = done + n <= 4096 ? n : 4096 - done;
            if (gtr_feed(e, e->gtr_in + done, m))
                while (evq_pop(&e->q_gtr, &ev)) route(e, ev, arp_on);
            /* palhetada que não virou nota (ruído, corda abafada): solta */
            if (e->gtr_pending && (e->gtr_pending_age += n) > (int)(0.032f * e->sr)) {
                synth_onset_cancel(&e->synth);
                e->gtr_pending = 0;
            }
            e->synth.input_level = atomic_load_explicit(&e->guitar.level, memory_order_relaxed);
        }
        if (arp_on) arp_process(&e->arp, sink_to_synth, e, n, e->sr, bpm);
        synth_render_stereo(&e->synth, e->mono, e->mono_r, n);
        if (gtr && e->direct_on == 1 && !arp_on && done < 4096) {
            int m = done + n <= 4096 ? n : 4096 - done;
            /* a nota que o detector de notas confirmou (o mesmo do modo
               Notas); logo depois da palhetada, até ele confirmar a nova,
               nenhuma: o som vem dos cruzamentos da corda */
            const NoteTracker *tk = &e->guitar.tracker;
            int active = tk->current >= 0;
            float hint = active && !tk->attack_pending && e->guitar.held_hz > 0.0f ? e->guitar.held_hz : 0.0f;
            direct_process(&e->direct, &e->synth.patch, e->gtr_in + done, e->mono, e->mono_r, m,
                           atomic_load_explicit(&e->guitar.pick_count, memory_order_relaxed), hint, active);
        }
        if (recording && gtr) /* esquerda: o que entrou da guitarra, cru; direita: o synth */
            for (int i = 0; i < n && done + i < 4096; i++) {
                fring_push(&e->rec_gtr_ring, e->gtr_in[done + i]);
                fring_push(&e->rec_gtr_ring, 0.5f * (e->mono[i] + e->mono_r[i]) * synth_gain);
            }
        /* o synth passa pelos efeitos dele; a guitarra, pelos dela, e as
           duas se juntam antes do looper */
        for (int i = 0; i < n; i++) {
            e->l[i] = e->mono[i] * synth_gain;
            e->r[i] = e->mono_r[i] * synth_gain;
        }
        fx_process(&e->fx, e->l, e->r, n, bpm);
        if (gtr && gtr_gain > 0.0f && done < 4096) {
            int m = done + n <= 4096 ? n : 4096 - done;
            e->gfx.pitch_hint = atomic_load_explicit(&e->guitar.st_hz, memory_order_relaxed);
            gtrfx_process(&e->gfx, e->gtr_in + done, e->gl, e->gr, m, bpm);
            for (int i = 0; i < m; i++) {
                e->l[i] += e->gl[i] * gtr_gain;
                e->r[i] += e->gr[i] * gtr_gain;
            }
        }
        /* bateria junto com o looper: o loop fecha no fim de um compasso */
        const int sync = param_geti(P_DRUM_LOOP_SYNC) && param_geti(P_DRUM_ON) && drums_ready();
        e->looper.quant = sync ? drums_bar_frames(&e->drums, bpm) : 0;
        int was = e->looper.state;
        looper_process(&e->looper, e->l, e->r, n, loop_vol);
        if (sync && was == LOOP_EMPTY && e->looper.state == LOOP_RECORDING) drums_restart(&e->drums);
        /* a bateria entra depois do looper: não é gravada no loop (segue tocando
           por baixo), mas vai para a gravação em WAV */
        if (e->in_plugin) drums_process_host(&e->drums, e->l, e->r, n, bpm, e->host_beats);
        else drums_process(&e->drums, e->l, e->r, n, bpm);
        /* o clique do metrônomo à parte: entra no limitador junto (senão
           passava do teto), mas não vai para a gravação */
        float ckl[ENGINE_CHUNK] = {0}, ckr[ENGINE_CHUNK] = {0};
        metronome(e, ckl, ckr, n, bpm, master);
        for (int i = 0; i < n; i++) {
            float l = e->l[i] * master, r = e->r[i] * master;
            /* limitador: nada passa de -1 dBFS (as somas de reverb, delay e
               arpejo batiam no teto e distorciam); abaixo disso, intocado.
               Reduz na hora e solta devagar (~120 ms). */
            float pk = fmaxf(fabsf(l + ckl[i]), fabsf(r + ckr[i]));
            if (pk > LIM_THRESH) {
                float want = LIM_THRESH / pk;
                if (want < e->lim_gain) e->lim_gain = want;
            }
            if (e->lim_gain < 1.0f) {
                l *= e->lim_gain;
                r *= e->lim_gain;
                ckl[i] *= e->lim_gain;
                ckr[i] *= e->lim_gain;
                atomic_fetch_add_explicit(&e->diag.limited, 1, memory_order_relaxed);
                e->lim_gain += (1.0f - e->lim_gain) * e->lim_rel;
                if (e->lim_gain > 0.9999f) e->lim_gain = 1.0f;
            }
            if (recording) { fring_push(&e->rec_ring, l); fring_push(&e->rec_ring, r); }
            e->l[i] = l + ckl[i];
            e->r[i] = r + ckr[i];
        }
        for (int i = 0; i < n; i++) {
            float l = e->l[i], r = e->r[i];
            l = l > 1 ? 1 : (l < -1 ? -1 : l);
            r = r > 1 ? 1 : (r < -1 ? -1 : r);
            out[2 * (done + i)]     = l;
            out[2 * (done + i) + 1] = r;
            float m = 0.5f * (l + r);
            atomic_store_explicit(&e->scope[sp++ & (SCOPE_SIZE - 1)], m, memory_order_relaxed);
            if (fabsf(m) > peak) peak = fabsf(m);
        }
    }
    atomic_store_explicit(&e->scope_pos, sp, memory_order_relaxed);
    latency_step(e, in, in_channels, out, frames);
    test_tone_step(e, out, frames);
    e->sample_clock += frames;
    atomic_store_explicit(&e->peak, peak, memory_order_relaxed);

    /* 5. quais notas estão soando (para acender o piano) */
    unsigned char on[128] = {0};
    for (int i = 0; i < MAX_VOICES; i++) {
        const Voice *v = &e->synth.voices[i];
        if (v->active && v->amp_env.stage != ENV_RELEASE && v->note >= 0 && v->note < 128) on[v->note] = 1;
    }
    for (int i = 0; i < 128; i++) atomic_store_explicit(&e->notes_on[i], on[i], memory_order_relaxed);
}

/* ------------------------------------------------------------------ */
/* Dispositivos (miniaudio)                                            */
/* ------------------------------------------------------------------ */
#ifdef HAVE_ASIO
static void asio_process(void *user, const float *in, int in_channels, float *out, int frames)
{
    diag_callback(user, frames);
    engine_process(user, in, in_channels, out, frames);
}
int engine_has_asio(void) { return 1; }
void engine_asio_panel(Engine *e) { (void)e; asio_control_panel(); }
#else
int engine_has_asio(void) { return 0; }
void engine_asio_panel(Engine *e) { (void)e; }
#endif

static void data_callback(ma_device *d, void *out, const void *in, ma_uint32 frames)
{
    Engine *e = d->pUserData;
    diag_callback(e, (int)frames);
    engine_process(e, in, (int)d->capture.channels, out, (int)frames);
}

/* aparelhos separados: a entrada só enche a ponte... */
static void capture_callback(ma_device *d, void *out, const void *in, ma_uint32 frames)
{
    (void)out;
    Engine *e = d->pUserData;
    drift_push(&e->audio->drift, in, (int)frames);
}

/* ...e a saída puxa dela no próprio relógio e roda o motor */
static void split_playback_callback(ma_device *d, void *out, const void *in, ma_uint32 frames)
{
    (void)in;
    Engine *e = d->pUserData;
    EngineAudio *a = e->audio;
    diag_callback(e, (int)frames);
    int ch = a->drift.ch, done = 0;
    float *o = out;
    while (done < (int)frames) {
        int m = (int)frames - done;
        if (m > a->bridge_cap) m = a->bridge_cap;
        drift_pull(&a->drift, a->bridge_in, m);
        engine_process(e, a->bridge_in, ch, o + (size_t)done * 2, m);
        done += m;
    }
}

/* Entrada e saída são a mesma interface? No Windows cada lado tem um nome
   ("Alto-falantes (USB Audio CODEC)" e "Microfone (USB Audio CODEC)"): vale
   o que está no último parêntese. */
static int same_interface(const char *a, const char *b)
{
    if (!a || !b || !a[0] || !b[0]) return 0;
    if (strcmp(a, b) == 0) return 1;
    const char *pa = strrchr(a, '('), *pb = strrchr(b, '(');
    if (!pa || !pb) return 0;
    size_t la = strcspn(pa, ")"), lb = strcspn(pb, ")");
    if (la != lb || la < 3) return 0;
    for (size_t i = 0; i < la; i++)
        if (tolower((unsigned char)pa[i]) != tolower((unsigned char)pb[i])) return 0;
    return 1;
}

static const char *dev_name_or_default(const AudioDevice *list, int n, int idx)
{
    if (idx >= 0 && idx < n) return list[idx].name;
    for (int i = 0; i < n; i++) if (list[i].is_default) return list[i].name;
    return "";
}

int engine_refresh_devices(Engine *e)
{
    EngineAudio *a = e->audio;
    if (!a->ctx_ok) {
#ifdef HAVE_ASIO
        /* procura os drivers ASIO antes do miniaudio iniciar o COM */
        if (!e->null_backend) (void)asio_driver_count();
#endif
        ma_backend null_only[1] = {ma_backend_null};
        if (ma_context_init(e->null_backend ? null_only : NULL, e->null_backend ? 1 : 0, NULL, &a->ctx) != MA_SUCCESS) return -1;
        a->ctx_ok = 1;
    }
    ma_device_info *pi, *ci;
    ma_uint32 np, nc;
    if (ma_context_get_devices(&a->ctx, &pi, &np, &ci, &nc) != MA_SUCCESS) return -1;
    e->nplay = (int)(np < MAX_AUDIO_DEVS ? np : MAX_AUDIO_DEVS);
    e->ncap  = (int)(nc < MAX_AUDIO_DEVS ? nc : MAX_AUDIO_DEVS);
    for (int i = 0; i < e->nplay; i++) {
        snprintf(e->play[i].name, sizeof e->play[i].name, "%s", pi[i].name);
        a->play_id[i] = pi[i].id;
        e->play[i].is_default = pi[i].isDefault;
        e->play[i].asio = -1;
    }
#ifdef HAVE_ASIO
    /* os drivers ASIO entram no fim da lista de saídas */
    if (!e->null_backend) {
        int na = asio_driver_count();
        for (int k = 0; k < na && e->nplay < MAX_AUDIO_DEVS; k++) {
            AudioDevice *d = &e->play[e->nplay++];
            snprintf(d->name, sizeof d->name, "ASIO: %s", asio_driver_name(k));
            d->is_default = 0;
            d->asio = k;
        }
    }
#endif
    for (int i = 0; i < e->ncap; i++) {
        snprintf(e->cap[i].name, sizeof e->cap[i].name, "%s", ci[i].name);
        a->cap_id[i] = ci[i].id;
        e->cap[i].is_default = ci[i].isDefault;
    }
    return 0;
}

/* Entrada e saída em aparelhos diferentes (ex.: interface USB na entrada e
   fone na placa do PC). Uma conexão duplex só funciona bem com um relógio
   só: com dois, falta ou sobra amostra de tempos em tempos (estalos). */
static int open_split(Engine *e, int play, int cap, int cap_channel)
{
    EngineAudio *a = e->audio;
    ma_uint32 period = e->period_frames > 0 ? (ma_uint32)e->period_frames : FRAMES_PER_BUFFER;
    ma_share_mode sm = e->exclusive ? ma_share_mode_exclusive : ma_share_mode_shared;
    e->exclusive_failed = 0;

    ma_device_config cc = ma_device_config_init(ma_device_type_capture);
    cc.sampleRate         = (ma_uint32)e->sr;
    cc.periodSizeInFrames = period;
    cc.performanceProfile = ma_performance_profile_low_latency;
    cc.capture.format     = ma_format_f32;
    cc.capture.channels   = 0;
    cc.capture.pDeviceID  = (cap >= 0 && cap < e->ncap) ? &a->cap_id[cap] : NULL;
    cc.capture.shareMode  = sm;
    cc.dataCallback       = capture_callback;
    cc.pUserData          = e;
    if (ma_device_init(&a->ctx, &cc, &a->cap_dev) != MA_SUCCESS) {
        if (!e->exclusive) return -1;
        cc.capture.shareMode = ma_share_mode_shared;
        if (ma_device_init(&a->ctx, &cc, &a->cap_dev) != MA_SUCCESS) return -1;
        e->exclusive_failed = 1;
    }

    ma_device_config pc = ma_device_config_init(ma_device_type_playback);
    pc.sampleRate         = (ma_uint32)e->sr;
    pc.periodSizeInFrames = period;
    pc.performanceProfile = ma_performance_profile_low_latency;
    pc.playback.format    = ma_format_f32;
    pc.playback.channels  = 2;
    pc.playback.pDeviceID = (play >= 0 && play < e->nplay) ? &a->play_id[play] : NULL;
    pc.playback.shareMode = sm;
    pc.dataCallback       = split_playback_callback;
    pc.pUserData          = e;
    if (ma_device_init(&a->ctx, &pc, &a->dev) != MA_SUCCESS) {
        pc.playback.shareMode = ma_share_mode_shared;
        if (ma_device_init(&a->ctx, &pc, &a->dev) != MA_SUCCESS) { ma_device_uninit(&a->cap_dev); return -1; }
        if (e->exclusive) e->exclusive_failed = 1;
    }

    /* a ponte guarda um bloco de cada lado e uma folga */
    int ch = (int)a->cap_dev.capture.channels;
    int cap_period  = (int)a->cap_dev.capture.internalPeriodSizeInFrames;
    int play_period = (int)a->dev.playback.internalPeriodSizeInFrames;
    int target = cap_period + play_period + 64;
    if (drift_init(&a->drift, ch, target) < 0) { ma_device_uninit(&a->dev); ma_device_uninit(&a->cap_dev); return -1; }
    a->bridge_cap = 1024;
    a->bridge_in  = calloc((size_t)a->bridge_cap * a->drift.ch, sizeof(float));
    if (!a->bridge_in) { drift_free(&a->drift); ma_device_uninit(&a->dev); ma_device_uninit(&a->cap_dev); return -1; }
    a->split = 1;

    e->dev_ok         = 1;
    e->dev_rate       = a->dev.playback.internalSampleRate;
    e->dev_latency_ms = e->dev_rate ? 1000.0f * play_period / e->dev_rate : 0;
    e->bridge_ms      = 1000.0f * target / e->sr;
    atomic_store(&e->cap_channel, cap_channel);
    snprintf(e->dev_name, sizeof e->dev_name, "%s", a->dev.playback.name);
    snprintf(e->cap_name, sizeof e->cap_name, "%s", a->cap_dev.capture.name);
    guitar_start(&e->guitar);
    if (ma_device_start(&a->cap_dev) != MA_SUCCESS || ma_device_start(&a->dev) != MA_SUCCESS) { engine_close(e); return -1; }
    return 0;
}

int engine_open(Engine *e, int play, int cap, int cap_channel)
{
    EngineAudio *a = e->audio;
    engine_close(e);
    e->diag.gaps_on = 1;    /* o app abre o aparelho: dá para ver atrasos de chamada */
    e->diag.warm_until = mono_now() + 1.5; /* zera quando o áudio estabilizar */
    if (!a->ctx_ok && engine_refresh_devices(e) < 0) return -1;
    e->asio_error[0] = 0;
#ifdef HAVE_ASIO
    if (play >= 0 && play < e->nplay && e->play[play].asio >= 0) {
        int frames = 0;
        if (cap != -2) guitar_start(&e->guitar);
        atomic_store(&e->cap_channel, cap_channel);
        e->asio_open = 1;
        e->dev_ok    = 1; /* antes de abrir: o callback já pode chegar */
        if (asio_open(e->play[play].asio, e->sr, e->period_frames, cap != -2, asio_process, e, &frames) < 0) {
            snprintf(e->asio_error, sizeof e->asio_error, "%s", asio_error());
            e->dev_ok = e->asio_open = 0;
            guitar_stop(&e->guitar);
            return -1;
        }
        e->exclusive_failed = 0;
        e->dev_rate       = (unsigned)e->sr;
        e->dev_latency_ms = 1000.0f * frames / e->sr;
        snprintf(e->dev_name, sizeof e->dev_name, "%s", e->play[play].name);
        snprintf(e->cap_name, sizeof e->cap_name, "%s", cap == -2 ? "" : e->play[play].name);
        return 0;
    }
#endif

    const char *pname = dev_name_or_default(e->play, e->nplay, play);
    const char *cname = cap == -2 ? "" : dev_name_or_default(e->cap, e->ncap, cap);
    if (cap != -2 && !e->force_duplex && !same_interface(pname, cname))
        return open_split(e, play, cap, cap_channel);
    a->split = 0;
    e->bridge_ms = 0.0f;

    ma_device_config cfg = ma_device_config_init(cap == -2 ? ma_device_type_playback : ma_device_type_duplex);
    cfg.sampleRate         = (ma_uint32)e->sr;
    cfg.periodSizeInFrames = e->period_frames > 0 ? (ma_uint32)e->period_frames : FRAMES_PER_BUFFER;
    cfg.performanceProfile = ma_performance_profile_low_latency;
    cfg.playback.format    = ma_format_f32;
    cfg.playback.channels  = 2;
    cfg.playback.pDeviceID = (play >= 0 && play < e->nplay) ? &a->play_id[play] : NULL;
    cfg.capture.format     = ma_format_f32;
    cfg.capture.channels   = 0; /* todos os canais do dispositivo */
    cfg.capture.pDeviceID  = (cap >= 0 && cap < e->ncap) ? &a->cap_id[cap] : NULL;
    cfg.dataCallback       = data_callback;
    cfg.pUserData          = e;

    e->exclusive_failed = 0;
    if (e->exclusive) {
        cfg.playback.shareMode = ma_share_mode_exclusive;
        cfg.capture.shareMode  = ma_share_mode_exclusive;
    }
    if (ma_device_init(&a->ctx, &cfg, &a->dev) != MA_SUCCESS) {
        if (!e->exclusive) return -1;
        /* o dispositivo não aceitou o modo exclusivo: tenta o compartilhado */
        cfg.playback.shareMode = ma_share_mode_shared;
        cfg.capture.shareMode  = ma_share_mode_shared;
        if (ma_device_init(&a->ctx, &cfg, &a->dev) != MA_SUCCESS) return -1;
        e->exclusive_failed = 1;
    }
    e->dev_ok         = 1;
    e->dev_rate       = a->dev.playback.internalSampleRate;
    e->dev_latency_ms = e->dev_rate ? 1000.0f * a->dev.playback.internalPeriodSizeInFrames / e->dev_rate : 0;
    atomic_store(&e->cap_channel, cap_channel);
    snprintf(e->dev_name, sizeof e->dev_name, "%s", a->dev.playback.name);
    snprintf(e->cap_name, sizeof e->cap_name, "%s", cap == -2 ? "" : a->dev.capture.name);
    if (cap != -2) guitar_start(&e->guitar);
    if (ma_device_start(&a->dev) != MA_SUCCESS) { engine_close(e); return -1; }
    return 0;
}

unsigned engine_bridge_faults(const Engine *e)
{
    const EngineAudio *a = e->audio;
    if (!a || !a->split) return 0;
    unsigned n = a->drift.underruns + a->drift.overruns, base = atomic_load(&e->diag.bridge_base);
    return n >= base ? n - base : n;
}

void engine_close(Engine *e)
{
    e->diag.gaps_on = 0;
#ifdef HAVE_ASIO
    if (e->asio_open) {
        asio_close();
        e->asio_open = e->dev_ok = 0;
    }
#endif
    if (e->dev_ok) {
        EngineAudio *a = e->audio;
        ma_device_uninit(&a->dev); /* para o callback antes de mexer no resto */
        if (a->split) {
            ma_device_uninit(&a->cap_dev);
            drift_free(&a->drift);
            free(a->bridge_in);
            a->bridge_in = NULL;
            a->split = 0;
        }
        e->dev_ok = 0;
    }
    guitar_stop(&e->guitar);
}

int engine_capture_channels(Engine *e)
{
#ifdef HAVE_ASIO
    if (e->asio_open) return asio_input_channels();
#endif
    if (e->dev_ok && e->audio->split) return (int)e->audio->drift.ch;
    return (e->dev_ok && e->audio->dev.type == ma_device_type_duplex) ? (int)e->audio->dev.capture.channels : 0;
}
