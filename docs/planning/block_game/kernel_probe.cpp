// Planning probe for docs/planning/plan_BLOCK_GAME.md (2026-12-22). NOT production code and not built by CMake.
// It holds the spike's kernel, a plain and a fast version of the planned kernel (compared pixel by pixel), the far
// silhouettes, a rough island and the renders of look_prototype.png. Build and run:
//   g++ -O2 -std=c++17 -pthread -o probe kernel_probe.cpp && taskset -c 2-7 ./probe OUT_DIR
#include <iterator>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cmath>
#include <vector>
#include <chrono>
#include <algorithm>
#include <thread>
#include <string>
using namespace std; typedef int64_t I;
static int16_t S1[1024]; static int16_t S4[4096];
static uint8_t fb[160*144]; static uint16_t zbuf[160*72];
struct W{I sx,sy,sz; vector<uint8_t> v,top;} w;
static uint8_t tex[64][3][64]; static uint8_t farc[64][3]; static uint8_t flg[64]; // 1 liquid 2 glow 4 cutout
static uint8_t col1[256][4];
static const uint8_t DK[16]={0,0,1,2,3,4,5,6,0,8,9,10,11,12,13,4};
static uint8_t SH[5][16];
inline I ix(I x,I y,I z){return (x*w.sz+z)*w.sy+y;}
void setb(I x,I y,I z,int m){ if((uint64_t)x>=(uint64_t)w.sx||(uint64_t)y>=(uint64_t)w.sy||(uint64_t)z>=(uint64_t)w.sz)return; w.v[ix(x,y,z)]=m; }
int getb(I x,I y,I z){ if((uint64_t)x>=(uint64_t)w.sx||(uint64_t)y>=(uint64_t)w.sy||(uint64_t)z>=(uint64_t)w.sz)return 0; return w.v[ix(x,y,z)]; }
uint32_t h2(int a,int b,int s=0){uint32_t h=a*374761393u+b*668265263u+s*1013904223u;h=(h^(h>>13))*1274126177u;return h^(h>>16);}
double vn(double x,double z,int s){int xi=floor(x),zi=floor(z);double fx=x-xi,fz=z-zi;fx=fx*fx*(3-2*fx);fz=fz*fz*(3-2*fz);auto g=[&](int i,int j){return (h2(i,j,s)&1023)/1023.0;};return (g(xi,zi)*(1-fx)+g(xi+1,zi)*fx)*(1-fz)+(g(xi,zi+1)*(1-fx)+g(xi+1,zi+1)*fx)*fz;}
enum{TURF=1,LOAM,SLATE,SAND,WATER,WOOD,LEAF,VEIN,BRICK,CAIRN,LAMP,TIN,KEEL};
int SEA=14;int CX=64,CZ=92;
int hgt(int x,int z){double n=vn(x/22.0,z/22.0,1)*14+vn(x/9.0,z/9.0,2)*5;double dx=x-64,dz=z-64;double r=sqrt(dx*dx+dz*dz);double isl=max(0.0,1-pow(r/62.0,4));double pk=max(0.0,22-hypot(x-64,z-60)*1.1);int h=int(6+ (n+2)*isl+pk*isl);return min(h,42);}
void gen(I sx,I sy,I sz){w.sx=sx;w.sy=sy;w.sz=sz;w.v.assign(sx*sy*sz,0);w.top.assign(sx*sz,0);
 for(int x=0;x<sx;x++)for(int z=0;z<sz;z++){int h=hgt(x,z);for(int y=0;y<h;y++)setb(x,y,z,y==0?KEEL:(y<h-3?SLATE:(y<h-1?LOAM:(h<=SEA+1?SAND:TURF))));for(int y=h;y<SEA;y++)setb(x,y,z,WATER);
  for(int y=1;y<h-4;y++){uint32_t q=h2(x*131+y,z*7+y*13,9);if(q%97==0)setb(x,y,z,VEIN);else if(q%61==0)setb(x,y,z,TIN);}}
 // caves
 for(int c=0;c<14;c++){double x=20+h2(c,1,5)%88,y=8+h2(c,2,5)%10,z=20+h2(c,3,5)%88,a=(h2(c,4,5)%628)/100.0;for(int i=0;i<40;i++){for(int dx=-2;dx<=2;dx++)for(int dy=-2;dy<=2;dy++)for(int dz=-2;dz<=2;dz++)if(dx*dx+dy*dy+dz*dz<=5&&getb(x+dx,y+dy,z+dz)!=WATER&&y+dy>1)setb(x+dx,y+dy,z+dz,0);x+=cos(a)*1.3;z+=sin(a)*1.3;y+=((int)(h2(c,i,6)%3)-1)*0.6;y=max(4.0,y);a+=((int)(h2(c,i,7)%100)-50)/110.0;}}
 for(int i=0;i<220;i++){int x=6+h2(i,1,3)%116,z=6+h2(i,2,3)%116,h=hgt(x,z);if(h<=SEA+1||h>30||getb(x,h-1,z)!=TURF)continue;int th=4+h2(i,3,3)%3;for(int y=0;y<th;y++)setb(x,h+y,z,WOOD);for(int dx=-2;dx<=2;dx++)for(int dz=-2;dz<=2;dz++)for(int dy=-1;dy<=1;dy++){int d=abs(dx)+abs(dz)+abs(dy);if(d<=3&&!(dx==0&&dz==0&&dy<1)&&getb(x+dx,h+th+dy,z+dz)==0)setb(x+dx,h+th+dy,z+dz,LEAF);}}
 // cairn near spawn
 {int cx=CX,cz=CZ,h=hgt(cx,cz);for(int y=h-2;y<h+6;y++)for(int dx=-1;dx<=1;dx++)for(int dz=-1;dz<=1;dz++)if(y<h+5||abs(dx)+abs(dz)==2)setb(cx+dx,y,cz+dz,CAIRN);setb(cx,h+5,cz,LAMP);}
 for(int x=0;x<sx;x++)for(int z=0;z<sz;z++){int y=sy-1;while(y>=0&&(getb(x,y,z)==0||getb(x,y,z)==WATER))y--;w.top[x*sz+z]=y+1;}
}
void mk(int id,const char*top,const char*side,const char*bot,int f){const char*a[3]={side,top,bot};for(int k=0;k<3;k++){const char*p=a[k];int n=0;int hist[17]={0};for(;*p&&n<64;p++){int c=-1;if(*p>='0'&&*p<='9')c=*p-'0';else if(*p>='a'&&*p<='f')c=*p-'a'+10;else if(*p=='.')c=255;if(c>=0){tex[id][k][n++]=c;if(c<16)hist[c]++;}}int b=0;for(int i=1;i<16;i++)if(hist[i]>hist[b])b=i;farc[id][k]=b;}flg[id]=f;}
void mats(){
 const char*loam="99989999 99999998 99a99999 89999989 99999999 99899a99 99999999 98999989";
 mk(TURF,"55556555 54555555 55555546 55655555 55555555 45555655 55545555 56555554","55655556 55455555 95559559 99599995 99999989 99899999 9999999a 98999999",loam,0);
 mk(LOAM,loam,loam,loam,0);
 const char*sl="33334333 33333334 43333333 33323333 22333332 33333333 33433333 33333233";
 mk(SLATE,sl,sl,sl,0);
 const char*sa="dddddddd ddcddddd dddddddd ddddddcd dddddddd cddddddd dddddddd ddddcddd";
 mk(SAND,sa,sa,sa,0);
 const char*wa="ffffffff fff66fff ffffffff ffffffff f6ffffff ffffff66 ffffffff ffffffff";
 mk(WATER,wa,wa,wa,1);
 mk(WOOD,"bccccccb cbbbbbbc cbccccbc cbcbbcbc cbcbbcbc cbccccbc cbbbbbbc bccccccb","44344494 44344394 43344994 44344934 44394434 44994344 44934344 44344344","bccccccb cbbbbbbc cbccccbc cbcbbcbc cbcbbcbc cbccccbc cbbbbbbc bccccccb",0);
 const char*lf="abaa.aba aaabaaa9 .aa9aaba aba.aaaa aaaabaa. 9aaaa9ab aab.aaaa a9aaabaa";
 mk(LEAF,lf,lf,lf,4);
 const char*ve="33334333 33cc3334 4cedc333 33cc3333 2233333c 3333cdc3 334333c3 33333233";
 mk(VEIN,ve,ve,ve,2);
 const char*ti="33334333 33773334 43673333 33323333 22333776 33333763 33433333 37333233";
 mk(TIN,ti,ti,ti,0);
 const char*br="44424444 44424444 44424444 22222222 44444442 44444442 44444442 22222222";
 mk(BRICK,br,br,br,0);
 const char*ca="66666665 66666665 66666665 55555555 66656666 66656666 66656666 55555555";
 mk(CAIRN,ca,ca,ca,0);
 const char*la="ceeeeeec eeeeeeee eeeeeeee eeeeeeee eeeeeeee eeeeeeee eeeeeeee ceeeeeec";
 mk(LAMP,la,la,la,2);
 mk(KEEL,"00010000 00000000 10000001 00000000 00100000 00000010 00000000 01000000","00010000 00000000 10000001 00000000 00100000 00000010 00000000 01000000","00010000 00000000 10000001 00000000 00100000 00000010 00000000 01000000",0);
 for(int c=0;c<16;c++){SH[0][c]=c;for(int l=1;l<5;l++)SH[l][c]=DK[SH[l-1][c]];}
 for(int i=1;i<14;i++){col1[i][0]=farc[i][0];col1[i][1]=farc[i][1];col1[i][2]=DK[farc[i][0]];col1[i][3]=DK[farc[i][0]];}
}
I steps_total;
// spike kernel (160x72 1x2), dist d
void spike(I cx,I cy,I cz,I yaw,I pitch,I dist){yaw&=1023;pitch&=1023;const I sy=S1[yaw],cyw=S1[(yaw+256)&1023],sp=S1[pitch],cp=S1[(pitch+256)&1023];const I fx=(sy*cp)>>14,fy=sp,fz=(cyw*cp)>>14,rgx=cyw,rgz=-sy,ux=-((sy*sp)>>14),uy=cp,uz=-((cyw*sp)>>14);const I maxs=3*dist/2,fogn=maxs*3/4;const I ox=cx<<8,oy=cy<<8,oz=cz<<8,x0=ox>>16,y0=oy>>16,z0=oz>>16,fxr=ox&65535,fyr=oy&65535,fzr=oz&65535,BIG=I(1)<<40;const uint8_t*world=w.v.data();const I sxm=w.sx,sym=w.sy,szm=w.sz;I steps=0;
 for(I py=0;py<72;py++){const I v2=144-(2*py+1)*2;const I rx0=fx*228+ux*v2,ry=fy*228+uy*v2,rz0=fz*228+uz*v2;const I sy_=ry>0?1:-1;const I tdy=BIG/((ry<0?-ry:ry)+1);const I tmy0=((ry>0?65536-fyr:fyr)*tdy)>>16;const I fyf=ry>0?3:1;for(I px=0;px<160;px++){const I u2=2*px+1-160;const I dx=rx0+rgx*u2,dz=rz0+rgz*u2;const I nx=dx>>63,nz=dz>>63,sx_=nx|1,sz_=nz|1;const I tdx=BIG/(((dx^nx)-nx)+1),tdz=BIG/(((dz^nz)-nz)+1);I tmx=((nx==0?65536-fxr:fxr)*tdx)>>16,tmz=((nz==0?65536-fzr:fzr)*tdz)>>16,tmy=tmy0,x=x0,y=y0,z=z0,face=0,m=0,n=0;while(n<maxs){if(tmx<tmy&&tmx<tmz){x+=sx_;tmx+=tdx;face=0;}else if(tmy<tmz){y+=sy_;tmy+=tdy;face=fyf;}else{z+=sz_;tmz+=tdz;face=2;}if(uint64_t(x)>=uint64_t(sxm)||uint64_t(z)>=uint64_t(szm)||uint64_t(y)>=uint64_t(sym))break;m=world[(x*szm+z)*sym+y];if(m)break;++n;}steps+=n+1;int c=6;if(m){c=col1[m][face];if(n>=fogn)c=DK[c];}for(int j=0;j<2;j++)memset(fb+(2*py+j)*160+px,c,1);}}steps_total=steps;}
