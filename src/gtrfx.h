/*
 * Efeitos só da guitarra: o som da própria guitarra, que sai junto com o
 * synth (ou sozinho), passa por uma pedaleira fixa:
 *
 *   gate de ruído + compressor -> amp (pré, distorção, graves/médios/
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
    /* tremolo */
    float trem_phase;
    /* trechos de trabalho */
    float mono[64];
} GtrFx;

int  gtrfx_init(GtrFx *g, float sr);
void gtrfx_free(GtrFx *g);
void gtrfx_reset(GtrFx *g);
/* in: guitarra (mono); l, r: o som dela já com os efeitos (n <= 64) */
void gtrfx_process(GtrFx *g, const float *in, float *l, float *r, int n, float bpm);

#endif
