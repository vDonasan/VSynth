/*
 * Acordes simples (2 a 3 notas) na guitarra - experimental.
 *
 * O detector de notas (guitar.c) é monofônico: segue uma nota por vez, com
 * pouco atraso. Para acordes, este módulo olha o espectro de uma janela
 * maior (~85 ms) e acha as notas por estimativa iterativa (Klapuri):
 *   1. acha os picos do espectro, com a frequência interpolada;
 *   2. para cada nota candidata, soma a força dos picos que caem nos
 *      harmônicos dela (os graves pesam mais);
 *   3. fica com a mais forte - se a fundamental dela existir: a nota uma
 *      oitava abaixo de outras juntaria os harmônicos delas e ganharia - e
 *      tira os picos dela;
 *   4. repete no que sobrou, enquanto a próxima nota for forte o bastante.
 * Oitavas e parentes inteiros (oitava + quinta...) de uma nota achada não
 * contam: não mudam o acorde e são as leituras menos confiáveis.
 */
#ifndef CHORD_H
#define CHORD_H

#define CHORD_MAX 3

typedef struct {
    float  sr;
    int    n, log2n;  /* tamanho da janela (potência de 2) */
    float *win;       /* Hann */
    float *re, *im;   /* área da FFT */
    float *mag;       /* espectro (n/2) */
    float *cs, *sn;   /* tabelas da FFT */
    int   *rev;       /* bit-reverso */
#define CHORD_PEAKS 256
    int   *at;        /* bin -> pico (ou -1) */
    int    np;
    float  pf[CHORD_PEAKS], pa[CHORD_PEAKS]; /* frequência e força de cada pico */
    unsigned char used[CHORD_PEAKS];         /* já explicado por uma nota achada */
} ChordDet;

int  chord_init(ChordDet *c, float sr);
void chord_free(ChordDet *c);
/* x: as últimas c->n amostras, da mais antiga para a mais nova. Devolve
   quantas notas achou (MIDI, da mais forte para a mais fraca) e, em
   strength, a força de cada uma (soma ponderada dos harmônicos). */
int  chord_analyze(ChordDet *c, const float *x, int *notes, float *strength);

#endif
