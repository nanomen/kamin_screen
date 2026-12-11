/*
 * Real-time wood fire. Coordinates are in pixels of the hearth plate.
 * C11 with SSE2. Uses a semi-Lagrangian transport of hot fuel in three
 * depth planes, with an upward draft and a multiscale curl field.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <math.h>
#include <string.h>
#include <emmintrin.h>

enum { W=1672, H=941, S=4, N=W/S, M=224, G=N*M, FPS=36, NP=144 };
typedef uint32_t Pixel;
static Pixel base[H*W], screen[H*W];
static float sat(float x){return fmaxf(0,fminf(x,1));}
static float mix(float x,float y,float a){return x+(y-x)*a;}
static float sq(float t){return t*t;}
static float smooth(float x){x=sat(x);return x*x*(3-2*x);}
static uint32_t seed=183161;
static uint32_t randbits(void){uint32_t x=seed;x^=x<<13;x^=x>>17;x^=x<<5;return seed=x;}
static float rnd(void){return (randbits()>>8)*(1.0f/16777216.0f);}


static double t;
static float heat=1.012f,wind;
static int front[W],back[W];
static const int bshape[][2]={
{0,848},{137,748},{147,701},{160,656},{197,604},{207,581},{238,575},{245,563},{278,561},{288,554},{351,555},{377,549},{432,553},{485,541},{527,534},{572,520},{605,518},{625,534},{665,537},{692,552},{716,580},{728,609},{754,623},{812,611},{828,537},{850,521},{880,519},{945,520},{1074,528},{1192,543},{1301,559},{1390,571},{1409,582},{1442,584},{1460,599},{1462,695},{1500,715},{1540,780},{1593,833},{W,862}};
static const int fshape[][2]={
{0,861},{196,842},{237,817},{265,810},{280,784},{318,777},{346,788},{373,787},{391,758},{417,750},{459,741},{500,730},{552,718},{589,710},{596,716},{644,702},{707,697},{753,682},{810,672},{849,671},{917,656},{1015,642},{1136,628},{1202,617},{1266,618},{1283,646},{1302,725},{1314,775},{1344,779},{1380,789},{1435,794},{1503,833},{1672,865}};
static void path(int *v,const int p[][2],int count){
 for(int i=1;i<count;i++) {
   int x0=p[i-1][0],x1=p[i][0];
   for(int x=x0;x<x1;x++)
     v[x]=(int)mix(p[i-1][1],p[i][1],(float)(x-x0)/(x1-x0));
 }
}

/* Curl of a travelling, periodic scalar potential. */
enum { SZ=512 };
typedef struct {float x,y;} Vec;
static Vec flow[SZ*SZ];
static void make_flow(void){
 /* Periodic wave vectors, with energy distributed over the inertial range. */
 const int count=250;
 for(int i=0;i<count;i++){
  float w=i/(float)count;
  float angle=rnd()*6.2831853f, freq=2.7f*powf(39,w);
  int kx=(int)roundf(cosf(angle)*freq),ky=(int)roundf(sinf(angle)*freq);
  float phase=rnd()*6.2831853f;
  float weight=.208f*powf(.162f,w);
  float vx=ky/freq*weight,vy=-kx/freq*weight;
  float wave[SZ];
  for(int j=0;j<SZ;j++)wave[j]=sinf(j*.0122718463f+phase);
  for(int y=0;y<SZ;y++)for(int x=0;x<SZ;x++){
   float e=wave[(x*kx+y*ky)&511];
   flow[y*SZ+x].x+=vx*e;
   flow[y*SZ+x].y+=vy*e;
  }
 }
}
static Vec at_flow(int x,int y){return flow[(y&511)*SZ+(x&511)];}
typedef struct {float x,y,r,amount,phase;int layer;} Vent;
/* Wood gas sources. */
static Vent vents[]={
 {248,626,26,.65,0,0},{300,610,45,.79,0,0},{353,624,18,.87,0,0},
 {408,603,62,1.04,0,0},{496,603,39,.94,0,0},{568,595,59,1.12,0,0},
 {686,642,59,1.05,0,0},{777,666,52,1.21,0,0},{862,602,83,1.13,0,0},
 {980,577,53,1.18,0,0},{1058,574,43,.89,0,0},{1150,607,69,1.00,0,0},
 {1250,625,49,.93,0,0},{1365,630,45,.85,0,0},{1414,642,17,.69,0,0},
 {271,796,20,.47,0,1},{355,781,19,.64,0,1},{445,737,25,.77,0,1},
 {491,754,36,.72,0,1},{590,730,45,.81,0,1},{644,739,33,.66,0,1},
 {728,723,46,.99,0,1},{806,726,35,.76,0,1},{882,728,42,1.09,0,1},
 {967,693,26,.82,0,1},{1040,700,46,.86,0,1},{1111,704,19,.73,0,1},
 {1203,652,36,.79,0,1},{1335,772,32,.66,0,1},{1398,788,19,.435,0,1},
 {482,841,13,.36,0,2},{595,842,16,.39,0,2},{662,853,13,.46,0,2},
 {793,840,13,.41,0,2},{862,837,28,.51,0,2},{903,841,21,.47,0,2},
 {1022,836,19,.45,0,2},{1144,843,14,.43,0,2},{1247,828,16,.47,0,2}
};
#define NV (sizeof(vents)/sizeof(*vents))
static float gas[3][G],workgas[G];
static float draftx[N],drafty[N],top[M];
static int frame;
static void emit(int layer,float *out){
 for(unsigned i=0;i<NV;i++){
  Vent s=vents[i];
  if(s.layer!=layer)continue;
  float q=s.phase;
  float h=(float)t;
  float rate=1.0f+0.200f*sinf(h*(3.8f+q*.045f)+q)+0.139f*sinf(1.95f*h+q*3.71f)+.19f*sinf(h*(9.6f-q*.11f)+q*7.04f)+.095f*sinf(h*17+q);
  float left=s.x+s.r*.58f*sinf(4*h+q+2.3f*sinf(q+h*1.7f));
  float radius=s.r*(.78f+.235f*sinf(h*6+q*2.7f)+.13f*sinf(14*h+q));
  float py=(s.y+4*sinf(q*17+h*8))/S;
  for(int x=(int)((left-radius)/S);x<=(int)((left+radius)/S);x++){
   float r=(x*S-left)/radius;
   float amount=(heat*(layer==2?0.52f:0.77f)+(layer==2?0.48f:0.23f))*s.amount*(rate+.09f*at_flow(2*x,frame*3+(int)q).x);
   amount=amount*(1.0f-.56f*r*r-.44f*r*r*r*r);
   for(int y=(int)py-5;y<=(int)py+4;y++){
    float str=amount*(1-.04f*sq(y-py));
    if(out[y*N+x]<str)out[y*N+x]=str;
   }
  }
 }
}
static void move_layer(int k,int l,int r,int start,int stop){
 float *in=gas[k],*out=workgas;
 float speed=k==0?1.f:(k==1?.91f:.61f);
 float drift=(float)t*3.6f+4*k;
 int a=(int)(t*(74.5f-5.17f*k)),b=(int)(t*(109.5f-6.35f*k));
 int u=(int)(19.0f*sinf((float)t*.54f+3*k)+k*173),v=(int)(33*sinf(.3f*drift)+k*63);
 float cool=k==0?0.0217f:(k==1?.024f:.032f);
 for(int y=start;y<stop;y++){
  int row=y*N;
  for(int x=l;x<r;x++){
   int i=row+x;
   Vec p=at_flow(x+u,y+a),q=at_flow(x+v,y+b);
   float f=in[i],g=(f+in[i+N]+in[i-1]+in[i+1])*.25f;
   float vx=(p.x*.73f+q.x*.539f)+draftx[x]+wind;
   float vy=(p.y*.70f+q.y*.59f)+drafty[x]+fminf(2.8f*g,1.66f);
   float px=(float)x-fmaxf(-20,fminf(20,vx*speed));
   float py=(float)y+fminf(7.92f,fmaxf(.3f,vy)*speed);
   int ix=(int)px,iy=(int)py;
   float fx=px-ix,fy=py-iy;
   int j=iy*N+ix;
   float val=mix(mix(in[j],in[j+1],fx),mix(in[j+N],in[j+N+1],fx),fy);
   float spread=(in[j]+in[j+N]+in[j+1]+in[j+N+1])*.25f;
   float local=fmaxf(in[j],fmaxf(in[j+1],fmaxf(in[j+N],in[j+N+1])));
   val+=.147f*(val-spread)+.037f*(local-val);
   val=fminf(val,local);
   out[i]=fmaxf(0,val-cool*(1+.22f*p.x+.17f*q.y)-top[y]);
  }
 }
 emit(k,out);
 for(int y=start;y<stop;y++)memcpy(&in[y*N+l],&out[y*N+l],(r-l)*sizeof(float));
}
static Pixel rgb(float,float,float);
/* Light flecks lifted by the draft with a short exposure trail. */
typedef struct {float x,y,vx,vy,lifetime,age,radius,power,twinkle;} Fleck;
static Fleck motes[NP];
static unsigned next;
static int flare;
static void fly(void){
 for(int i=0;i<NP;i++){
  Fleck *p=motes+i;
  if(p->age>=p->lifetime)continue;
  Vec e=at_flow((int)p->x/6,(int)p->y/6+frame*2);
  p->vx=p->vx*.956f+.185f*e.x+wind*.13f+.035f*(836-p->x)/140;
  p->vy=p->vy*.962f+.037f*(4.45f+e.y*1.2f);
  p->x+=p->vx;p->y-=p->vy;p->age+=1.f;
 }
 flare=0;
 float chance=rnd();
 if(chance>.48f)return;
 float x=285+rnd()*1100;
 int n=1;
 if(chance<.012f){n=5+(int)(rnd()*14);flare=1;}
 int y=(chance<.12f?front:back)[(int)x]-7;
 while(n-->0){
  Fleck *p=motes+next;
  next=(next+1)%NP;
  p->x=x+25*(rnd()-.5f);p->y=y-12*rnd();
  p->vx=rnd()*4-2;p->vy=3+rnd()*9;
  p->radius=.67f+sq(rnd())*1.09f;
  p->twinkle=rnd()*6.28f;
  p->power=.57f+.82f*rnd();
  p->lifetime=13+sq(rnd())*102;p->age=0;
 }
}
static void scatter(void){
 for(int i=0;i<NP;i++){
  Fleck p=motes[i];
  if(p.age>=p.lifetime||p.x<20||p.x>=W-20||p.y<18||p.y>=H-20)continue;
  float adv=p.age/p.lifetime;
  float luminance=smooth((1-adv)*2.3f)*(.8f+.20f*sinf(p.twinkle+.48f*p.age))*p.power*smooth((p.y-15)/60);
  float dx=p.vx*.5f,dy=-p.vy*.5f,len=1.f/(dx*dx+dy*dy+.001f);
  float rad=1.f/(p.radius*p.radius);
  for(int y=(int)p.y-12;y<=(int)p.y+12;y++)for(int x=(int)p.x-12;x<=(int)p.x+12;x++){
   float rx=x-p.x,ry=y-p.y;
   float h=sat(.5f+len*(rx*dx+ry*dy))-.5f;
   float d=sq(rx-h*dx)+sq(ry-h*dy);
   float a=1.f/(1.f+rad*d),b=1.f/(1.f+.057f*d);
   float l=luminance*(a*a+.19f*b*b);
   Pixel emit=rgb(389*l,205*l*(1-.53f*adv),52*l);
   int j=y*W+x;
   screen[j]=_mm_cvtsi128_si32(_mm_adds_epu8(_mm_cvtsi32_si128(screen[j]),_mm_cvtsi32_si128(emit)));
  }
 }
}

