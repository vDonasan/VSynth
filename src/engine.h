/*
 * Motor de áudio: junta tudo o que acontece dentro do callback.
 *
 *  teclado/piano ─fila─┐
 *  MIDI ──────────fila─┼─> [arpejador] ─> Synth ─┐
 *  guitarra (YIN) fila─┘                         ├─> efeitos ─> looper ─> volume ─> saída
 *  guitarra (som limpo) ─────────────────────────┘                  │        + metrônomo
 *                                                                   └─> gravação WAV
 */
#ifndef ENGINE_H
#define ENGINE_H

#include <stdatomic.h>
#include <stdbool.h>

#include "arp.h"
#include "fx.h"
#include "gtrfx.h"
#include "guitar.h"
#include "gtr_direct.h"
#include "looper.h"
#include "drums.h"
#include "queue.h"
#include "synth.h"

#define ENGINE_CHUNK   32    /* resolução de tempo do arpejador/metrônomo (0,7 ms) */
#define SCOPE_SIZE     2048
#define MAX_AUDIO_DEVS 32
#define REC_RING_SIZE  (1u << 19)

/* Os detalhes do miniaudio ficam escondidos em engine.c: no Windows o
   miniaudio.h inclui windows.h, que tem nomes iguais aos do raylib. */
typedef struct EngineAudio EngineAudio;

typedef struct {
    char name[256];
    int  is_default;
    int  asio;      /* >= 0: driver ASIO (entrada e saída juntas); -1: miniaudio */
} AudioDevice;

/* Diagnóstico: o que pode fazer o som estalar ou distorcer. Escrito pela
   thread de áudio, lido pela tela; zerado pela tela (guarda 0). */
typedef struct {
    _Atomic float    cpu_avg;    /* parte do tempo de cada bloco gasta processando (0..1) */
    _Atomic float    cpu_peak;   /* maior valor desde que zerou */
    atomic_uint      overloads;  /* blocos que passaram de 90% do tempo disponível */
    atomic_uint      dropouts;   /* o sistema atrasou a chamada de áudio (só no app) */
    atomic_uint      in_clips;   /* blocos com a entrada da guitarra saturada (>= 0,98) */
    atomic_uint      limited;    /* amostras em que o limitador da saída reduziu o volume */
    atomic_uint      resets;     /* quantas vezes foi zerado (a tela usa para marcar a hora) */
    double           t0, frames_total; /* relógio x áudio entregue desde que começou a contar */
    double           win_start, win_min, prev_min; /* menor atraso em janelas de 0,5 s */
    int              gaps_on;    /* contar atrasos de chamada (só com aparelho aberto pelo app) */
    double           warm_until; /* logo depois de abrir o aparelho, não conta (o áudio está se acomodando) */
    atomic_uint      bridge_base;/* falhas da ponte até o último zerar */
    atomic_int       reset_req;  /* zerar pedido pela interface (a thread de áudio zera o relógio) */
    double acc_time;   /* tempo de processamento acumulado (trechos >= 64 amostras) */
    int    acc_frames;
} EngineDiag;

