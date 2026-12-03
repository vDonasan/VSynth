#include "synth.h"
#include "params.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#define PI_F     3.14159265358979f
#define TWO_PI_F 6.28318530717959f

static float clampf(float x, float lo, float hi) { return x < lo ? lo : (x > hi ? hi : x); }
static float midi_to_hz(float n) { return 440.0f * exp2f((n - 69.0f) / 12.0f); }

const char *waveform_name(Waveform w)
{
    static const char *names[WAVE_COUNT] = {"seno", "serra", "quadrada", "triangulo"};
    return (w >= 0 && w < WAVE_COUNT) ? names[w] : "?";
}

void synth_init(Synth *s, float sample_rate)
{
    memset(s, 0, sizeof *s);
    s->sr = sample_rate;
    s->bpm = 120.0f;
    s->lfo[0].rnd = 12345u; s->lfo[1].rnd = 67890u;
    synth_load_params(s);
}

void synth_load_params(Synth *s)
{
    Patch *p = &s->patch;
    p->osc1_wave   = (Waveform)param_geti(P_OSC1_WAVE);
    p->osc2_wave   = (Waveform)param_geti(P_OSC2_WAVE);
    p->osc2_detune = param_s(P_DETUNE);
    p->osc_mix     = param_s(P_OSC_MIX);
    p->cutoff      = param_s(P_CUTOFF);
    p->resonance   = param_s(P_RESONANCE);
    p->amp_env     = (AdsrParams){param_get(P_ATTACK), param_get(P_DECAY), param_get(P_SUSTAIN), param_get(P_RELEASE)};
    p->filt_env    = (AdsrParams){param_get(P_FATTACK), param_get(P_FDECAY), param_get(P_FSUSTAIN), param_get(P_FRELEASE)};
    float bpm      = s->bpm > 1.0f ? s->bpm : 120.0f;
    p->lfo_rate    = lfo_rate_hz(param_s(P_LFO_RATE), param_geti(P_LFO_SYNC), bpm);
    p->lfo_shape   = (LfoShape)param_geti(P_LFO_SHAPE);
    p->lfo2_rate   = lfo_rate_hz(param_s(P_LFO2_RATE), param_geti(P_LFO2_SYNC), bpm);
    p->lfo2_shape  = (LfoShape)param_geti(P_LFO2_SHAPE);
    p->uni_voices  = param_geti(P_UNI_VOICES);
    if (p->uni_voices < 1) p->uni_voices = 1;
    if (p->uni_voices > UNI_MAX) p->uni_voices = UNI_MAX;
    p->uni_cents   = 50.0f * param_s(P_UNI_SPREAD);
    p->uni_width   = param_s(P_UNI_WIDTH);
    p->lfo_retrig  = param_geti(P_LFO_RETRIG);
    p->lfo2_retrig = param_geti(P_LFO2_RETRIG);
    p->glide       = param_s(P_GLIDE);
    p->volume      = param_s(P_SYNTH_LEVEL);
    p->mod_wheel   = param_s(P_MODWHEEL);
    for (int i = 0; i < MAX_MOD_SLOTS; i++) {
        if (i < MOD_SLOTS) {
            p->mods[i].source = (ModSource)param_geti(P_MOD_SRC(i));
            p->mods[i].via    = (ModSource)param_geti(P_MOD_VIA(i));
            p->mods[i].dest   = (ModDest)param_geti(P_MOD_DST(i));
            p->mods[i].amount = param_s(P_MOD_AMT(i));
        } else {
            p->mods[i] = (ModSlot){MOD_NONE, MOD_NONE, DST_PITCH, 0};
        }
    }
}

/* ------------------------------------------------------------------ */
/* Envelope ADSR                                                       */
/* ------------------------------------------------------------------ */
static float adsr_next(Adsr *e, const AdsrParams *p, float sr)
{
    switch (e->stage) {
    case ENV_ATTACK:
        e->level += 1.0f / (fmaxf(p->attack, 0.0005f) * sr);
        if (e->level >= 1.0f) { e->level = 1.0f; e->stage = ENV_DECAY; }
        break;
    case ENV_DECAY:
        e->level -= (1.0f - p->sustain) / (fmaxf(p->decay, 0.0005f) * sr);
        if (e->level <= p->sustain) { e->level = p->sustain; e->stage = ENV_SUSTAIN; }
        break;
    case ENV_SUSTAIN:
        e->level = p->sustain;
        break;
    case ENV_RELEASE:
        e->level -= 1.0f / (fmaxf(p->release, 0.0005f) * sr);
        if (e->level <= 0.0f) { e->level = 0.0f; e->stage = ENV_IDLE; }
        break;
    case ENV_IDLE:
        break;
    }
    return e->level;
}

