/* Stereo wood crackle synthesizer, independent of display refresh rate. */
#include <stdint.h>
#include <math.h>
enum { RATE=44100, VOICES=24, ROOM=4096 };
typedef struct {
 float amp,attack,decay,lp,bp,alpha,omega,tone,pan;
} Snap;
typedef struct {
 float bass,mid,slow,treble,swell,dc,buf[ROOM];
} Ear;
static Ear ears[2];
static Snap voices[VOICES];
static unsigned tick,voice;
static float audioGain,fireRoar,busy;
static uint32_t soundSeed=4501299;
static float noise01(void){
 uint32_t x=soundSeed;
 x^=x<<13;x^=x>>17;x^=x<<5;soundSeed=x;
 return (x>>8)*(1.f/16777216.f);
}
static float white(void){return noise01()*2.f-1.f;}
static void crack(float size){
 Snap *v=&voices[voice];
 voice=(voice+1)%VOICES;
 float high=noise01();
 v->amp=size*(.73f+.4f*noise01());
 v->attack=0;
 v->decay=expf(-1.f/(18.f+noise01()*91+size*167));
 v->alpha=.18f+.73f*high;
 v->omega=.049f+high*.623f;
 v->tone=.16f+noise01()*.53f;
 v->lp=0;
 v->bp=white();
 v->pan=white()*.62f;
 busy=fminf(.99f,busy+size*.78f);
}
static float filter_bed(Ear *e,float x){
 e->slow+=.0042f*(x-e->slow);
 e->bass+=.020f*(x-e->bass);
 e->mid+=.074f*(x-e->mid);
 e->treble+=.44f*(x-e->treble);
 e->swell+=.000095f*(white()-e->swell);
 float bed=(e->bass-e->slow)*.85f + (e->mid-e->bass)*.136f + (e->treble-e->mid)*.018f;
 return bed*(.63f+fminf(.4f,fmaxf(-.4f,e->swell*23.f)))*fireRoar;
}
static int16_t reflect(Ear *e,float dry,int spread){
 unsigned a=tick-537-spread,b=tick-1317+spread,c=tick-2711-spread;
 float s=dry+.18f*e->buf[a&(ROOM-1)]+.134f*e->buf[b&(ROOM-1)]+.082f*e->buf[c&(ROOM-1)];
 e->buf[tick&(ROOM-1)]=s;
 e->dc+=.0037f*(s-e->dc);
 float z=(s-e->dc)*audioGain;
 return (int16_t)(32767.f*z/sqrtf(1.f+z*z));
}
static void synth(int16_t *output,int count,float gain,float level,int burst){
 if(burst)crack(.74f);
 for(int i=0;i<count;i++){
  audioGain+=(gain-audioGain)*.0018f;
  fireRoar+=(.74f+.42f*level-fireRoar)*.000085f;
  busy*=.999885f;
  float r=noise01();
  if(r<(47+busy*152)*(.84f+.3f*level)/RATE){
   float a=noise01();
   crack(.018f+.141f*a*a*a*a);
  }
  if(r>1-1.92f/RATE)crack(.23f+.61f*noise01());
  float common=white()*.73f;
  float left=filter_bed(ears,common+.47f*white());
  float right=filter_bed(ears+1,common+.47f*white());
  for(int k=0;k<VOICES;k++){
   Snap *v=voices+k;
   if(v->amp<.00005f)continue;
   v->attack+=.32f*(1-v->attack);
   float x=white();
   v->lp+=v->omega*v->bp;
   v->bp+=v->omega*(x-v->lp-v->bp*(.22f+.65f*v->alpha));
   float z=v->attack*v->amp*(v->tone*v->bp+.71f*v->alpha*x+.4f*v->lp);
   v->amp*=v->decay;
   left+=z*(1-v->pan); right+=z*(1+v->pan);
  }
  output[i*2]=reflect(ears,left,0);
  output[i*2+1]=reflect(ears+1,right,89);
  ++tick;
 }
}