static void step(void){
 fly();
 ++frame;t=frame*(1./FPS);
 wind=.32f*sinf((float)t*1.73f)+.16f*sinf((float)t*4.3f);
 move_layer(0,25,N-25,0,180);
 move_layer(1,36,N-35,3,207);
 move_layer(2,77,N-73,110,215);
}
static void init_fire(void){
 make_flow();
 for(unsigned i=0;i<NV;i++)vents[i].phase=rnd()*50;
 for(int i=0;i<N;i++) {
  float x=2.f*i/N-1.f;
  draftx[i]=-.92f*x;
  drafty[i]=2.72f-1.29f*x*x;
 }
 for(int y=0;y<M;y++)top[y]=.18f*sq(sat(1-y/38.f));
 path(back,bshape,sizeof(bshape)/sizeof(*bshape));
 path(front,fshape,sizeof(fshape)/sizeof(*fshape));
}

enum { GX=N/2, GY=M/2, GL=GX*GY };
static float flame[G],smallglow[GL],bigglow[GL],glowtmp[GL];
static float side;
static inline float compute_mass(float f){
 float rim=.24f*expf(-sq((f-.253f)*14.0f));
 return f*(.67f+.082f*sinf(f*26.f)) + rim*smooth(f*10);
}
static float masses[4096];
static inline float mass(float f){
 return masses[(int)fmaxf(0,fminf(4095,1024*f))];
}
static void blur(float *im,int r){
 const float n=1.f/(2*r+1);
 for(int y=0;y<GY;y++) {
  int i=y*GX;
  float sum=0;
  for(int x=0;x<=r;x++)sum+=im[i+x];
  for(int x=0;x<GX;x++) {
   glowtmp[i+x]=sum*n;
   if(x>=r)sum-=im[i+x-r];
   if(x+r+1<GX)sum+=im[i+x+r+1];
  }
 }
 for(int x=0;x<GX;x++){
  float sum=0;
  for(int y=0;y<=r;y++)sum+=glowtmp[y*GX+x];
  for(int y=0;y<GY;y++) {
   im[y*GX+x]=sum*n;
   if(y>=r)sum-=glowtmp[(y-r)*GX+x];
   if(y+r+1<GY)sum+=glowtmp[(y+r+1)*GX+x];
  }
 }
}
static void lighting(void){
 float total=0;
 for(int y=2;y<M-2;y++)for(int x=2;x<N-2;x++){
  int i=y*N+x,px=x*S,py=y*S;
  float a=gas[0][i]*smooth((695.f-py)*.014f)*smooth(.73f+(back[px]-py+2.32f*at_flow(x*3,100).x)*.085f);
  float b=gas[1][i]*smooth(.67f+(front[px]-py+1.93f*at_flow(x*3,110).x)*.101f);
  float c=gas[2][i]*smooth((851.f-py)*.065f);
  float f=0;
  if(a+b+c>0){
    float band=1.f+.195f*at_flow(x+264,y+frame*4).x+.105f*at_flow(x*2,y*2+frame*6).x;
    float fc=.55f+.45f*smooth((848.f-py)/87);
    float fmid=.46f+.60f*smooth((front[px]-py)/120.f);
    f=(mass(a)*1.07f+mass(b)*fmid+mass(c)*.23f*fc)*fmaxf(.32f,band);
    f*=.22f+.78f*smooth((float)y/117.f);
   }
  f*=smooth((float)y*.06f);
  flame[i]=f;
  total+=f;
 }
 for(int y=0;y<GY;y++)for(int x=0;x<GX;x++){
  int i=2*y*N+2*x;
  smallglow[y*GX+x]=(flame[i]+flame[i+1]+flame[i+N]+flame[i+N+1])*.25f;
 }
 blur(smallglow,3); blur(smallglow,4);
 memcpy(bigglow,smallglow,sizeof(bigglow));
 blur(bigglow,13);blur(bigglow,15);
 side=total/8200.f;
}
static Pixel table[4096];
static inline int clip8(float x){return (int)fminf(fmaxf(x,0),255);}
static Pixel rgb(float r,float g,float b){
 return (clip8(r)<<16)|(clip8(g)<<8)|clip8(b);
}
static void palette(void){
 const float bands[][4]={
  {0,0,0,0},{.027,5,1,1},{.058,24,4,2},{.102,73,16,4},
  {.16,174,53,6},{.24,242,104,9},{.35,255,159,18},{.48,255,199,51},
  {.66,255,220,91},{.85,255,233,135},{1.1,255,244,176},{1.6,255,254,225},{4.1,255,255,252}};
 int j=0;
 for(int i=0;i<4096;i++){
  masses[i]=compute_mass(i/1024.f);
  float f=i*.001f;
  while(bands[j+1][0]<f)j++;
  const float *a=bands[j],*b=bands[j+1];
  float z=(f-a[0])/(b[0]-a[0]);
  table[i]=rgb(mix(a[1],b[1],z),mix(a[2],b[2],z),mix(a[3],b[3],z));
 }
}
static inline __m128i expand(Pixel p){
 return _mm_unpacklo_epi8(_mm_cvtsi32_si128(p),_mm_setzero_si128());
}
static inline __m128i combine2(int i, __m128i gain, __m128i bias, __m128i flames){
 __m128i val=_mm_loadl_epi64((const __m128i*)&base[i]);
 val=_mm_unpacklo_epi8(val,_mm_setzero_si128());
 val=_mm_srli_epi16(_mm_mullo_epi16(val,gain),7);
 val=_mm_add_epi16(val,bias);
 val=_mm_min_epi16(val,_mm_set1_epi16(255));
 val=_mm_sub_epi16(_mm_add_epi16(val,flames),_mm_srli_epi16(_mm_mullo_epi16(val,flames),8));
 return val;
}
static inline void draw4(int i, __m128i gain, __m128i bias, __m128i flames){
 __m128i z=_mm_setzero_si128();
 __m128i a=combine2(i,gain,bias,_mm_unpacklo_epi8(flames,z));
 __m128i b=combine2(i+2,gain,bias,_mm_unpackhi_epi8(flames,z));
 _mm_storeu_si128((__m128i*)&screen[i],_mm_packus_epi16(a,b));
}
static __m128i embers(int j,float py){
 float a=mix(flame[j],flame[j+N],py),b=mix(flame[j+1],flame[j+1+N],py);
 if(a+b<.002f)return _mm_setzero_si128();
 a=fminf(a,4.08f)*1000; b=fminf(b,4.08f)*1000;
 float s=(b-a)*.25f;
 return _mm_set_epi32(table[(int)(a+3*s)],table[(int)(a+2*s)],table[(int)(a+s)],table[(int)a]);
}
static void render(void){
 lighting();
 float glint=.021f*sinf((float)t*6)+.02f*sinf((float)t*11.3f);
 for(int y=0;y<H;y++){
  int gy=y/8;if(gy>=GY-1)gy=GY-2;
  float fy=(y%8)*.125f, py=(y%4)*.25f;
  float bottom=smooth((y-510.f)/245);
  if(y>=888)fy=1;
  float fade=sat((H-y)/53.f);
  float prevHalo=0,prevLight=0;
  float basegain=.867f+fminf(.30f,.185f*side)+glint;
  for(int x=0;x<W;x+=8){
   int i=y*W+x,j=gy*GX+x/8+(x<W-8);
   float a=mix(smallglow[j],smallglow[j+GX],fy)*fade;
   float b=mix(bigglow[j],bigglow[j+GX],fy)*fade;
   float e1=at_flow((x>>3)+frame/9,y>>3).x;
   float e2=at_flow((x>>3)+frame/9+1,y>>3).x;
   float light=basegain+.54f*b+.26f*a+bottom*(.083f*mix(e1,e2,(float)(frame%9)/9));
   float halo=189.f*b+142.f*a;
   if(x==0){prevLight=light;prevHalo=halo;}
   float halfL=mix(prevLight,light,.25f),halfH=mix(prevHalo,halo,.25f);
   __m128i gain2=_mm_set1_epi16((short)(128*fminf(1.96f,halfL)));
   __m128i bias2=expand(rgb(halfH,halfH*.42f,halfH*.105f));
   bias2=_mm_unpacklo_epi64(bias2,bias2);
   float L=light,T=halo;
   light=mix(prevLight,light,.75f);
   halo=mix(prevHalo,halo,.75f);
   prevLight=L;prevHalo=T;
   __m128i gain=_mm_set1_epi16((short)(128*fminf(1.96f,light)));
   __m128i bias=expand(rgb(halo,halo*.42f,halo*.105f));
   bias=_mm_unpacklo_epi64(bias,bias);
   int f=(y/4)*N+(x/4);
   __m128i zero=_mm_setzero_si128();
   int hot=y<880 && x>=88 && x<1584;
   draw4(i,gain2,bias2,hot?embers(f,py):zero);
   draw4(i+4,gain,bias,hot?embers(f+1,py):zero);
  }
 }
 scatter();
}
