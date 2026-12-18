#include "params.h"
#include "drum_groove_names.h"
#include "tunings.h"

#include <math.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define WAVES   "Seno;Serra;Quadrada;Triângulo"
#define MSRC    "Nenhuma;LFO;Env. filtro;Velocity;Roda mod.;Nível guitarra;LFO 2"
#define LFOSYNC "Livre;4 comp.;2 comp.;1 comp.;1/2;1/4;1/8;1/16;1/4 tercina;1/8 tercina"
#define LFOSHAPE "Seno;Triângulo;Serra;Quadrada;Aleatório"
#define MDST    "Altura;Corte;Volume;Mistura OSC"

static const ParamDef DEFS[P_COUNT] = {
    [P_OSC1_WAVE]   = {"osc1_onda", "Onda OSC1", 0, 3, 1, K_CHOICE, "", WAVES, 0},
    [P_OSC2_WAVE]   = {"osc2_onda", "Onda OSC2", 0, 3, 2, K_CHOICE, "", WAVES, 0},
    [P_OSC_MIX]     = {"osc_mix", "Mistura OSC", 0, 1, 0.35f, K_LIN, "%", NULL, 0},
    [P_DETUNE]      = {"osc2_desafinacao", "Desafinação", -12, 12, 0.08f, K_LIN, "st", NULL, 0},
    [P_CUTOFF]      = {"corte", "Corte", 40, 18000, 900, K_LOG, "Hz", NULL, 0},
    [P_RESONANCE]   = {"ressonancia", "Ressonância", 0, 0.98f, 0.35f, K_LIN, "%", NULL, 0},
    [P_ATTACK]      = {"ataque", "Ataque", 0.001f, 3, 0.005f, K_LOG, "s", NULL, 0},
    [P_DECAY]       = {"decaimento", "Decaimento", 0.01f, 4, 0.3f, K_LOG, "s", NULL, 0},
    [P_SUSTAIN]     = {"sustentacao", "Sustentação", 0, 1, 0.7f, K_LIN, "%", NULL, 0},
    [P_RELEASE]     = {"release", "Release", 0.01f, 6, 0.35f, K_LOG, "s", NULL, 0},
    [P_FATTACK]     = {"filtro_ataque", "Ataque", 0.001f, 3, 0.005f, K_LOG, "s", NULL, 0},
    [P_FDECAY]      = {"filtro_decaimento", "Decaimento", 0.01f, 4, 0.45f, K_LOG, "s", NULL, 0},
    [P_FSUSTAIN]    = {"filtro_sustentacao", "Sustentação", 0, 1, 0.25f, K_LIN, "%", NULL, 0},
    [P_FRELEASE]    = {"filtro_release", "Release", 0.01f, 6, 0.4f, K_LOG, "s", NULL, 0},
    [P_LFO_RATE]    = {"lfo_velocidade", "LFO", 0.05f, 20, 5.5f, K_LOG, "Hz", NULL, 0},
    [P_MODWHEEL]    = {"roda_mod", "Roda de mod.", 0, 1, 0, K_LIN, "%", NULL, 0},
    [P_GLIDE]       = {"glide", "Glide", 0, 0.5f, 0.025f, K_LIN, "s", NULL, 0},
    [P_SYNTH_LEVEL] = {"nivel_synth", "Nível synth", 0, 1, 0.5f, K_LIN, "%", NULL, 0},

#define MOD(i, s, v, d, a)                                                              \
    [P_MOD##i##_SRC] = {"mod" #i "_fonte", "Fonte", 0, 6, s, K_CHOICE, "", MSRC, 0},    \
    [P_MOD##i##_VIA] = {"mod" #i "_via", "Via", 0, 6, v, K_CHOICE, "", MSRC, 0},        \
    [P_MOD##i##_DST] = {"mod" #i "_destino", "Destino", 0, 3, d, K_CHOICE, "", MDST, 0}, \
    [P_MOD##i##_AMT] = {"mod" #i "_quantidade", "Quantidade", -6, 6, a, K_LIN, "", NULL, 0}
    MOD(0, 2, 0, 1, 3.0f),  /* env. filtro -> corte */
    MOD(1, 3, 0, 1, 1.5f),  /* velocity -> corte */
    MOD(2, 1, 4, 0, 0.6f),  /* LFO (via roda) -> altura = vibrato */
    MOD(3, 5, 0, 1, 2.0f),  /* nível da guitarra -> corte */
    MOD(4, 0, 0, 0, 0.0f),
    MOD(5, 0, 0, 0, 0.0f),
#undef MOD

    [P_INPUT_MODE]  = {"entrada", "Entrada", 0, 2, 0, K_CHOICE, "", "Teclado;MIDI;Guitarra", F_NOPRESET | F_HIDDEN},
    [P_GTR_GATE]    = {"gtr_gate", "Gate", -70, -10, -42, K_LIN, "dB", NULL, F_NOPRESET},
    [P_GTR_GAIN]    = {"gtr_ganho", "Ganho", 0.25f, 16, 1, K_LOG, "x", NULL, F_NOPRESET},
    [P_GTR_BLEND]   = {"gtr_mistura", "Mistura", 0, 1, 0.25f, K_LIN, "mix", NULL, 0},
    [P_GTR_OCTAVE]  = {"gtr_oitava", "Oitava", -2, 2, 0, K_INT, "", NULL, 0},
    [P_GTR_BENDS]   = {"gtr_bends", "Seguir bends", 0, 1, 1, K_BOOL, "", NULL, 0},
    [P_GTR_FAST]    = {"gtr_ataque_imediato", "Ataque imediato", 0, 1, 1, K_BOOL, "", NULL, F_NOPRESET},
    [P_GTR_DIRECT]  = {"gtr_modo_direto", "Modo", 0, 1, 0, K_CHOICE, "", "Notas;Direto", F_NOPRESET},
    [P_KEYS_OCTAVE] = {"teclado_oitava", "Oitava", 1, 7, 4, K_INT, "", NULL, F_NOPRESET | F_HIDDEN},

    [P_DIST_ON]     = {"dist_ligada", "Distorção", 0, 1, 0, K_BOOL, "", NULL, 0},
    [P_DIST_DRIVE]  = {"dist_drive", "Drive", 0, 40, 18, K_LIN, "dB", NULL, 0},
    [P_DIST_TONE]   = {"dist_tom", "Tom", 400, 12000, 3500, K_LOG, "Hz", NULL, 0},
    [P_DIST_MIX]    = {"dist_mix", "Mix", 0, 1, 1, K_LIN, "%", NULL, 0},
    [P_CHO_ON]      = {"chorus_ligado", "Chorus", 0, 1, 0, K_BOOL, "", NULL, 0},
    [P_CHO_RATE]    = {"chorus_vel", "Velocidade", 0.05f, 5, 0.8f, K_LOG, "Hz", NULL, 0},
    [P_CHO_DEPTH]   = {"chorus_prof", "Profundidade", 0, 1, 0.5f, K_LIN, "%", NULL, 0},
    [P_CHO_MIX]     = {"chorus_mix", "Mix", 0, 1, 0.5f, K_LIN, "%", NULL, 0},
    [P_PHA_ON]      = {"phaser_ligado", "Phaser", 0, 1, 0, K_BOOL, "", NULL, 0},
    [P_PHA_RATE]    = {"phaser_vel", "Velocidade", 0.02f, 5, 0.4f, K_LOG, "Hz", NULL, 0},
    [P_PHA_DEPTH]   = {"phaser_prof", "Profundidade", 0, 1, 0.7f, K_LIN, "%", NULL, 0},
    [P_PHA_FB]      = {"phaser_realim", "Realimentação", 0, 0.9f, 0.5f, K_LIN, "%", NULL, 0},
    [P_PHA_MIX]     = {"phaser_mix", "Mix", 0, 1, 0.8f, K_LIN, "%", NULL, 0},
    [P_DLY_ON]      = {"delay_ligado", "Delay", 0, 1, 0, K_BOOL, "", NULL, 0},
    [P_DLY_SYNC]    = {"delay_sync", "Tempo", 0, 5, 2, K_CHOICE, "", "Livre;1/4;1/8;1/8 pont.;1/16;1/4 tercina", 0},
    [P_DLY_TIME]    = {"delay_ms", "Tempo livre", 20, 1500, 350, K_LOG, "ms", NULL, 0},
    [P_DLY_FB]      = {"delay_repeticoes", "Repetições", 0, 0.95f, 0.4f, K_LIN, "%", NULL, 0},
    [P_DLY_MIX]     = {"delay_mix", "Mix", 0, 1, 0.3f, K_LIN, "%", NULL, 0},
    [P_DLY_PING]    = {"delay_pingpong", "Ping-pong", 0, 1, 1, K_BOOL, "", NULL, 0},
    [P_REV_ON]      = {"reverb_ligado", "Reverb", 0, 1, 1, K_BOOL, "", NULL, 0},
    [P_REV_SIZE]    = {"reverb_sala", "Tamanho", 0, 1, 0.6f, K_LIN, "%", NULL, 0},
    [P_REV_DAMP]    = {"reverb_abafar", "Abafamento", 0, 1, 0.5f, K_LIN, "%", NULL, 0},
    [P_REV_MIX]     = {"reverb_mix", "Mix", 0, 1, 0.2f, K_LIN, "%", NULL, 0},
    [P_FX_ORDER0]   = {"fx_ordem0", "Ordem 1", 0, 4, 0, K_INT, "", NULL, F_HIDDEN},
    [P_FX_ORDER1]   = {"fx_ordem1", "Ordem 2", 0, 4, 1, K_INT, "", NULL, F_HIDDEN},
    [P_FX_ORDER2]   = {"fx_ordem2", "Ordem 3", 0, 4, 2, K_INT, "", NULL, F_HIDDEN},
    [P_FX_ORDER3]   = {"fx_ordem3", "Ordem 4", 0, 4, 3, K_INT, "", NULL, F_HIDDEN},
    [P_FX_ORDER4]   = {"fx_ordem4", "Ordem 5", 0, 4, 4, K_INT, "", NULL, F_HIDDEN},

    [P_BPM]         = {"bpm", "BPM", 40, 240, 110, K_INT, "", NULL, 0},
    [P_METRO_ON]    = {"metronomo", "Metrônomo", 0, 1, 0, K_BOOL, "", NULL, F_NOPRESET},
    [P_METRO_VOL]   = {"metronomo_vol", "Vol. metrônomo", 0, 1, 0.5f, K_LIN, "%", NULL, F_NOPRESET},
    [P_ARP_ON]      = {"arp_ligado", "Arpejador", 0, 1, 0, K_BOOL, "", NULL, 0},
    [P_ARP_MODE]    = {"arp_modo", "Modo", 0, 4, 0, K_CHOICE, "", "Sobe;Desce;Sobe e desce;Aleatório;Como tocado", 0},
    [P_ARP_RATE]    = {"arp_divisao", "Divisão", 0, 4, 3, K_CHOICE, "", "1/4;1/8;1/8 tercina;1/16;1/32", 0},
    [P_ARP_OCT]     = {"arp_oitavas", "Oitavas", 1, 4, 1, K_INT, "", NULL, 0},
    [P_ARP_GATE]    = {"arp_gate", "Duração", 0.05f, 1, 0.6f, K_LIN, "%", NULL, 0},
    [P_ARP_HOLD]    = {"arp_segurar", "Segurar", 0, 1, 0, K_BOOL, "", NULL, 0},
    [P_LOOP_VOL]    = {"looper_vol", "Vol. looper", 0, 1, 0.8f, K_LIN, "%", NULL, F_NOPRESET},
    [P_MASTER]      = {"volume_geral", "Volume", 0, 1, 0.8f, K_LIN, "%", NULL, F_NOPRESET},

    [P_HARM_ON]       = {"harm_ligado", "Harmonizador", 0, 1, 0, K_BOOL, "", NULL, 0},
    [P_HARM_INTERVAL] = {"harm_intervalo", "Intervalo", 0, 7, 0, K_CHOICE, "",
                         "Terça acima;Quarta acima;Quinta acima;Sexta acima;Oitava acima;Terça abaixo;Oitava abaixo;Acorde (terça+quinta)", 0},
    [P_HARM_KEY]      = {"harm_tom", "Tom", 0, 11, 0, K_CHOICE, "", "C;C#;D;D#;E;F;F#;G;G#;A;A#;B", 0},
    [P_HARM_SCALE]    = {"harm_escala", "Escala", 0, 2, 0, K_CHOICE, "", "Maior;Menor;Cromática (fixo)", 0},
    [P_HARM_LEVEL]    = {"harm_volume", "Volume", 0.05f, 1, 0.7f, K_LIN, "%", NULL, 0},
    [P_HARM_SRC]      = {"harm_fonte", "Aplicar em", 0, 1, 0, K_CHOICE, "", "Só guitarra;Tudo", 0},

    [P_MOUT_SRC]  = {"midi_saida", "Enviar", 0, 2, 0, K_CHOICE, "", "Nada;Guitarra;Tudo (com harmonia e arpejo)", F_NOPRESET | F_HIDDEN},
    [P_MOUT_CH]   = {"midi_saida_canal", "Canal", 1, 16, 1, K_INT, "", NULL, F_NOPRESET | F_HIDDEN},
    [P_MOUT_BEND] = {"midi_saida_bend", "Faixa do bend", 1, 24, 2, K_INT, "", NULL, F_NOPRESET | F_HIDDEN},

    [P_GFX_DYN_ON]     = {"gfx_dinamica_ligada", "Dinâmica", 0, 1, 0, K_BOOL, "", NULL, 0},
    [P_GFX_GATE]       = {"gfx_gate", "Gate de ruído", -90, -30, -90, K_LIN, "gate", NULL, 0},
    [P_GFX_COMP]       = {"gfx_sustain", "Sustain", 0, 1, 0.5f, K_LIN, "%", NULL, 0},
    [P_GFX_AMP_ON]     = {"gfx_amp_ligado", "Amp", 0, 1, 0, K_BOOL, "", NULL, 0},
    [P_GFX_AMP_TYPE]   = {"gfx_amp_tipo", "Tipo de amp", 0, 3, 1, K_CHOICE, "", "Limpo;Crunch;Lead;Fuzz", 0},
    [P_GFX_AMP_GAIN]   = {"gfx_amp_ganho", "Ganho do amp", 0, 1, 0.5f, K_LIN, "%", NULL, 0},
    [P_GFX_AMP_BASS]   = {"gfx_amp_graves", "Graves", -12, 12, 0, K_LIN, "dBs", NULL, 0},
    [P_GFX_AMP_MID]    = {"gfx_amp_medios", "Médios", -12, 12, 0, K_LIN, "dBs", NULL, 0},
    [P_GFX_AMP_TREBLE] = {"gfx_amp_agudos", "Agudos", -12, 12, 0, K_LIN, "dBs", NULL, 0},
    [P_GFX_AMP_VOL]    = {"gfx_amp_volume", "Volume do amp", -24, 12, 0, K_LIN, "dBs", NULL, 0},
    [P_GFX_CAB]        = {"gfx_caixa", "Caixa", 0, 1, 1, K_BOOL, "", NULL, 0},
    [P_GFX_MOD_ON]     = {"gfx_mod_ligada", "Modulação da guitarra", 0, 1, 0, K_BOOL, "", NULL, 0},
    [P_GFX_MOD_TYPE]   = {"gfx_mod_tipo", "Tipo de modulação", 0, 2, 0, K_CHOICE, "", "Chorus;Phaser;Tremolo", 0},
    [P_GFX_MOD_RATE]   = {"gfx_mod_vel", "Velocidade", 0.05f, 10, 0.8f, K_LOG, "Hz", NULL, 0},
    [P_GFX_MOD_DEPTH]  = {"gfx_mod_prof", "Profundidade", 0, 1, 0.5f, K_LIN, "%", NULL, 0},
    [P_GFX_MOD_MIX]    = {"gfx_mod_mix", "Mix", 0, 1, 0.5f, K_LIN, "%", NULL, 0},
    [P_GFX_DLY_ON]     = {"gfx_delay_ligado", "Delay da guitarra", 0, 1, 0, K_BOOL, "", NULL, 0},
    [P_GFX_DLY_SYNC]   = {"gfx_delay_sync", "Tempo", 0, 5, 2, K_CHOICE, "", "Livre;1/4;1/8;1/8 pont.;1/16;1/4 tercina", 0},
    [P_GFX_DLY_TIME]   = {"gfx_delay_ms", "Tempo livre", 20, 1500, 380, K_LOG, "ms", NULL, 0},
    [P_GFX_DLY_FB]     = {"gfx_delay_repeticoes", "Repetições", 0, 0.95f, 0.35f, K_LIN, "%", NULL, 0},
    [P_GFX_DLY_MIX]    = {"gfx_delay_mix", "Mix", 0, 1, 0.3f, K_LIN, "%", NULL, 0},
    [P_GFX_REV_ON]     = {"gfx_reverb_ligado", "Reverb da guitarra", 0, 1, 0, K_BOOL, "", NULL, 0},
    [P_GFX_REV_SIZE]   = {"gfx_reverb_sala", "Tamanho", 0, 1, 0.6f, K_LIN, "%", NULL, 0},
    [P_GFX_REV_MIX]    = {"gfx_reverb_mix", "Mix", 0, 1, 0.25f, K_LIN, "%", NULL, 0},
    [P_LFO_SYNC]    = {"lfo_sync", "Tempo", 0, 9, 0, K_CHOICE, "", LFOSYNC, 0},
    [P_LFO_SHAPE]   = {"lfo_forma", "Forma", 0, 4, 0, K_CHOICE, "", LFOSHAPE, 0},
    [P_LFO2_RATE]   = {"lfo2_velocidade", "LFO 2", 0.05f, 20, 0.3f, K_LOG, "Hz", NULL, 0},
    [P_LFO2_SHAPE]  = {"lfo2_forma", "Forma", 0, 4, 1, K_CHOICE, "", LFOSHAPE, 0},
    [P_LFO2_SYNC]   = {"lfo2_sync", "Tempo", 0, 9, 0, K_CHOICE, "", LFOSYNC, 0},
    [P_UNI_VOICES]  = {"unissono_vozes", "Uníssono", 1, 7, 1, K_INT, "", NULL, 0},
    [P_UNI_SPREAD]  = {"unissono_espalhar", "Espalhar", 0, 1, 0.35f, K_LIN, "%", NULL, 0},
    [P_UNI_WIDTH]   = {"unissono_largura", "Largura", 0, 1, 0.8f, K_LIN, "%", NULL, 0},
    [P_LFO_RETRIG]  = {"lfo_reinicia", "Reinicia", 0, 1, 0, K_BOOL, "", NULL, 0},
    [P_LFO2_RETRIG] = {"lfo2_reinicia", "Reinicia", 0, 1, 0, K_BOOL, "", NULL, 0},
    [P_GFX_OD_ON]    = {"gfx_drive_ligado", "Drive", 0, 1, 0, K_BOOL, "", NULL, 0},
    [P_GFX_OD_TYPE]  = {"gfx_drive_tipo", "Tipo", 0, 1, 0, K_CHOICE, "", "Overdrive;Boost", 0},
    [P_GFX_OD_DRIVE] = {"gfx_drive_ganho", "Drive", 0, 1, 0.5f, K_LIN, "%", NULL, 0},
    [P_GFX_OD_TONE]  = {"gfx_drive_tom", "Tom", 0, 1, 0.5f, K_LIN, "%", NULL, 0},
    [P_GFX_OD_LEVEL] = {"gfx_drive_nivel", "Nível", -12, 12, 0, K_LIN, "dBs", NULL, 0},
    [P_GFX_CAB_TYPE] = {"gfx_caixa_tipo", "Caixa", 0, 8, 0, K_CHOICE, "",
                        "Clássica (filtros);4x12 (versátil);Twin (limpo);AC30 (crunch);Bassman (blues);Marshall (rock);Mesa (pesado);1x12 (solo);Sua IR (.wav)", 0},
    [P_GFX_WAH_ON]   = {"gfx_wah_ligado", "Wah", 0, 1, 0, K_BOOL, "", NULL, 0},
    [P_GFX_WAH_MODE] = {"gfx_wah_modo", "Modo", 0, 2, 0, K_CHOICE, "", "Auto;Ritmo;Pedal", 0},
    [P_GFX_WAH_SENS] = {"gfx_wah_sens", "Sensibilidade", 0, 1, 0.5f, K_LIN, "%", NULL, 0},
    [P_GFX_WAH_RATE] = {"gfx_wah_vel", "Velocidade", 0.2f, 8, 1.5f, K_LOG, "Hz", NULL, 0},
    [P_GFX_WAH_POS]  = {"gfx_wah_pedal", "Pedal", 0, 1, 0.5f, K_LIN, "%", NULL, 0},
    [P_GFX_WAH_RESO] = {"gfx_wah_reso", "Ressonância", 0, 1, 0.5f, K_LIN, "%", NULL, 0},
    [P_GFX_OCT_ON]   = {"gfx_oitava_ligada", "Oitava", 0, 1, 0, K_BOOL, "", NULL, 0},
    [P_GFX_OCT_MODE] = {"gfx_oitava_modo", "Modo", 0, 1, 0, K_CHOICE, "", "Oitavas;Whammy", 0},
    [P_GFX_OCT_SUB2] = {"gfx_oitava_menos2", "-2 oitavas", 0, 1, 0, K_LIN, "%", NULL, 0},
    [P_GFX_OCT_SUB1] = {"gfx_oitava_menos1", "-1 oitava", 0, 1, 0.6f, K_LIN, "%", NULL, 0},
    [P_GFX_OCT_UP1]  = {"gfx_oitava_mais1", "+1 oitava", 0, 1, 0, K_LIN, "%", NULL, 0},
    [P_GFX_OCT_DRY]  = {"gfx_oitava_original", "Original", 0, 1, 1, K_LIN, "%", NULL, 0},
    [P_GFX_WHAM_INT] = {"gfx_whammy_intervalo", "Intervalo", 0, 6, 1, K_CHOICE, "",
                        "+2 oitavas;+1 oitava;+5ª;+4ª;-1 tom;-1 oitava;-2 oitavas", 0},
    [P_GFX_WHAM_POS] = {"gfx_whammy_pedal", "Pedal", 0, 1, 1, K_LIN, "%", NULL, 0},
    [P_DRUM_ON]      = {"bateria", "Bateria", 0, 1, 0, K_BOOL, "", NULL, F_NOPRESET},
    [P_DRUM_STYLE]   = {"bateria_estilo", "Estilo", 0, DRUM_GROOVE_N - 1, 0, K_CHOICE, "", DRUM_GROOVE_NAMES, F_NOPRESET},
    [P_DRUM_VOL]     = {"bateria_vol", "Volume", -30, 6, -6, K_LIN, "dB", NULL, F_NOPRESET},
    [P_DRUM_FILL_EVERY] = {"bateria_viradas", "Viradas", 0, 2, 2, K_CHOICE, "", "Só no botão;A cada 4 compassos;A cada 8 compassos", F_NOPRESET},
    [P_DRUM_LOOP_SYNC]  = {"bateria_looper", "Junto com o looper", 0, 1, 1, K_BOOL, "", NULL, F_NOPRESET},
    [P_GFX_ORDER_PRE]  = {"gfx_ordem_antes", "Ordem antes do amp", 0, 23, 0, K_INT, "", NULL, F_HIDDEN},
    [P_GFX_ORDER_POST] = {"gfx_ordem_depois", "Ordem dos efeitos", 0, 5, 0, K_INT, "", NULL, F_HIDDEN},
    [P_TUNE_REF] = {"afinacao_la", "Lá de referência", 415, 466, 440, K_LIN, "Hz", NULL, F_NOPRESET | F_HIDDEN},
    [P_TUNING]   = {"afinacao", "Afinação", 0, TUNING_N - 1, 1, K_CHOICE, "", TUNING_NAMES, F_NOPRESET | F_HIDDEN},
    [P_FILTER_TYPE] = {"filtro_tipo", "Tipo", 0, 3, 0, K_CHOICE, "", "Passa-baixa 12 dB;Passa-baixa 24 dB;Passa-alta;Passa-banda", 0},
    [P_GTR_AUTO]    = {"gtr_nivel_auto", "Nível automático", 0, 1, 1, K_BOOL, "", NULL, F_NOPRESET},
    [P_GTR_CHORDS]  = {"gtr_acordes", "Acordes", 0, 1, 0, K_BOOL, "", NULL, F_NOPRESET},
};

/* Os valores ficam num ParamSet. O app usa um só (o padrão); o plugin tem
   um por instância e o liga na thread que está processando aquela
   instância (params_bind), então várias instâncias convivem. */
static ParamSet g_default;
static _Thread_local ParamSet *g_bound = NULL;
#define PS (g_bound ? g_bound : &g_default)
#define g_values (PS->values)
#define g_smooth (PS->smooth)
#define g_smooth_ready (PS->smooth_ready)

ParamSet *params_bind(ParamSet *ps)
{
    ParamSet *old = g_bound;
    g_bound = ps;
    return old;
}

void paramset_init(ParamSet *ps)
{
    for (int i = 0; i < P_COUNT; i++) atomic_store(&ps->values[i], DEFS[i].def);
    ps->smooth_ready = 0;
}

const ParamDef *param_def(int id) { return (id >= 0 && id < P_COUNT) ? &DEFS[id] : NULL; }

void params_init(void)
{
    for (int i = 0; i < P_COUNT; i++) atomic_store(&g_values[i], DEFS[i].def);
}

void params_reset_sound(void)
{
    for (int i = 0; i < P_COUNT; i++)
        if (!(DEFS[i].flags & F_NOPRESET)) atomic_store(&g_values[i], DEFS[i].def);
}

float param_get(int id) { return atomic_load_explicit(&g_values[id], memory_order_relaxed); }
int   param_geti(int id) { return (int)lroundf(param_get(id)); }

void param_set(int id, float v)
{
    if (id < 0 || id >= P_COUNT || v != v) return;
    const ParamDef *d = &DEFS[id];
    if (v < d->min) v = d->min;
    if (v > d->max) v = d->max;
    if (d->kind == K_INT || d->kind == K_BOOL || d->kind == K_CHOICE) v = roundf(v);
    atomic_store_explicit(&g_values[id], v, memory_order_relaxed);
}

float param_get_norm(int id)
{
    const ParamDef *d = &DEFS[id];
    float v = param_get(id);
    if (d->kind == K_LOG) return logf(v / d->min) / logf(d->max / d->min);
    return (v - d->min) / (d->max - d->min);
}

void param_set_norm(int id, float n)
{
    const ParamDef *d = &DEFS[id];
    if (n < 0) n = 0;
    if (n > 1) n = 1;
    if (d->kind == K_LOG) param_set(id, d->min * powf(d->max / d->min, n));
    else param_set(id, d->min + n * (d->max - d->min));
}

int param_find(const char *key)
{
    for (int i = 0; i < P_COUNT; i++)
        if (!strcmp(DEFS[i].key, key)) return i;
    return -1;
}

/* Copia a n-ésima opção de "A;B;C" */
static void choice_text(const char *choices, int n, char *buf, int len)
{
    const char *p = choices;
    for (int i = 0; i < n && p; i++) {
        p = strchr(p, ';');
        if (p) p++;
    }
    if (!p) { snprintf(buf, len, "?"); return; }
    const char *end = strchr(p, ';');
    int l = end ? (int)(end - p) : (int)strlen(p);
    snprintf(buf, len, "%.*s", l, p);
}

void param_format(int id, char *buf, int len)
{
    const ParamDef *d = &DEFS[id];
    float v = param_get(id);
    switch (d->kind) {
    case K_CHOICE: choice_text(d->choices, (int)lroundf(v), buf, len); return;
    case K_BOOL:   snprintf(buf, len, v > 0.5f ? "ligado" : "desligado"); return;
    case K_INT:    snprintf(buf, len, d->min < 0 ? "%+d" : "%d", (int)lroundf(v)); return;
    default: break;
    }
    if (!strcmp(d->unit, "%"))        snprintf(buf, len, "%.0f%%", v * 100.0f);
    else if (!strcmp(d->unit, "Hz"))  snprintf(buf, len, v >= 1000 ? "%.1f kHz" : (v < 10 ? "%.2f Hz" : "%.0f Hz"), v >= 1000 ? v / 1000 : v);
    else if (!strcmp(d->unit, "s"))   snprintf(buf, len, v < 1 ? "%.0f ms" : "%.2f s", v < 1 ? v * 1000 : v);
    else if (!strcmp(d->unit, "ms"))  snprintf(buf, len, "%.0f ms", v);
    else if (!strcmp(d->unit, "dB"))  snprintf(buf, len, "%.0f dB", v);
    else if (!strcmp(d->unit, "dBs")) snprintf(buf, len, "%+.1f dB", v);
    else if (!strcmp(d->unit, "gate")) { /* no mínimo, desligado */
        if (v <= d->min + 0.5f) snprintf(buf, len, "desligado");
        else snprintf(buf, len, "%.0f dB", v);
    }
    else if (!strcmp(d->unit, "st"))  snprintf(buf, len, "%+.2f st", v);
    else if (!strcmp(d->unit, "mix")) {
        if (v < 0.02f) snprintf(buf, len, "só synth");
        else if (v > 0.98f) snprintf(buf, len, "só gtr");
        else snprintf(buf, len, "%.0f%% gtr", v * 100.0f);
    }
    else if (!strcmp(d->unit, "x"))   snprintf(buf, len, "%.2fx", v);
    else                              snprintf(buf, len, "%+.2f", v);
}

/* ------------------------------------------------------------------ */
/* Suavização                                                          */
/* ------------------------------------------------------------------ */

void params_smooth_snap(void)
{
    for (int i = 0; i < P_COUNT; i++) g_smooth[i] = param_get(i);
    g_smooth_ready = 1;
}

void params_smooth_step(float coef)
{
    if (!g_smooth_ready) { params_smooth_snap(); return; }
    for (int i = 0; i < P_COUNT; i++) {
        float target = param_get(i), s = g_smooth[i];
        switch (DEFS[i].kind) {
        case K_LIN:
            s += (target - s) * coef;
            if (fabsf(target - s) < 1e-6f) s = target;
            break;
        case K_LOG: /* anda em proporção (oitavas), não em Hz */
            s *= powf(target / s, coef);
            if (fabsf(target - s) < 1e-6f * target) s = target;
            break;
        default:
            s = target;
            break;
        }
        g_smooth[i] = s;
    }
}

float param_s(int id)
{
    if (!g_smooth_ready) params_smooth_snap();
    return g_smooth[id];
}

/* ------------------------------------------------------------------ */
/* Presets                                                             */
/* ------------------------------------------------------------------ */
int preset_save(const char *path, int category)
{
    FILE *f = fopen(path, "w");
    if (!f) return -1;
    fprintf(f, "# Preset do sintetizador: chave = valor\n");
    fprintf(f, "categoria = %s\n", preset_cat_name(category));
    for (int i = 0; i < P_COUNT; i++)
        if (!(DEFS[i].flags & F_NOPRESET)) fprintf(f, "%s = %g\n", DEFS[i].key, param_get(i));
    fclose(f);
    return 0;
}

void params_write_all(FILE *f)
{
    for (int i = 0; i < P_COUNT; i++) fprintf(f, "%s = %g\n", DEFS[i].key, param_get(i));
}

int params_read_line(const char *key, const char *value)
{
    int id = param_find(key);
    if (id < 0) return 0;
    param_set(id, (float)atof(value));
    return 1;
}

static void apply_line(char *line)
{
    char *eq = strchr(line, '=');
    if (!eq || line[0] == '#') return;
    *eq = 0;
    char *k = line, *v = eq + 1;
    while (*k == ' ' || *k == '\t') k++;
    char *e = k + strlen(k);
    while (e > k && (e[-1] == ' ' || e[-1] == '\t')) *--e = 0;
    int id = param_find(k);
    if (id >= 0 && !(DEFS[id].flags & F_NOPRESET)) param_set(id, (float)atof(v));
}

int preset_file_category(const char *path)
{
    FILE *f = fopen(path, "r");
    if (!f) return PRESET_CAT_USER;
    char line[256];
    int cat = PRESET_CAT_USER;
    for (int n = 0; n < 4 && fgets(line, sizeof line, f); n++) {
        char v[64];
        if (sscanf(line, " categoria = %63[^\r\n]", v) == 1) {
            int c = preset_cat_find(v);
            if (c >= 0) cat = c;
            break;
        }
    }
    fclose(f);
    return cat;
}

int preset_load(const char *path)
{
    FILE *f = fopen(path, "r");
    if (!f) return -1;
    params_reset_sound(); /* o que não estiver no arquivo volta ao padrão */
    char line[256];
    while (fgets(line, sizeof line, f)) apply_line(line);
    fclose(f);
    return 0;
}

/* Dicas que aparecem ao parar o mouse em cima de um controle */
#define MOD_HELP(i)                                                                                      \
    [P_MOD##i##_SRC] = "De onde vem o movimento: LFO, LFO 2, envelope do filtro, força da nota, roda de mod. ou volume da guitarra.", \
    [P_MOD##i##_VIA] = "Opcional: um segundo sinal que controla quanto da modulação passa (ex.: vibrato só com a roda).", \
    [P_MOD##i##_DST] = "O que vai ser mexido: altura, corte do filtro, volume ou mistura dos osciladores.", \
    [P_MOD##i##_AMT] = "Quanto modular. Negativo inverte o sentido."
static const char *HELP[P_COUNT] = {
    [P_OSC1_WAVE]  = "Forma de onda do oscilador 1. Seno é puro, serra é brilhante, quadrada é oca, triângulo é suave.",
    [P_OSC2_WAVE]  = "Forma de onda do oscilador 2.",
    [P_OSC_MIX]    = "Quanto do oscilador 2 entra no som. 0% = só o OSC1.",
    [P_DETUNE]     = "Afinação do OSC2 em semitons. Valores pequenos engordam o som; 12 = uma oitava acima.",
    [P_CUTOFF]     = "Frequência de corte do filtro. Mais baixo = som mais escuro e abafado.",
    [P_RESONANCE]  = "Realce em volta do corte. Alto dá aquele assobio típico de synth.",
    [P_ATTACK]     = "Tempo para o volume subir quando a nota começa.",
    [P_DECAY]      = "Tempo para o volume cair do pico até a sustentação.",
    [P_SUSTAIN]    = "Volume enquanto a nota continua apertada.",
    [P_RELEASE]    = "Tempo para o som sumir depois que a nota é solta.",
    [P_FATTACK]    = "Tempo para o envelope do filtro abrir.",
    [P_FDECAY]     = "Tempo para o filtro fechar depois do ataque. Curto = som de pluck.",
    [P_FSUSTAIN]   = "Quanto o filtro fica aberto enquanto a nota dura.",
    [P_FRELEASE]   = "Tempo para o filtro fechar depois que a nota é solta.",
    [P_LFO_RATE]   = "Velocidade do LFO, a onda lenta usada para vibrato e movimento.",
    [P_MODWHEEL]   = "Roda de modulação virtual. Por padrão, controla o vibrato.",
    [P_GLIDE]      = "Tempo para deslizar de uma nota para a outra (portamento).",
    [P_SYNTH_LEVEL]= "Volume do sintetizador antes dos efeitos.",
    MOD_HELP(0), MOD_HELP(1), MOD_HELP(2), MOD_HELP(3), MOD_HELP(4), MOD_HELP(5),
    [P_GTR_GATE]   = "Abaixo deste nível a guitarra é ignorada. Use Calibrar para achar o valor sozinho.",
    [P_GTR_GAIN]   = "Volume da guitarra que entra nos pedais. Suba se a sua interface entra baixo: não muda a detecção de notas (o gate é medido antes do ganho).",
    [P_GTR_BLEND]  = "Quanto do som limpo da guitarra aparece junto com o synth.",
    [P_GTR_OCTAVE] = "Toca o synth oitavas acima ou abaixo do que a guitarra toca.",
    [P_GTR_BENDS]  = "O synth acompanha bends e vibrato da guitarra.",
    [P_GTR_DIRECT] = "Notas: reconhece cada nota e toca no synth. Direto: o som sai da própria corda na hora (sem atraso; acordes viram fuzz sintético) e trava na nota assim que ela é reconhecida. Nos dois funcionam MIDI e harmonizador; no Direto, com o arpejador ligado, ele toca no lugar da corda.",
    [P_GTR_FAST]   = "O som começa já na palhetada, abafado, e a nota se acerta assim que é reconhecida. Bem menos atraso nas cordas graves.",
    [P_DIST_ON]    = "Liga ou desliga a distorção.",
    [P_DIST_DRIVE] = "Quanto saturar. Mais drive = mais sujeira e sustain.",
    [P_DIST_TONE]  = "Brilho da distorção. Baixe se ficar áspero.",
    [P_DIST_MIX]   = "Mistura entre o som limpo e o distorcido.",
    [P_CHO_ON]     = "Liga ou desliga o chorus.",
    [P_CHO_RATE]   = "Velocidade da ondulação do chorus.",
    [P_CHO_DEPTH]  = "Quanto o chorus desafina as cópias. Mais = mais largo.",
    [P_CHO_MIX]    = "Quanto do chorus entra no som.",
    [P_PHA_ON]     = "Liga ou desliga o phaser.",
    [P_PHA_RATE]   = "Velocidade do giro do phaser.",
    [P_PHA_DEPTH]  = "Faixa de frequências que o phaser varre.",
    [P_PHA_FB]     = "Realimentação: deixa o phaser mais marcado e metálico.",
    [P_PHA_MIX]    = "Quanto do phaser entra no som.",
    [P_DLY_ON]     = "Liga ou desliga o delay.",
    [P_DLY_SYNC]   = "Tempo do eco seguindo o BPM, ou Livre para usar milissegundos.",
    [P_DLY_TIME]   = "Tempo do eco em milissegundos (no modo Livre).",
    [P_DLY_FB]     = "Quantas vezes o eco se repete.",
    [P_DLY_MIX]    = "Volume dos ecos.",
    [P_DLY_PING]   = "Os ecos alternam entre esquerda e direita.",
    [P_REV_ON]     = "Liga ou desliga o reverb.",
    [P_REV_SIZE]   = "Tamanho da sala. Mais = cauda mais longa.",
    [P_REV_DAMP]   = "Abafa os agudos da cauda, como uma sala com cortinas.",
    [P_REV_MIX]    = "Quanto de ambiente entra no som.",
    [P_BPM]        = "Andamento em batidas por minuto. Afeta arpejador, delay e metrônomo.",
    [P_METRO_ON]   = "Liga o metrônomo (ele não entra na gravação).",
    [P_METRO_VOL]  = "Volume do metrônomo.",
    [P_ARP_ON]     = "Liga o arpejador: as notas seguradas são tocadas uma por vez, no tempo.",
    [P_ARP_MODE]   = "Ordem em que as notas do arpejo são tocadas.",
    [P_ARP_RATE]   = "Duração de cada passo do arpejo em relação ao tempo.",
    [P_ARP_OCT]    = "Quantas oitavas o arpejo percorre.",
    [P_ARP_GATE]   = "Quanto de cada passo a nota fica soando. Baixo = staccato.",
    [P_ARP_HOLD]   = "Continua arpejando depois que você solta as notas.",
    [P_LOOP_VOL]   = "Volume do que o looper está repetindo.",
    [P_MASTER]     = "Volume geral de saída.",
    [P_HARM_ON]    = "Liga o harmonizador: toca uma segunda voz junto com cada nota.",
    [P_HARM_INTERVAL] = "Distância da segunda voz. Segue a escala escolhida, então a terça muda entre maior e menor sozinha.",
    [P_HARM_KEY]   = "Tom da música. O harmonizador usa as notas dessa escala.",
    [P_HARM_SCALE] = "Escala usada para escolher as notas da harmonia. Fixo = sempre o mesmo número de semitons.",
    [P_HARM_LEVEL] = "Volume da voz harmonizada.",
    [P_HARM_SRC]   = "Harmonizar só o que vem da guitarra ou todas as notas.",
    [P_MOUT_SRC]   = "O que mandar para a saída MIDI (para gravar numa DAW).",
    [P_MOUT_CH]    = "Canal MIDI usado na saída.",
    [P_MOUT_BEND]  = "Faixa de pitch bend configurada no instrumento da DAW, em semitons.",
    [P_GFX_DYN_ON] = "Liga o gate de ruído e o compressor da guitarra.",
    [P_GFX_GATE]   = "Silencia a guitarra abaixo deste nível (chiado, zumbido entre as notas). No mínimo, desligado.",
    [P_GFX_COMP]   = "Compressor: iguala as notas fortes e fracas e faz a nota durar mais.",
    [P_GFX_AMP_ON] = "Liga o amplificador simulado da guitarra.",
    [P_GFX_AMP_TYPE] = "Limpo: sem distorção. Crunch: rock clássico. Lead: distorção alta para solos. Fuzz: saturado e rasgado.",
    [P_GFX_AMP_GAIN] = "Quanto o amp distorce.",
    [P_GFX_AMP_BASS] = "Graves do amp (corpo).",
    [P_GFX_AMP_MID]  = "Médios do amp: mais = a guitarra aparece mais na mistura.",
    [P_GFX_AMP_TREBLE] = "Agudos do amp (brilho).",
    [P_GFX_AMP_VOL]  = "Volume na saída do amp.",
    [P_GFX_CAB]      = "Simula a caixa de alto-falantes: tira o chiado da distorção. Desligue para ligar direto num amp de verdade.",
    [P_GFX_MOD_ON]   = "Liga a modulação da guitarra.",
    [P_GFX_MOD_TYPE] = "Chorus: dobra e alarga. Phaser: varredura de filtros. Tremolo: o volume pulsa.",
    [P_GFX_MOD_RATE] = "Velocidade da modulação.",
    [P_GFX_MOD_DEPTH] = "Intensidade da modulação.",
    [P_GFX_MOD_MIX]  = "Quanto do som modulado entra.",
    [P_GFX_DLY_ON]   = "Liga o delay da guitarra.",
    [P_GFX_DLY_SYNC] = "Tempo do eco seguindo o BPM, ou Livre para usar milissegundos.",
    [P_GFX_DLY_TIME] = "Tempo do eco em milissegundos (no modo Livre).",
    [P_GFX_DLY_FB]   = "Quantas vezes o eco se repete.",
    [P_GFX_DLY_MIX]  = "Volume dos ecos.",
    [P_GFX_REV_ON]   = "Liga o reverb da guitarra.",
    [P_GFX_REV_SIZE] = "Tamanho da sala. Mais = cauda mais longa.",
    [P_GFX_REV_MIX]  = "Quanto de ambiente entra no som da guitarra.",
    [P_LFO_SYNC]     = "Velocidade do LFO seguindo o BPM (1 comp. = um compasso de 4 tempos), ou Livre para usar Hz.",
    [P_LFO_SHAPE]    = "Forma da onda do LFO. Quadrada liga e desliga; Aleatório sorteia um valor a cada ciclo.",
    [P_LFO2_RATE]    = "Velocidade do segundo LFO. Ligue-o na aba Modulação escolhendo a fonte \"LFO 2\".",
    [P_LFO2_SHAPE]   = "Forma da onda do LFO 2. Quadrada liga e desliga; Aleatório sorteia um valor a cada ciclo.",
    [P_LFO2_SYNC]    = "Velocidade do LFO 2 seguindo o BPM, ou Livre para usar Hz.",
    [P_UNI_VOICES]   = "Cópias desafinadas de cada nota. 7 com serra = supersaw. Mais cópias gastam mais processador.",
    [P_UNI_WIDTH]    = "Abre as cópias do uníssono entre a esquerda e a direita (0% = tudo no meio, em mono).",
    [P_LFO_RETRIG]   = "Liga: a onda do LFO recomeça a cada nota nova (cada nota faz o mesmo movimento). Desliga: o LFO corre solto.",
    [P_LFO2_RETRIG]  = "Liga: a onda do LFO 2 recomeça a cada nota nova (cada nota faz o mesmo movimento). Desliga: o LFO corre solto.",
    [P_GFX_OD_ON]    = "Pedal antes do amp. Overdrive: distorção suave com médios realçados, o clássico para solo. Boost: só aumenta o volume, para o amp distorcer mais.",
    [P_GFX_OD_TYPE]  = "Overdrive distorce sozinho (e empurra o amp); Boost não distorce, só aumenta o sinal que entra no amp.",
    [P_GFX_OD_DRIVE] = "Overdrive: quanto distorce. Boost: quanto aumenta o sinal (até +20 dB).",
    [P_GFX_OD_TONE]  = "Mais escuro à esquerda, mais brilhante à direita.",
    [P_GFX_OD_LEVEL] = "Volume na saída do pedal. Antes de um amp com ganho, mais nível = mais distorção no amp.",
    [P_GFX_CAB_TYPE] = "Qual caixa de alto-falantes. Clássica é simulada por filtros; as outras são gravações de caixas de verdade (IRs). Sua IR: escolha um arquivo .wav de IR no botão da pasta (ou arraste para a janela do app).",
    [P_GFX_WAH_ON]   = "Wah: um filtro que varre os médios e faz a guitarra \"falar\". Auto segue a força da palhetada; Ritmo balança sozinho; Pedal segue o knob ou um pedal de expressão MIDI (CC 11).",
    [P_GFX_WAH_MODE] = "Auto: abre quando você palheta forte (filtro de envelope). Ritmo: abre e fecha sozinho. Pedal: segue o knob Pedal (ligue um pedal de expressão MIDI no CC 11, ou use o MIDI learn).",
    [P_GFX_WAH_SENS] = "Modo Auto: quanto a palhetada abre o filtro.",
    [P_GFX_WAH_RATE] = "Modo Ritmo: quantas vezes por segundo o wah abre e fecha.",
    [P_GFX_WAH_POS]  = "Modo Pedal: posição do pedal (0 = calcanhar, grave; 100% = ponta, agudo).",
    [P_GFX_WAH_RESO] = "Quanto o filtro ressoa: mais = som mais \"vocal\".",
    [P_GFX_OCT_ON]   = "Oitavas: soma uma ou duas oitavas abaixo e uma acima ao som da corda (funciona com acordes). Whammy: muda a altura da nota pelo intervalo escolhido, de leve até o fim com o Pedal.",
    [P_GFX_OCT_MODE] = "Oitavas: mistura de oitavas abaixo e acima. Whammy: muda a nota pelo intervalo, controlado pelo Pedal.",
    [P_GFX_OCT_SUB2] = "Volume da voz duas oitavas abaixo.",
    [P_GFX_OCT_SUB1] = "Volume da voz uma oitava abaixo (som de baixo).",
    [P_GFX_OCT_UP1]  = "Volume da voz uma oitava acima (som de 12 cordas).",
    [P_GFX_OCT_DRY]  = "Volume do som original da corda.",
    [P_GFX_WHAM_INT] = "Até onde o Whammy leva a nota com o Pedal no fim.",
    [P_GFX_WHAM_POS] = "Modo Whammy: 0 = nota original; 100% = o intervalo inteiro. Mova devagar para um bend; ligue um pedal pelo MIDI learn.",
    [P_DRUM_ON]      = "Liga a bateria. São grooves tocados por bateristas de verdade (Groove MIDI Dataset) num kit acústico gravado (MuldjordKit), no BPM do programa.",
    [P_DRUM_STYLE]   = "Qual groove a bateria toca. Cada um foi tocado por um baterista de verdade; o andamento segue o BPM.",
    [P_DRUM_VOL]     = "Volume da bateria.",
    [P_DRUM_FILL_EVERY] = "De quanto em quanto tempo a bateria faz uma virada (e bate o prato no começo do compasso seguinte). O botão Virada pede uma na hora.",
    [P_DRUM_LOOP_SYNC]  = "Ao começar a gravar no looper, a bateria volta ao compasso 1; ao fechar a gravação, o loop termina no fim de um compasso. Assim o loop fica no tempo da bateria.",
    [P_GFX_ORDER_PRE]  = "Ordem dos pedais antes do amp (Dinâmica, Oitava, Wah, Drive), mudada pelas setas embaixo de cada pedal.",
    [P_GFX_ORDER_POST] = "Ordem dos efeitos depois do amp (Modulação, Delay, Reverb), mudada pelas setas embaixo de cada pedal.",
    [P_TUNE_REF] = "Frequência do lá (A4). 440 Hz é o padrão; mude para tocar junto com um piano ou gravação afinados em outra (442, 432...). Vale para o afinador, para as notas que a guitarra toca no synth e para o teclado.",
    [P_TUNING]   = "Afinação da guitarra: o afinador mostra as cordas dela e diz quanto falta para cada uma.",
    [P_FILTER_TYPE]  = "Passa-baixa tira os agudos (24 dB corta mais e soa mais gordo); passa-alta tira os graves; passa-banda deixa só uma faixa em volta do corte.",
    [P_GTR_AUTO]     = "Acerta sozinho o volume da guitarra que entra nos pedais, pela força com que você toca: os amps distorcem e os efeitos aparecem mesmo com a interface baixa. Desligado, vale o botão Ganho.",
    [P_GTR_CHORDS]   = "Acordes (experimental): como Notas, e quando 2 ou 3 notas soam juntas o synth toca o acorde inteiro, uns 90 ms depois da palhetada. Bends não são seguidos no acorde; uma nota só volta ao normal.",
    [P_UNI_SPREAD]   = "Quanto as cópias do uníssono se desafinam entre si (até meio semitom).",
};
#undef MOD_HELP

const char *param_help(int id) { return (id >= 0 && id < P_COUNT) ? HELP[id] : NULL; }

/* Categorias dos presets (a última é a dos presets do usuário sem categoria) */
static const char *CATS[PRESET_CAT_COUNT] = {"Inicial", "Lead", "Pad", "Baixo", "Teclas", "Pluck", "Arpejo", "Guitarra", "Pedais", "Meus"};
static const char *CAT_TAGS[PRESET_CAT_COUNT] = {"INIT", "LEAD", "PAD", "BAIXO", "TECLAS", "PLUCK", "ARPEJO", "GUITARRA", "PEDAIS", "MEU"};

const char *preset_cat_name(int c) { return (c >= 0 && c < PRESET_CAT_COUNT) ? CATS[c] : CATS[PRESET_CAT_USER]; }
const char *preset_cat_tag(int c) { return (c >= 0 && c < PRESET_CAT_COUNT) ? CAT_TAGS[c] : CAT_TAGS[PRESET_CAT_USER]; }
int preset_cat_find(const char *name)
{
    for (int c = 0; c < PRESET_CAT_COUNT; c++)
        if (!strcasecmp(name, CATS[c]) || !strcasecmp(name, CAT_TAGS[c])) return c;
    return -1;
}

/* Presets de fábrica: só o que muda em relação ao padrão. Em ordem de
   categoria, para as setas ‹ › passarem por uma categoria de cada vez. */
static const struct { const char *name; int cat; const char *desc, *data; } FACTORY[] = {
    {"Inicial", 0, "Serra simples com filtro: o ponto de partida", ""},

    {"Lead de guitarra", 1, "Duas serras com distorção e delay. Feito para solar",
     "osc1_onda=1;osc2_onda=1;osc2_desafinacao=12;osc_mix=0.3;corte=1400;ressonancia=0.45;"
     "sustentacao=0.9;release=0.25;glide=0.04;gtr_mistura=0.2;"
     "dist_ligada=1;dist_drive=14;dist_tom=4000;dist_mix=0.6;delay_ligado=1;delay_sync=3;"
     "delay_repeticoes=0.35;delay_mix=0.25;reverb_mix=0.18"},
    {"Lead 8 bits", 1, "Onda quadrada seca com glide, som de videogame",
     "osc1_onda=2;osc2_onda=2;osc2_desafinacao=12;osc_mix=0.2;corte=9000;ressonancia=0;"
     "ataque=0.002;sustentacao=1;release=0.05;glide=0.06;mod0_quantidade=0;mod1_quantidade=0;"
     "delay_ligado=1;delay_sync=4;delay_repeticoes=0.25;delay_mix=0.18;reverb_ligado=0"},
    {"Solo cantado", 1, "Serra macia com vibrato e phaser. Use a roda de mod.",
     "osc1_onda=1;osc2_onda=3;osc2_desafinacao=0.1;osc_mix=0.4;corte=2200;ressonancia=0.25;"
     "ataque=0.03;sustentacao=0.85;release=0.4;glide=0.08;roda_mod=0.5;lfo_velocidade=5.8;"
     "phaser_ligado=1;phaser_vel=0.25;phaser_mix=0.5;delay_ligado=1;delay_sync=1;"
     "delay_repeticoes=0.3;delay_mix=0.2;reverb_mix=0.3"},
    {"Lead supersaw", 1, "Sete serras em uníssono, chorus e delay: lead largo de trance",
     "osc1_onda=1;osc2_onda=1;osc2_desafinacao=0.1;osc_mix=0.5;unissono_vozes=7;unissono_espalhar=0.45;corte=3200;ressonancia=0.2;ataque=0.01;"
     "sustentacao=0.9;release=0.35;glide=0.03;chorus_ligado=1;chorus_vel=0.6;chorus_prof=0.8;chorus_mix=0.6;"
     "delay_ligado=1;delay_sync=3;delay_repeticoes=0.4;delay_mix=0.25;reverb_mix=0.3"},
    {"Lead quadrado vintage", 1, "Quadrada com filtro ressonante e vibrato lento, estilo anos 70",
     "osc1_onda=2;osc2_onda=2;osc2_desafinacao=-12;osc_mix=0.3;corte=1600;ressonancia=0.55;ataque=0.005;"
     "sustentacao=0.85;release=0.2;glide=0.05;roda_mod=0.35;lfo_velocidade=5;mod0_quantidade=2;"
     "dist_ligada=1;dist_drive=6;dist_mix=0.3;delay_ligado=1;delay_sync=2;delay_repeticoes=0.25;delay_mix=0.15;reverb_mix=0.15"},

    {"Pad espacial", 2, "Entrada lenta, filtro que respira e reverb grande",
     "osc1_onda=1;osc2_onda=1;osc2_desafinacao=0.15;osc_mix=0.5;corte=700;ressonancia=0.2;"
     "ataque=0.9;decaimento=1.5;sustentacao=0.8;release=2.5;filtro_ataque=1.2;filtro_sustentacao=0.5;"
     "mod2_fonte=1;mod2_via=0;mod2_destino=1;mod2_quantidade=0.6;lfo_velocidade=0.3;"
     "chorus_ligado=1;chorus_mix=0.6;reverb_sala=0.9;reverb_mix=0.45"},
    {"Cordas quentes", 2, "Naipe de cordas sintético, largo e com chorus",
     "osc1_onda=1;osc2_onda=1;osc2_desafinacao=0.22;osc_mix=0.5;corte=2600;ressonancia=0.1;"
     "ataque=0.35;decaimento=1;sustentacao=0.9;release=1.2;mod0_quantidade=0.5;"
     "chorus_ligado=1;chorus_vel=0.5;chorus_prof=0.7;chorus_mix=0.7;reverb_sala=0.75;reverb_mix=0.35"},
    {"Coral de vidro", 2, "Triângulos brilhantes com phaser lento",
     "osc1_onda=3;osc2_onda=0;osc2_desafinacao=12;osc_mix=0.35;corte=5000;ressonancia=0.15;"
     "ataque=0.6;sustentacao=0.85;release=3;mod0_quantidade=0;"
     "phaser_ligado=1;phaser_vel=0.08;phaser_prof=0.9;phaser_realim=0.7;phaser_mix=0.7;"
     "reverb_sala=0.95;reverb_abafar=0.2;reverb_mix=0.5"},
    {"Pad quente analógico", 2, "Serras escuras que abrem devagar, com chorus largo",
     "osc1_onda=1;osc2_onda=1;osc2_desafinacao=0.12;osc_mix=0.5;corte=500;ressonancia=0.15;ataque=1.2;"
     "decaimento=2;sustentacao=0.85;release=3;filtro_ataque=2;filtro_decaimento=2.5;filtro_sustentacao=0.4;"
     "mod0_quantidade=2.5;mod1_quantidade=0;chorus_ligado=1;chorus_vel=0.3;chorus_prof=0.8;chorus_mix=0.7;"
     "reverb_sala=0.85;reverb_mix=0.4"},
    {"Pad picotado", 2, "Supersaw cortado em semicolcheias pelo LFO 2, no tempo do BPM: o gate de trance",
     "osc1_onda=1;osc2_onda=1;osc2_desafinacao=0.08;osc_mix=0.5;unissono_vozes=7;unissono_espalhar=0.4;"
     "corte=2400;ressonancia=0.15;ataque=0.02;sustentacao=1;release=0.6;mod0_quantidade=0;mod1_quantidade=0;"
     "mod4_fonte=6;mod4_via=0;mod4_destino=2;mod4_quantidade=0.95;lfo2_forma=3;lfo2_sync=7;"
     "delay_ligado=1;delay_sync=3;delay_repeticoes=0.3;delay_mix=0.2;reverb_sala=0.8;reverb_mix=0.35"},
    {"Drone escuro", 2, "Tapete grave e lento que pulsa com o LFO, para trilhas",
     "osc1_onda=1;osc2_onda=2;osc2_desafinacao=-12;osc_mix=0.45;corte=350;ressonancia=0.5;ataque=2;"
     "sustentacao=1;release=4;mod0_quantidade=0;mod2_fonte=1;mod2_via=0;mod2_destino=1;mod2_quantidade=1.2;"
     "lfo_velocidade=0.15;phaser_ligado=1;phaser_vel=0.05;phaser_mix=0.5;reverb_sala=1;reverb_abafar=0.6;reverb_mix=0.55"},

    {"Baixo grave", 3, "Quadrada com sub uma oitava abaixo e um pouco de sujeira",
     "osc1_onda=2;osc2_onda=1;osc2_desafinacao=-12;osc_mix=0.5;corte=300;ressonancia=0.55;"
     "decaimento=0.25;sustentacao=0.6;release=0.12;filtro_decaimento=0.2;mod0_quantidade=3.5;"
     "dist_ligada=1;dist_drive=8;dist_mix=0.4;reverb_ligado=0;gtr_oitava=-1"},
    {"Baixo ácido", 3, "Serra com ressonância alta e filtro que estala",
     "osc1_onda=1;osc_mix=0;corte=220;ressonancia=0.85;decaimento=0.3;sustentacao=0.7;release=0.08;"
     "filtro_decaimento=0.16;filtro_sustentacao=0;mod0_quantidade=5;mod1_quantidade=2.5;glide=0.05;"
     "dist_ligada=1;dist_drive=12;dist_tom=5000;dist_mix=0.5;reverb_ligado=0"},
    {"Sub limpo", 3, "Seno puro com oitava abaixo: só peso, sem brilho",
     "osc1_onda=0;osc2_onda=0;osc2_desafinacao=-12;osc_mix=0.45;corte=1200;ressonancia=0;"
     "ataque=0.004;sustentacao=1;release=0.1;mod0_quantidade=0;mod1_quantidade=0;reverb_ligado=0;gtr_oitava=-1"},
    {"Baixo reese", 3, "Duas serras desafinadas e filtro fechado: grave que gira, de drum and bass",
     "osc1_onda=1;osc2_onda=1;osc2_desafinacao=0.18;osc_mix=0.5;corte=420;ressonancia=0.3;ataque=0.005;"
     "sustentacao=1;release=0.15;mod0_quantidade=0.5;mod1_quantidade=0;glide=0.03;"
     "dist_ligada=1;dist_drive=10;dist_tom=2500;dist_mix=0.5;reverb_ligado=0;gtr_oitava=-1"},
    {"Baixo wobble", 3, "Filtro que abre e fecha no tempo do BPM (colcheias): grave de dubstep",
     "osc1_onda=1;osc2_onda=2;osc2_desafinacao=-12;osc_mix=0.4;corte=220;ressonancia=0.55;ataque=0.005;"
     "sustentacao=1;release=0.12;mod0_quantidade=0;mod1_quantidade=0;mod2_fonte=1;mod2_via=0;mod2_destino=1;"
     "mod2_quantidade=3;lfo_sync=6;lfo_forma=1;unissono_vozes=3;unissono_espalhar=0.25;glide=0.03;"
     "dist_ligada=1;dist_drive=6;dist_tom=3000;dist_mix=0.4;reverb_ligado=0;gtr_oitava=-1"},
    {"Baixo pluck", 3, "Ataque estalado que some rápido, bom para linhas de baixo",
     "osc1_onda=2;osc2_onda=0;osc2_desafinacao=-12;osc_mix=0.4;corte=260;ressonancia=0.4;ataque=0.001;"
     "decaimento=0.35;sustentacao=0.25;release=0.1;filtro_decaimento=0.1;filtro_sustentacao=0;mod0_quantidade=4;"
     "reverb_ligado=0;gtr_oitava=-1"},

    {"Órgão", 4, "Senos com vibrato pela roda e phaser de caixa rotativa",
     "osc1_onda=0;osc2_onda=0;osc2_desafinacao=12;osc_mix=0.45;corte=6000;ressonancia=0;"
     "ataque=0.004;sustentacao=1;release=0.06;mod0_quantidade=0;mod1_quantidade=0;"
     "mod2_quantidade=0.25;roda_mod=1;lfo_velocidade=6.5;phaser_ligado=1;phaser_vel=0.6;"
     "phaser_mix=0.5;reverb_mix=0.25"},
    {"Piano elétrico", 4, "Ataque de martelo que some devagar, com chorus",
     "osc1_onda=3;osc2_onda=0;osc2_desafinacao=12;osc_mix=0.3;corte=2400;ressonancia=0.1;"
     "ataque=0.002;decaimento=1.6;sustentacao=0.15;release=0.5;filtro_decaimento=0.8;"
     "mod0_quantidade=1.5;mod1_quantidade=2.5;chorus_ligado=1;chorus_vel=0.9;chorus_mix=0.45;reverb_mix=0.2"},
    {"Sino", 4, "Seno e triângulo afastados, cauda longa",
     "osc1_onda=0;osc2_onda=3;osc2_desafinacao=7;osc_mix=0.35;corte=8000;ressonancia=0;"
     "ataque=0.001;decaimento=2.5;sustentacao=0;release=2.5;mod0_quantidade=0;"
     "reverb_sala=0.85;reverb_abafar=0.3;reverb_mix=0.4"},
    {"Clavinete", 4, "Quadrada curta e funky, com phaser",
     "osc1_onda=2;osc2_onda=1;osc2_desafinacao=12;osc_mix=0.2;corte=1800;ressonancia=0.45;ataque=0.001;"
     "decaimento=0.4;sustentacao=0.2;release=0.08;filtro_decaimento=0.15;filtro_sustentacao=0.1;"
     "mod0_quantidade=3;mod1_quantidade=3;phaser_ligado=1;phaser_vel=0.8;phaser_mix=0.4;reverb_mix=0.12"},
    {"Órgão de igreja", 4, "Senos em oitavas com reverb enorme",
     "osc1_onda=0;osc2_onda=3;osc2_desafinacao=12;osc_mix=0.5;corte=4000;ressonancia=0;ataque=0.08;"
     "sustentacao=1;release=1.5;mod0_quantidade=0;mod1_quantidade=0;reverb_sala=1;reverb_abafar=0.4;reverb_mix=0.55"},

    {"Pluck com delay", 5, "Notas curtas que ecoam no tempo da música",
     "osc1_onda=3;osc2_onda=2;osc_mix=0.25;corte=500;ressonancia=0.5;decaimento=0.35;"
     "sustentacao=0;release=0.35;filtro_decaimento=0.18;filtro_sustentacao=0;mod0_quantidade=4.5;"
     "delay_ligado=1;delay_sync=3;delay_repeticoes=0.5;delay_mix=0.35;reverb_mix=0.25"},
    {"Harpa", 5, "Beliscado suave de triângulo, bom para arpejos lentos",
     "osc1_onda=3;osc2_onda=0;osc2_desafinacao=12;osc_mix=0.2;corte=1800;ressonancia=0.15;"
     "decaimento=1.2;sustentacao=0;release=1.2;filtro_decaimento=0.5;filtro_sustentacao=0;"
     "mod0_quantidade=2.5;reverb_sala=0.7;reverb_mix=0.35"},
    {"Kalimba", 5, "Toque curto e oco, como lâminas de metal",
     "osc1_onda=0;osc2_onda=3;osc2_desafinacao=12;osc_mix=0.4;corte=3000;ressonancia=0.3;"
     "ataque=0.001;decaimento=0.45;sustentacao=0;release=0.45;filtro_decaimento=0.08;filtro_sustentacao=0;"
     "mod0_quantidade=2;reverb_sala=0.5;reverb_mix=0.25"},
    {"Marimba", 5, "Toque de madeira, curto e redondo",
     "osc1_onda=0;osc2_onda=0;osc2_desafinacao=24;osc_mix=0.2;corte=2400;ressonancia=0.1;ataque=0.001;"
     "decaimento=0.6;sustentacao=0;release=0.6;filtro_decaimento=0.2;filtro_sustentacao=0;mod0_quantidade=1.5;"
     "reverb_sala=0.45;reverb_mix=0.2"},
    {"Steel drum", 5, "Metálico e brilhante, de música caribenha",
     "osc1_onda=3;osc2_onda=0;osc2_desafinacao=19;osc_mix=0.35;corte=3500;ressonancia=0.35;ataque=0.002;"
     "decaimento=0.8;sustentacao=0.05;release=0.7;filtro_decaimento=0.3;filtro_sustentacao=0.1;mod0_quantidade=2;"
     "chorus_ligado=1;chorus_mix=0.3;reverb_mix=0.25"},

    {"Arpejo trance", 6, "Arpejador ligado: sobe e desce em semicolcheias a 138 BPM",
     "osc1_onda=1;osc2_onda=1;osc2_desafinacao=0.12;corte=800;ressonancia=0.6;decaimento=0.2;"
     "sustentacao=0.3;release=0.15;filtro_decaimento=0.15;filtro_sustentacao=0;mod0_quantidade=4;"
     "arp_ligado=1;arp_modo=2;arp_divisao=3;arp_oitavas=2;arp_gate=0.5;bpm=138;"
     "delay_ligado=1;delay_sync=3;delay_mix=0.25;reverb_mix=0.3"},
    {"Sequência anos 80", 6, "Quadrada com chorus, arpejo subindo a 118 BPM",
     "osc1_onda=2;osc2_onda=1;osc2_desafinacao=0.1;osc_mix=0.3;corte=1600;ressonancia=0.35;"
     "decaimento=0.2;sustentacao=0.2;release=0.12;filtro_decaimento=0.12;filtro_sustentacao=0.1;"
     "mod0_quantidade=3;arp_ligado=1;arp_modo=0;arp_divisao=3;arp_oitavas=2;arp_gate=0.4;bpm=118;"
     "chorus_ligado=1;chorus_mix=0.5;reverb_mix=0.25"},
    {"Arpejo ambiente", 6, "Notas em ordem aleatória, lentas, numa sala enorme",
     "osc1_onda=3;osc2_onda=0;osc2_desafinacao=12;osc_mix=0.3;corte=2200;ressonancia=0.2;ataque=0.01;"
     "decaimento=0.8;sustentacao=0.2;release=1.5;mod0_quantidade=1;arp_ligado=1;arp_modo=3;arp_divisao=1;"
     "arp_oitavas=2;arp_gate=0.7;arp_segurar=1;bpm=84;delay_ligado=1;delay_sync=3;delay_repeticoes=0.55;"
     "delay_mix=0.35;reverb_sala=0.95;reverb_mix=0.5"},
    {"Arpejo synthwave", 6, "Serra com filtro e delay no tempo, subindo e descendo a 100 BPM",
     "osc1_onda=1;osc2_onda=1;osc2_desafinacao=0.1;osc_mix=0.4;corte=1100;ressonancia=0.45;decaimento=0.25;"
     "sustentacao=0.25;release=0.2;filtro_decaimento=0.2;filtro_sustentacao=0.05;mod0_quantidade=3.5;"
     "arp_ligado=1;arp_modo=2;arp_divisao=3;arp_oitavas=2;arp_gate=0.55;bpm=100;chorus_ligado=1;chorus_mix=0.4;"
     "delay_ligado=1;delay_sync=3;delay_repeticoes=0.35;delay_mix=0.25;reverb_mix=0.3"},

    {"Guitarra harmonizada", 7, "Toca uma terça acima junto com a guitarra (escala de Dó)",
     "osc1_onda=1;osc2_onda=1;osc2_desafinacao=0.1;osc_mix=0.4;corte=1800;ressonancia=0.3;"
     "sustentacao=0.85;release=0.3;gtr_mistura=0.55;harm_ligado=1;harm_volume=0.6;"
     "delay_ligado=1;delay_sync=3;delay_repeticoes=0.3;delay_mix=0.2;reverb_mix=0.25"},
    {"Oitavador", 7, "Guitarra com um sub uma oitava abaixo, estilo pedal",
     "osc1_onda=0;osc2_onda=2;osc2_desafinacao=0;osc_mix=0.25;corte=900;ressonancia=0.1;"
     "ataque=0.003;sustentacao=1;release=0.08;gtr_mistura=0.6;gtr_oitava=-1;mod0_quantidade=0;mod3_quantidade=1;"
     "reverb_ligado=0"},
    {"Synth-guitarra fuzz", 7, "A guitarra controla um synth com fuzz e o filtro segue a palhetada",
     "osc1_onda=1;osc2_onda=2;osc2_desafinacao=0.08;osc_mix=0.4;corte=500;ressonancia=0.5;"
     "sustentacao=1;release=0.15;gtr_mistura=0.15;mod3_quantidade=4;"
     "dist_ligada=1;dist_drive=26;dist_tom=3000;dist_mix=0.8;reverb_mix=0.2"},
    {"Guitarra + pad", 7, "A guitarra limpa com chorus e um pad que entra devagar por trás",
     "osc1_onda=1;osc2_onda=1;osc2_desafinacao=0.12;osc_mix=0.5;corte=900;ressonancia=0.15;ataque=0.6;"
     "decaimento=1.5;sustentacao=0.8;release=2;mod0_quantidade=1;nivel_synth=0.35;chorus_ligado=1;chorus_mix=0.5;"
     "reverb_sala=0.85;reverb_mix=0.45;gtr_mistura=0.5;"
     "gfx_dinamica_ligada=1;gfx_gate=-72;gfx_sustain=0.4;gfx_amp_ligado=1;gfx_amp_tipo=0;gfx_amp_ganho=0.3;"
     "gfx_mod_ligada=1;gfx_mod_tipo=0;gfx_mod_vel=0.5;gfx_mod_prof=0.3;gfx_mod_mix=0.45;"
     "gfx_reverb_ligado=1;gfx_reverb_sala=0.7;gfx_reverb_mix=0.3"},
    {"Crunch + sub", 7, "Guitarra crunch com um synth uma oitava abaixo dando peso",
     "osc1_onda=0;osc2_onda=2;osc2_desafinacao=0;osc_mix=0.2;corte=700;ressonancia=0.1;ataque=0.004;"
     "sustentacao=1;release=0.1;mod0_quantidade=0;mod3_quantidade=0.8;nivel_synth=0.45;reverb_ligado=0;"
     "gtr_oitava=-1;gtr_mistura=0.5;"
     "gfx_dinamica_ligada=1;gfx_gate=-62;gfx_sustain=0.3;gfx_amp_ligado=1;gfx_amp_tipo=1;gfx_amp_ganho=0.55;"
     "gfx_amp_graves=2;gfx_amp_medios=1;gfx_reverb_ligado=1;gfx_reverb_sala=0.4;gfx_reverb_mix=0.15"},
    {"Lead dobrado", 7, "Guitarra de solo distorcida com um lead de synth uma oitava acima",
     "osc1_onda=1;osc2_onda=2;osc2_desafinacao=0.08;osc_mix=0.3;corte=2600;ressonancia=0.3;ataque=0.01;"
     "sustentacao=0.9;release=0.3;glide=0.03;nivel_synth=0.3;gtr_oitava=1;gtr_mistura=0.5;"
     "delay_ligado=1;delay_sync=3;delay_repeticoes=0.3;delay_mix=0.2;reverb_mix=0.2;"
     "gfx_dinamica_ligada=1;gfx_gate=-58;gfx_sustain=0.5;gfx_amp_ligado=1;gfx_amp_tipo=2;gfx_amp_ganho=0.6;"
     "gfx_amp_medios=3;gfx_delay_ligado=1;gfx_delay_sync=3;gfx_delay_repeticoes=0.3;gfx_delay_mix=0.25;"
     "gfx_reverb_ligado=1;gfx_reverb_mix=0.2"},
    {"Guitarra com cordas", 7, "Guitarra limpa e um naipe de cordas que acompanha as notas",
     "osc1_onda=1;osc2_onda=1;osc2_desafinacao=0.22;osc_mix=0.5;corte=2200;ressonancia=0.1;ataque=0.4;"
     "decaimento=1;sustentacao=0.9;release=1.4;mod0_quantidade=0.5;nivel_synth=0.35;chorus_ligado=1;chorus_vel=0.5;"
     "chorus_prof=0.7;chorus_mix=0.7;reverb_sala=0.8;reverb_mix=0.4;gtr_mistura=0.5;"
     "gfx_amp_ligado=1;gfx_amp_tipo=0;gfx_amp_ganho=0.2;gfx_reverb_ligado=1;gfx_reverb_sala=0.75;gfx_reverb_mix=0.3"},

    /* Pedais: só a guitarra, com os efeitos dela (o synth fica mudo) */
    {"Limpo com chorus", 8, "Guitarra limpa, larga e brilhante, com chorus e um pouco de sala",
     "gtr_mistura=1;gfx_dinamica_ligada=1;gfx_gate=-72;gfx_sustain=0.35;gfx_amp_ligado=1;gfx_amp_volume=6;gfx_amp_tipo=0;"
     "gfx_amp_ganho=0.3;gfx_amp_agudos=2;gfx_mod_ligada=1;gfx_mod_tipo=0;gfx_mod_vel=0.5;gfx_mod_prof=0.3;"
     "gfx_mod_mix=0.5;gfx_reverb_ligado=1;gfx_reverb_sala=0.55;gfx_reverb_mix=0.22;gfx_caixa_tipo=2"},
    {"Limpo cristalino", 8, "Compressor e reverb: notas que soam iguais e duram, para dedilhados",
     "gtr_mistura=1;gfx_dinamica_ligada=1;gfx_gate=-74;gfx_sustain=0.7;gfx_amp_ligado=1;gfx_amp_volume=5;gfx_amp_tipo=0;"
     "gfx_amp_ganho=0.15;gfx_amp_graves=-2;gfx_amp_agudos=3;gfx_reverb_ligado=1;gfx_reverb_sala=0.75;gfx_reverb_mix=0.3;"
     "gfx_caixa_tipo=2"},
    {"Blues", 8, "Crunch leve que limpa quando você toca mais fraco",
     "gtr_mistura=1;gfx_dinamica_ligada=1;gfx_gate=-66;gfx_sustain=0.2;gfx_amp_ligado=1;gfx_amp_volume=2;gfx_amp_tipo=1;"
     "gfx_amp_ganho=0.3;gfx_amp_graves=1;gfx_amp_medios=2;gfx_amp_agudos=-1;"
     "gfx_reverb_ligado=1;gfx_reverb_sala=0.45;gfx_reverb_mix=0.18;gfx_caixa_tipo=4;"
     "gfx_drive_ligado=1;gfx_drive_tipo=0;gfx_drive_ganho=0.2;gfx_drive_tom=0.45"},
    {"Crunch clássico", 8, "Rock dos anos 70: distorção média, médios na frente",
     "gtr_mistura=1;gfx_dinamica_ligada=1;gfx_gate=-62;gfx_sustain=0.25;gfx_amp_ligado=1;gfx_amp_tipo=1;"
     "gfx_amp_ganho=0.65;gfx_amp_graves=2;gfx_amp_medios=3;gfx_amp_agudos=1;"
     "gfx_reverb_ligado=1;gfx_reverb_sala=0.4;gfx_reverb_mix=0.12;gfx_caixa_tipo=5"},
    {"Lead de solo", 8, "Distorção alta com sustain, delay no tempo e reverb: pronto para solar",
     "gtr_mistura=1;gfx_dinamica_ligada=1;gfx_gate=-56;gfx_sustain=0.55;gfx_amp_ligado=1;gfx_amp_tipo=2;"
     "gfx_amp_ganho=0.7;gfx_amp_graves=1;gfx_amp_medios=4;gfx_amp_agudos=1;gfx_delay_ligado=1;gfx_delay_sync=3;"
     "gfx_delay_repeticoes=0.35;gfx_delay_mix=0.25;gfx_reverb_ligado=1;gfx_reverb_sala=0.6;gfx_reverb_mix=0.2;"
     "gfx_caixa_tipo=1;gfx_drive_ligado=1;gfx_drive_tipo=0;gfx_drive_ganho=0.3;gfx_drive_tom=0.55"},
    {"Peso moderno", 8, "Lead com ganho alto, médios cavados e gate fechado: riffs pesados",
     "gtr_mistura=1;gfx_dinamica_ligada=1;gfx_gate=-50;gfx_sustain=0.3;gfx_amp_ligado=1;gfx_amp_tipo=2;gfx_amp_volume=-2;"
     "gfx_amp_ganho=0.95;gfx_amp_graves=4;gfx_amp_medios=-5;gfx_amp_agudos=3;"
     "gfx_reverb_ligado=1;gfx_reverb_sala=0.3;gfx_reverb_mix=0.08;gfx_caixa_tipo=6;"
     "gfx_drive_ligado=1;gfx_drive_tipo=1;gfx_drive_ganho=0.35;gfx_drive_tom=0.6"},
    {"Fuzz anos 60", 8, "Fuzz rasgado e grave, estilo psicodélico",
     "gtr_mistura=1;gfx_dinamica_ligada=1;gfx_gate=-60;gfx_sustain=0;gfx_amp_ligado=1;gfx_amp_volume=2;gfx_amp_tipo=3;"
     "gfx_amp_ganho=0.7;gfx_amp_graves=3;gfx_amp_medios=-2;gfx_amp_agudos=-2;"
     "gfx_mod_ligada=1;gfx_mod_tipo=1;gfx_mod_vel=0.3;gfx_mod_prof=0.6;gfx_mod_mix=0.4;"
     "gfx_reverb_ligado=1;gfx_reverb_sala=0.5;gfx_reverb_mix=0.18;gfx_caixa_tipo=3"},
    {"Tremolo surf", 8, "Limpo com tremolo e muito reverb, de surf music",
     "gtr_mistura=1;gfx_amp_ligado=1;gfx_amp_volume=9;gfx_amp_tipo=0;gfx_amp_ganho=0.45;gfx_amp_agudos=4;gfx_amp_graves=-2;"
     "gfx_mod_ligada=1;gfx_mod_tipo=2;gfx_mod_vel=6;gfx_mod_prof=0.6;gfx_mod_mix=1;"
     "gfx_reverb_ligado=1;gfx_reverb_sala=0.8;gfx_reverb_mix=0.4;gfx_caixa_tipo=2"},
    {"Ambiente", 8, "Delay longo e reverb enorme: cada nota vira uma nuvem",
     "gtr_mistura=1;gfx_dinamica_ligada=1;gfx_gate=-70;gfx_sustain=0.6;gfx_amp_ligado=1;gfx_amp_volume=2;gfx_amp_tipo=0;"
     "gfx_amp_ganho=0.25;gfx_amp_agudos=-1;gfx_mod_ligada=1;gfx_mod_tipo=0;gfx_mod_vel=0.3;gfx_mod_prof=0.35;"
     "gfx_mod_mix=0.5;gfx_delay_ligado=1;gfx_delay_sync=1;gfx_delay_repeticoes=0.6;gfx_delay_mix=0.4;"
     "gfx_reverb_ligado=1;gfx_reverb_sala=1;gfx_reverb_mix=0.5"},
    {"Funk com wah", 8, "Wah automático que abre com a palhetada, limpo e comprimido: funk dos anos 70",
     "gtr_mistura=1;gfx_dinamica_ligada=1;gfx_gate=-55;gfx_sustain=0.45;gfx_amp_ligado=1;gfx_amp_tipo=0;gfx_amp_ganho=0.3;gfx_amp_volume=10;"
     "gfx_amp_agudos=1;gfx_caixa_tipo=2;gfx_wah_ligado=1;gfx_wah_modo=0;gfx_wah_sens=0.6;gfx_wah_reso=0.6;"
     "gfx_reverb_ligado=1;gfx_reverb_sala=0.3;gfx_reverb_mix=0.1"},
    {"Wah no pedal", 8, "Crunch com wah no pedal de expressão (MIDI CC 11) ou no knob Pedal",
     "gtr_mistura=1;gfx_dinamica_ligada=1;gfx_gate=-55;gfx_sustain=0.2;gfx_amp_ligado=1;gfx_amp_tipo=1;gfx_amp_ganho=0.55;"
     "gfx_amp_medios=1;gfx_caixa_tipo=5;gfx_wah_ligado=1;gfx_wah_modo=2;gfx_wah_pedal=0.5;gfx_wah_reso=0.7;"
     "gfx_reverb_ligado=1;gfx_reverb_sala=0.4;gfx_reverb_mix=0.12"},
    {"Baixo de oitava", 8, "Uma oitava abaixo forte e um pouco de duas abaixo: a guitarra faz o baixo",
     "gtr_mistura=1;gfx_dinamica_ligada=1;gfx_gate=-55;gfx_sustain=0.4;gfx_amp_ligado=1;gfx_amp_tipo=0;gfx_amp_ganho=0.25;gfx_amp_volume=-3;"
     "gfx_amp_graves=2;gfx_amp_agudos=-3;gfx_caixa_tipo=4;gfx_oitava_ligada=1;gfx_oitava_modo=0;gfx_oitava_menos1=1;"
     "gfx_oitava_menos2=0.35;gfx_oitava_mais1=0;gfx_oitava_original=0.25"},
    {"12 cordas", 8, "Oitava acima junto com a corda, chorus leve e reverb: violão de 12 cordas",
     "gtr_mistura=1;gfx_dinamica_ligada=1;gfx_gate=-60;gfx_sustain=0.5;gfx_amp_ligado=1;gfx_amp_tipo=0;gfx_amp_ganho=0.2;gfx_amp_volume=5;"
     "gfx_amp_agudos=2;gfx_caixa_tipo=2;gfx_oitava_ligada=1;gfx_oitava_modo=0;gfx_oitava_menos1=0;gfx_oitava_menos2=0;"
     "gfx_oitava_mais1=0.55;gfx_oitava_original=1;gfx_mod_ligada=1;gfx_mod_tipo=0;gfx_mod_vel=0.4;gfx_mod_prof=0.3;"
     "gfx_mod_mix=0.3;gfx_reverb_ligado=1;gfx_reverb_sala=0.6;gfx_reverb_mix=0.22"},
    {"Solo com whammy", 8, "Lead com whammy de uma oitava: mova o knob Pedal (ou um pedal MIDI pelo MIDI learn)",
     "gtr_mistura=1;gfx_dinamica_ligada=1;gfx_gate=-50;gfx_sustain=0.3;gfx_amp_ligado=1;gfx_amp_tipo=2;gfx_amp_ganho=0.65;"
     "gfx_amp_medios=2;gfx_caixa_tipo=5;gfx_oitava_ligada=1;gfx_oitava_modo=1;gfx_whammy_intervalo=1;gfx_whammy_pedal=0;"
     "gfx_delay_ligado=1;gfx_delay_sync=1;gfx_delay_repeticoes=0.3;gfx_delay_mix=0.2;"
     "gfx_reverb_ligado=1;gfx_reverb_sala=0.5;gfx_reverb_mix=0.15"},
};

int         factory_preset_count(void) { return (int)(sizeof FACTORY / sizeof FACTORY[0]); }
const char *factory_preset_name(int i) { return FACTORY[i].name; }
int         factory_preset_category(int i) { return FACTORY[i].cat; }
const char *factory_preset_desc(int i) { return FACTORY[i].desc; }

/* para os testes: quantas chaves do preset não existem (erro de digitação) */
int factory_preset_unknown_keys(int i)
{
    char buf[1024];
    int bad = 0;
    snprintf(buf, sizeof buf, "%s", FACTORY[i].data);
    for (char *tok = strtok(buf, ";"); tok; tok = strtok(NULL, ";")) {
        char *eq = strchr(tok, '=');
        if (!eq) { bad++; continue; }
        *eq = 0;
        if (param_find(tok) < 0) bad++;
    }
    return bad;
}

void factory_preset_apply(int i)
{
    params_reset_sound();
    char buf[1024];
    snprintf(buf, sizeof buf, "%s", FACTORY[i].data);
    for (char *tok = strtok(buf, ";"); tok; tok = strtok(NULL, ";")) apply_line(tok);
}