// proposed kernel
static uint32_t LEN[160*72]; // |dir| scale: t limit per pixel for 1 block (metric)
struct P{I cx,cy,cz,yaw,pitch,dist;int night;I lamp;int hi,lo;bool texon,cover,liq;I ymax;};
void initlen(){for(int py=0;py<72;py++)for(int px=0;px<160;px++){double u=2*px+1-160,v=144-(2*py+1)*2;LEN[py*160+px]=uint32_t(sqrt(228.0*228+u*u+v*v)*16);}}
I rowsband(const P&p,int r0,int r1){I yaw=p.yaw&4095,pitch=p.pitch&4095;const I sy=S4[yaw],cyw=S4[(yaw+1024)&4095],sp=S4[pitch],cp=S4[(pitch+1024)&4095];const I fx=(sy*cp)>>14,fy=sp,fz=(cyw*cp)>>14,rgx=cyw,rgz=-sy,ux=-((sy*sp)>>14),uy=cp,uz=-((cyw*sp)>>14);const I ox=p.cx<<8,oy=p.cy<<8,oz=p.cz<<8,x0=ox>>16,y0=oy>>16,z0=oz>>16,fxr=ox&65535,fyr=oy&65535,fzr=oz&65535,BIG=I(1)<<40;const uint8_t*world=w.v.data();const uint8_t*top=w.top.data();const I sxm=w.sx,sym=w.sy,szm=w.sz;I steps=0;
 // t units: distance d blocks <-> t = d * 2^40 / (|dir|<<14)  => per pixel
 int inliq=0;{int s=getb(x0,y0,z0);inliq=s&&(flg[s]&1);}
 for(I py=r0;py<r1;py++){const I v2=144-(2*py+1)*2;const I rx0=fx*228+ux*v2,ry=fy*228+uy*v2,rz0=fz*228+uz*v2;const I sy_=ry>0?1:-1;const I tdy=BIG/((ry<0?-ry:ry)+1);const I tmy0=((ry>0?65536-fyr:fyr)*tdy)>>16;const I fyf=ry>0?3:1;uint8_t*o0=fb+2*py*160,*o1=o0+160;const I yhi=ry>0?p.ymax:sym;
  for(I px=0;px<160;px++){const I u2=2*px+1-160;const I dx=rx0+rgx*u2,dz=rz0+rgz*u2;const I nx=dx>>63,nz=dz>>63,sx_=nx|1,sz_=nz|1;const I tdx=BIG/(((dx^nx)-nx)+1),tdz=BIG/(((dz^nz)-nz)+1);I tmx=((nx==0?65536-fxr:fxr)*tdx)>>16,tmz=((nz==0?65536-fzr:fzr)*tdz)>>16,tmy=tmy0,x=x0,y=y0,z=z0,face=0,m=0,tt=0;const I len=LEN[py*160+px];const I t1=((I(1)<<30)/len);/* t for one block: 2^40/(len/16*2^14)=2^30/len */ const I tmax=t1*p.dist;int c=-1;int wet=0;const int ck=(px+py)&1;
   for(;;){I ox_=x,oz_=z,oy_=y;if(tmx<tmy&&tmx<tmz){x+=sx_;tt=tmx;tmx+=tdx;face=0;}else if(tmy<tmz){y+=sy_;tt=tmy;tmy+=tdy;face=fyf;}else{z+=sz_;tt=tmz;tmz+=tdz;face=2;}++steps;if(tt>tmax)break;if(uint64_t(x)>=uint64_t(sxm)||uint64_t(z)>=uint64_t(szm)||uint64_t(y)>=uint64_t(sym)||y>=yhi)break;m=world[(x*szm+z)*sym+y];if(!m)continue;const int f=flg[m];if(f&1){if(inliq||wet)continue;if(p.liq&&ck){wet=1;continue;}}
    int tc;const int k=face==1?1:(face==3?2:0);
    if((p.texon&&tt<t1*8)||(f&4)){I hx=(ox+((dx*tt)>>24)),hy=(oy+((ry*tt)>>24)),hz=(oz+((dz*tt)>>24));int u,v;if(face==0){u=(hz>>13)&7;v=7-((hy>>13)&7);}else if(face==2){u=(hx>>13)&7;v=7-((hy>>13)&7);}else{u=(hx>>13)&7;v=(hz>>13)&7;}tc=tex[m][k][v*8+u];if(tc==255){if(tt<t1*8)continue;tc=farc[m][k];}if(!(tt<t1*8))tc=farc[m][k];}else tc=farc[m][k];
    if(f&2){c=tc;break;}
    int lv=face==2?1:(face==3?2:0);if(p.cover&&oy_<top[ox_*szm+oz_])lv+=1;lv+=p.night;if(p.night&&tt<p.lamp*t1>>8)lv=max(0,lv-p.night);else if(p.night&&tt<(p.lamp*t1>>8)*3/2)lv=max(0,lv-1);if(lv>4)lv=4;c=SH[lv][tc];if(wet)c=ck?c:c;
    if(tt>(tmax*3>>2)){if(tt>(tmax*7>>3)||ck)c=ck||tt>(tmax*15>>4)?p.lo:c;}break;}
   if(c<0){I e=ry*16/len; /* sin elev *2^14 */ c=e>5200?p.hi:(e>3600?(ck?p.hi:p.lo):p.lo);}
   o0[px]=c;o1[px]=c;zbuf[py*160+px]=uint16_t(min<I>(65535,tt>>10));}}
 return steps;}

