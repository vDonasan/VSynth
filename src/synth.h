/*
 * Motor de síntese subtrativa com matriz de modulação.
 * Os valores vêm da tabela de parâmetros (params.h) a cada bloco.
 *
 *   OSC1 ─┐
 *         ├─ mix ─> FILTRO (SVF passa-baixa) ─> VCA ─> saída
 *   OSC2 ─┘           ▲                          ▲
 *                     │                          │
 *        ENV2, LFO, velocidade, nível da guitarra... (matriz de modulação)
 *
 * A parte "modular" é a matriz: cada ModSlot liga uma FONTE a um DESTINO
 * com uma intensidade, opcionalmente escalada por uma segunda fonte (via).
 * Ex.: LFO -> PITCH, intensidade 0,5 semitom, via MODWHEEL = vibrato
 * controlado pela roda de modulação.
 */
#ifndef SYNTH_H
#define SYNTH_H

#include "config.h"
#include "queue.h"

typedef enum { WAVE_SINE, WAVE_SAW, WAVE_SQUARE, WAVE_TRIANGLE, WAVE_COUNT } Waveform;

typedef enum {
    MOD_NONE,         /* slot vazio / "via" sem escala */
    MOD_LFO,          /* -1..1 */
    MOD_ENV2,         /* 0..1  envelope do filtro */
    MOD_VELOCITY,     /* 0..1 */
    MOD_MODWHEEL,     /* 0..1  CC1 do MIDI ou teclas U/I */
    MOD_INPUT_LEVEL,  /* 0..1  intensidade com que a guitarra está sendo tocada */
    MOD_LFO2,         /* -1..1 (no fim: presets antigos guardam os números) */
    MOD_SRC_COUNT
} ModSource;

typedef enum {
    DST_PITCH,   /* semitons */
    DST_CUTOFF,  /* oitavas */
    DST_AMP,     /* ganho adicional (-1..1) */
    DST_OSC_MIX, /* 0..1 */
    DST_COUNT
} ModDest;

typedef struct {
    ModSource source;
    ModSource via;
    ModDest   dest;
    float     amount;
} ModSlot;

typedef struct { float attack, decay, sustain, release; } AdsrParams;

/* Filtro de variáveis de estado (topologia de Simper/Cytomic), usado pelo
   synth e pelo modo direto. Passa-baixa 24 dB = dois em série: o primeiro
   com a ressonância, o segundo neutro (Butterworth). Passa-banda com o pico
   em 1 (a ressonância estreita a faixa, não aumenta o volume). */
typedef enum { FILT_LP12, FILT_LP24, FILT_HP, FILT_BP, FILT_TYPE_COUNT } FiltType;
typedef struct { float a1, a2, a3, k, b1, b2, b3; } FiltCoef;
static inline void filt_coef(FiltCoef *c, float g, float k, int type)
{
    c->k = k;
    c->a1 = 1.0f / (1.0f + g * (g + k));
    c->a2 = g * c->a1;
    c->a3 = g * c->a2;
    if (type == FILT_LP24) {
        c->b1 = 1.0f / (1.0f + g * (g + 1.41421356f));
        c->b2 = g * c->b1;
        c->b3 = g * c->b2;
    } else c->b1 = c->b2 = c->b3 = 0.0f;
}
/* s: o estado (4 valores; o segundo par só no 24 dB) */
static inline float filt_run(float *s, float x, const FiltCoef *c, int type)
{
    float v3 = x - s[1];
    float v1 = c->a1 * s[0] + c->a2 * v3;
    float v2 = s[1] + c->a2 * s[0] + c->a3 * v3;
    s[0] = 2.0f * v1 - s[0];
    s[1] = 2.0f * v2 - s[1];
    switch (type) {
    case FILT_HP: return x - c->k * v1 - v2;
    case FILT_BP: return c->k * v1;
    case FILT_LP24: {
        float w3 = v2 - s[3];
        float w1 = c->b1 * s[2] + c->b2 * w3;
        float w2 = s[3] + c->b2 * s[2] + c->b3 * w3;
        s[2] = 2.0f * w1 - s[2];
        s[3] = 2.0f * w2 - s[3];
        return w2;
    }
    default: return v2;
    }
}