/* ------------------------------------------------------------------ */
/* Osciladores com PolyBLEP (reduz o aliasing de serra e quadrada)     */
/* ------------------------------------------------------------------ */
static float poly_blep(float t, float dt)
{
    if (t < dt) { t /= dt; return t + t - t * t - 1.0f; }
    if (t > 1.0f - dt) { t = (t - 1.0f) / dt; return t * t + t + t + 1.0f; }
    return 0.0f;
}

static float oscillator(Waveform w, float t, float dt)
{
    switch (w) {
    case WAVE_SINE:
        return sinf(TWO_PI_F * t);
    case WAVE_SAW:
        return 2.0f * t - 1.0f - poly_blep(t, dt);
    case WAVE_SQUARE: {
        float v  = t < 0.5f ? 1.0f : -1.0f;
        float t2 = t + 0.5f;
        if (t2 >= 1.0f) t2 -= 1.0f;
        return v + poly_blep(t, dt) - poly_blep(t2, dt);
    }
    case WAVE_TRIANGLE:
        return 4.0f * fabsf(t - 0.5f) - 1.0f;
    default:
        return 0.0f;
    }
}

/* Usados também pelo modo direto (gtr_direct.c) */
float synth_adsr_next(Adsr *e, const AdsrParams *p, float sr) { return adsr_next(e, p, sr); }
float synth_oscillator(Waveform w, float t, float dt) { return oscillator(w, t, dt); }

/* ------------------------------------------------------------------ */
/* LFOs e uníssono                                                     */
/* ------------------------------------------------------------------ */
float lfo_rate_hz(float rate, int sync, float bpm)
{
    /* duração de um ciclo, em tempos (semínimas) */
    static const float beats[10] = {0, 16, 8, 4, 2, 1, 0.5f, 0.25f, 2.0f / 3.0f, 1.0f / 3.0f};
    if (sync <= 0 || sync > 9 || bpm <= 0.0f) return rate;
    return bpm / 60.0f / beats[sync];
}

void lfo_restart(Lfo *l)
{
    l->ph = 0.0f;
    l->rnd = l->rnd * 1664525u + 1013904223u; /* aleatório: valor novo */
    l->sh = (float)(l->rnd >> 8) / 8388608.0f - 1.0f;
}

void lfo_align(Lfo *l, int sync, double beats)
{
    static const double cyc[10] = {0, 16, 8, 4, 2, 1, 0.5, 0.25, 2.0 / 3.0, 1.0 / 3.0};
    if (sync <= 0 || sync > 9 || beats < 0.0) return;
    double c = beats / cyc[sync];
    float ph = (float)(c - floor(c));
    if (ph < l->ph - 0.5f) { /* passou da volta: sorteia o próximo valor */
        l->rnd = l->rnd * 1664525u + 1013904223u;
        l->sh = (float)(l->rnd >> 8) / 8388608.0f - 1.0f;
    }
    l->ph = ph;
}

float lfo_step(Lfo *l, LfoShape shape, float rate, float sr)
{
    float ph = l->ph, v;
    switch (shape) {
    case LFO_TRIANGLE: v = ph < 0.5f ? 4.0f * ph - 1.0f : 3.0f - 4.0f * ph; break;
    case LFO_SAW:      v = 1.0f - 2.0f * ph; break; /* desce: "wah" que fecha a cada ciclo */
    case LFO_SQUARE:   v = ph < 0.5f ? 1.0f : -1.0f; break;
    case LFO_RANDOM:   v = l->sh; break;
    default:           v = sinf(TWO_PI_F * ph); break;
    }
    l->ph += rate / sr;
    if (l->ph >= 1.0f) {
        l->ph -= floorf(l->ph);
        l->rnd = l->rnd * 1664525u + 1013904223u;
        l->sh = (float)(l->rnd >> 8) / 8388608.0f - 1.0f;
    }
    return v;
}

