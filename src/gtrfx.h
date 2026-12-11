/*
 * Efeitos só da guitarra: o som da própria guitarra, que sai junto com o
 * synth (ou sozinho), passa por uma pedaleira fixa:
 *
 *   gate de ruído + compressor -> drive/boost -> amp (pré, distorção, graves/médios/
 *   agudos, caixa) -> modulação (chorus, phaser, tremolo) -> delay -> reverb
 *
 * Mono até o amp, estéreo depois. Lê os parâmetros P_GFX_* e o ganho de
 * entrada da guitarra (P_GTR_GAIN). Toda a memória
 * é alocada em gtrfx_init; nada de malloc no callback de áudio.
 */
#ifndef GTRFX_H
#define GTRFX_H

#include "fx.h"

typedef struct { float b0, b1, b2, a1, a2, z1, z2; } Biquad;

typedef struct {
    float sr;
    Fx    fx;                 /* linhas do chorus, phaser, delay e reverb */
    /* gate de ruído e compressor */
    float gate_env, gate_gain, gate_hold;
    float comp_env;
    /* amp */
    Biquad pre_hp, pre_peak, up[2], down[2], inter_hp, inter_lp, tone[3], cab[6];
    float  dc_x, dc_y;
    int    amp_type, cab_on;  /* do último cálculo dos filtros */
    float  bass, mid, treble;
    /* drive / boost (antes do amp) */
    Biquad od_hp, od_tone, od_up[2], od_down[2];
    float  od_tone_set, od_type_set, od_drive_set, od_makeup;
    /* tremolo */
    float trem_phase;
    /* nível automático da entrada (P_GTR_AUTO): segue os picos das notas e
       traz a palhetada forte para ~0,35, o nível para o qual os amps e o
       volume dos pedais foram acertados */
    float lvl_env, lvl_ref, lvl_gain;
    int   lvl_learn;          /* amostras tocando que ainda faltam do aprendizado rápido */
    _Atomic float lvl_view;   /* ganho automático, para a tela */
    /* trechos de trabalho */
    float mono[64];
} GtrFx;

int  gtrfx_init(GtrFx *g, float sr);
void gtrfx_free(GtrFx *g);
void gtrfx_reset(GtrFx *g);
/* in: guitarra (mono); l, r: o som dela já com os efeitos (n <= 64) */
void gtrfx_process(GtrFx *g, const float *in, float *l, float *r, int n, float bpm);

/* ganho que o nível automático está aplicando agora (1 = desligado) */
float gtrfx_auto_gain(const GtrFx *g);

#endif