I rowsfast(const P&p,int r0,int r1){I yaw=p.yaw&4095,pitch=p.pitch&4095;const I sy=S4[yaw],cyw=S4[(yaw+1024)&4095],sp=S4[pitch],cp=S4[(pitch+1024)&4095];const I fx=(sy*cp)>>14,fy=sp,fz=(cyw*cp)>>14,rgx=cyw,rgz=-sy,ux=-((sy*sp)>>14),uy=cp,uz=-((cyw*sp)>>14);const I ox=p.cx<<8,oy=p.cy<<8,oz=p.cz<<8,x0=ox>>16,y0=oy>>16,z0=oz>>16,fxr=ox&65535,fyr=oy&65535,fzr=oz&65535,BIG=I(1)<<40;const uint8_t*world=w.v.data();const uint8_t*top=w.top.data();const I sxm=w.sx,sym=w.sy,szm=w.sz;I steps=0;const I start=(x0*szm+z0)*sym+y0;const I DX=szm*sym,DZ=sym;
 int inliq=0;{int s=world[start];inliq=s&&(flg[s]&1);}
 for(I py=r0;py<r1;py++){const I v2=144-(2*py+1)*2;const I rx0=fx*228+ux*v2,ry=fy*228+uy*v2,rz0=fz*228+uz*v2;const I tdy=BIG/((ry<0?-ry:ry)+1);const I tmy0=((ry>0?65536-fyr:fyr)*tdy)>>16;const I idy=ry>0?1:-1;const I ty=tmy0+tdy*(ry>0?sym-1-y0:y0);const I fyf=ry>0?3:1;uint8_t*o0=fb+2*py*160,*o1=o0+160;
  for(I px=0;px<160;px++){const I u2=2*px+1-160;const I dx=rx0+rgx*u2,dz=rz0+rgz*u2;const bool nx=dx<0,nz=dz<0;const I tdx=BIG/((nx?-dx:dx)+1),tdz=BIG/((nz?-dz:dz)+1);I tmx=((nx?fxr:65536-fxr)*tdx)>>16,tmz=((nz?fzr:65536-fzr)*tdz)>>16,tmy=tmy0;const I idx=nx?-DX:DX,idz=nz?-DZ:DZ;const uint32_t len=LEN[py*160+px];const I t1=(1u<<30)/len;const I tmax=t1*p.dist;
   I lim=tmax;{I a=tmx+tdx*(nx?x0:sxm-1-x0),b=tmz+tdz*(nz?z0:szm-1-z0);if(a<=lim)lim=a-1;if(b<=lim)lim=b-1;if(ty<=lim)lim=ty-1;}
   const uint8_t*q=world+start;I tt=0;int face=0,c=-1,wet=0;const int ck=(px+py)&1;int n=0;
   for(;;){int m;for(;;){++n;if(tmx<tmy&&tmx<tmz){tt=tmx;tmx+=tdx;face=0;if(tt>lim)goto sky;q+=idx;}else if(tmy<tmz){tt=tmy;tmy+=tdy;face=1;if(tt>lim)goto sky;q+=idy;}else{tt=tmz;tmz+=tdz;face=2;if(tt>lim)goto sky;q+=idz;}m=*q;if(m)break;}
    const int f=flg[m];if(f&1){if(inliq||wet)continue;if(p.liq&&ck){wet=1;continue;}}
    const int fc=face==1?int(fyf):face;const int k=fc==1?1:(fc==3?2:0);int tc;
    if(tt<t1*8){if(p.texon||(f&4)){const I hx=(ox+((dx*tt)>>24)),hy=(oy+((ry*tt)>>24)),hz=(oz+((dz*tt)>>24));int u,v;if(face==0){u=(hz>>13)&7;v=7-((hy>>13)&7);}else if(face==2){u=(hx>>13)&7;v=7-((hy>>13)&7);}else{u=(hx>>13)&7;v=(hz>>13)&7;}tc=tex[m][k][v*8+u];if(tc==255)continue;}else tc=farc[m][k];}else tc=farc[m][k];
    if(f&2){c=tc;break;}
    int lv=fc==2?1:(fc==3?2:0);if(p.cover){const I o=I(std::distance<const uint8_t*>(world,q))-(face==0?idx:face==1?idy:idz);const I col=o/sym;if(o-col*sym<top[col])lv+=1;}
    if(p.night){lv+=p.night;const I tl=p.lamp*t1>>8;if(tt<tl)lv=max(0,lv-p.night);else if(tt<tl*3/2)lv=max(0,lv-1);}if(lv>4)lv=4;c=SH[lv][tc];
    if(tt>(tmax*3>>2)){if(tt>(tmax*7>>3)||ck)c=ck||tt>(tmax*15>>4)?p.lo:c;}break;}
   sky:steps+=n;if(c<0){I e=ry*16/len;c=e>5200?p.hi:(e>3600?(ck?p.hi:p.lo):p.lo);}
   o0[px]=c;o1[px]=c;zbuf[py*160+px]=(tt>lim||tt>(tmax*3>>2))?uint16_t(tt>lim?65535:65534):0;}}
 return steps;}
