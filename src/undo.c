#include "undo.h"
#include <stdio.h>
#include <string.h>

#define SETTLE 0.35 /* segundos sem mudança para fechar um passo */

static bool sound_param(int i) { return !(param_def(i)->flags & F_NOPRESET); }

static void capture(UndoSnap *s, const char *name, int preset)
{
    for (int i = 0; i < P_COUNT; i++) s->v[i] = param_get(i);
    snprintf(s->name, sizeof s->name, "%s", name ? name : "");
    s->preset = preset;
}

static bool differs(const float *a, const float *b)
{
    for (int i = 0; i < P_COUNT; i++)
        if (sound_param(i) && a[i] != b[i]) return true;
    return false;
}

static void push(UndoSnap *st, int *n, const UndoSnap *s)
{
    if (*n == UNDO_MAX) { /* cheio: esquece o mais antigo */
        memmove(st, st + 1, sizeof *st * (UNDO_MAX - 1));
        (*n)--;
    }
    st[(*n)++] = *s;
}

static void apply(Undo *u, const UndoSnap *s)
{
    for (int i = 0; i < P_COUNT; i++)
        if (sound_param(i)) param_set(i, s->v[i]);
    u->base = *s;
    for (int i = 0; i < P_COUNT; i++) u->prev[i] = u->base.v[i] = param_get(i); /* já limitados */
}

void undo_init(Undo *u, const char *name, int preset)
{
    memset(u, 0, sizeof *u);
    capture(&u->base, name, preset);
    memcpy(u->prev, u->base.v, sizeof u->prev);
}

/* fecha o passo pendente (se houver): a foto antiga vai para a pilha */
static void commit(Undo *u, const char *name, int preset)
{
    UndoSnap cur;
    capture(&cur, name, preset);
    if (!differs(cur.v, u->base.v)) {
        u->base = cur; /* só mudou configuração: acompanha sem criar passo */
        return;
    }
    push(u->stack, &u->n, &u->base);
    u->nr = 0;
    u->base = cur;
}

void undo_track(Undo *u, double now, bool busy, const char *name, int preset)
{
    float cur[P_COUNT];
    for (int i = 0; i < P_COUNT; i++) cur[i] = param_get(i);
    if (differs(cur, u->prev)) {
        u->changed_at = now;
        memcpy(u->prev, cur, sizeof cur);
    }
    if (!busy && now - u->changed_at >= SETTLE && differs(cur, u->base.v)) commit(u, name, preset);
}

const UndoSnap *undo_undo(Undo *u, const char *name, int preset)
{
    commit(u, name, preset); /* uma mudança ainda sem passo conta como o último */
    if (u->n == 0) return NULL;
    push(u->redo, &u->nr, &u->base);
    UndoSnap s = u->stack[--u->n];
    apply(u, &s);
    return &u->base;
}

const UndoSnap *undo_redo(Undo *u, const char *name, int preset)
{
    UndoSnap cur;
    capture(&cur, name, preset);
    if (differs(cur.v, u->base.v)) { /* mexeu depois de desfazer: o refazer perdeu o sentido */
        commit(u, name, preset);
        return NULL;
    }
    if (u->nr == 0) return NULL;
    int keep = u->nr - 1;
    push(u->stack, &u->n, &u->base);
    UndoSnap s = u->redo[keep];
    u->nr = keep;
    apply(u, &s);
    return &u->base;
}

bool undo_can_undo(const Undo *u) { return u->n > 0 || differs(u->prev, u->base.v); }
bool undo_can_redo(const Undo *u) { return u->nr > 0; }
