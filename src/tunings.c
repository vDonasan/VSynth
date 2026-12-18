#include "tunings.h"
#include <math.h>

const Tuning TUNINGS[] = {
    {"Cromático", 0, {0}},
    {"Padrão", 6, {40, 45, 50, 55, 59, 64}},
    {"Drop D", 6, {38, 45, 50, 55, 59, 64}},
    {"DADGAD", 6, {38, 45, 50, 55, 57, 62}},
    {"Meio tom abaixo", 6, {39, 44, 49, 54, 58, 63}},
    {"Um tom abaixo", 6, {38, 43, 48, 53, 57, 62}},
    {"Drop C#", 6, {37, 44, 49, 54, 58, 63}},
    {"Drop C", 6, {36, 43, 48, 53, 57, 62}},
    {"Open G", 6, {38, 43, 50, 55, 59, 62}},
    {"Open D", 6, {38, 45, 50, 54, 57, 62}},
    {"Open E", 6, {40, 47, 52, 56, 59, 64}},
    {"Open C", 6, {36, 43, 48, 55, 60, 64}},
    {"7 cordas", 7, {35, 40, 45, 50, 55, 59, 64}},
    {"Baixo", 4, {28, 33, 38, 43}},
    {"Baixo 5 cordas", 5, {23, 28, 33, 38, 43}},
};
const int TUNING_COUNT = (int)(sizeof TUNINGS / sizeof TUNINGS[0]);

int tuning_nearest_string(const Tuning *t, float midi)
{
    if (!t || t->n <= 0) return -1;
    int best = 0;
    for (int i = 1; i < t->n; i++)
        if (fabsf(midi - t->notes[i]) < fabsf(midi - t->notes[best])) best = i;
    return best;
}