int synth_unison_pan(int n, float width, float *gl, float *gr)
{
    int st = n > 1 && width > 0.001f;
    for (int k = 0; k < n && k < UNI_MAX; k++) {
        float pan = st ? synth_unison_pos(k, n) * width : 0.0f; /* -1 esquerda .. +1 direita */
        float a = (pan + 1.0f) * 0.25f * PI_F;
        gl[k] = 1.41421356f * cosf(a); /* no meio, 1 e 1: igual ao mono */
        gr[k] = 1.41421356f * sinf(a);
    }
    return st;
}

float synth_unison_pos(int k, int n)
{
    /* a cópia 0 fica na nota; as outras se abrem em pares (+, -) */
    if (k <= 0 || n <= 1) return 0.0f;
    int pairs = n / 2; /* n=2: 1, n=3: 1, n=7: 3 */
    float mag = (float)((k + 1) / 2) / (float)pairs;
    /* as de dentro ficam mais perto (como no supersaw): curva suave */
    mag = mag * (0.35f + 0.65f * mag);
    return (k & 1) ? mag : -mag;
}

/* ------------------------------------------------------------------ */
/* Gerência de vozes                                                   */
/* ------------------------------------------------------------------ */
static Voice *alloc_voice(Synth *s)
{
    Voice *oldest = NULL, *oldest_rel = NULL;
    for (int i = 0; i < MAX_VOICES; i++) {
        Voice *v = &s->voices[i];
        if (!v->active) return v;
        if (v->amp_env.stage == ENV_RELEASE && (!oldest_rel || v->age < oldest_rel->age)) oldest_rel = v;
        if (!oldest || v->age < oldest->age) oldest = v;
    }
    return oldest_rel ? oldest_rel : oldest; /* "rouba" uma voz */
}

static Voice *find_held_audio_voice(Synth *s)
{
    for (int i = 0; i < MAX_VOICES; i++) {
        Voice *v = &s->voices[i];
        if (v->active && v->source == SRC_AUDIO && v->amp_env.stage != ENV_RELEASE) return v;
    }
    return NULL;
}

static void voice_start(Synth *s, Voice *v, int note, float exact_note, float vel, int source)
{
    /* LFO que reinicia: cada ataque recomeça a onda (o LFO é um só para
       todas as vozes, como num synth monofônico) */
    if (s->patch.lfo_retrig) lfo_restart(&s->lfo[0]);
    if (s->patch.lfo2_retrig) lfo_restart(&s->lfo[1]);
    int was_active = v->active;
    v->active      = 1;
    v->note        = note;
    v->source      = source;
    v->velocity    = vel;
    v->target_freq = midi_to_hz(exact_note);
    v->freq        = v->target_freq;
    v->age         = ++s->counter;
    v->sustained   = 0;
    v->pending     = 0;
    v->damp        = 0.0f;
    v->kill        = 0.0f;
    v->t_on        = 0;
    v->fast_glide  = 0;
    if (!was_active) {
        v->phase1 = v->phase2 = 0.0f;
        /* cópias do uníssono em fases soltas: senão começam todas juntas
           e a nota "varre" no ataque */
        for (int k = 0; k < UNI_MAX; k++) {
            unsigned h = (v->age * 2654435761u) ^ (k * 40503u + 977u);
            h ^= h >> 13; h *= 0x5bd1e995u; h ^= h >> 15;
            v->uph1[k] = (h & 0xffff) / 65536.0f;
            v->uph2[k] = (h >> 16) / 65536.0f;
        }
        v->ic1eq = v->ic2eq = v->ic1r = v->ic2r = 0.0f;
        v->amp_env.level = v->filt_env.level = 0.0f;
    }
    /* Reaproveita o nível atual do envelope: evita estalo ao redisparar. */
    v->amp_env.stage  = ENV_ATTACK;
    v->filt_env.stage = ENV_ATTACK;
}

