/* Quanto do processador o plugin gasta: carrega o VirtualSynth.clap como
   uma DAW, toca 30 s de guitarra sintética (cordas dedilhadas) com a
   entrada em Guitarra e mede o tempo de CPU da thread de áudio.
   Uso: bench_plugin VirtualSynth.clap [taxa=48000] [bloco=256] [efeitos 0/1] */
#define main test_main
#include "test_clap_host.c"
#undef main
#include <time.h>
#ifdef _WIN32
static double now(void){FILETIME a,b,k,u;GetThreadTimes(GetCurrentThread(),&a,&b,&k,&u);return (((unsigned long long)u.dwHighDateTime<<32)|u.dwLowDateTime)*1e-7;}
#else
static double now(void){struct timespec t;clock_gettime(CLOCK_THREAD_CPUTIME_ID,&t);return t.tv_sec+t.tv_nsec*1e-9;}
#endif
/* Karplus-Strong: notas de guitarra a cada 0,5 s */
static float *make_gtr(int n,double sr){
  float *x=calloc(n,sizeof(float)); int notes[]={40,45,50,55,59,64,52,57,62,67};
  unsigned s=1;
  for(int k=0;k*sr*0.5<n;k++){
    double f=440*pow(2,(notes[k%10]-69)/12.0); int L=(int)(sr/f); float buf[4096];
    for(int i=0;i<L;i++){s=s*1664525u+1013904223u;buf[i]=((s>>9)/8388608.0f-1)*0.4f;}
    int st=(int)(k*sr*0.5);
    for(int i=0;st+i<n && i<sr*2;i++){int j=i%L,j1=(i+1)%L;float v=buf[j];buf[j]=0.996f*0.5f*(buf[j]+buf[j1]);x[st+i]+=v;}
  }
  return x;
}
int main(int argc,char**argv){
  SRATE = argc>2?atof(argv[2]):48000; int B=argc>3?atoi(argv[3]):256; int fxall=argc>4?atoi(argv[4]):0;
  if(argc<2){printf("uso: bench_plugin caminho/VirtualSynth.clap [taxa] [bloco] [efeitos 0/1]\n");return 1;}
  void*lib=load_lib(argv[1]); if(!lib){printf("não abriu %s (use ./ para um arquivo na pasta atual)\n",argv[1]);return 1;}
  const clap_plugin_entry_t*en=get_sym(lib,"clap_entry"); en->init(argv[1]);
  const clap_plugin_factory_t*f=en->get_factory(CLAP_PLUGIN_FACTORY_ID);
  const clap_plugin_t*p=make(f);
  const clap_plugin_params_t*pa=p->get_extension(p,CLAP_EXT_PARAMS);
  InList il; il_init(&il); clap_event_param_value_t evs[16]; int ne=0;
  /* guitarra como entrada */
  for(uint32_t i=0;i<pa->count(p);i++){clap_param_info_t in;pa->get_info(p,i,&in);
    double v=-1;
    if(!strcmp(in.name,"Entrada")) v=2;
    if(fxall && strstr(in.name,"ligad")) v=1; /* todos os efeitos ligados */
    if(v>=0){evs[ne]=pv(in.id,v);il.ev[il.n++]=&evs[ne].header;ne++;}
  }
  int secs=getenv("SECS")?atoi(getenv("SECS")):30, n=(int)(SRATE*secs); float*g=make_gtr(n+B,SRATE);
  static float inL[8192],inR[8192],oL[8192],oR[8192]; float*ins[2]={inL,inR},*outs[2]={oL,oR};
  clap_audio_buffer_t ib={ins,NULL,2,0,0},ob={outs,NULL,2,0,0};
  InList empty; il_init(&empty); OutList out; ol_init(&out);
  double worst=0,t0=now(); long pos=0;
  for(int b=0;pos+B<=n;b++){
    for(int i=0;i<B;i++)inL[i]=inR[i]=g[pos+i]; pos+=B;
    clap_process_t pr; memset(&pr,0,sizeof pr); pr.frames_count=B;
    pr.audio_inputs=&ib;pr.audio_inputs_count=1;pr.audio_outputs=&ob;pr.audio_outputs_count=1;
    pr.in_events=b==0?&il.in:&empty.in; pr.out_events=&out.out;
    double a=now(); p->process(p,&pr); double d=now()-a; if(d>worst)worst=d; if(d>B/SRATE*0.5 && getenv("SHOW")) printf("  bloco %d (%.2f s): %.3f ms\n",b,pos/SRATE,d*1e3);
  }
  double t=now()-t0;
  printf("%.0f Hz, bloco %d%s: %.2f%% de um núcleo, pior bloco %.3f ms (orçamento %.3f ms)\n",
    SRATE,B,fxall?", efeitos ligados":"",100*t/secs,worst*1e3,B/SRATE*1e3);
  return 0;}
