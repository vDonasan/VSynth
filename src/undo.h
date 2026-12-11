/*
 * Desfazer / refazer (Ctrl+Z, Ctrl+Shift+Z ou Ctrl+Y) das mudanças de som:
 * knobs, botões, presets carregados. Guarda fotos dos parâmetros que vão
 * para os presets (os de configuração do equipamento, F_NOPRESET, ficam de
 * fora: desfazer não troca a interface de áudio).
 *
 * Não precisa saber quem mudou o quê: a cada quadro a tela chama
 * undo_track(), que compara os valores com a última foto. Uma mudança vira
 * um passo quando o mouse é solto e nada mais muda por um instante; assim
 * arrastar um knob, girar a roda do mouse ou carregar um preset é um passo só.
 */
#ifndef UNDO_H
#define UNDO_H

#include <stdbool.h>
#include "params.h"

#define UNDO_MAX 64

typedef struct {
    float v[P_COUNT];
    char  name[64];   /* nome do preset que aparecia na tela */
    int   preset;     /* índice do preset (para as setas) */
} UndoSnap;

typedef struct {
    UndoSnap stack[UNDO_MAX], redo[UNDO_MAX];
    int      n, nr;
    UndoSnap base;       /* estado do último passo */
    float    prev[P_COUNT];
    double   changed_at; /* quando algo mudou pela última vez */
} Undo;

void undo_init(Undo *u, const char *name, int preset);
/* chamar a cada quadro; busy = o usuário ainda está arrastando */
void undo_track(Undo *u, double now, bool busy, const char *name, int preset);
/* aplicam o estado (param_set) e devolvem a foto aplicada, ou NULL se não há */
const UndoSnap *undo_undo(Undo *u, const char *name, int preset);
const UndoSnap *undo_redo(Undo *u, const char *name, int preset);
bool undo_can_undo(const Undo *u);
bool undo_can_redo(const Undo *u);

#endif