static bool FASTK=true;

static bool SIL=false;static I silsteps=0;
void silh(const P&p){silsteps=0;I pit=p.pitch;if(pit>600||pit<-600)return;const I yaw=p.yaw&4095,pi=pit&4095;const I sy=S4[yaw],cy=S4[(yaw+1024)&4095],sp=S4[pi],cp=S4[(pi+1024)&4095];const uint8_t*top=w.top.data();
 static int hy[161];for(int i=0;i<=160;i++)hy[i]=1000;I lpx=-1,lpy=0;
 for(int a=-84;a<=84;a++){I az=(yaw+a*6)&4095;const I dx=S4[az],dz=S4[(az+1024)&4095];I best=-(I(1)<<40);
  // march the column heights from p.dist to 56 blocks, 2 blocks a step; best = max of (top - eye) / distance in 16.16
  for(I d=p.dist-1;d<=56;d+=2){++silsteps;const I x=(p.cx*64+dx*d)>>14,z=(p.cz*64+dz*d)>>14;if(uint64_t(x)>=uint64_t(w.sx)||uint64_t(z)>=uint64_t(w.sz))break;const I h=max<I>(top[x*w.sz+z],14);const I e=((h*256-p.cy)<<8)/d;if(e>best)best=e;}
  if(best<=-(I(1)<<39)){lpx=-1;continue;}
  const I hx=dx,hv=best>>2,hz=dz; // direction (dx, best(16.16)->14 bit, dz)
  const I fw=(((sy*cp)>>14)*hx+sp*hv+((cy*cp)>>14)*hz)>>14;if(fw<=512){lpx=-1;continue;}
  const I rt=(cy*hx-sy*hz)>>14,upv=(-((sy*sp)>>14)*hx+cp*hv-((cy*sp)>>14)*hz)>>14;
  const I px=80+rt*114/fw,py=36-upv*57/fw;
  if(lpx>=0||a>-84){if(lpx!=-1&&px>lpx){for(I q=max<I>(0,lpx);q<=min<I>(159,px);q++)hy[q]=min<int>(hy[q],int(lpy+(py-lpy)*(q-lpx)/max<I>(1,px-lpx)));}}
  lpx=px;lpy=py;}
 const uint8_t c=p.hi;for(int py=0;py<72;py++)for(int px=0;px<160;px++)if(zbuf[py*160+px]==65535&&py>=hy[px]&&hy[px]<1000){fb[2*py*160+px]=c;fb[(2*py+1)*160+px]=c;}}
