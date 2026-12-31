/* Cache antialiased native rounded surfaces and original stroke icon textures.
   No layout or application state; all geometry placement comes from Blood. */
#define SDL_MAIN_HANDLED
#include "ui_primitives.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>
static struct{SDL_Texture*t;int w,h,r,a;uint32_t color;uint64_t stamp;size_t bytes;} round_cache[96];static uint64_t round_tick;static size_t round_bytes;
static struct{SDL_Texture*t;int glyph,size;uint32_t color;} glyph_cache[64];static unsigned glyph_slot;
static float dpi_scale=1.0f;static SDL_Texture *canvas=NULL;
void bvui_scale(float scale){dpi_scale=scale>=1.0f&&scale<=3.0f?scale:1.0f;}
static float clamp01(float x){return x<0?0:x>1?1:x;}
static void write_pixel(SDL_Surface*s,int x,int y,uint32_t c,int a){uint8_t*p=(uint8_t*)s->pixels+(size_t)y*s->pitch+4*x;p[0]=(c>>16)&255;p[1]=(c>>8)&255;p[2]=c&255;p[3]=(uint8_t)a;}
void bvui_round(SDL_Renderer*r,int x,int y,int w,int h,int rad,uint32_t c,int a){if(!r||w<=0||h<=0)return;int logical_w=w,logical_h=h;w=(int)ceilf(w*dpi_scale);h=(int)ceilf(h*dpi_scale);rad=(int)ceilf(rad*dpi_scale);if(w>4096||h>4096)return;if(rad<0)rad=0;if(rad>w/2)rad=w/2;if(rad>h/2)rad=h/2;if(a<0)a=0;if(a>255)a=255;
 unsigned i;for(i=0;i<96;i++)if(round_cache[i].t&&round_cache[i].w==w&&round_cache[i].h==h&&round_cache[i].r==rad&&round_cache[i].color==c&&round_cache[i].a==a)break;
 if(i==96){size_t bytes=(size_t)w*h*4;if(bytes>24u*1024*1024)return;
  /* Evict oldest cached masks, with an explicit 24 MiB pixel-byte cap. */
  while(round_bytes+bytes>24u*1024*1024){unsigned old=96;for(unsigned j=0;j<96;j++)if(round_cache[j].t&&(old==96||round_cache[j].stamp<round_cache[old].stamp))old=j;if(old==96)break;SDL_DestroyTexture(round_cache[old].t);round_bytes-=round_cache[old].bytes;round_cache[old].t=NULL;}
  for(i=0;i<96;i++)if(!round_cache[i].t)break;if(i==96){i=0;for(unsigned j=1;j<96;j++)if(round_cache[j].stamp<round_cache[i].stamp)i=j;SDL_DestroyTexture(round_cache[i].t);round_bytes-=round_cache[i].bytes;round_cache[i].t=NULL;}
  SDL_Surface*s=SDL_CreateRGBSurfaceWithFormat(0,w,h,32,SDL_PIXELFORMAT_RGBA32);if(!s)return;
  SDL_FillRect(s,NULL,SDL_MapRGBA(s->format,(c>>16)&255,(c>>8)&255,c&255,(uint8_t)a));
  for(int yy=0;yy<rad;yy++)for(int xx=0;xx<rad;xx++){int count=0;const int n=8;for(int sy=0;sy<n;sy++)for(int sx=0;sx<n;sx++){float dx=rad-xx-(sx+.5f)/n,dy=rad-yy-(sy+.5f)/n;count+=dx*dx+dy*dy<=rad*rad;}int ca=(count*a+n*n/2)/(n*n);write_pixel(s,xx,yy,c,ca);write_pixel(s,w-1-xx,yy,c,ca);write_pixel(s,xx,h-1-yy,c,ca);write_pixel(s,w-1-xx,h-1-yy,c,ca);}
  round_cache[i].t=SDL_CreateTextureFromSurface(r,s);SDL_FreeSurface(s);if(!round_cache[i].t)return;SDL_SetTextureBlendMode(round_cache[i].t,SDL_BLENDMODE_BLEND);SDL_SetTextureScaleMode(round_cache[i].t,SDL_ScaleModeLinear);round_cache[i].w=w;round_cache[i].h=h;round_cache[i].r=rad;round_cache[i].color=c;round_cache[i].a=a;round_cache[i].bytes=bytes;round_bytes+=bytes;}
 round_cache[i].stamp=++round_tick;SDL_Rect d={x,y,logical_w,logical_h};SDL_RenderCopy(r,round_cache[i].t,NULL,&d);
}
static int hitline(float x,float y,float a,float b,float c,float d,float radius){float vx=c-a,vy=d-b,den=vx*vx+vy*vy;float t=den?clamp01(((x-a)*vx+(y-b)*vy)/den):0;float dx=x-(a+t*vx),dy=y-(b+t*vy);return dx*dx+dy*dy<=radius*radius;}
static int dot(float x,float y,float a,float b,float r){return (x-a)*(x-a)+(y-b)*(y-b)<=r*r;}
static float cross(float ax,float ay,float bx,float by,float x,float y){return (bx-ax)*(y-ay)-(by-ay)*(x-ax);}
static int tri(float x,float y,float ax,float ay,float bx,float by,float cx,float cy){float a=cross(ax,ay,bx,by,x,y),b=cross(bx,by,cx,cy,x,y),c=cross(cx,cy,ax,ay,x,y);return (a>=0&&b>=0&&c>=0)||(a<=0&&b<=0&&c<=0);}
#define L(a,b,c,d) hitline(x,y,a,b,c,d,.92f)
/* Smooth upright droplet: round tip to Hermite taper to the circular body. */
static int drop_hit(float x,float y){const float cy=14.5f,r=8.6f,top=2.15f,cap=1.05f,join=9.0f;if(y<top-cap||y>cy+r)return 0;float w;if(y<=top){float d=y-top;w=sqrtf(fmaxf(0,cap*cap-d*d));}else if(y>=join){float d=y-cy;w=sqrtf(fmaxf(0,r*r-d*d));}else{float end=sqrtf(r*r-(join-cy)*(join-cy)),slope=(cy-join)/end,span=join-top,t=(y-top)/span,t2=t*t,t3=t2*t;w=(2*t3-3*t2+1)*cap+(-2*t3+3*t2)*end+(t3-t2)*span*slope;}return fabsf(x-12)<=w;}
static int icon_hit(int n,float x,float y){switch(n){
 case 0:return tri(x,y,8.7f,5.5f,8.7f,18.5f,19.1f,12)||hitline(x,y,8.7f,5.5f,8.7f,18.5f,0.9f)||hitline(x,y,8.7f,5.5f,19.1f,12,0.9f)||hitline(x,y,8.7f,18.5f,19.1f,12,0.9f);
 case 1:return hitline(x,y,8.5f,5.5f,8.5f,18.5f,2)||hitline(x,y,15.5f,5.5f,15.5f,18.5f,2);
 case 2:case 3:{if(n==3)x=24-x;const float radius=9.0f,stroke=1.0f;float dx=x-12,dy=y-12,r=sqrtf(dx*dx+dy*dy);float angle=atan2f(dy,dx);const float start=-2.35619449f,end=-.69813170f;const float sx=12+radius*cosf(start),sy=12+radius*sinf(start),ex=12+radius*cosf(end),ey=12+radius*sinf(end);int arc=fabsf(r-radius)<=stroke&&(angle<=start||angle>=end);return arc||dot(x,y,sx,sy,stroke)||dot(x,y,ex,ey,stroke)||hitline(x,y,sx,sy,sx,sy-4.05f,stroke)||hitline(x,y,sx,sy,sx+4.05f,sy,stroke);}
 case 4:case 13:{int speaker=L(4,9,7,9)||L(4,9,4,15)||L(4,15,7,15)||L(7,9,12,5)||L(7,15,12,19)||L(12,5,12,19);if(n==13)return speaker||L(15,9,21,15)||L(21,9,15,15);float dx=x-12,dy=y-12,r=sqrtf(dx*dx+dy*dy);return speaker||((fabsf(r-5.3f)<.85f||fabsf(r-9.0f)<.85f)&&dx>0&&fabsf(dy)<dx*.85f);}
 case 5:return dot(x,y,5,6,1.2f)||dot(x,y,5,12,1.2f)||dot(x,y,5,18,1.2f)||L(9,6,20,6)||L(9,12,20,12)||L(9,18,20,18);
 case 6:return L(4,6,20,6)||L(4,12,20,12)||L(4,18,20,18)||dot(x,y,9,6,2.1f)||dot(x,y,15,12,2.1f)||dot(x,y,8,18,2.1f);
 case 7:return L(4,4,9,4)||L(4,4,4,9)||L(20,4,15,4)||L(20,4,20,9)||L(4,20,9,20)||L(4,20,4,15)||L(20,20,15,20)||L(20,20,20,15);
 case 8:return L(3,8,21,8)||L(3,8,3,19)||L(3,19,21,19)||L(21,19,21,8)||L(3,8,3,5)||L(3,5,10,5)||L(10,5,12,8);
 case 9:return L(6,6,18,18)||L(6,18,18,6);
 case 10:return L(15,5,8,12)||L(8,12,15,19);
 case 11:return L(9,5,16,12)||L(16,12,9,19);
 case 12:return L(5,12,10,17)||L(10,17,19,7);
 case 14:return tri(x,y,5,5,5,19,15,12)||L(18,5,18,19);
 case 15:return L(5,8,19,8)||L(19,8,16,5)||L(19,8,16,11)||L(19,16,5,16)||L(5,16,8,13)||L(5,16,8,19);
 /* 16 = smooth upward drop, 17 = inverted drop thumb, 18/19 = perfectly round transport button. */
 case 16:return drop_hit(x,y);
 case 17:return drop_hit(x,24-y);
 case 18:case 19:return dot(x,y,12,12,10.4f);
 case 20:{float ax=(x-7.5f)/3.3f,ay=(y-18.2f)/2.6f,bx=(x-16.5f)/3.3f,by=(y-15.6f)/2.6f;return ax*ax+ay*ay<=1||bx*bx+by*by<=1||hitline(x,y,10.3f,17.8f,10.3f,5.5f,1.05f)||hitline(x,y,19.3f,15.2f,19.3f,3.0f,1.05f)||hitline(x,y,10.3f,5.5f,19.3f,3.0f,1.35f)||hitline(x,y,10.3f,8.5f,19.3f,6.0f,1.1f);}

 default:return 0;}}
