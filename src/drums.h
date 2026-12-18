/*
 * Bateria para praticar: grooves tocados por bateristas de verdade (Groove
 * MIDI Dataset, CC BY 4.0) num kit acústico gravado (MuldjordKit do
 * DrumGizmo, CC BY 4.0). Os grooves seguem o BPM sem perder o jeito de quem
 * tocou: cada golpe guarda o tempo em que o baterista bateu (em tempos do
 * compasso), não uma grade.
 *
 * O kit vem embutido como um FLAC (assets/drums/drum_kit.flac) e só é
 * descompactado quando a bateria é ligada pela primeira vez (drums_prepare,
 * fora da thread de áudio). Fica na memória uma vez só, para todas as
 * instâncias.
 */
#ifndef DRUMS_H
#define DRUMS_H

#include <stdbool.h>
#include "drum_kit_index.h"
#include "drum_groove_names.h"

typedef struct {
    float         beat;  /* em tempos desde o começo do trecho (pode ser um pouco negativo) */
    unsigned char piece; /* DK_* */
    unsigned char vel;   /* 1..127, como o baterista tocou */
} DrumEv;

typedef struct {
    const DrumEv *ev;
    int           n;
} DrumFill;

typedef struct {
    const char   *name;
    float         bpm;   /* andamento em que foi gravado */
    int           bars;  /* compassos de 4 tempos */
    const DrumEv *ev;
    int           n;
    DrumFill      fills[3]; /* viradas de um compasso (n = 0: não há) */
    const char   *source;   /* arquivo de origem no GMD */
} DrumGroove;

extern const DrumGroove DRUM_GROOVES[];
extern const int        DRUM_GROOVE_COUNT;

#define DRUM_VOICES 32

typedef struct {
    int    hit;   /* índice em DRUM_HIT_TABLE; -1 = livre */
    double pos;   /* posição na amostra (na taxa do kit) */
    float  gain, choke;
    int    piece;
} DrumVoice;

typedef struct {
    float     sr;
    bool      playing;
    double    beat;        /* tempo atual no ciclo (0 .. bars*4 do groove) */
    long long bar;         /* compassos desde o começo */
    int       groove;
    int       fill_next;   /* virada pedida para o próximo compasso */
    int       fill_now;    /* -1 ou qual virada está tocando neste compasso */
    int       fill_rot;
    int       crash_next;  /* prato no 1 depois da virada */
    bool      need_bar;
    float     groove_gain; /* iguala o volume entre os grooves */
    long long hits;        /* golpes tocados (testes) */    /* entrando num compasso novo: decidir virada */
    int       rr[DRUM_PIECES];
    DrumVoice v[DRUM_VOICES];
    /* para a tela */
    _Atomic int  st_bar, st_beat, st_fill;
    _Atomic bool want_fill;
} Drums;

/* descompacta o kit (uma vez só; chamar fora do áudio). false = falhou */
bool drums_prepare(void);
bool drums_ready(void);

void drums_init(Drums *d, float sr);
/* pede uma virada no próximo compasso (da interface) */
void drums_fill(Drums *d);
/* volta ao compasso 1 (ao começar a gravar no looper) */
void drums_restart(Drums *d);
/* soma a bateria em l/r; bpm do programa */
void drums_process(Drums *d, float *l, float *r, int n, float bpm);
/* plugin: segue a DAW. host_beats = posição no começo do bloco (em tempos,
   0 = compasso 1), < 0 = parada: a bateria só toca com a DAW tocando */
void drums_process_host(Drums *d, float *l, float *r, int n, float bpm, double host_beats);
/* frames por compasso neste BPM (para o looper fechar no compasso) */
int  drums_bar_frames(const Drums *d, float bpm);

#endif