static void note_on(Synth *s, const Event *e)
{
    float vel   = e->velocity / 127.0f;
    float exact = (e->source == SRC_AUDIO || e->source == SRC_HARM) ? e->value : (float)e->note;

    if (e->source == SRC_AUDIO) {
        /* Guitarra é monofônica: se já há nota soando, desliza (legato). */
        Voice *v = find_held_audio_voice(s);
        if (v && v->pending) { /* confirma a nota provisória: altura certa já */
            v->note        = e->note;
            v->target_freq = v->freq = midi_to_hz(exact);
            v->velocity    = vel;
            v->pending     = 0; /* o abafamento some em ~3 ms (synth_render) */
            return;
        }
        if (v) {
            /* meio tom logo no começo da nota: é a mesma nota sendo corrigida
               pelo detector, desliza rápido (8 ms) mesmo sem glide */
            if (abs(e->note - v->note) == 1 && v->t_on < (unsigned)(0.1f * s->sr)) v->fast_glide = 1;
            v->note        = e->note;
            v->target_freq = midi_to_hz(exact);
            return;
        }
    } else {
        /* Mesma tecla de novo: reutiliza a voz. */
        for (int i = 0; i < MAX_VOICES; i++) {
            Voice *v = &s->voices[i];
            if (v->active && v->note == e->note && v->source == e->source) {
                voice_start(s, v, e->note, exact, vel, e->source);
                return;
            }
        }
    }
    voice_start(s, alloc_voice(s), e->note, exact, vel, e->source);
}

static void note_off(Synth *s, const Event *e)
{
    for (int i = 0; i < MAX_VOICES; i++) {
        Voice *v = &s->voices[i];
        if (!v->active || v->source != e->source) continue;
        if (v->pending) continue; /* nota provisória: espera a confirmação */
        if (e->source == SRC_AUDIO || v->note == e->note) {
            if (s->sustain && e->source != SRC_AUDIO) { v->sustained = 1; continue; }
            if (v->amp_env.stage != ENV_IDLE) v->amp_env.stage = ENV_RELEASE;
            if (v->filt_env.stage != ENV_IDLE) v->filt_env.stage = ENV_RELEASE;
        }
    }
}

void synth_onset(Synth *s, int velocity, float guess_note)
{
    float vel = velocity / 127.0f;
    Voice *v = find_held_audio_voice(s);
    int note = (int)lroundf(guess_note);
    if (v) { /* palhetada nova com nota soando: redispara na altura atual */
        float f = v->freq;
        voice_start(s, v, v->note, guess_note, vel, SRC_AUDIO);
        v->freq = v->target_freq = f;
    } else {
        v = alloc_voice(s);
        voice_start(s, v, note, guess_note, vel, SRC_AUDIO);
    }
    v->pending = 1;
    v->damp    = 1.0f;
}

void synth_onset_cancel(Synth *s)
{
    for (int i = 0; i < MAX_VOICES; i++) {
        Voice *v = &s->voices[i];
        if (v->active && v->pending) {
            v->pending        = 0;
            v->kill           = 1.0f; /* some em ~5 ms, sem esperar o release do preset */
            v->amp_env.stage  = ENV_RELEASE;
            v->filt_env.stage = ENV_RELEASE;
        }
    }
}

static void release_sustained(Synth *s)
{
    for (int i = 0; i < MAX_VOICES; i++) {
        Voice *v = &s->voices[i];
        if (v->active && v->sustained) {
            v->sustained      = 0;
            v->amp_env.stage  = ENV_RELEASE;
            v->filt_env.stage = ENV_RELEASE;
        }
    }
}

static void all_off(Synth *s)
{
    s->sustain = 0;
    for (int i = 0; i < MAX_VOICES; i++) {
        s->voices[i].sustained = 0;
        s->voices[i].pending   = 0;
        s->voices[i].amp_env.stage  = ENV_RELEASE;
        s->voices[i].filt_env.stage = ENV_RELEASE;
    }
}

void synth_handle_event(Synth *s, const Event *e)
{
    switch (e->type) {
    case EV_NOTE_ON:
        if (e->velocity == 0) note_off(s, e); else note_on(s, e);
        break;
    case EV_NOTE_OFF:
        note_off(s, e);
        break;
    case EV_PITCH_TRACK: {
        if (e->source == SRC_HARM) { /* voz de harmonia acompanha o bend da guitarra */
            for (int i = 0; i < MAX_VOICES; i++) {
                Voice *v = &s->voices[i];
                if (v->active && v->source == SRC_HARM && v->note == e->note && v->amp_env.stage != ENV_RELEASE)
                    v->target_freq = midi_to_hz(e->value);
            }
            break;
        }
        Voice *v = find_held_audio_voice(s);
        if (v) v->target_freq = midi_to_hz(e->value);
        break;
    }
    case EV_PITCH_BEND:
        s->pitch_bend = e->value;
        break;
    case EV_CC:
        /* Os demais controladores viram parâmetros no módulo MIDI. */
        if (e->note == 64) {                    /* pedal de sustain */
            s->sustain = e->velocity >= 64;
            if (!s->sustain) release_sustained(s);
        } else if (e->note == 120 || e->note == 123) {
            all_off(s);
        }
        break;
    case EV_ALL_OFF:
        all_off(s);
        break;
    case EV_ONSET:
        synth_onset(s, e->velocity, e->value);
        break;
    }
}

