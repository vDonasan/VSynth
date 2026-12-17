/* Mede o volume de cada groove (gera os números de src/drum_groove_gain.h).
   Rodar com VSYNTH_BATERIA_SEM_GANHO=1 e usar ganho = -22 - (dB RMS),
   limitado a ±6 dB. Também grava drums.f32 (48 kHz estéreo) para ouvir.
   gcc -O2 -Isrc tools/drums_levels.c -Lbuild -lsynthcore -lm -lpthread -ldl */
#include "drums.h"
#include "params.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
int main(void){
  if(!drums_prepare()){printf("falhou\n");return 1;}
  params_init(); param_set(P_DRUM_ON,1); param_set(P_DRUM_VOL,0); param_set(P_DRUM_FILL_EVERY,1); params_smooth_snap();
  float sr=48000; long cap=(long)(sr*60*8); float*l=calloc(cap,4),*r=calloc(cap,4); long w=0;
  for(int gi=0; gi<DRUM_GROOVE_COUNT; gi++){
    static Drums d; drums_init(&d,sr); param_set(P_DRUM_STYLE,gi); params_smooth_snap();
    float bpm=DRUM_GROOVES[gi].bpm; long len=(long)(4*4*60.0/bpm*sr); /* 4 compassos: o último é virada */
    if(w+len+sr>cap) break;
    for(long p=0;p<len;p+=256) drums_process(&d,l+w+p,r+w+p,256,bpm);
    { double e=0,pk=0; for(long i=w;i<w+len;i++){e+=l[i]*l[i]+r[i]*r[i]; pk=fmax(pk,fabs(l[i]));} printf("%-14s %3.0f bpm  %.1f dB RMS pico %.2f\n",DRUM_GROOVES[gi].name,bpm,10*log10(e/len/2),pk);}
    w+=len; param_set(P_DRUM_ON,0); for(long p=0;p<sr/2;p+=256) drums_process(&d,l+w+p,r+w+p,256,bpm); w+=sr/2; param_set(P_DRUM_ON,1);
  }
  FILE*f=fopen("drums.f32","wb"); for(long i=0;i<w;i++){ fwrite(&l[i],4,1,f); fwrite(&r[i],4,1,f);} fclose(f);
  double pk=0; for(long i=0;i<w;i++) pk=fmax(pk,fmax(fabs(l[i]),fabs(r[i]))); printf("pico %.2f, %.0f s\n",pk,w/sr); }