#undef L
void bvui_glyph(SDL_Renderer*r,int glyph,int cx,int cy,int size,uint32_t c){if(!r||size<12||size>64)return;int logical_size=size;size=(int)ceilf(size*dpi_scale);unsigned i;for(i=0;i<64;i++)if(glyph_cache[i].t&&glyph_cache[i].glyph==glyph&&glyph_cache[i].size==size&&glyph_cache[i].color==c)break;
 if(i==64){i=glyph_slot++%64;if(glyph_cache[i].t)SDL_DestroyTexture(glyph_cache[i].t);glyph_cache[i].t=NULL;SDL_Surface*s=SDL_CreateRGBSurfaceWithFormat(0,size,size,32,SDL_PIXELFORMAT_RGBA32);if(!s)return;int samples=8;int total=samples*samples;for(int y=0;y<size;y++)for(int x=0;x<size;x++){int count=0;for(int sy=0;sy<samples;sy++)for(int sx=0;sx<samples;sx++)count+=icon_hit(glyph,(x+(sx+.5f)/samples)*24/size,(y+(sy+.5f)/samples)*24/size);write_pixel(s,x,y,c,(count*255+total/2)/total);}glyph_cache[i].t=SDL_CreateTextureFromSurface(r,s);SDL_FreeSurface(s);if(!glyph_cache[i].t)return;SDL_SetTextureBlendMode(glyph_cache[i].t,SDL_BLENDMODE_BLEND);SDL_SetTextureScaleMode(glyph_cache[i].t,SDL_ScaleModeLinear);glyph_cache[i].glyph=glyph;glyph_cache[i].size=size;glyph_cache[i].color=c;}
 SDL_Rect d={cx-logical_size/2,cy-logical_size/2,logical_size,logical_size};SDL_RenderCopy(r,glyph_cache[i].t,NULL,&d);}