int synth_active_voices(const Synth *s)
{
    int n = 0;
    for (int i = 0; i < MAX_VOICES; i++) n += s->voices[i].active;
    return n;
}

/* ------------------------------------------------------------------ */
/* Renderização                                                        */
/* ------------------------------------------------------------------ */
/* Nota provisória (ataque imediato da guitarra): filtro mais fechado e
   volume menor até a altura ser confirmada. Soa como o "tchic" da
   palhetada; a nota de verdade abre logo em seguida. */
#define DAMP_OCTAVES 2.5f
#define DAMP_GAIN    0.6f

void synth_render(Synth *s, float *out, int frames) { synth_render_stereo(s, out, NULL, frames); }

void synth_render_stereo(Synth *s, float *out, float *out_r, int frames)
{
    const Patch *p  = &s->patch;
    const float  sr = s->sr;
    const float glide_coef = p->glide > 0.0f ? 1.0f - expf(-1.0f / (p->glide * sr)) : 1.0f;
    const float fast_glide_coef = 1.0f - expf(-1.0f / (0.008f * sr));
    const float level_coef = 1.0f - expf(-1.0f / (0.015f * sr));
    const float detune_mul = exp2f(p->osc2_detune / 12.0f);
    const float k = 2.0f - 1.95f * p->resonance; /* amortecimento do filtro */
    const float damp_coef = 1.0f - expf(-1.0f / (0.003f * sr)); /* sai do abafado em ~3 ms */
    const float kill_mul  = expf(-1.0f / (0.0015f * sr));        /* -60 dB em ~10 ms */
    /* uníssono: razão de frequência de cada cópia */
    const int nu = p->uni_voices;
    float umul[UNI_MAX];
    for (int k = 0; k < nu; k++) umul[k] = exp2f(p->uni_cents * synth_unison_pos(k, nu) / 1200.0f);
    const float ugain = 1.0f / sqrtf((float)nu);
    /* uníssono estéreo: cada cópia num lugar entre esquerda e direita (as
       que sobem de um lado, as que descem do outro). Precisa de um filtro
       por canal; sem estéreo, o direito é cópia do esquerdo. */
    float pl[UNI_MAX], pr[UNI_MAX];
    const int stereo = out_r && synth_unison_pan(nu, p->uni_width, pl, pr);

    for (int i = 0; i < frames; i++) {
        s->input_level_smooth += (s->input_level - s->input_level_smooth) * level_coef;

        float lfo  = lfo_step(&s->lfo[0], p->lfo_shape, p->lfo_rate, sr);
        float lfo2 = lfo_step(&s->lfo[1], p->lfo2_shape, p->lfo2_rate, sr);

        float sum = 0.0f, sum_r = 0.0f;
        for (int vi = 0; vi < MAX_VOICES; vi++) {
            Voice *v = &s->voices[vi];
            if (!v->active) continue;

            float amp  = adsr_next(&v->amp_env, &p->amp_env, sr);
            float env2 = adsr_next(&v->filt_env, &p->filt_env, sr);
            if (v->amp_env.stage == ENV_IDLE) { v->active = 0; continue; }

            /* Matriz de modulação */
            float src[MOD_SRC_COUNT] = {1.0f, lfo, env2, v->velocity, p->mod_wheel, s->input_level_smooth, lfo2};
            float dst[DST_COUNT]     = {0};
            for (int m = 0; m < MAX_MOD_SLOTS; m++) {
                const ModSlot *slot = &p->mods[m];
                if (slot->source == MOD_NONE || slot->amount == 0.0f) continue;
                dst[slot->dest] += src[slot->source] * src[slot->via] * slot->amount;
            }

            /* Osciladores */
            float gc = (v->source == SRC_AUDIO || v->source == SRC_HARM) ? glide_coef : 1.0f;
            if (v->fast_glide) {
                gc = fast_glide_coef;
                if (fabsf(v->target_freq - v->freq) < 0.001f * v->target_freq) v->fast_glide = 0;
            }
            v->freq += (v->target_freq - v->freq) * gc;
            v->t_on++;
            float f1  = v->freq * exp2f((s->pitch_bend + dst[DST_PITCH]) / 12.0f);
            float dt1 = fminf(f1 / sr, 0.5f);
            float dt2 = fminf(f1 * detune_mul / sr, 0.5f);
            float o1  = oscillator(p->osc1_wave, v->phase1, dt1);
            float o2  = oscillator(p->osc2_wave, v->phase2, dt2);
            v->phase1 += dt1; if (v->phase1 >= 1.0f) v->phase1 -= 1.0f;
            v->phase2 += dt2; if (v->phase2 >= 1.0f) v->phase2 -= 1.0f;
            float o1r = o1, o2r = o2;
            if (nu > 1) { /* cópias desafinadas (a 0 é a central) */
                for (int k = 1; k < nu; k++) {
                    float u1 = fminf(dt1 * umul[k], 0.5f), u2 = fminf(dt2 * umul[k], 0.5f);
                    float c1 = oscillator(p->osc1_wave, v->uph1[k], u1);
                    float c2 = oscillator(p->osc2_wave, v->uph2[k], u2);
                    if (stereo) {
                        o1 += pl[k] * c1; o2 += pl[k] * c2;
                        o1r += pr[k] * c1; o2r += pr[k] * c2;
                    } else {
                        o1 += c1; o2 += c2;
                    }
                    v->uph1[k] += u1; if (v->uph1[k] >= 1.0f) v->uph1[k] -= 1.0f;
                    v->uph2[k] += u2; if (v->uph2[k] >= 1.0f) v->uph2[k] -= 1.0f;
                }
                o1 *= ugain; o2 *= ugain;
                o1r *= ugain; o2r *= ugain;
            }
            float mix = clampf(p->osc_mix + dst[DST_OSC_MIX], 0.0f, 1.0f);
            float x   = (1.0f - mix) * o1 + mix * o2;

            /* Filtro de variáveis de estado (topologia de Simper/Cytomic) */
            if (!v->pending && v->damp > 0.0f) { v->damp -= v->damp * damp_coef; if (v->damp < 1e-3f) v->damp = 0.0f; }
            float fc = clampf(p->cutoff * exp2f(dst[DST_CUTOFF] - DAMP_OCTAVES * v->damp), 20.0f, sr * 0.45f);
            float g  = tanf(PI_F * fc / sr);
            float a1 = 1.0f / (1.0f + g * (g + k));
            float a2 = g * a1, a3 = g * a2;
            float v3 = x - v->ic2eq;
            float v1 = a1 * v->ic1eq + a2 * v3;
            float v2 = v->ic2eq + a2 * v->ic1eq + a3 * v3;
            v->ic1eq = 2.0f * v1 - v->ic1eq;
            v->ic2eq = 2.0f * v2 - v->ic2eq;
            float v2r = v2;
            if (stereo) { /* o mesmo filtro, no canal direito */
                float xr = (1.0f - mix) * o1r + mix * o2r;
                float w3 = xr - v->ic2r;
                float w1 = a1 * v->ic1r + a2 * w3;
                v2r = v->ic2r + a2 * v->ic1r + a3 * w3;
                v->ic1r = 2.0f * w1 - v->ic1r;
                v->ic2r = 2.0f * v2r - v->ic2r;
            } else { /* acompanha: ligar o estéreo no meio da nota não estala */
                v->ic1r = v->ic1eq;
                v->ic2r = v->ic2eq;
            }

            /* VCA */
            float gain = amp * (0.35f + 0.65f * v->velocity) * clampf(1.0f + dst[DST_AMP], 0.0f, 2.0f) *
                         (1.0f - DAMP_GAIN * v->damp);
            if (v->kill > 0.0f) {
                gain *= v->kill;
                v->kill *= kill_mul;
                if (v->kill < 1e-4f) { v->active = 0; v->kill = 0.0f; v->amp_env.stage = ENV_IDLE; }
            }
            sum += v2 * gain;
            sum_r += v2r * gain;
        }
        out[i] = tanhf(sum * p->volume); /* saturação suave: nunca passa de ±1 */
        if (out_r) out_r[i] = stereo ? tanhf(sum_r * p->volume) : out[i];
    }
}
