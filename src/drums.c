#include "drums.h"
#include "params.h"
#include "miniaudio.h"
#include "drum_groove_gain.h"

#include <math.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

/* o FLAC embutido (cmake/embed.cmake) */
extern const unsigned char drum_kit_flac[];
extern const unsigned int  drum_kit_flac_size;

static bool       g_no_gain;      /* tools/drums_levels.c mede sem o ganho */
static int16_t   *g_kit;          /* estéreo intercalado, DRUM_KIT_RATE */
static long long  g_kit_frames;
static atomic_int g_state;        /* 0 = não, 1 = descompactando, 2 = pronto, 3 = falhou */

/* golpe de cada peça por camada de força e variação (round robin) */
static int g_hit[DRUM_PIECES][3][2], g_nrr[DRUM_PIECES];

static void build_lookup(void)
{
    memset(g_nrr, 0, sizeof g_nrr);
    for (int i = 0; i < DRUM_HITS; i++) {
        int p = DRUM_HIT_TABLE[i].piece, l = DRUM_HIT_TABLE[i].layer, r = DRUM_HIT_TABLE[i].rr;
        if (l < 3 && r < 2) {
            g_hit[p][l][r] = i;
            if (r + 1 > g_nrr[p]) g_nrr[p] = r + 1;
        }
    }
}

bool drums_prepare(void)
{
    int z = 0;
    if (!atomic_compare_exchange_strong(&g_state, &z, 1)) {
        while (atomic_load(&g_state) == 1) { /* outra janela está descompactando */ }
        return atomic_load(&g_state) == 2;
    }
    build_lookup();
    g_no_gain = getenv("VSYNTH_BATERIA_SEM_GANHO") != NULL;
    ma_decoder_config cfg = ma_decoder_config_init(ma_format_s16, 2, DRUM_KIT_RATE);
    ma_decoder dec;
    bool ok = false;
    if (ma_decoder_init_memory(drum_kit_flac, drum_kit_flac_size, &cfg, &dec) == MA_SUCCESS) {
        ma_uint64 frames = 0;
        if (ma_decoder_get_length_in_pcm_frames(&dec, &frames) == MA_SUCCESS && frames > 0) {
            int16_t *buf = malloc((size_t)frames * 2 * sizeof(int16_t));
            ma_uint64 got = 0;
            if (buf && ma_decoder_read_pcm_frames(&dec, buf, frames, &got) == MA_SUCCESS && got > 0) {
                g_kit = buf;
                g_kit_frames = (long long)got;
                ok = true;
            } else free(buf);
        }
        ma_decoder_uninit(&dec);
    }
    atomic_store(&g_state, ok ? 2 : 3);
    return ok;
}

bool drums_ready(void) { return atomic_load_explicit(&g_state, memory_order_acquire) == 2; }

void drums_init(Drums *d, float sr)
{
    memset(d, 0, sizeof *d);
    d->sr = sr;
    d->fill_now = -1;
    d->groove = -1;
    for (int i = 0; i < DRUM_VOICES; i++) d->v[i].hit = -1;
}

void drums_fill(Drums *d) { atomic_store(&d->want_fill, true); }

void drums_restart(Drums *d)
{
    d->beat = 0;
    d->bar = 0;
    d->fill_now = -1;
    d->crash_next = 0;
    d->need_bar = true;
}

int drums_bar_frames(const Drums *d, float bpm)
{
    return (int)lrint(4.0 * 60.0 / (bpm > 1 ? bpm : 1) * d->sr);
}

/* Os tempos dos golpes vão de um pouco antes do 1 (o baterista adianta) até
   o fim. O relógio da bateria anda LEAD tempos à frente, para que um golpe
   adiantado do 1 caia ainda no compasso dele. */
#define LEAD 0.12