void prop(const P&p,int th){if(th<=1){steps_total=(FASTK?rowsfast:rowsband)(p,0,72);if(SIL){silh(p);steps_total+=silsteps;}return;}I s[4];vector<thread>v;for(int i=0;i<th;i++)v.emplace_back([&,i]{s[i]=0;for(int r=i;r<72;r+=0){s[i]=rowsfast(p,72*i/th,72*(i+1)/th);break;}});for(auto&t:v)t.join();steps_total=0;for(int i=0;i<th;i++)steps_total+=s[i];}
static const uint8_t PAL[48]={0x0b,0x0e,0x14,0x15,0x1b,0x27,0x21,0x2a,0x3a,0x32,0x3e,0x53,0x4b,0x5a,0x70,0x71,0x81,0x9a,0xa5,0xb2,0xc4,0xdd,0xe5,0xee,0x3e,0x13,0x16,0x8e,0x1d,0x19,0xd4,0x40,0x1c,0xf4,0x7b,0x1b,0xff,0xb5,0x3d,0xff,0xe3,0x8b,0xff,0xf8,0xe7,0x4b,0x9b,0xc9};
void dump(const char*fn){FILE*f=fopen(fn,"wb");fprintf(f,"P6 160 144 255\n");for(int i=0;i<160*144;i++)fwrite(PAL+3*fb[i],1,3,f);fclose(f);}
int main(int argc,char**argv){for(int i=0;i<1024;i++)S1[i]=lround(sin(i*M_PI/512)*16384);for(int i=0;i<4096;i++)S4[i]=lround(sin(i*M_PI/2048)*16384);initlen();mats();
 string dir=argv[1];
 int sys[3]={48,64,32};
 for(int si=0;si<2;si++){gen(128,sys[si],128);int ymax=0;for(auto t:w.top)ymax=max<int>(ymax,t);
  // path: walk around the island at eye height, turning
  struct Pose{I x,y,z,yaw,pitch;};vector<Pose> ps;for(int i=0;i<720;i++){double a=i*2*M_PI/720;double r=30+14*sin(a*3);double x=64+cos(a)*r,z=64+sin(a)*r;int h=0;for(int y=sys[si]-1;y>=0;y--)if(getb(x,y,z)){h=y+1;break;}ps.push_back({I(x*256),I((h+1.6)*256),I(z*256),I((i*23)&4095),I(-100+300*sin(a*5))});}
  auto bench=[&](const char*nm,auto fn){vector<double> tm;I st=0;for(int rep=0;rep<5;rep++)for(auto&q:ps){auto t0=chrono::steady_clock::now();fn(q);auto t1=chrono::steady_clock::now();tm.push_back(chrono::duration<double,milli>(t1-t0).count());st+=steps_total;}sort(tm.begin(),tm.end());double m=0;for(double d:tm)m+=d;printf("sy=%d %-34s mean %.3f p50 %.3f p99 %.3f ms  steps/frame %lld\n",sys[si],nm,m/tm.size(),tm[tm.size()/2],tm[tm.size()*99/100],(long long)(st/(I)tm.size()));};
  P b{0,0,0,0,0,16,0,0,6,7,false,false,false,ymax};
  bench("spike d16",[&](Pose&q){spike(q.x,q.y,q.z,q.yaw/4,q.pitch/4,16);});
  auto run=[&](P c,int th){return [=](Pose&q){P e=c;e.cx=q.x;e.cy=q.y;e.cz=q.z;e.yaw=q.yaw;e.pitch=q.pitch;prop(e,th);};};
  {long bad=0;P e=b;e.texon=e.cover=e.liq=true;static uint8_t A[160*144];for(int nt=0;nt<3;nt+=2)for(auto&q:ps){e.cx=q.x;e.cy=q.y;e.cz=q.z;e.yaw=q.yaw;e.pitch=q.pitch;e.night=nt;e.lamp=6*256;e.ymax=sys[si];rowsband(e,0,72);memcpy(A,fb,sizeof A);rowsfast(e,0,72);for(int i=0;i<160*144;i++)bad+=A[i]!=fb[i];}printf("pixels different slow vs fast: %ld of %d\n",bad,1440*160*144);}
  FASTK=true;P c=b;c.ymax=sys[si];bench("metric dist, flat",run(c,1));c.ymax=ymax;bench("+ymax exit",run(c,1));c.texon=true;bench("+textures",run(c,1));c.cover=true;c.liq=true;bench("+cover+liquid (full) d16",run(c,1));c.night=2;c.lamp=6*256;bench("full, night d16",run(c,1));SIL=true;c.night=0;bench("full d16 + far silhouettes",run(c,1));SIL=false;c.dist=20;bench("full d20",run(c,1));c.dist=24;bench("full d24",run(c,1));c.dist=16;for(int th=2;th<=3;th++){bench(("full d16, bands="+to_string(th)+" (new threads)").c_str(),run(c,th));}
  if(si==0){auto pic=[&](const char*n,double x,double z,double up,I yaw,I pitch,int night,int hi,int lo,I dist){P e=c;int h=0;for(int y=47;y>=0;y--){int m=getb(x,y,z);if(m&&m!=LEAF){h=y+1;break;}}e.cx=x*256;e.cy=(h+up)*256;e.cz=z*256;e.yaw=yaw;e.pitch=pitch;e.night=night;e.lamp=6*256;e.hi=hi;e.lo=lo;e.dist=dist;prop(e,1);dump((dir+"/"+n+".ppm").c_str());};
   c.liq=false;
   auto look=[&](const char*n,double x,double z,double up,double tx,double tz,I pitch,int night,int hi,int lo,I dist){I yw=lround(atan2(tx-x,tz-z)/(2*M_PI)*4096);pic(n,x+.5,z+.5,up,yw,pitch,night,hi,lo,dist);};
   for(int z=110;z>60;z--)if(hgt(64,z)>SEA+1){printf("south shore z=%d\n",z);break;}
   SIL=true;
   CX=48;CZ=74;
   look("1 wood, day",50,80,1.6,40,70,0,0,6,7,16);look("2 shore, day",80,84,1.6,90,72,0,0,6,7,16);look("3 hill, day",64,74,2.6,50,100,-150,0,6,7,16);SIL=false;look("4 the same hill, no far layer",64,74,2.6,50,100,-150,0,6,7,16);SIL=true;
   look("5 hill, dusk",64,74,2.6,40,60,-60,1,10,12,16);look("6 wood, night, lantern",50,80,1.6,40,70,-60,2,0,1,16);look("7 cairn, night",58,84,1.6,64,92,20,2,0,1,16);
   // find a cave
   int bx=0,by=0,bz=0;for(int x=30;x<100&&!bx;x++)for(int z=30;z<100&&!bx;z++)for(int y=4;y<12;y++)if(!getb(x,y,z)&&!getb(x,y+1,z)&&getb(x,y-1,z)&&!getb(x+3,y+1,z)&&!getb(x+6,y+1,z)&&y<w.top[x*128+z]){bx=x;by=y;bz=z;break;}
   P e=c;e.cx=bx*256+128;e.cy=by*256+400;e.cz=bz*256+128;e.yaw=1024;e.night=1;e.lamp=5*256;e.pitch=-60;prop(e,1);dump((dir+"/8 cave, lantern.ppm").c_str());}
 }
}