typedef struct {
    float  sr;
    Synth  synth;
    Fx     fx;
    GtrFx  gfx;    /* efeitos só da guitarra */
    Arp    arp;
    Looper looper;
    Drums  drums;
    Guitar guitar;
    /* a análise da guitarra foi feita para ~48 kHz: em projetos de 88,2 kHz
       ou mais (plugin) ela recebe uma cópia reduzida (filtro + 1 de cada D) */
    int    gtr_dec;
    int    gtr_dec_phase;
    float  gtr_dec_z[2][2];
    float  gtr_dec_b[2][5];
    float  gtr_dec_buf[4096];

    EventQueue q_ui;    /* teclado do computador e piano na tela */
    EventQueue q_midi;
    EventQueue q_gtr;
    EventQueue q_mout;  /* notas que vão para a saída MIDI (thread do MIDI envia) */

    /* dispositivos */
    EngineAudio *audio;
    int         null_backend; /* testes: áudio "de mentira", mas no tempo certo */
    int         dev_ok;
    unsigned    dev_rate;       /* taxa real do dispositivo */
    int         period_frames;  /* tamanho do buffer pedido (64, 128, 256...) */
    int         exclusive;      /* modo exclusivo (WASAPI no Windows): menos atraso */
    int         exclusive_failed;
    int         asio_open;      /* o dispositivo aberto é um driver ASIO */
    char        asio_error[256];
    float       dev_latency_ms; /* tamanho do buffer em ms */
    float       bridge_ms;      /* > 0: entrada e saída em aparelhos diferentes, atraso da ponte */
    int         force_duplex;   /* não usa a ponte mesmo com aparelhos diferentes */
    AudioDevice play[MAX_AUDIO_DEVS], cap[MAX_AUDIO_DEVS];
    int         nplay, ncap;
    atomic_int  cap_channel; /* a interface pode trocar com o áudio rodando */
    char        dev_name[256], cap_name[256];

    /* estado do callback */
    int    arp_was_on;
    int    gtr_arp_note;
    Direct direct;           /* modo direto da guitarra */
    int    direct_on;        /* modo em uso (-1 = ainda não lido) */
    int    gtr_pending;      /* ataque imediato: nota provisória soando */
    int    gtr_pending_age;  /* amostras desde a palhetada */
    float  gtr_last_note;    /* última nota da guitarra: palpite para a próxima */
    int    harm_map[2][128][2]; /* notas de harmonia por tecla (MIDI, teclado) */
    int    harm_audio[2];       /* harmonia da nota atual da guitarra */
    int    mout_audio_note, mout_prev;
    double metro_counter;
    int    metro_beat;
    float  click_env, click_phase, click_freq;
    float  l[ENGINE_CHUNK], r[ENGINE_CHUNK], mono[ENGINE_CHUNK], mono_r[ENGINE_CHUNK], gl[ENGINE_CHUNK], gr[ENGINE_CHUNK];
    float  gtr_in[4096];

    /* monitoramento para a interface */
    _Atomic float scope[SCOPE_SIZE];
    atomic_uint   scope_pos;
    _Atomic float peak;
    float  lim_gain;         /* limitador da saída (1 = sem redução) */
    float  lim_rel;
    EngineDiag diag;
    atomic_uchar  notes_on[128];
    atomic_int    beat;

    /* medidor de latência real (ida e volta pela placa de som) */
    atomic_int    lat_state;   /* LatState */
    atomic_int    lat_result;  /* amostras entre o clique sair e voltar */
    long long     sample_clock, lat_t0, lat_deadline;
    float         lat_noise;
    /* som de teste da saída (assistente): amostras que faltam */
    atomic_int    test_tone;
    int           tt_total;
    double        tt_phase;

    /* gravação: o callback escreve no anel, a interface grava no disco */
    FloatRing   rec_ring;
    FloatRing   rec_gtr_ring;  /* gravação para diagnóstico: entrada crua da guitarra + synth */
    atomic_bool rec_on;
    /* plugin: posição da DAW em tempos no começo do bloco (os LFOs no tempo
       do BPM ficam presos à grade da música); < 0 = parada/desconhecida */
    double host_beats;
    bool   in_plugin;      /* plugin: a bateria segue o transporte da DAW */
    int    chord_map[128]; /* nota de acorde -> nota que tocou (com a oitava da hora) */
} Engine;

typedef enum { LAT_IDLE, LAT_NOISE, LAT_CLICK, LAT_LISTEN, LAT_DONE, LAT_FAIL } LatState;

int  engine_init(Engine *e, float sr);
/* Mede a latência de ida e volta: mede o ruído da entrada, toca um clique
   e espera ele voltar pela entrada (cabo da saída na entrada, ou
   microfone perto do alto-falante). Resultado em lat_result (amostras). */
void engine_latency_start(Engine *e);
/* toca um arpejo curto (lá, dó#, mi) direto na saída, por cima de tudo:
   serve para testar a saída mesmo com o synth mudo */
void engine_test_tone(Engine *e);
void engine_free(Engine *e);

/* in: amostras entrelaçadas de captura (ou NULL); out: estéreo entrelaçado */
void engine_process(Engine *e, const float *in, int in_channels, float *out, int frames);

int  engine_refresh_devices(Engine *e);
/* play/cap: índice na lista, -1 = padrão do sistema; cap = -2 sem entrada */
int  engine_open(Engine *e, int play, int cap, int cap_channel);
void engine_close(Engine *e);
int  engine_capture_channels(Engine *e);
int  engine_has_asio(void);          /* compilado com suporte a ASIO */
void engine_asio_panel(Engine *e);   /* abre o painel do driver ASIO */

/* Notas que o harmonizador acrescenta a `note` (até 2); retorna quantas. */
int  engine_harmony_notes(int note, int out[2]);

/* Liga FTZ/DAZ na thread atual (o callback já chama sozinho). */
void engine_disable_denormals(void);
/* zera os números do diagnóstico */
void engine_diag_reset(Engine *e);
/* falhas da ponte entre aparelhos (faltou/sobrou amostra); 0 sem ponte */
unsigned engine_bridge_faults(const Engine *e);

/* Envia um evento da thread da interface (teclado/piano). */
void engine_ui_event(Engine *e, EventType type, int note, int vel);

#endif