static void trigger(Drums *d, int piece, int vel, int offset)
{
    if (piece < 0 || piece >= DRUM_PIECES || !g_nrr[piece]) return;
    d->hits++;
    int layer = vel < 48 ? 0 : (vel < 96 ? 1 : 2);
    static const float CENTER[3] = {34, 74, 114};
    float gain = vel / CENTER[layer];
    gain = gain < 0.45f ? 0.45f : (gain > 1.2f ? 1.2f : gain);
    int rr = d->rr[piece]++ % g_nrr[piece];
    int hit = g_hit[piece][layer][rr];
    if (piece == DK_HH_CLOSED) /* chimbal fechado abafa o aberto */
        for (int i = 0; i < DRUM_VOICES; i++)
            if (d->v[i].hit >= 0 && d->v[i].piece == DK_HH_OPEN) d->v[i].choke = 1;
    int slot = -1;
    double oldest = -1;
    for (int i = 0; i < DRUM_VOICES; i++) {
        if (d->v[i].hit < 0) { slot = i; break; }
        if (d->v[i].pos > oldest) { oldest = d->v[i].pos; slot = i; }
    }
    DrumVoice *v = &d->v[slot];
    v->hit = hit;
    v->piece = piece;
    v->gain = gain * d->groove_gain;
    v->choke = 0;
    /* começa "antes": as amostras deste bloco antes do golpe ficam em silêncio */
    v->pos = -offset * (double)DRUM_KIT_RATE / d->sr;
}

/* golpes do trecho [c0, c1) do relógio, num compasso (bar_in_cycle) */
static void schedule(Drums *d, const DrumGroove *g, double c0, double c1, double frames_per_beat, int at0)
{
    const double L = g->bars * 4.0;
    const int    cbar = (int)floor(c0 / 4.0);
    if (d->fill_now >= 0) {
        const DrumFill *f = &g->fills[d->fill_now];
        for (int i = 0; i < f->n; i++) {
            double s = cbar * 4.0 + f->ev[i].beat + LEAD;
            if (s >= c0 && s < c1) trigger(d, f->ev[i].piece, f->ev[i].vel, at0 + (int)((s - c0) * frames_per_beat));
        }
    } else {
        for (int i = 0; i < g->n; i++) {
            double s = g->ev[i].beat + LEAD;
            if (s < 0) s += L;
            if (s >= L) s -= L;
            if (s >= c0 && s < c1) trigger(d, g->ev[i].piece, g->ev[i].vel, at0 + (int)((s - c0) * frames_per_beat));
        }
    }
    /* prato no 1 depois da virada */
    if (d->crash_next) {
        double s = cbar * 4.0 + LEAD;
        if (s >= c0 && s < c1) {
            trigger(d, DK_CRASH, 112, at0 + (int)((s - c0) * frames_per_beat));
            trigger(d, DK_KICK, 110, at0 + (int)((s - c0) * frames_per_beat));
            d->crash_next = 0;
        }
    }
}

static void new_bar(Drums *d, const DrumGroove *g)
{
    int every = param_geti(P_DRUM_FILL_EVERY) == 1 ? 4 : (param_geti(P_DRUM_FILL_EVERY) == 2 ? 8 : 0);
    bool was_fill = d->fill_now >= 0;
    d->fill_now = -1;
    int nf = 0;
    while (nf < 3 && g->fills[nf].n > 0) nf++;
    bool want = atomic_exchange(&d->want_fill, false);
    if (nf && (want || (every && (d->bar + 1) % every == 0))) {
        d->fill_now = d->fill_rot++ % nf;
    }
    if (was_fill) d->crash_next = 1;
}

static void drums_run(Drums *d, float *l, float *r, int n, float bpm, double host_beats, bool host);

void drums_process(Drums *d, float *l, float *r, int n, float bpm) { drums_run(d, l, r, n, bpm, -1, false); }

void drums_process_host(Drums *d, float *l, float *r, int n, float bpm, double host_beats)
{
    drums_run(d, l, r, n, bpm, host_beats, true);
}

/* Põe a bateria no ponto da música em que a DAW está (o relógio anda LEAD
   tempos à frente, como em drums_restart). */
static void host_align(Drums *d, double host_beats, double L)
{
    double c = host_beats + LEAD;
    double want = fmod(c, L);
    if (want < 0) want += L;
    double diff = fabs(want - d->beat);
    if (diff > L / 2) diff = L - diff;
    if (d->playing && diff < 0.02) return; /* já está no lugar */
    d->beat = want;
    d->bar = (long long)floor(c / 4.0);
    d->fill_now = -1;
    d->crash_next = 0;
    /* caiu exatamente num começo de compasso: decide a virada; no meio, não */
    d->need_bar = fmod(want, 4.0) < 1e-6;
}

