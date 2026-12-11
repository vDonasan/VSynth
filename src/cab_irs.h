/* IRs de caixa que vêm com o programa (48 kHz, volume já igualado).
   A ordem segue a lista "Caixa" do amp, depois da caixa clássica (filtros). */
#ifndef CAB_IRS_H
#define CAB_IRS_H

#define CAB_IR_RATE 48000.0f
#define CAB_IR_COUNT 7 /* 4x12, Twin, AC30, Bassman, Marshall, Mesa, 1x12 */

typedef struct {
    const float *v;
    int          len;
} CabIr;

extern const CabIr CAB_IRS[CAB_IR_COUNT];

#endif
