/*
 * Guitarra / microfone: transforma o áudio de entrada em notas.
 *
 * A análise roda dentro do próprio callback de áudio, a cada PITCH_HOP
 * amostras (guitar_feed). Assim a nota reconhecida começa no ponto exato
 * do bloco em que foi reconhecida, sem esperar outra thread nem o
 * próximo bloco. Em cada passo:
 *   1. filtra (remove DC e agudos acima de ~1,6 kHz, que confundem o YIN)
 *   2. mede o volume (dB)
 *   3. detecta a frequência: primeiro numa janela curta (rápida, serve
 *      para notas agudas); se não der, na janela longa (notas graves)
 *   4. o NoteTracker gera NOTE_ON/OFF/PITCH_TRACK
 * Gate e ganho são lidos da tabela de parâmetros a cada análise.
 */
#ifndef GUITAR_H
#define GUITAR_H

#include <stdatomic.h>
#include <stdbool.h>

#include "config.h"
#include "pitch.h"
#include "chord.h"
#include "queue.h"

typedef struct {
    EventQueue   *q;
    int           started;
    float         hop_buf[PITCH_HOP];
    int           hop_fill;
    Yin           yin;        /* janela longa (graves) */
    Yin           yin_short;  /* janela curta (agudas, menos atraso) */
    Yin           yin_mid;    /* janela média (graves, menos atraso que a longa) */
    NoteTracker   tracker;
    float         sr;
    float         dc_x1, dc_y1, lp_y1, lp_coef;
    /* volume: seguidor de pico (não oscila dentro de um ciclo da corda) */
    float         env, env_rel;
    /* palhetada: o "tchic" da palheta tem muito agudo; a corda soando, pouco */
    float         hp1, hp2, hp_coef, hf_env, hf_rel;
    float         hf_hist[8];
    int           fresh;        /* amostras desde a última palhetada */
    float         prev_db;
    float         db_hist[6];
    int           pick_hold;
    atomic_uint   pick_count;   /* palhetadas detectadas (o modo direto usa) */    /* o estalo da palhetada anterior ainda está subindo */
    int           hf_pos;
    float         window[PITCH_WINDOW + PITCH_HOP]; /* janela + passo novo */

    /* Cancelamento harmônico (de Cheveigné): notas que continuam soando
       (cordas deixadas soar) são subtraídas com um filtro em pente
       y[n] - y[n-P], que zera a nota de período P e todos os harmônicos
       dela. A nota nova aparece no que sobra. */
#define GTR_RING_MAX 3
#define GTR_HIST     8192
    float         hist[GTR_HIST];   /* sinal filtrado, para os atrasos do pente */
    unsigned      hist_pos;
    float         ring_hz[GTR_RING_MAX];   /* notas anteriores ainda soando */
    int           ring_age[GTR_RING_MAX];  /* amostras desde que foram confirmadas */
    int           n_ring;
    float         att_p[GTR_RING_MAX + 1]; /* cancelados nesta palhetada (as que soavam) */
    int           n_att;
    unsigned      pick_abs;                /* onde foi a última palhetada (índice absoluto) */
    int           held_present;            /* a nota atual ainda soava na última palhetada */
    float         cancel_p[GTR_RING_MAX + 1]; /* períodos sendo cancelados agora */
    int           n_cancel;
    float         cwin[PITCH_WINDOW + PITCH_HOP]; /* janela já com o cancelamento */
    float         hann1024[1024], hann768[768];  /* janelas do goertzel */
    /* harmonic_newcomer: energia antes da palhetada, guardada durante o ataque */
    unsigned      nc_pick;
    int           nc_n;
    float         nc_p[GTR_RING_MAX + 1], nc_pre[GTR_RING_MAX + 1][8];
    Yin           cyin, cyin_short, cyin_mid;     /* as três análises, no sinal cancelado */
    float         held_hz;    /* frequência da nota que está soando */
    /* lidos pela interface (afinador, medidor) e pelo motor */
    atomic_int    st_note;
    _Atomic float st_hz, st_db, level; /* level: 0..1, fonte de modulação */
    /* calibração do gate: a thread de áudio conta o nível de cada hop num
       histograma (1 dB por casa, de -120 a 0 dB) enquanto calib_left > 0 */
    atomic_int    calib_left;
    unsigned      calib_hist[121];
    /* calibração do ganho: picos das palhetadas (0,5 dB por casa, sem o
       ganho), só dos trechos acima de pk_floor */
    atomic_int    pk_left;
    unsigned      pk_hist[241];
    float         pk_floor;

    /* acordes (experimental, P_GTR_CHORDS): o detector monofônico segue a
       nota principal; chord.c acha 2-3 notas na janela grande e, quando
       acha, assume (veja chord_step). Nota de acorde só começa logo depois
       de uma palhetada, e não se já soava antes dela (corda deixada soar
       não vira acorde) */
    ChordDet      chord;
    int           chord_ok;
    float        *chord_buf;
    int           chord_tick;
    int           chord_since;        /* amostras desde a última palhetada */
    /* por nome de nota (0..11) */
    float         chord_pre[12];      /* força logo antes da palhetada */
    float         chord_last[12];     /* na última análise */
    unsigned char chord_streak[12];   /* últimas 4 leituras, um bit cada */
    unsigned char chord_miss[12];
    unsigned char chord_retrig[12];   /* já atacou nesta palhetada */
    unsigned char chord_heard[12];    /* últimas 4 leituras, um bit cada: o nome apareceu (qualquer força) */
    int           chord_low[12];      /* oitava mais grave vista (a que toca) */
    int           chord_on[12];       /* nota MIDI ligada, ou -1 */
    int           chord_n_on;
    float         chord_db;           /* nível na última análise */
    int           chord_takeover;     /* acorde tocando: notas do detector monofônico de fora */
    int           audio_note;         /* nota SRC_AUDIO ligada (para soltar ao assumir) */
    int           trk_pick_note;      /* nota que o detector confirmou depois da última palhetada */
    int           last_vel;
} Guitar;

int  guitar_init(Guitar *g, float sr, EventQueue *q);
int  guitar_start(Guitar *g);                           /* antes de abrir o áudio */
void guitar_stop(Guitar *g);                            /* depois de fechar o áudio */
void guitar_free(Guitar *g);
void guitar_reset(Guitar *g);
/* Gate automático: mede o ruído da entrada (guitarra parada) por alguns
   segundos. guitar_calib_result devolve 1 quando terminou, com o nível
   típico do ruído (percentil 70, em dB) e o gate sugerido. */
void guitar_calib_start(Guitar *g, float seconds);
int  guitar_calib_running(const Guitar *g);
int  guitar_calib_result(const Guitar *g, float *noise_db, float *gate_db);
/* segunda etapa: mede os picos das notas tocadas (acima de floor_db, nível
   da interface) por 'seconds'. Resultado: pico típico de uma palhetada forte
   (dB da interface) e quantos trechos com nota foram medidos. */
void guitar_peak_start(Guitar *g, float seconds, float floor_db);
int  guitar_peak_running(const Guitar *g);
int  guitar_peak_result(const Guitar *g, float *peak_db, int *hops);                           /* esquece o estado (troca de entrada) */
/* Do callback: acumula amostras e analisa a cada PITCH_HOP. Devolve
   quantas análises rodaram (os eventos vão para a fila q). */
int  guitar_feed(Guitar *g, const float *mono, int frames);
void guitar_process_hop(Guitar *g, const float *hop);   /* PITCH_HOP amostras */

#endif