static void drums_run(Drums *d, float *l, float *r, int n, float bpm, double host_beats, bool host)
{
    bool on = param_geti(P_DRUM_ON) && drums_ready();
    if (host && host_beats < 0) on = false; /* DAW parada */
    if (on && host) {
        int gi0 = param_geti(P_DRUM_STYLE);
        if (gi0 < 0 || gi0 >= DRUM_GROOVE_COUNT) gi0 = 0;
        if (gi0 != d->groove) {
            d->groove = gi0;
            d->groove_gain = g_no_gain ? 1.0f : powf(10.0f, DRUM_GROOVE_GAIN_DB[gi0] / 20.0f);
            d->playing = false; /* força o alinhamento */
        }
        host_align(d, host_beats, DRUM_GROOVES[gi0].bars * 4.0);
    } else if (on && !d->playing) drums_restart(d);
    d->playing = on;
    if (on) {
        int gi = param_geti(P_DRUM_STYLE);
        if (gi < 0 || gi >= DRUM_GROOVE_COUNT) gi = 0;
        const DrumGroove *g = &DRUM_GROOVES[gi];
        const double L = g->bars * 4.0;
        if (gi != d->groove) { /* troca de estilo: segue no mesmo ponto do compasso */
            d->groove = gi;
            d->groove_gain = g_no_gain ? 1.0f : powf(10.0f, DRUM_GROOVE_GAIN_DB[gi] / 20.0f);
            d->beat = fmod(d->beat, L);
            d->fill_now = -1;
        }
        const double fpb = 60.0 / (bpm > 1 ? bpm : 1) * d->sr; /* amostras por tempo */
        int done = 0;
        while (done < n) {
            double c0 = d->beat;
            if (d->need_bar) { /* começo de compasso: decide se é virada */
                new_bar(d, g);
                d->need_bar = false;
            }
            double bar_end = (floor(c0 / 4.0 + 1e-9) + 1) * 4.0;
            int    room = n - done;
            int    to_end = (int)ceil((bar_end - c0) * fpb - 1e-6);
            int    m = to_end < room ? to_end : room;
            if (m < 1) m = 1;
            double c1 = (m == to_end) ? bar_end : c0 + m / fpb;
            schedule(d, g, c0, c1, fpb, done);
            done += m;
            if (m == to_end) { d->bar++; d->need_bar = true; }
            d->beat = c1 >= L - 1e-9 ? 0 : c1;
        }
        atomic_store_explicit(&d->st_bar, (int)(d->bar % 1000000), memory_order_relaxed);
        atomic_store_explicit(&d->st_beat, (int)floor(fmod(d->beat - LEAD + L, 4.0)), memory_order_relaxed);
        atomic_store_explicit(&d->st_fill, d->fill_now >= 0, memory_order_relaxed);
    }
    if (!g_kit) return;
    /* vozes (continuam soando um pouco depois de desligar) */
    const float vol = powf(10.0f, param_s(P_DRUM_VOL) / 20.0f);
    const double step = (double)DRUM_KIT_RATE / d->sr;
    const float choke_k = 1.0f - expf(-1.0f / (0.012f * d->sr));
    for (int k = 0; k < DRUM_VOICES; k++) {
        DrumVoice *v = &d->v[k];
        if (v->hit < 0) continue;
        const long long start = DRUM_HIT_TABLE[v->hit].start, len = DRUM_HIT_TABLE[v->hit].len;
        float gch = 1.0f;
        for (int i = 0; i < n; i++) {
            double p = v->pos;
            v->pos += step;
            if (p < 0) continue;
            long long ip = (long long)p;
            if (ip + 1 >= len) { v->hit = -1; break; }
            if (v->choke > 0) { gch -= gch * choke_k; if (gch < 1e-3f) { v->hit = -1; break; } }
            float fr = (float)(p - ip);
            const int16_t *s = g_kit + 2 * (start + ip);
            float a = (s[0] + (s[2] - s[0]) * fr) * (1.0f / 32768.0f);
            float b = (s[1] + (s[3] - s[1]) * fr) * (1.0f / 32768.0f);
            float gg = v->gain * vol * gch;
            l[i] += a * gg;
            r[i] += b * gg;
        }
        if (v->choke > 0 && v->hit >= 0) v->gain *= gch; /* o abafamento continua no próximo bloco */
    }
}