void bvui_canvas(SDL_Renderer*r,int x,int y,int w,int h){if(!canvas){SDL_Surface*s=SDL_CreateRGBSurfaceWithFormat(0,128,128,32,SDL_PIXELFORMAT_RGBA32);if(!s)return;for(int yy=0;yy<128;yy++)for(int xx=0;xx<128;xx++){float dx=(xx-64)/94.0f,dy=(yy-43)/96.0f;float v=fmaxf(0,1-sqrtf(dx*dx+dy*dy));v=v*v;uint32_t c=((uint32_t)(10+15*v)<<16)|((uint32_t)(13+20*v)<<8)|(uint32_t)(18+28*v);write_pixel(s,xx,yy,c,255);}canvas=SDL_CreateTextureFromSurface(r,s);SDL_FreeSurface(s);if(canvas)SDL_SetTextureScaleMode(canvas,SDL_ScaleModeLinear);}if(canvas){SDL_Rect d={x,y,w,h};SDL_RenderCopy(r,canvas,NULL,&d);}}
void bvui_clear(void){if(canvas){SDL_DestroyTexture(canvas);canvas=NULL;}for(int i=0;i<96;i++){if(round_cache[i].t)SDL_DestroyTexture(round_cache[i].t);round_cache[i].t=NULL;}round_bytes=0;for(int i=0;i<64;i++){if(glyph_cache[i].t)SDL_DestroyTexture(glyph_cache[i].t);glyph_cache[i].t=NULL;}}