typedef enum { LFO_SINE, LFO_TRIANGLE, LFO_SAW, LFO_SQUARE, LFO_RANDOM, LFO_SHAPE_COUNT } LfoShape;
typedef struct { float ph, sh; unsigned rnd; } Lfo;
/* avança uma amostra e devolve -1..1 */
float lfo_step(Lfo *l, LfoShape shape, float rate, float sr);
/* Hz do LFO: livre (rate) ou no tempo do BPM (sync = índice de P_LFO_SYNC) */
float lfo_rate_hz(float rate, int sync, float bpm);
/* volta ao começo da onda (LFO que reinicia a cada nota) */
void  lfo_restart(Lfo *l);
/* LFO no tempo: põe a fase de acordo com a posição da música (em tempos) */
void  lfo_align(Lfo *l, int sync, double beats);

#define UNI_MAX 7
/* posição de cada cópia do uníssono, -1..1 (a 0 é a central) */
float synth_unison_pos(int k, int n);
/* ganhos esquerda/direita de cada cópia (lugar no estéreo = posição ×
   largura, potência constante); largura 0: as duas = 1 (mono). Devolve se
   há estéreo de fato (mais de uma cópia e largura > 0). */
int   synth_unison_pan(int n, float width, float *gl, float *gr);

typedef enum { ENV_IDLE, ENV_ATTACK, ENV_DECAY, ENV_SUSTAIN, ENV_RELEASE } EnvStage;
typedef struct { EnvStage stage; float level; } Adsr;

typedef struct {
    Waveform   osc1_wave, osc2_wave;
    float      osc2_detune;   /* semitons */
    float      osc_mix;       /* 0 = só OSC1, 1 = só OSC2 */
    float      cutoff;        /* Hz */
    int        filter_type;   /* FiltType */
    float      resonance;     /* 0..0,98 */
    AdsrParams amp_env, filt_env;
    float      lfo_rate;      /* Hz (já com o tempo do BPM) */
    LfoShape   lfo_shape;
    float      lfo2_rate;
    LfoShape   lfo2_shape;
    int        uni_voices;    /* 1 = sem uníssono */
    float      uni_cents;     /* desvio máximo das cópias */
    float      uni_width;     /* 0..1: abertura no estéreo */
    int        lfo_retrig, lfo2_retrig; /* recomeça a onda a cada nota */
    float      glide;         /* s – portamento das notas vindas da guitarra */
    float      volume;        /* 0..1 */
    float      mod_wheel;     /* 0..1 */
    ModSlot    mods[MAX_MOD_SLOTS];
} Patch;

typedef struct {
    int      active;
    int      note;
    int      source;
    float    velocity;
    float    freq, target_freq;
    float    phase1, phase2;
    float    uph1[UNI_MAX], uph2[UNI_MAX]; /* cópias do uníssono */
    float    fs[2][4];        /* estado do filtro: [canal][...] (direito: uníssono estéreo) */
    Adsr     amp_env, filt_env;
    unsigned age;
    int      sustained;       /* soltou a tecla com o pedal pressionado */
    int      pending;         /* guitarra: começou na palhetada, nota ainda não confirmada */
    float    damp;            /* 1 = abafada (nota provisória) ... 0 = normal */
    float    kill;            /* > 0: sumindo rápido (palhetada que não virou nota) */
    unsigned t_on;            /* amostras desde que a voz começou */
    int      fast_glide;      /* guitarra: correção de meio tom logo no começo, desliza rápido */
} Voice;

typedef struct {
    float    sr;
    Patch    patch;
    Voice    voices[MAX_VOICES];
    Lfo      lfo[2];
    float    bpm;             /* para os LFOs no tempo (o engine atualiza) */
    float    pitch_bend;      /* semitons */
    int      sustain;         /* pedal de sustain (CC64 ou barra de espaço) */
    float    input_level;     /* nível da guitarra 0..1 (do detector) */
    float    input_level_smooth;
    unsigned counter;
} Synth;

void        synth_init(Synth *s, float sample_rate);
void        synth_load_params(Synth *s); /* copia a tabela de parâmetros para o patch */
void        synth_handle_event(Synth *s, const Event *e);
void        synth_render(Synth *s, float *out, int frames); /* mono (uníssono no meio) */
void        synth_render_stereo(Synth *s, float *l, float *r, int frames);
int         synth_active_voices(const Synth *s);
/* Ataque imediato da guitarra: começa a nota abafada, numa altura
   provisória, assim que a palhetada é detectada. O NOTE_ON seguinte
   (SRC_AUDIO) acerta a altura na hora e tira o abafamento. */
void        synth_onset(Synth *s, int velocity, float guess_note);
void        synth_onset_cancel(Synth *s); /* palhetada sem nota: solta a provisória */
const char *waveform_name(Waveform w);
float       synth_adsr_next(Adsr *e, const AdsrParams *p, float sr);
float       synth_oscillator(Waveform w, float phase, float dt);

#endif
