/*
 * Afinações da guitarra (e do baixo) para o afinador. As cordas vão da mais
 * grave para a mais aguda, em números de nota MIDI (40 = mi grave da guitarra).
 * A 0 é "Cromático": qualquer nota, sem cordas.
 */
#ifndef TUNINGS_H
#define TUNINGS_H

#define TUNING_MAX_STRINGS 7

typedef struct {
    const char *name;  /* para a lista */
    int         n;     /* cordas (0 = cromático) */
    int         notes[TUNING_MAX_STRINGS];
} Tuning;

extern const Tuning TUNINGS[];
extern const int    TUNING_COUNT;

/* nomes separados por ";" (lista de escolha do parâmetro) */
#define TUNING_NAMES "Cromático (qualquer nota);Padrão (E A D G B E);Drop D (D A D G B E);DADGAD;Meio tom abaixo (Eb);" \
                     "Um tom abaixo (D G C F A D);Drop C# (C# G# C# F# A# D#);Drop C (C G C F A D);Open G (D G D G B D);" \
                     "Open D (D A D F# A D);Open E (E B E G# B E);Open C (C G C G C E);7 cordas (B E A D G B E);" \
                     "Baixo (E A D G);Baixo 5 cordas (B E A D G)"
#define TUNING_N 15

/* corda mais perto da nota (em semitons, com fração); -1 se cromático */
int tuning_nearest_string(const Tuning *t, float midi);

#endif
