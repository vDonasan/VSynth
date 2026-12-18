/*
 * Efeitos só da guitarra: o som da própria guitarra, que sai junto com o
 * synth (ou sozinho), passa por uma pedaleira fixa:
 *
 *   gate de ruído + compressor -> oitava/whammy -> wah -> drive/boost -> amp (pré, distorção, graves/médios/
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
    /* caixa por IR (P_GFX_CAB_TYPE > 0): convolução direta. ir guarda a
       IR já na taxa do áudio e de trás para frente; ir_hist o sinal, duas
       vezes, para ler os últimos ir_len valores de uma vez */
    float *ir, *ir_hist;
    int    ir_len, ir_pos, ir_loaded;
    /* IR do usuário: preparada fora do áudio (gtrfx_load_user_ir) e
       copiada pelo áudio; user_ver ímpar = sendo escrita */
    float      *user_ir;
    int         user_len;
    _Atomic int user_ver;
    int         user_seen;
    long long   user_stamp; /* data+tamanho do sua-ir.wav já lido */
    /* wah */
    float wah_v1, wah_v2, wah_env, wah_pos, wah_phase;
    /* oitava / whammy: linha de atraso lida em outras velocidades */
    float *ps_buf;
    int    ps_w;
    struct { double d; int grain; } ps[8]; /* 4 vozes x 2 cabeças */
    float  ps_lp[4];
    float  pitch_hint; /* Hz da nota da guitarra (do detector), 0 = nenhuma */
    Biquad oct_lp;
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

#define GTRFX_IR_MAX 4096 /* amostras na taxa do áudio */
#define GTRFX_PS_LEN 8192 /* linha de atraso da oitava (potência de 2) */

/* Lê uma IR .wav (PCM 16/24/32 bits ou float; usa o 1º canal), passa para
   a taxa do áudio, iguala o volume e entrega ao áudio. Chamar fora da
   thread de áudio. Devolve o número de amostras usadas ou < 0 (erro). */
int  gtrfx_load_user_ir(GtrFx *g, const char *path);
int  gtrfx_user_ir_len(GtrFx *g);
/* Ordem dos pedais. Antes do amp (mono): 0 Dinâmica, 1 Oitava, 2 Wah,
   3 Drive, numa das 24 ordens (P_GFX_ORDER_PRE). Depois do amp (estéreo):
   0 Modulação, 1 Delay, 2 Reverb, numa das 6 ordens (P_GFX_ORDER_POST).
   O número guardado é a posição da ordem na lista de todas as ordens
   (código de Lehmer): 0 = a ordem de sempre. */
enum { GFX_PRE_DYN, GFX_PRE_OCT, GFX_PRE_WAH, GFX_PRE_DRIVE, GFX_PRE_N };
enum { GFX_POST_MOD, GFX_POST_DLY, GFX_POST_REV, GFX_POST_N };
void gtrfx_order_decode(int code, int n, int *order);
int  gtrfx_order_encode(const int *order, int n);
/* posição atual do wah (0..1), para a tela */
float gtrfx_wah_pos(GtrFx *g);
/* relê o sua-ir.wav da pasta de dados se ele mudou (outro plugin ou o app
   trocou a IR). Chamar de vez em quando, fora do áudio. 1 = recarregou */
int  gtrfx_user_ir_check(GtrFx *g);
/* anota o arquivo atual como já lido (depois de gravá-lo) */
void gtrfx_user_ir_mark(GtrFx *g);
/* reamostra uma IR (sinc com janela); devolve o tamanho de saída */
int  gtrfx_resample_ir(const float *in, int n, float sr_in, float *out, int max, float sr_out);

#endif
