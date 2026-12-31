/* Portable C ABI adapter: owns SDL/mpv handles only. UI layout and behavior are Blood. */
#define SDL_MAIN_HANDLED
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#endif
#include <SDL2/SDL.h>
#include <SDL2/SDL_ttf.h>
#include <mpv/client.h>
#include <mpv/render.h>
#include "ui_primitives.h"
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <sys/stat.h>
#include <math.h>
#ifdef _WIN32
#include <windows.h>
#include <commdlg.h>
#include <SDL2/SDL_syswm.h>
#include <malloc.h>
#include <wchar.h>
#include <aclapi.h>
#include <sddl.h>
#define strcasecmp _stricmp
#else
#include <strings.h>
#include <dlfcn.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#endif
#ifdef _WIN32
static HANDLE bv_lifetime_mutex;
#endif
static int ui_language=0,ui_preference=0;
static void lang_init(int headless);
static SDL_Window *window;static SDL_Renderer *renderer;static mpv_handle *mp;static mpv_render_context *render;
static SDL_Texture *video;static uint8_t *pixels;static int vw,vh,pitch,loaded,dirty,full;
static int source_w,source_h,geometry_dirty=1,view_mode,view_aspect;static uint64_t rendered_frames,render_failures,presented_frames,allocated_surfaces;static int output_w,output_h;
/* mpv observes inexpensive UI properties instead of synchronous API queries for every present. */
struct observed {const char *name; mpv_format format; int valid; double number; int flag; char text[512];};
static struct observed props[]={
 {"time-pos",MPV_FORMAT_DOUBLE}, {"duration",MPV_FORMAT_DOUBLE}, {"volume",MPV_FORMAT_DOUBLE}, {"speed",MPV_FORMAT_DOUBLE},
 {"pause",MPV_FORMAT_FLAG}, {"mute",MPV_FORMAT_FLAG}, {"eof-reached",MPV_FORMAT_FLAG},
 {"aid",MPV_FORMAT_STRING}, {"sid",MPV_FORMAT_STRING}, {"video-codec",MPV_FORMAT_STRING}, {"audio-codec-name",MPV_FORMAT_STRING}, {"frame-drop-count",MPV_FORMAT_STRING},
 {"width",MPV_FORMAT_DOUBLE}, {"height",MPV_FORMAT_DOUBLE}, {"chapter",MPV_FORMAT_DOUBLE}, {"chapters",MPV_FORMAT_DOUBLE},
 {"audio-delay",MPV_FORMAT_DOUBLE}, {"ab-loop-a",MPV_FORMAT_STRING}, {"ab-loop-b",MPV_FORMAT_STRING}, {"sub-delay",MPV_FORMAT_DOUBLE}, {"sub-font-size",MPV_FORMAT_DOUBLE},
};
#define PROP_COUNT (sizeof props/sizeof props[0])
static struct observed *find_prop(const char*n){for(size_t i=0;i<PROP_COUNT;i++)if(!strcmp(props[i].name,n))return &props[i];return NULL;}
static void observe_props(void){for(size_t i=0;i<PROP_COUNT;i++)mpv_observe_property(mp,100+i,props[i].name,props[i].format);}
static int observe_event(mpv_event*e){if(e->reply_userdata<100||e->reply_userdata>=100+PROP_COUNT||!e->data)return 0;size_t i=(size_t)(e->reply_userdata-100);struct observed *o=&props[i];mpv_event_property *p=e->data;if(!p->data||p->format!=o->format){int was=o->valid;o->valid=0;return was?4:0;}int changed=!o->valid;o->valid=1;if(o->format==MPV_FORMAT_DOUBLE){double v=*(double*)p->data;if(!isfinite(v)){o->valid=0;return 0;}if(i==0){if(floor(v)!=floor(o->number))changed=1;}else if(v!=o->number)changed=1;o->number=v;}else if(o->format==MPV_FORMAT_FLAG){int v=*(int*)p->data;if(v!=o->flag)changed=1;o->flag=v;}else if(o->format==MPV_FORMAT_STRING){const char*v=*(char**)p->data;if(!v)v="";if(strcmp(v,o->text))changed=1;snprintf(o->text,sizeof o->text,"%s",v);}return changed?(i==7||i==8?12:4):0;}
static void invalidate_media(void){for(size_t i=0;i<PROP_COUNT;i++)if(i<2||i>=6)props[i].valid=0;}
static SDL_Event pending_event;static int pending;static SDL_atomic_t wake_queued;
static void wake(void *ctx){(void)ctx;if(SDL_AtomicCAS(&wake_queued,0,1)){SDL_Event e={0};e.type=SDL_USEREVENT;if(SDL_PushEvent(&e)<0)SDL_AtomicSet(&wake_queued,0);}}
static char event_text[32768],status[512],title[512],audio_output[32768],local_path[32768],prop_text[1024];static TTF_Font *fonts[8];static float dpi_scale=1.0f,test_scale=0.0f;static char font_base[32768];
static struct{char s[512];int font;uint32_t color;SDL_Texture *t;int w,h;} cache[64];static unsigned nextcache;
#define BV_FONT_COUNT 8
/* Numeric faces use the existing redistributable bundled DejaVu faces, whose
   decimal digits have equal advances. The seek badge is one ink-centered mask. */
static SDL_Texture *seek_number_texture;static SDL_Rect seek_number_ink;static char numeric_wide[BV_FONT_COUNT];
static SDL_Color color(uint32_t c){return(SDL_Color){(c>>16)&255,(c>>8)&255,c&255,255};}
/* Native Win32 local-file identity and aligned allocator. */
#ifdef _WIN32
static void* bv_aligned(size_t n){return _aligned_malloc(n,64);}
static void bv_aligned_release(void*p){_aligned_free(p);}
static int local_drive(const wchar_t*p){
 if(!p||!p[0]||p[1]!=L':'||(p[2]!=L'\\'&&p[2]!=L'/'))return 0;
 wchar_t root[4]={p[0],L':',L'\\',0};UINT t=GetDriveTypeW(root);
 return t==DRIVE_FIXED||t==DRIVE_REMOVABLE||t==DRIVE_CDROM||t==DRIVE_RAMDISK;
}
static int no_reparse_ancestors(wchar_t*p){
 /* All directory ancestors must exist and be real local directories; final may be new. */
 for(wchar_t*q=p+3;*q;q++){if(*q==L'\\'||*q==L'/'){wchar_t saved=*q;*q=0;DWORD a=GetFileAttributesW(p);*q=saved;if(a==INVALID_FILE_ATTRIBUTES||!(a&FILE_ATTRIBUTE_DIRECTORY)||(a&FILE_ATTRIBUTE_REPARSE_POINT))return 0;}}return 1;
}
static int no_reparse_components(wchar_t*p){if(!no_reparse_ancestors(p))return 0;DWORD a=GetFileAttributesW(p);return a!=INVALID_FILE_ATTRIBUTES&&!(a&FILE_ATTRIBUTE_REPARSE_POINT);}
static char* utf8_alloc(const wchar_t*p){
 int n=WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,p,-1,NULL,0,NULL,NULL);
 if(n<2||n>=32768)return NULL;char*out=malloc((size_t)n);if(!out)return NULL;
 if(!WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,p,-1,out,n,NULL,NULL)){free(out);return NULL;}return out;
}
static int file_info(const char*path,char**canon,uint64_t*size,int64_t*modified){
 if(canon)*canon=NULL;if(!path||!*path||strlen(path)>=32768)return -1;
 wchar_t wide[32768],fullpath[32768],finalpath[32768];
 if(!MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,path,-1,wide,32768))return -1;
 DWORD n=GetFullPathNameW(wide,32768,fullpath,NULL);if(!n||n>=32768||!local_drive(fullpath)||!no_reparse_components(fullpath))return -1;
 HANDLE f=CreateFileW(fullpath,FILE_READ_ATTRIBUTES,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,NULL,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL|FILE_FLAG_OPEN_REPARSE_POINT,NULL);
 if(f==INVALID_HANDLE_VALUE)return -1;BY_HANDLE_FILE_INFORMATION info;int rc=-1;
 if(GetFileType(f)!=FILE_TYPE_DISK||!GetFileInformationByHandle(f,&info)||(info.dwFileAttributes&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT)))goto done;
 n=GetFinalPathNameByHandleW(f,finalpath,32768,FILE_NAME_NORMALIZED|VOLUME_NAME_DOS);if(!n||n>=32768)goto done;
 const wchar_t*normalized=finalpath;if(!wcsncmp(normalized,L"\\\\?\\",4))normalized+=4;
 if(!local_drive(normalized))goto done;
 if(canon){*canon=utf8_alloc(normalized);if(!*canon)goto done;}
 if(size)*size=((uint64_t)info.nFileSizeHigh<<32)|info.nFileSizeLow;
 if(modified){ULARGE_INTEGER t;t.LowPart=info.ftLastWriteTime.dwLowDateTime;t.HighPart=info.ftLastWriteTime.dwHighDateTime;*modified=(int64_t)(t.QuadPart/10000000ULL)-11644473600LL;}
 rc=0;
 done:CloseHandle(f);return rc;
}
#else
static void* bv_aligned(size_t n){return aligned_alloc(64,n);}
static void bv_aligned_release(void*p){free(p);}
static int file_info(const char*path,char**canon,uint64_t*size,int64_t*modified){
 if(canon)*canon=NULL;struct stat st;if(!path||stat(path,&st)||!S_ISREG(st.st_mode))return -1;
 if(canon){*canon=realpath(path,NULL);if(!*canon)return -1;}
 if(size)*size=(uint64_t)st.st_size;if(modified)*modified=(int64_t)st.st_mtime;return 0;
}
#endif
static const char* file_basename(const char*p){const char*a=strrchr(p,'/'),*b=strrchr(p,'\\');if(b&&(!a||b>a))a=b;return a?a+1:p;}
static int prohibited_playlist(const char*path){const char*ext=strrchr(path,'.');return ext&&(!strcasecmp(ext,".m3u")||!strcasecmp(ext,".m3u8")||!strcasecmp(ext,".pls")||!strcasecmp(ext,".url")||!strcasecmp(ext,".sdp"));}
static void message(const char*s){snprintf(status,sizeof status,"%s",s?s:"");}
static void playback_error(int code){snprintf(status,sizeof status,"Playback error: %s",mpv_error_string(code));}
static int init_font(const char *base,const char *name,int size,TTF_Font **out){
 #ifdef _WIN32
 wchar_t sys[1024],path[1100];UINT n=GetWindowsDirectoryW(sys,1024);
 if(n>0&&n<1024){const wchar_t *font=strstr(name,"Bold")?L"seguisb.ttf":L"segoeui.ttf";if(swprintf(path,1100,L"%ls\\Fonts\\%ls",sys,font)>0){char *utf=utf8_alloc(path);if(utf){*out=TTF_OpenFont(utf,size);free(utf);if(*out)return 0;}}}
 #endif
 char p[32768];snprintf(p,sizeof p,"%sassets/%s",base,name);*out=TTF_OpenFont(p,size);return *out?0:-1;
}
static int init_numeric_font(const char *base,const char *name,int size,TTF_Font **out){
 char p[32768];snprintf(p,sizeof p,"%sassets/%s",base,name);*out=TTF_OpenFont(p,size);
 if(!*out)return -1;
 TTF_SetFontKerning(*out,0);TTF_SetFontHinting(*out,TTF_HINTING_LIGHT);return 0;
}
static void seek_number_clear(void){if(seek_number_texture){SDL_DestroyTexture(seek_number_texture);seek_number_texture=NULL;}seek_number_ink=(SDL_Rect){0,0,0,0};}
int bv_init(int headless){
 #ifdef _WIN32
 bv_lifetime_mutex=CreateMutexW(NULL,FALSE,L"Bloodvi.Windows.Player.8A7B09E2");
 if(!bv_lifetime_mutex)return -11;
 #endif
 SDL_SetMainReady();if(SDL_Init(SDL_INIT_VIDEO|SDL_INIT_EVENTS)<0)return -1;if(TTF_Init()<0)return -2;
 window=SDL_CreateWindow("bloodvi",SDL_WINDOWPOS_CENTERED,SDL_WINDOWPOS_CENTERED,960,640,SDL_WINDOW_RESIZABLE|SDL_WINDOW_ALLOW_HIGHDPI);if(!window)return -3;SDL_SetWindowMinimumSize(window,760,560);
 renderer=SDL_CreateRenderer(window,-1,SDL_RENDERER_ACCELERATED|SDL_RENDERER_PRESENTVSYNC);if(!renderer)renderer=SDL_CreateRenderer(window,-1,SDL_RENDERER_SOFTWARE);if(!renderer)return -4;
 char *base=SDL_GetBasePath();if(!base)return -5;snprintf(font_base,sizeof font_base,"%s",base);SDL_free(base);int e=init_font(font_base,"DejaVuSans.ttf",14,&fonts[0])|init_font(font_base,"DejaVuSans-Bold.ttf",16,&fonts[1])|init_font(font_base,"DejaVuSans-Bold.ttf",28,&fonts[2])|init_font(font_base,"DejaVuSans.ttf",13,&fonts[3])|init_font(font_base,"DejaVuSans.ttf",23,&fonts[4])|init_numeric_font(font_base,"DejaVuSans-Bold.ttf",10,&fonts[5])|init_numeric_font(font_base,"DejaVuSans.ttf",13,&fonts[6])|init_numeric_font(font_base,"DejaVuSans.ttf",14,&fonts[7]);if(e)return -6;
 mp=mpv_create();if(!mp)return -7;mpv_set_option_string(mp,"config","no");mpv_set_option_string(mp,"load-scripts","no");mpv_set_option_string(mp,"ytdl","no");mpv_set_option_string(mp,"osc","no");mpv_set_option_string(mp,"vo","libmpv");mpv_set_option_string(mp,"idle","yes");mpv_set_option_string(mp,"keep-open","yes");mpv_set_option_string(mp,"input-default-bindings","no");mpv_set_option_string(mp,"input-vo-keyboard","no");if(mpv_set_option_string(mp,"load-unsafe-playlists","no")<0||mpv_set_option_string(mp,"access-references","no")<0||mpv_set_option_string(mp,"autoload-files","no")<0||mpv_set_option_string(mp,"demuxer-lavf-o","protocol_whitelist=file")<0)return -10;if(headless==2){mpv_set_option_string(mp,"ao","pcm");mpv_set_option_string(mp,"ao-pcm-file",audio_output);mpv_set_option_string(mp,"ao-pcm-waveheader","yes");}else if(headless)mpv_set_option_string(mp,"ao","null");
 #ifdef _WIN32
 if(mpv_set_option_string(mp,"hwdec-software-fallback","yes")<0)return -12;
 /* Normal playback defaults to vendor-neutral copy-back. Deterministic dummy CLI tests
    default software; a dedicated test can explicitly enable Auto. */
 if(!headless && mpv_set_option_string(mp,"hwdec","auto-copy")<0)mpv_set_option_string(mp,"hwdec","no");
#endif
 if(mpv_initialize(mp)<0)return -8;mpv_render_param p[]={{MPV_RENDER_PARAM_API_TYPE,(void*)MPV_RENDER_API_TYPE_SW},{MPV_RENDER_PARAM_INVALID,NULL}};if(mpv_render_context_create(&render,mp,p)<0)return -9;observe_props();mpv_set_wakeup_callback(mp,wake,NULL);mpv_render_context_set_update_callback(render,wake,NULL);SDL_StartTextInput();lang_init(headless);message("Ready — local files only");return 0;}
void bv_close(void){if(render){mpv_render_context_set_update_callback(render,NULL,NULL);mpv_render_context_free(render);}if(mp){mpv_set_wakeup_callback(mp,NULL,NULL);mpv_terminate_destroy(mp);}if(video)SDL_DestroyTexture(video);bv_aligned_release(pixels);for(int i=0;i<64;i++)if(cache[i].t)SDL_DestroyTexture(cache[i].t);seek_number_clear();for(int i=0;i<BV_FONT_COUNT;i++)if(fonts[i])TTF_CloseFont(fonts[i]);if(renderer){bvui_clear();SDL_DestroyRenderer(renderer);}if(window)SDL_DestroyWindow(window); TTF_Quit();SDL_Quit();
 #ifdef _WIN32
 if(bv_lifetime_mutex){CloseHandle(bv_lifetime_mutex);bv_lifetime_mutex=NULL;}
 #endif
}
static void update_dpi(float scale){if(scale<1.0f)scale=1.0f;if(scale>3.0f)scale=3.0f;if(fabsf(scale-dpi_scale)<.05f)return;TTF_Font *f[BV_FONT_COUNT]={0};int error=init_font(font_base,"DejaVuSans.ttf",(int)roundf(14*scale),&f[0])|init_font(font_base,"DejaVuSans-Bold.ttf",(int)roundf(16*scale),&f[1])|init_font(font_base,"DejaVuSans-Bold.ttf",(int)roundf(28*scale),&f[2])|init_font(font_base,"DejaVuSans.ttf",(int)roundf(13*scale),&f[3])|init_font(font_base,"DejaVuSans.ttf",(int)roundf(23*scale),&f[4])|init_numeric_font(font_base,"DejaVuSans-Bold.ttf",(int)floorf(10*scale),&f[5])|init_numeric_font(font_base,"DejaVuSans.ttf",(int)roundf(13*scale),&f[6])|init_numeric_font(font_base,"DejaVuSans.ttf",(int)roundf(14*scale),&f[7]);if(error){for(int i=0;i<BV_FONT_COUNT;i++)if(f[i])TTF_CloseFont(f[i]);return;}for(int i=0;i<64;i++){if(cache[i].t)SDL_DestroyTexture(cache[i].t);cache[i].t=NULL;}seek_number_clear();memset(numeric_wide,0,sizeof numeric_wide);for(int i=0;i<BV_FONT_COUNT;i++){TTF_CloseFont(fonts[i]);fonts[i]=f[i];}dpi_scale=scale;bvui_clear();bvui_scale(scale);}
void bv_size(int*w,int*h){int ww,hh,rw,rh;SDL_GetWindowSize(window,&ww,&hh);SDL_GetRendererOutputSize(renderer,&rw,&rh);if(ww<1||hh<1||rw<1||rh<1){*w=960;*h=640;return;}float sx=(float)rw/ww,sy=(float)rh/hh;if(test_scale>0){sx=sy=test_scale;ww=(int)(rw/sx);hh=(int)(rh/sy);}update_dpi(fminf(sx,sy));SDL_RenderSetScale(renderer,sx,sy);*w=ww;*h=hh;}
void bv_test_dpi(int scale){if(scale>=1&&scale<=3){test_scale=(float)scale;SDL_SetWindowSize(window,960*scale,640*scale);}}
void bv_test_dpi_pct(int scale){if(scale>=100&&scale<=300){test_scale=scale/100.0f;SDL_SetWindowSize(window,(int)roundf(960*test_scale),(int)roundf(640*test_scale));}}

int bv_event(int *x,int *y){SDL_Event ev;if(pending){ev=pending_event;pending=0;}else if(!SDL_PollEvent(&ev))return 0;*x=*y=0;switch(ev.type){case SDL_USEREVENT:SDL_AtomicSet(&wake_queued,0);return 7;case SDL_QUIT:return 1;case SDL_WINDOWEVENT:return 2;case SDL_MOUSEBUTTONDOWN:case SDL_MOUSEBUTTONUP:{if(ev.button.button!=SDL_BUTTON_LEFT)return 7;int ww,hh,rw,rh;SDL_GetWindowSize(window,&ww,&hh);SDL_GetRendererOutputSize(renderer,&rw,&rh);*x=ev.button.x;*y=ev.button.y;return ev.type==SDL_MOUSEBUTTONDOWN?3:8;}case SDL_MOUSEMOTION:{int ww,hh,rw,rh;SDL_GetWindowSize(window,&ww,&hh);SDL_GetRendererOutputSize(renderer,&rw,&rh);*x=ev.motion.x;*y=ev.motion.y;return 9;}case SDL_KEYDOWN:*x=ev.key.keysym.sym;*y=ev.key.keysym.mod;return 4;case SDL_TEXTINPUT:snprintf(event_text,sizeof event_text,"%s",ev.text.text);return 5;case SDL_DROPFILE:snprintf(event_text,sizeof event_text,"%s",ev.drop.file);SDL_free(ev.drop.file);return 6;default:return 7;}}
int bv_copy(int which,uint8_t*out,size_t n){const char*s=which==0?event_text:which==1?status:which==2?title:which==3?local_path:prop_text;size_t len=strlen(s);if(len>=n)len=n-1;memcpy(out,s,len);return (int)len;}
/* Only fixed user-selected values; never pass arbitrary filters/options. */
static const char *view_aspects[]={"no","4:3","16:9","1:1","21:9"};
static int view_apply(int kind,int val){
 int rc=-1;
 if(kind==0&&val>=0&&val<=2){rc=mpv_set_property_string(mp,"panscan",val==1?"1":"0");if(rc>=0)view_mode=val;}
 if(kind==1&&val>=0&&val<5){rc=mpv_set_property_string(mp,"video-aspect-override",view_aspects[val]);if(rc>=0)view_aspect=val;}
 if(rc>=0){geometry_dirty=1;dirty=1;}
 return rc;
}
int bv_view_get(int kind){switch(kind){case 0:return view_mode;case 1:return view_aspect;default:return -1;}}
int bv_view_set(int kind,int val){if(!loaded)return -1;int rc=view_apply(kind,val);if(rc<0)message("View setting unavailable for this decoder");return rc;}
int bv_view_reset(void){int a=view_apply(0,0),b=view_apply(1,0);return a<0||b<0?-1:0;}
/* Diagnostic snapshot is queried only by the open details panel; never poll a closed panel.
 * Each missing/error value stays blank (not zero), including drop counters. */
static char diag[9][192];
static uint64_t diag_at;
static void diag_str(int i,const char *name){
 char *p=mpv_get_property_string(mp,name);
 if(p&&*p)snprintf(diag[i],sizeof diag[i],"%s",p);
 if(p)mpv_free(p);
}
static void diag_fps(int i,const char*name){
 double d=0;if(mpv_get_property(mp,name,MPV_FORMAT_DOUBLE,&d)>=0&&isfinite(d)&&d>0&&d<=10000)
 snprintf(diag[i],sizeof diag[i],"%.2f",d);
}
static void diag_count(int i,const char*name){
 int64_t n=0;if(mpv_get_property(mp,name,MPV_FORMAT_INT64,&n)>=0&&n>=0)
 snprintf(diag[i],sizeof diag[i],"%lld",(long long)n);
}
void bv_diag_refresh(void){
 if(!loaded){memset(diag,0,sizeof diag);diag_at=0;return;}
 uint64_t now=SDL_GetTicks64();if(diag_at&&now-diag_at<1000)return;
 memset(diag,0,sizeof diag);diag_at=now?now:1;
 diag_str(0,"file-format");diag_str(1,"video-format");diag_str(2,"audio-codec-name");
 diag_fps(3,"container-fps");diag_fps(4,"estimated-vf-fps");diag_str(5,"hwdec-current");
 diag_count(6,"decoder-frame-drop-count");diag_count(7,"frame-drop-count");diag_str(8,"video-params/pixelformat");
}
void bv_diag_read(int i){snprintf(prop_text,sizeof prop_text,"%s",i>=0&&i<9?diag[i]:"");}
static const char* sync_prop(int kind){return kind==0?"audio-delay":kind==1?"sub-delay":NULL;}
/* Fresh property read on each explicit input: rapid repeated clicks do not use stale observed values. */
int bv_sync_ms(int kind){const char*p=sync_prop(kind);if(!p||!loaded)return 0;double v=0;if(mpv_get_property(mp,p,MPV_FORMAT_DOUBLE,&v)<0||!isfinite(v))return 0;return (int)llround(fmax(-10000.0,fmin(10000.0,v*1000.0)));}
int bv_sync_adjust(int kind,int delta){const char*p=sync_prop(kind);if(!p||!loaded||(delta!=-100&&delta!=0&&delta!=100))return -1;
 if(kind==0){char *aid=mpv_get_property_string(mp,"aid");int ok=aid&&*aid&&strcmp(aid,"no");if(aid)mpv_free(aid);if(!ok)return -1;}
 int ms=delta?bv_sync_ms(kind)+delta:0;if(ms>10000)ms=10000;if(ms< -10000)ms=-10000;double value=ms/1000.0;int rc=mpv_set_property(mp,p,MPV_FORMAT_DOUBLE,&value);
 if(rc>=0){struct observed*o=find_prop(p);if(o){o->valid=1;o->number=value;}}else message("Sync adjustment unavailable");return rc;}
int bv_open(const char*path){if(!path){message("Cannot open: choose an existing local media file.");return -1;}if(prohibited_playlist(path)){message("Playlist/remote-reference formats are not enabled.");return -1;}char *abspath=NULL;if(file_info(path,&abspath,NULL,NULL)<0){message("Cannot resolve local path");return -1;}if(prohibited_playlist(abspath)){free(abspath);message("Playlist/remote-reference formats are not enabled.");return -1;}const char*cmd[]={"loadfile",abspath,"replace",NULL};int rc=mpv_command_async(mp,1,cmd);if(rc>=0)snprintf(local_path,sizeof local_path,"%s",abspath);free(abspath);if(rc<0){playback_error(rc);return rc;}bv_view_reset();double zero=0;mpv_set_property(mp,"audio-delay",MPV_FORMAT_DOUBLE,&zero);mpv_set_property(mp,"sub-delay",MPV_FORMAT_DOUBLE,&zero);memset(diag,0,sizeof diag);diag_at=0;loaded=0;dirty=1;geometry_dirty=1;source_w=source_h=0;invalidate_media();snprintf(title,sizeof title,"%s",file_basename(path));message("Opening…");return 0;}
int bv_poll(void){int changed=0;for(;;){mpv_event *e=mpv_wait_event(mp,0);if(e->event_id==MPV_EVENT_NONE)break;switch(e->event_id){case MPV_EVENT_PROPERTY_CHANGE:changed|=observe_event(e);break;case MPV_EVENT_FILE_LOADED:loaded=1;dirty=1;geometry_dirty=1;message("Playing");changed|=2;break;case MPV_EVENT_END_FILE:{mpv_event_end_file *end=e->data;if(end&&end->reason==MPV_END_FILE_REASON_ERROR){playback_error(end->error);loaded=0;}else message("Playback ended");changed|=2;break;}case MPV_EVENT_COMMAND_REPLY:if(e->error<0){playback_error(e->error);changed|=2;}else if(e->reply_userdata==7){message("Local subtitle loaded");changed|=2|8;}break;case MPV_EVENT_VIDEO_RECONFIG:dirty=1;geometry_dirty=1;changed|=2;break;default:break;}}if(mpv_render_context_update(render)&MPV_RENDER_UPDATE_FRAME){dirty=1;changed|=1;}return changed;}
int bv_loaded(void){return loaded;}
double bv_get(const char*p){struct observed*o=find_prop(p);if(o&&o->valid&&o->format==MPV_FORMAT_DOUBLE)return o->number;double v=0;if(mpv_get_property(mp,p,MPV_FORMAT_DOUBLE,&v)<0||!isfinite(v))return 0;return v;}
int bv_flag(const char*p){struct observed*o=find_prop(p);if(o&&o->valid&&o->format==MPV_FORMAT_FLAG)return o->flag;int v=0;mpv_get_property(mp,p,MPV_FORMAT_FLAG,&v);return v;}
void bv_set(const char*p,double v){if(isfinite(v))mpv_set_property(mp,p,MPV_FORMAT_DOUBLE,&v);}
void bv_cycle(const char*p){const char*cmd[]={"cycle",p,NULL};mpv_command_async(mp,2,cmd);}
void bv_full(void){int desired=!full;if(SDL_SetWindowFullscreen(window,desired?SDL_WINDOW_FULLSCREEN_DESKTOP:0)==0)full=desired;}
void bv_rect(int x,int y,int w,int h,uint32_t c){SDL_Color z=color(c);SDL_SetRenderDrawColor(renderer,z.r,z.g,z.b,255);SDL_Rect r={x,y,w,h};if(w>0&&h>0)SDL_RenderFillRect(renderer,&r);}
/* Keep language labels and filenames in the existing UI face. Standalone
   timecodes, percentages, speeds, signed offsets and numeric diagnostics use
   one tabular family. Width measurement and drawing share this selection. */
static int numeric_style(const char*s,int font){
 if(!s||(font!=0&&font!=3)||strlen(s)>=512)return font;int digits=0;
 const unsigned char*p=(const unsigned char*)s;
 while(*p){
  if(*p>='0'&&*p<='9'){digits++;p++;continue;}
  if(*p==' '||*p==':'||*p=='.'||*p==','||*p=='+'||*p=='-'||*p=='/'||*p=='%'||*p=='x'){p++;continue;}
  if(p[0]==0xc3&&p[1]==0x97){p+=2;continue;} /* multiplication sign */
  if(p[0]==0xe2&&p[1]==0x88&&p[2]==0x92){p+=3;continue;} /* minus */
  if(digits&&(!strcmp((const char*)p,"ms")||!strcmp((const char*)p,"Hz")||!strcmp((const char*)p,"kHz"))){break;}
  return font;
 }
 return digits?(font==3?6:7):font;
}
/* Keep the alignment slot stable when SDL_ttf reports a different visible
   ink extent for a final digit (the font's actual digit advances are equal).
   Use the widest digit in the same font for all decimal positions, preserving
   punctuation and signs. Drawing still uses the real, unscaled glyph texture. */
static int numeric_width(const char*s,int font){
 char sample[512];size_t n=strlen(s);int w=0,h=0;if(n>=sizeof sample){TTF_SizeUTF8(fonts[font],s,&w,&h);return w;}
 if(!numeric_wide[font]){char wide='0';int maxw=0;for(char d='0';d<='9';d++){char one[2]={d,0};int dw=0,dh=0;if(TTF_SizeUTF8(fonts[font],one,&dw,&dh)==0&&dw>maxw){maxw=dw;wide=d;}}numeric_wide[font]=wide;}char wide=numeric_wide[font];
 for(size_t i=0;i<n;i++)sample[i]=s[i]>='0'&&s[i]<='9'?wide:s[i];sample[n]=0;
 TTF_SizeUTF8(fonts[font],sample,&w,&h);return w;
}
/* Numeric textures already have physical DPI resolution. Avoid a second
   integer logical-size rounding pass; pixel-align the target at actual
   renderer scale, then use an exact physical-pixel-size destination. */
static void numeric_copy(SDL_Texture*t,const SDL_Rect*src,int x,int y,int w,int h,int centered){
 float sx=1,sy=1;SDL_RenderGetScale(renderer,&sx,&sy);if(sx<=0||sy<=0)return;
 SDL_FRect d={roundf(x*sx-(centered?w*.5f:0))/sx,roundf(y*sy-(centered?h*.5f:0))/sy,w/sx,h/sy};
 SDL_RenderCopyF(renderer,t,src,&d);
}
void bv_text(const char*s,int x,int y,int font,uint32_t c){
 if(!s||!s[0]||font<0||font>=BV_FONT_COUNT)return;font=numeric_style(s,font);
 int i;for(i=0;i<64;i++)if(cache[i].t&&cache[i].font==font&&cache[i].color==c&&!strcmp(cache[i].s,s))break;
 if(i==64){i=(int)(nextcache++%64);if(cache[i].t)SDL_DestroyTexture(cache[i].t);cache[i].t=NULL;
  SDL_Surface *ss=TTF_RenderUTF8_Blended(fonts[font],s,color(c));if(!ss)return;
  cache[i].t=SDL_CreateTextureFromSurface(renderer,ss);cache[i].w=ss->w;cache[i].h=ss->h;cache[i].font=font;cache[i].color=c;snprintf(cache[i].s,sizeof cache[i].s,"%s",s);SDL_FreeSurface(ss);
  if(cache[i].t&&font>=5)SDL_SetTextureScaleMode(cache[i].t,SDL_ScaleModeLinear);
 }
 if(!cache[i].t)return;
 if(font>=5){numeric_copy(cache[i].t,NULL,x,y,cache[i].w,cache[i].h,0);return;}
 SDL_Rect d={x,y,(int)roundf(cache[i].w/dpi_scale),(int)roundf(cache[i].h/dpi_scale)};SDL_RenderCopy(renderer,cache[i].t,NULL,&d);
}
/* Render a true small-font numeral, not a hand-drawn digit or an ordinary
   line of text sitting on its font ascent. Center the *visible ink* inside
   each mirrored arrow, independently of glyph bearings or platform DPI. */
static void draw_seek_number(int cx,int cy,uint32_t c){
 if(!seek_number_texture){
  SDL_Surface*raw=TTF_RenderUTF8_Blended(fonts[5],"10",(SDL_Color){255,255,255,255});if(!raw)return;
  SDL_Surface*ink=SDL_ConvertSurfaceFormat(raw,SDL_PIXELFORMAT_RGBA32,0);SDL_FreeSurface(raw);if(!ink)return;
  if(SDL_MUSTLOCK(ink)&&SDL_LockSurface(ink)<0){SDL_FreeSurface(ink);return;}
  int l=ink->w,r=-1,t=ink->h,b=-1;
  for(int y=0;y<ink->h;y++)for(int x=0;x<ink->w;x++){const uint8_t*p=(const uint8_t*)ink->pixels+(size_t)y*ink->pitch+4*x;if(p[3]){if(x<l)l=x;if(x>r)r=x;if(y<t)t=y;if(y>b)b=y;}}
  if(SDL_MUSTLOCK(ink))SDL_UnlockSurface(ink);
  if(r>=l&&b>=t){seek_number_texture=SDL_CreateTextureFromSurface(renderer,ink);seek_number_ink=(SDL_Rect){l,t,r-l+1,b-t+1};}
  SDL_FreeSurface(ink);if(!seek_number_texture)return;
  SDL_SetTextureBlendMode(seek_number_texture,SDL_BLENDMODE_BLEND);SDL_SetTextureScaleMode(seek_number_texture,SDL_ScaleModeLinear);
 }
 SDL_Color z=color(c);SDL_SetTextureColorMod(seek_number_texture,z.r,z.g,z.b);
 numeric_copy(seek_number_texture,&seek_number_ink,cx,cy,seek_number_ink.w,seek_number_ink.h,1);
}
/* Fit display aspect first; SDL scales the bounded composited video surface. */
static void geometry(void){if(!geometry_dirty)return;geometry_dirty=0;int64_t w=0,h=0;int a=mpv_get_property(mp,"dwidth",MPV_FORMAT_INT64,&w),b=mpv_get_property(mp,"dheight",MPV_FORMAT_INT64,&h);if(a>=0&&b>=0&&w>0&&h>0&&w<=16384&&h<=16384){source_w=(int)w;source_h=(int)h;}else{source_w=source_h=0;}}
static void fit_surface(int w,int h,int sw,int sh,int *dw,int*dh,int*rw,int*rh){
 *dw=w;*dh=h;
 if(sw>0&&sh>0){if((int64_t)w*sh>(int64_t)h*sw)*dw=(int)((int64_t)h*sw/sh);else *dh=(int)((int64_t)w*sh/sw);}
 if(*dw<1)*dw=1;if(*dh<1)*dh=1;*rw=*dw;*rh=*dh;
 if(sw>0&&sh>0&&(*rw>sw||*rh>sh)){*rw=sw;*rh=sh;}
 if(*rw>7680||*rh>4320){double r=fmin(7680.0/(*rw),4320.0/(*rh));*rw=(int)(*rw*r);*rh=(int)(*rh*r);}
 if(*rw<1)*rw=1;if(*rh<1)*rh=1;
}
void bv_fit(int w,int h,int sw,int sh,int *dw,int*dh,int*rw,int*rh){fit_surface(w,h,sw,sh,dw,dh,rw,rh);}
/* Fit preserves full image. Fill asks mpv to crop within a virtual canvas so OSD/subtitles
   stay part of the composed viewport rather than rotating/cropping the final SDL texture.
   Actual size is 1 display pixel per logical pixel at most, downscaling as needed. */
static void view_surface(int w,int h,int sw,int sh,int mode,int *dw,int*dh,int*rw,int*rh){
 fit_surface(w,h,sw,sh,dw,dh,rw,rh);
 if(sw<1||sh<1)return;
 if(mode==2&&*dw>=sw&&*dh>=sh){*dw=sw;*dh=sh;return;}
 if(mode==1){
  *dw=w;*dh=h;
  double ratio=fmin(1.0,fmin((double)sw/w,(double)sh/h));
  struct observed *sid=find_prop("sid");
  if(sid&&sid->valid&&sid->text[0]&&strcmp(sid->text,"no")){
   double caption_ratio=fmin(1.0,fmin(1280.0/w,720.0/h));
   ratio=fmax(ratio,caption_ratio);
  }
  ratio=fmin(ratio,fmin(7680.0/w,4320.0/h));
  *rw=(int)(w*ratio);*rh=(int)(h*ratio);if(*rw<1)*rw=1;if(*rh<1)*rh=1;
 }
}
void bv_video(int x,int y,int w,int h){
 if(!loaded||w<1||h<1||w>7680||h>4320)return;
 geometry();int dw,dh,rw,rh;view_surface(w,h,source_w,source_h,view_mode,&dw,&dh,&rw,&rh);output_w=dw;output_h=dh;/* physical fit for crisp high-DPI video; still bounded by source */if(dpi_scale>1.05f){int pdw,pdh;view_surface((int)(w*dpi_scale),(int)(h*dpi_scale),source_w,source_h,view_mode,&pdw,&pdh,&rw,&rh);}
 if(!video||!pixels||rw!=vw||rh!=vh){
  int npitch=(rw*4+63)&~63;size_t bytes=(size_t)npitch*(size_t)rh;uint8_t *next=bv_aligned(bytes);
  SDL_Texture *nt=SDL_CreateTexture(renderer,SDL_PIXELFORMAT_XRGB8888,SDL_TEXTUREACCESS_STREAMING,rw,rh);
  if(!next||!nt){bv_aligned_release(next);if(nt)SDL_DestroyTexture(nt);render_failures++;return;}
  SDL_SetTextureScaleMode(nt,SDL_ScaleModeLinear);memset(next,0,bytes);
  if(video)SDL_DestroyTexture(video);bv_aligned_release(pixels);video=nt;pixels=next;pitch=npitch;vw=rw;vh=rh;allocated_surfaces++;dirty=1;
 }
 if(dirty&&video&&pixels){int size[]={vw,vh};size_t stride=(size_t)pitch;mpv_render_param p[]={{MPV_RENDER_PARAM_SW_SIZE,size},{MPV_RENDER_PARAM_SW_FORMAT,"bgr0"},{MPV_RENDER_PARAM_SW_STRIDE,&stride},{MPV_RENDER_PARAM_SW_POINTER,pixels},{0,NULL}};int rc=mpv_render_context_render(render,p);if(rc>=0&&SDL_UpdateTexture(video,NULL,pixels,pitch)==0){dirty=0;rendered_frames++;}else render_failures++;}
 if(video){SDL_Rect d={x+(w-dw)/2,y+(h-dh)/2,dw,dh};SDL_RenderCopy(renderer,video,NULL,&d);}
}
void bv_present(void){SDL_RenderPresent(renderer);presented_frames++;}
void bv_stats(void){fprintf(stderr,"rendered=%llu failures=%llu presents=%llu surfaces=%llu native=%dx%d output=%dx%d\n",(unsigned long long)rendered_frames,(unsigned long long)render_failures,(unsigned long long)presented_frames,(unsigned long long)allocated_surfaces,vw,vh,output_w,output_h);}
uint64_t bv_counter(int which){switch(which){case 0:return rendered_frames;case 1:return render_failures;case 2:return presented_frames;case 3:return allocated_surfaces;case 4:return (uint64_t)vw;case 5:return (uint64_t)vh;case 6:return (uint64_t)output_w;case 7:return (uint64_t)output_h;default:return 0;}}

void bv_wait(int ms){if(!pending&&SDL_WaitEventTimeout(&pending_event,ms))pending=1;}
void bv_delay(int ms){SDL_Delay(ms);}
/* Export only an explicitly chosen absolute local PNG path.
 * Walk directory components using anchored no-follow descriptors. Render into a 0700
 * staging directory on the same filesystem and publish using atomic no-clobber linkat.
 * The mpv command never receives the chosen user path, only a private proc-fd path. */
#ifdef __linux__
static uint32_t png_be(const unsigned char*p){return ((uint32_t)p[0]<<24)|((uint32_t)p[1]<<16)|((uint32_t)p[2]<<8)|p[3];}
static int export_parent(const char*path,char leaf[256]){
 if(!path||path[0]!='/'||strlen(path)>4095){message("Enter an absolute local PNG path");return -1;}
 int fd=open("/",O_RDONLY|O_DIRECTORY|O_CLOEXEC);if(fd<0)return -1;
 const char*p=path+1;int dirs=0;
 for(;;){const char*q=strchr(p,'/');size_t n=q?(size_t)(q-p):strlen(p);
  if(!n||n>255||(n==1&&p[0]=='.')||(n==2&&p[0]=='.'&&p[1]=='.')){message("Use an existing folder and a PNG filename");close(fd);return -1;}
  for(size_t i=0;i<n;i++)if((unsigned char)p[i]<32||(unsigned char)p[i]==127){message("Path contains an unsupported control character");close(fd);return -1;}
  char part[256];memcpy(part,p,n);part[n]=0;
  if(!q){if(!dirs||n<5||strcasecmp(part+n-4,".png")){message("Choose a folder and a .png filename");close(fd);return -1;}memcpy(leaf,part,n+1);return fd;}
  int next=openat(fd,part,O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);close(fd);
  if(next<0){message("Folder missing, inaccessible, or a symbolic link");return -1;}fd=next;p=q+1;dirs++;
 }
}
int bv_export_supported(void){return 1;}
int bv_export_png(const char*path){
 if(!loaded){message("Open a video first");return -1;}
 int64_t w=0,h=0,dw=0,dh=0;
 if(mpv_get_property(mp,"width",MPV_FORMAT_INT64,&w)<0||mpv_get_property(mp,"height",MPV_FORMAT_INT64,&h)<0||
 mpv_get_property(mp,"dwidth",MPV_FORMAT_INT64,&dw)<0||mpv_get_property(mp,"dheight",MPV_FORMAT_INT64,&dh)<0||
 w<1||h<1||dw<1||dh<1||w>7680||h>7680||dw>7680||dh>7680||w*h>33177600||dw*dh>33177600){
  message("No supported video frame (maximum 8K pixel area)");return -1;}
 char leaf[256];int parent=export_parent(path,leaf);if(parent<0)return -1;
 struct stat st;if(fstatat(parent,leaf,&st,AT_SYMLINK_NOFOLLOW)==0){message("That name already exists — choose another");close(parent);return -1;}
 if(errno!=ENOENT){message("Cannot check destination safely");close(parent);return -1;}
 char stage[128];snprintf(stage,sizeof stage,"/proc/self/fd/%d/.bloodvi-export-XXXXXX",parent);
 if(!mkdtemp(stage)){message("Cannot create a private temporary folder");close(parent);return -1;}
 char*stage_name=strrchr(stage,'/')+1;int stagefd=openat(parent,stage_name,O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);int file=-1,rc=-1;
 if(stagefd<0){message("Cannot verify temporary folder");goto cleanup;}
 char private_path[128];snprintf(private_path,sizeof private_path,"/proc/self/fd/%d/frame.png",stagefd);
 if(mpv_set_property_string(mp,"screenshot-format","png")<0||mpv_set_property_string(mp,"screenshot-high-bit-depth","no")<0){message("PNG capture unavailable in this decoder");goto cleanup;}
 const char*cmd[]={"screenshot-to-file",private_path,"video",NULL};int result=mpv_command(mp,cmd);
 if(result<0){message("Decoder could not capture a video frame");goto cleanup;}
 file=openat(stagefd,"frame.png",O_RDONLY|O_NOFOLLOW|O_CLOEXEC|O_NONBLOCK);
 unsigned char header[24];
 if(file<0||fstat(file,&st)||!S_ISREG(st.st_mode)||st.st_nlink!=1||st.st_size<45||st.st_size>268435456||
 read(file,header,sizeof header)!=(ssize_t)sizeof header||memcmp(header,"\x89PNG\r\n\x1a\n",8)||
 png_be(header+8)!=13||memcmp(header+12,"IHDR",4)){message("Capture did not produce a valid PNG");goto cleanup;}
 uint32_t pw=png_be(header+16),ph=png_be(header+20);
 if(!pw||!ph||pw>7680||ph>7680||(uint64_t)pw*ph>33177600){message("Captured PNG dimensions exceed limit");goto cleanup;}
 if(fchmod(file,0600)||fsync(file)){message("Could not safely finish PNG");goto cleanup;}
 /* No-clobber even if another process creates the destination after our first check. */
 if(linkat(stagefd,"frame.png",parent,leaf,0)){message(errno==EEXIST?"That name already exists — choose another":"Cannot publish PNG without overwrite");goto cleanup;}
 rc=0;fsync(parent);snprintf(status,sizeof status,"Saved PNG %u × %u · no subtitles",pw,ph);
 cleanup:
 if(file>=0)close(file);
 if(stagefd>=0){unlinkat(stagefd,"frame.png",0);close(stagefd);}
 unlinkat(parent,stage_name,AT_REMOVEDIR);close(parent);return rc;
}
#elif defined(_WIN32)
/* Windows screenshot uses a protected same-volume staging folder and no-replace rename.
 * The decoder receives only the stage path, never the chosen destination. */
static TOKEN_USER *history_user(void);
static PSECURITY_DESCRIPTOR history_sd(PSID sid,int directory);
static int history_acl(HANDLE h,PSID user,int directory);
static uint32_t png_be(const unsigned char*p){return ((uint32_t)p[0]<<24)|((uint32_t)p[1]<<16)|((uint32_t)p[2]<<8)|p[3];}
int bv_export_supported(void){return 1;}
static int export_local_name(const wchar_t *p){if(!local_drive(p))return 0;const wchar_t *part=p+3;for(const wchar_t *q=part;;q++){if(*q==L'\\'||*q==L'/'||!*q){size_t n=q-part;if(!n||(n==1&&part[0]==L'.')||(n==2&&part[0]==L'.'&&part[1]==L'.')||part[n-1]==L'.'||part[n-1]==L' ')return 0;if(!*q)break;part=q+1;}else if(*q<32||*q==L':'||*q==L'<'||*q==L'>'||*q==L'"'||*q==L'|'||*q==L'?'||*q==L'*')return 0;}return 1;}
int bv_export_png(const char *path){
 if(!loaded){message("Open a video first");return -1;}
 int64_t w=0,h=0,dw=0,dh=0;if(mpv_get_property(mp,"width",MPV_FORMAT_INT64,&w)<0||mpv_get_property(mp,"height",MPV_FORMAT_INT64,&h)<0||mpv_get_property(mp,"dwidth",MPV_FORMAT_INT64,&dw)<0||mpv_get_property(mp,"dheight",MPV_FORMAT_INT64,&dh)<0||w<1||h<1||dw<1||dh<1||w>7680||h>7680||dw>7680||dh>7680||w*h>33177600||dw*dh>33177600){message("No supported video frame (maximum 8K pixel area)");return -1;}
 if(!path||!*path||strlen(path)>=32000){message("Enter an absolute local PNG path");return -1;}
 wchar_t raw[32768],target[32768],parent[32768],stage[32768],frame[32768],name[128];if(!MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,path,-1,raw,32768)||!export_local_name(raw)){message("Choose an absolute local PNG path");return -1;}DWORD n=GetFullPathNameW(raw,32768,target,NULL);if(n<8||n>=32000||_wcsicmp(target+n-4,L".png")||!no_reparse_ancestors(target)){message("Choose an existing folder and a new PNG name");return -1;}
 wchar_t *leaf=wcsrchr(target,L'\\');if(!leaf||leaf-target<3||!leaf[1]){message("Choose an existing folder and a PNG filename");return -1;}size_t plen=(size_t)(leaf-target);memcpy(parent,target,plen*sizeof(wchar_t));parent[plen]=0;
 HANDLE dhnd=INVALID_HANDLE_VALUE,shnd=INVALID_HANDLE_VALUE,fhnd=INVALID_HANDLE_VALUE;TOKEN_USER *u=NULL;PSECURITY_DESCRIPTOR sd=NULL;int created=0,rc=-1;unsigned char hdr[24];DWORD got=0;uint32_t pw=0,ph=0;
 dhnd=CreateFileW(parent,FILE_READ_ATTRIBUTES,FILE_SHARE_READ|FILE_SHARE_WRITE,NULL,OPEN_EXISTING,FILE_FLAG_BACKUP_SEMANTICS|FILE_FLAG_OPEN_REPARSE_POINT,NULL);BY_HANDLE_FILE_INFORMATION b;if(dhnd==INVALID_HANDLE_VALUE||!GetFileInformationByHandle(dhnd,&b)||!(b.dwFileAttributes&FILE_ATTRIBUTE_DIRECTORY)||(b.dwFileAttributes&FILE_ATTRIBUTE_REPARSE_POINT)){message("Destination folder unavailable or a symbolic link");goto cleanup;}
 if(GetFileAttributesW(target)!=INVALID_FILE_ATTRIBUTES){message("That name already exists - choose another");goto cleanup;}if(GetLastError()!=ERROR_FILE_NOT_FOUND){message("Cannot check destination safely");goto cleanup;}
 u=history_user();if(!u||(sd=history_sd(u->User.Sid,1))==NULL){message("Cannot create a private temporary folder");goto cleanup;}SECURITY_ATTRIBUTES sa={sizeof sa,sd,FALSE};
 for(int i=0;i<16;i++){if(swprintf(name,128,L".bloodvi-export-%lu-%llu-%d",(unsigned long)GetCurrentProcessId(),(unsigned long long)GetTickCount64(),i)<=0||swprintf(stage,32768,L"%ls\\%ls",parent,name)<=0){message("Invalid temporary path");goto cleanup;}if(CreateDirectoryW(stage,&sa)){created=1;break;}if(GetLastError()!=ERROR_ALREADY_EXISTS){message("Cannot create a private temporary folder");goto cleanup;}}
 if(!created){message("Cannot create a private temporary folder");goto cleanup;}
 if(swprintf(frame,32768,L"%ls\\frame.png",stage)<=0){message("Invalid temporary path");goto cleanup;}
 shnd=CreateFileW(stage,READ_CONTROL|FILE_READ_ATTRIBUTES,FILE_SHARE_READ|FILE_SHARE_WRITE,NULL,OPEN_EXISTING,FILE_FLAG_BACKUP_SEMANTICS|FILE_FLAG_OPEN_REPARSE_POINT,NULL);if(shnd==INVALID_HANDLE_VALUE||!GetFileInformationByHandle(shnd,&b)||!(b.dwFileAttributes&FILE_ATTRIBUTE_DIRECTORY)||(b.dwFileAttributes&FILE_ATTRIBUTE_REPARSE_POINT)||!history_acl(shnd,u->User.Sid,1)){message("Cannot verify private temporary folder");goto cleanup;}
 char *utf=utf8_alloc(frame);if(!utf){message("Unsupported output path");goto cleanup;}
 if(mpv_set_property_string(mp,"screenshot-format","png")<0||mpv_set_property_string(mp,"screenshot-high-bit-depth","no")<0){free(utf);message("PNG capture unavailable in this decoder");goto cleanup;}
 const char *cmd[]={"screenshot-to-file",utf,"video",NULL};int result=mpv_command(mp,cmd);free(utf);if(result<0){message("Decoder could not capture a video frame");goto cleanup;}
 fhnd=CreateFileW(frame,GENERIC_READ|GENERIC_WRITE|READ_CONTROL,FILE_SHARE_READ,NULL,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,NULL);LARGE_INTEGER sz;if(fhnd==INVALID_HANDLE_VALUE||!GetFileInformationByHandle(fhnd,&b)||(b.dwFileAttributes&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT))||b.nNumberOfLinks!=1||!history_acl(fhnd,u->User.Sid,0)||!GetFileSizeEx(fhnd,&sz)||sz.QuadPart<45||sz.QuadPart>268435456||!ReadFile(fhnd,hdr,sizeof hdr,&got,NULL)||got!=sizeof hdr||memcmp(hdr,"\x89PNG\r\n\x1a\n",8)||png_be(hdr+8)!=13||memcmp(hdr+12,"IHDR",4)){message("Capture did not produce a valid PNG");goto cleanup;}
 pw=png_be(hdr+16);ph=png_be(hdr+20);if(!pw||!ph||pw>7680||ph>7680||(uint64_t)pw*ph>33177600){message("Captured PNG dimensions exceed limit");goto cleanup;}if(!FlushFileBuffers(fhnd)){message("Could not finish PNG safely");goto cleanup;}CloseHandle(fhnd);fhnd=INVALID_HANDLE_VALUE;
 if(!MoveFileExW(frame,target,MOVEFILE_WRITE_THROUGH)){DWORD err=GetLastError();message(err==ERROR_FILE_EXISTS||err==ERROR_ALREADY_EXISTS?"That name already exists - choose another":"Cannot publish PNG without overwrite");goto cleanup;}
 rc=0;snprintf(status,sizeof status,"Saved PNG %u x %u - no subtitles",pw,ph);
 cleanup:if(fhnd!=INVALID_HANDLE_VALUE)CloseHandle(fhnd);if(created){if(shnd!=INVALID_HANDLE_VALUE){DeleteFileW(frame);CloseHandle(shnd);}RemoveDirectoryW(stage);}if(sd)LocalFree(sd);if(u)free(u);if(dhnd!=INVALID_HANDLE_VALUE)CloseHandle(dhnd);return rc;
}
#else
int bv_export_supported(void){return 0;}
int bv_export_png(const char*path){(void)path;message("Safe PNG export is not available on this platform");return -1;}
#endif
/* Test helper: dispatch ASCII fixture path segments through the same SDL text-input event route. */
int bv_inject_text(const char*value){if(!value)return -1;size_t n=strlen(value);if(n>4095)return -1;
 for(size_t off=0;off<n;){SDL_Event event={0};event.type=SDL_TEXTINPUT;size_t take=n-off;if(take>sizeof event.text.text-1)take=sizeof event.text.text-1;
 memcpy(event.text.text,value+off,take);event.text.text[take]=0;if(SDL_PushEvent(&event)<=0)return -1;off+=take;}return 0;}
int bv_capture(const char*p){int w,h;SDL_GetRendererOutputSize(renderer,&w,&h);SDL_Surface*s=SDL_CreateRGBSurfaceWithFormat(0,w,h,32,SDL_PIXELFORMAT_ARGB8888);if(!s)return -1;int rc=SDL_RenderReadPixels(renderer,NULL,SDL_PIXELFORMAT_ARGB8888,s->pixels,s->pitch);if(!rc)rc=SDL_SaveBMP(s,p);SDL_FreeSurface(s);return rc;}
/* Small ABI wrapper for audio filters; profiles are authored in Blood. */
int bv_filter(const char*filter){return mpv_set_property_string(mp,"af",filter);}
int bv_set_string(const char*p,const char*v){return mpv_set_property_string(mp,p,v);}
void bv_step(void){const char*cmd[]={"frame-step",NULL};mpv_command_async(mp,2,cmd);}
/* Native primitive: rounded solid rectangle, no application policy. */
void bv_round(int x,int y,int w,int h,int r,uint32_t c){bvui_round(renderer,x,y,w,h,r,c,255);}
void bv_pill(int x,int y,int w,int h,uint32_t c){if(w<=0||h<=0)return;if(w<=h){bv_round(x,y,w,h,h/2,c);return;}int r=h/2;bv_rect(x+r,y,w-2*r,h,c);bv_round(x,y,h,h,r,c);bv_round(x+w-h,y,h,h,r,c);}
void bv_glyph(int id,int cx,int cy,int size,uint32_t c){bvui_glyph(renderer,id,cx,cy,size,c);if(id==2||id==3)draw_seek_number(cx,cy,c);}

int bv_clip(void){char*p=SDL_GetClipboardText();if(!p)return 0;snprintf(event_text,sizeof event_text,"%s",p);SDL_free(p);return (int)strlen(event_text);}
int bv_audio_file(const char*name){ /* testing only; set before loading media */
 if(!name||file_info(name,NULL,NULL,NULL)==0||strlen(name)>=sizeof audio_output)return -1;snprintf(audio_output,sizeof audio_output,"%s",name);return 0;
}
void bv_clip_rect(int x,int y,int w,int h){SDL_Rect r={x,y,w,h};SDL_RenderSetClipRect(renderer,&r);}
void bv_unclip(void){SDL_RenderSetClipRect(renderer,NULL);}
/* Optional native Linux file chooser. If no graphical GTK backend is available,
   let the Blood UI present its explicit local-path fallback. No shell helper. */
static int choose_local(int subtitle){
#ifndef _WIN32
 const char *driver=SDL_GetCurrentVideoDriver();if(!driver||(!strcmp(driver,"dummy"))||(!strcmp(driver,"offscreen")))return -2;
 static void* gtk; if(!gtk)gtk=dlopen("libgtk-3.so.0",RTLD_LAZY|RTLD_LOCAL); if(!gtk)return -2;
 int(*init)(int*,char***)=dlsym(gtk,"gtk_init_check");void*(*make)(const char*,void*,int,const char*,const char*)=dlsym(gtk,"gtk_file_chooser_native_new");int(*run)(void*)=dlsym(gtk,"gtk_native_dialog_run");char*(*name)(void*)=dlsym(gtk,"gtk_file_chooser_get_filename");void(*local)(void*,int)=dlsym(gtk,"gtk_file_chooser_set_local_only");void(*destroy)(void*)=dlsym(gtk,"gtk_native_dialog_destroy");void(*unref)(void*)=dlsym(gtk,"g_object_unref");void(*release)(void*)=dlsym(gtk,"g_free");
 if(!init||!make||!run||!name||!local||!destroy||!unref||!release||!init(NULL,NULL))return -2;
 void *d=make(subtitle?(ui_language==1?"Выбрать субтитры":ui_language==2?"Elegir subtítulos":"Choose a local subtitle"):(ui_language==1?"Открыть файл":ui_language==2?"Abrir archivo":"Open media"),NULL,0,ui_language==1?"Открыть":ui_language==2?"Abrir":"Open",ui_language==1?"Отмена":ui_language==2?"Cancelar":"Cancel");if(!d)return -2;local(d,1);int result=run(d);int rc=0;if(result==-3){char *p=name(d);if(p){if(strlen(p)<sizeof event_text){snprintf(event_text,sizeof event_text,"%s",p);rc=1;}release(p);}}destroy(d);unref(d);return rc;
#else
 const char*driver=SDL_GetCurrentVideoDriver();if(!driver||!strcmp(driver,"dummy")||!strcmp(driver,"offscreen"))return -2;
 wchar_t name[32768]={0};OPENFILENAMEW dialog={0};dialog.lStructSize=sizeof dialog;dialog.lpstrFile=name;dialog.nMaxFile=32768;
 dialog.lpstrTitle=subtitle?(ui_language==1?L"Выбрать субтитры":ui_language==2?L"Elegir subtítulos":L"Choose a local subtitle"):(ui_language==1?L"Открыть файл":ui_language==2?L"Abrir archivo":L"Open local media");
 #define BV_VID L"*.mp4;*.mkv;*.webm;*.avi;*.mov;*.ts;*.ogv;*.flv;*.m4v;*.mpg;*.mpeg;*.wmv;*.m2ts;*.vob;*.gif;*.apng;*.png"
 #define BV_AUD L"*.mp3;*.wav;*.flac;*.m4a;*.aac;*.ogg;*.opus;*.wma;*.aiff"
 #define BV_SUB L"*.srt;*.ass;*.ssa;*.vtt"
 if(subtitle){dialog.lpstrFilter=ui_language==1?L"Субтитры\0" BV_SUB L"\0Все файлы\0*.*\0\0":ui_language==2?L"Subtítulos\0" BV_SUB L"\0Todos los archivos\0*.*\0\0":L"Subtitle files\0" BV_SUB L"\0All files\0*.*\0\0";}
 else{dialog.lpstrFilter=ui_language==1?L"Медиафайлы\0" BV_VID L";" BV_AUD L"\0Видео и анимация\0" BV_VID L"\0Аудио\0" BV_AUD L"\0Все файлы\0*.*\0\0":ui_language==2?L"Archivos multimedia\0" BV_VID L";" BV_AUD L"\0Vídeo y animación\0" BV_VID L"\0Audio\0" BV_AUD L"\0Todos los archivos\0*.*\0\0":L"Media files\0" BV_VID L";" BV_AUD L"\0Video and animation\0" BV_VID L"\0Audio files\0" BV_AUD L"\0All files\0*.*\0\0";}
 #undef BV_VID
 #undef BV_AUD
 #undef BV_SUB
 dialog.Flags=OFN_EXPLORER|OFN_FILEMUSTEXIST|OFN_PATHMUSTEXIST|OFN_NOCHANGEDIR|OFN_DONTADDTORECENT;
 SDL_SysWMinfo info;SDL_VERSION(&info.version);if(SDL_GetWindowWMInfo(window,&info)&&info.subsystem==SDL_SYSWM_WINDOWS)dialog.hwndOwner=info.info.win.window;
 if(!GetOpenFileNameW(&dialog))return CommDlgExtendedError()?-2:0;
 char *p=utf8_alloc(name);if(!p)return -2;snprintf(event_text,sizeof event_text,"%s",p);free(p);return 1;
#endif
}
int bv_choose(void){return choose_local(0);}
int bv_choose_sub(void){return choose_local(1);}
int bv_choose_export(void){
#ifdef _WIN32
 const char *driver=SDL_GetCurrentVideoDriver();if(!driver||!strcmp(driver,"dummy")||!strcmp(driver,"offscreen"))return -2;
 wchar_t name[32768]=L"frame.png";OPENFILENAMEW dialog={0};dialog.lStructSize=sizeof dialog;dialog.lpstrFile=name;dialog.nMaxFile=32768;dialog.lpstrTitle=ui_language==1?L"Сохранить кадр":ui_language==2?L"Guardar fotograma":L"Save video frame";dialog.lpstrFilter=ui_language==1?L"Изображение PNG\0*.png\0\0":ui_language==2?L"Imagen PNG\0*.png\0\0":L"PNG image\0*.png\0\0";dialog.lpstrDefExt=L"png";dialog.Flags=OFN_EXPLORER|OFN_PATHMUSTEXIST|OFN_NOCHANGEDIR|OFN_DONTADDTORECENT;
 SDL_SysWMinfo info;SDL_VERSION(&info.version);if(SDL_GetWindowWMInfo(window,&info)&&info.subsystem==SDL_SYSWM_WINDOWS)dialog.hwndOwner=info.info.win.window;
 if(!GetSaveFileNameW(&dialog))return CommDlgExtendedError()?-2:0;
 char *p=utf8_alloc(name);if(!p)return -2;snprintf(event_text,sizeof event_text,"%s",p);free(p);return 1;
#else
 return -2;
#endif
}
int bv_decode_supported(void){
#ifdef _WIN32
 return 1;
#else
 return 0;
#endif
}
int bv_decode_mode(void){char *p=mpv_get_property_string(mp,"hwdec");int mode=p&&strcmp(p,"no")&&*p;if(p)mpv_free(p);return mode;}
int bv_decode_set(int mode){if(!bv_decode_supported()||mode<0||mode>1)return -1;int rc=mpv_set_property_string(mp,"hwdec",mode?"auto-copy":"no");if(rc<0)message("Decoder setting unavailable");return rc;}
void bv_prop_text(const char*property){struct observed*o=find_prop(property);if(o&&o->valid&&o->format==MPV_FORMAT_STRING){snprintf(prop_text,sizeof prop_text,"%s",o->text);return;}char*s=mpv_get_property_string(mp,property);snprintf(prop_text,sizeof prop_text,"%s",s?s:"");if(s)mpv_free(s);}
int bv_meta(uint64_t *size,int64_t *modified){return local_path[0]?file_info(local_path,NULL,size,modified):-1;}
int bv_seek(double seconds){if(!isfinite(seconds)||seconds<0)return -1;char value[64];snprintf(value,sizeof value,"%.6f",seconds);const char*cmd[]={"seek",value,"absolute+exact",NULL};return mpv_command_async(mp,4,cmd);}
/* Query/capture test events only used by explicit --verify-ui entry. */
int bv_inject(int kind,int x,int y){SDL_Event ev={0};if(kind==3){ev.type=SDL_MOUSEBUTTONDOWN;ev.button.button=SDL_BUTTON_LEFT;ev.button.x=x;ev.button.y=y;}else if(kind==4){ev.type=SDL_KEYDOWN;ev.key.keysym.sym=x;ev.key.keysym.mod=y;}else if(kind==8){ev.type=SDL_MOUSEBUTTONUP;ev.button.button=SDL_BUTTON_LEFT;ev.button.x=x;ev.button.y=y;}else if(kind==9){ev.type=SDL_MOUSEMOTION;ev.motion.x=x;ev.motion.y=y;}else return -1;return SDL_PushEvent(&ev);}
int bv_validate(const char*path){char*p=NULL;if(!path||prohibited_playlist(path)||file_info(path,&p,NULL,NULL)<0)return -1;int ok=!prohibited_playlist(p)&&strlen(p)<sizeof event_text;if(ok)snprintf(event_text,sizeof event_text,"%s",p);free(p);return ok?0:-1;}
int bv_is_full(void){return full;}
/* Drawing primitives: no app-specific layout, device-independent coordinates. */
void bv_line(int x1,int y1,int x2,int y2,uint32_t c,int thick){SDL_Color z=color(c);SDL_SetRenderDrawColor(renderer,z.r,z.g,z.b,255);for(int i=0;i<thick;i++)SDL_RenderDrawLine(renderer,x1+i-thick/2,y1,x2+i-thick/2,y2);}
void bv_triangle(int x1,int y1,int x2,int y2,int x3,int y3,uint32_t c){SDL_Color z=color(c);SDL_Vertex v[3]={{{x1,y1},z,{0,0}},{{x2,y2},z,{0,0}},{{x3,y3},z,{0,0}}};SDL_RenderGeometry(renderer,NULL,v,3,NULL,0);}
void bv_round_alpha(int x,int y,int w,int h,int r,uint32_t c,int alpha){if(r==0){SDL_Color z=color(c);SDL_SetRenderDrawBlendMode(renderer,SDL_BLENDMODE_BLEND);SDL_SetRenderDrawColor(renderer,z.r,z.g,z.b,(uint8_t)alpha);SDL_Rect d={x,y,w,h};SDL_RenderFillRect(renderer,&d);SDL_SetRenderDrawBlendMode(renderer,SDL_BLENDMODE_NONE);return;}bvui_round(renderer,x,y,w,h,r,c,alpha);}

int bv_text_width(const char*s,int font){int w=0,h=0;if(!s||font<0||font>=BV_FONT_COUNT)return 0;font=numeric_style(s,font);if(font>=5)w=numeric_width(s,font);else TTF_SizeUTF8(fonts[font],s,&w,&h);return (int)roundf(w/dpi_scale);}
void bv_resize(int w,int h){SDL_SetWindowSize(window,w,h);}
#ifndef _WIN32
#include <unistd.h>
#endif
int bv_history_supported(void){return 1;}
#ifdef _WIN32
/* History is local, opt-in and bounded. Windows uses a protected owner+SYSTEM ACL,
 * no reparse components, handle validation and same-directory atomic replacement. */
static TOKEN_USER *history_user(void){HANDLE token=NULL;DWORD len=0;TOKEN_USER *u=NULL;if(!OpenProcessToken(GetCurrentProcess(),TOKEN_QUERY,&token))return NULL;GetTokenInformation(token,TokenUser,NULL,0,&len);if(len){u=malloc(len);if(u&&!GetTokenInformation(token,TokenUser,u,len,&len)){free(u);u=NULL;}}CloseHandle(token);return u;}
static PSECURITY_DESCRIPTOR history_sd(PSID sid,int directory){LPWSTR str=NULL;PSECURITY_DESCRIPTOR sd=NULL;wchar_t text[1024];if(!ConvertSidToStringSidW(sid,&str))return NULL;int n=swprintf(text,1024,directory?L"O:%lsD:P(A;OICI;FA;;;%ls)(A;OICI;FA;;;SY)":L"O:%lsD:P(A;;FA;;;%ls)(A;;FA;;;SY)",str,str);LocalFree(str);if(n>0)ConvertStringSecurityDescriptorToSecurityDescriptorW(text,SDDL_REVISION_1,&sd,NULL);return sd;}
static int history_acl(HANDLE h,PSID user,int directory){PSID owner=NULL;PACL acl=NULL;PSECURITY_DESCRIPTOR sd=NULL;int ok=0;SECURITY_DESCRIPTOR_CONTROL control=0;DWORD rev=0;DWORD err=GetSecurityInfo(h,SE_FILE_OBJECT,OWNER_SECURITY_INFORMATION|DACL_SECURITY_INFORMATION,&owner,NULL,&acl,NULL,&sd);if(err!=ERROR_SUCCESS||!sd||!owner||!IsValidSid(owner)||!EqualSid(owner,user)||!acl||!IsValidAcl(acl))goto done;if(!GetSecurityDescriptorControl(sd,&control,&rev)||(directory&&!(control&SE_DACL_PROTECTED)))goto done;for(DWORD i=0;i<acl->AceCount;i++){void *p=NULL;if(!GetAce(acl,i,&p)||!p)goto done;ACE_HEADER *h=(ACE_HEADER*)p;if(h->AceType!=ACCESS_ALLOWED_ACE_TYPE)goto done;ACCESS_ALLOWED_ACE *a=(ACCESS_ALLOWED_ACE*)p;PSID q=(PSID)&a->SidStart;if(!IsValidSid(q)||(!EqualSid(q,user)&&!IsWellKnownSid(q,WinLocalSystemSid)))goto done;}ok=1;done:if(sd)LocalFree(sd);return ok;}
static int history_error;static HANDLE history_dir(const char *path,int create,wchar_t full[32768],TOKEN_USER **user){history_error=1;*user=NULL;if(!path||!*path||strlen(path)>=32768)return INVALID_HANDLE_VALUE;wchar_t raw[32768];history_error=2;if(!MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,path,-1,raw,32768))return INVALID_HANDLE_VALUE;history_error=3;DWORD n=GetFullPathNameW(raw,32768,full,NULL);if(n<4||n>=32000||full[n-1]==L'\\'||full[n-1]==L'/'||!local_drive(full)||!no_reparse_ancestors(full))return INVALID_HANDLE_VALUE;history_error=4;TOKEN_USER *u=history_user();if(!u)return INVALID_HANDLE_VALUE;history_error=5;DWORD a=GetFileAttributesW(full);if(a==INVALID_FILE_ATTRIBUTES&&create){history_error=6;PSECURITY_DESCRIPTOR sd=history_sd(u->User.Sid,1);if(!sd){free(u);return INVALID_HANDLE_VALUE;}SECURITY_ATTRIBUTES sa={sizeof sa,sd,FALSE};history_error=7;BOOL made=CreateDirectoryW(full,&sa);DWORD err=GetLastError();LocalFree(sd);if(!made&&err!=ERROR_ALREADY_EXISTS){free(u);SetLastError(err);return INVALID_HANDLE_VALUE;}a=GetFileAttributesW(full);}history_error=8;if(a==INVALID_FILE_ATTRIBUTES||!(a&FILE_ATTRIBUTE_DIRECTORY)||(a&FILE_ATTRIBUTE_REPARSE_POINT)){free(u);return INVALID_HANDLE_VALUE;}history_error=9;HANDLE h=CreateFileW(full,READ_CONTROL|FILE_READ_ATTRIBUTES,FILE_SHARE_READ|FILE_SHARE_WRITE,NULL,OPEN_EXISTING,FILE_FLAG_BACKUP_SEMANTICS|FILE_FLAG_OPEN_REPARSE_POINT,NULL);if(h==INVALID_HANDLE_VALUE){free(u);return h;}BY_HANDLE_FILE_INFORMATION b;history_error=10;if(!GetFileInformationByHandle(h,&b)||!(b.dwFileAttributes&FILE_ATTRIBUTE_DIRECTORY)||(b.dwFileAttributes&FILE_ATTRIBUTE_REPARSE_POINT)||!history_acl(h,u->User.Sid,1)){CloseHandle(h);free(u);return INVALID_HANDLE_VALUE;}*user=u;return h;}
static int history_child(const wchar_t *root,const wchar_t *name,wchar_t p[32768]){return swprintf(p,32768,L"%ls\\%ls",root,name)>0;}
static HANDLE history_file(const wchar_t *p,PSID user,int *missing){*missing=0;HANDLE h=CreateFileW(p,GENERIC_READ|READ_CONTROL,FILE_SHARE_READ,NULL,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,NULL);if(h==INVALID_HANDLE_VALUE){*missing=GetLastError()==ERROR_FILE_NOT_FOUND;return h;}BY_HANDLE_FILE_INFORMATION b;if(!GetFileInformationByHandle(h,&b)||(b.dwFileAttributes&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT))||b.nNumberOfLinks!=1||!history_acl(h,user,0)){CloseHandle(h);return INVALID_HANDLE_VALUE;}return h;}
int bv_history_backend(void){return 1;}
static int private_read_named(const char *path,const wchar_t *leaf_name,uint8_t *out,size_t cap){if(!out||cap<1)return -1;wchar_t root[32768],p[32768];TOKEN_USER *u=NULL;HANDLE d=history_dir(path,0,root,&u);if(d==INVALID_HANDLE_VALUE)return -1;int rc=-1,missing=0;if(history_child(root,leaf_name,p)){HANDLE f=history_file(p,u->User.Sid,&missing);if(f!=INVALID_HANDLE_VALUE){LARGE_INTEGER sz;DWORD actual=0;if(GetFileSizeEx(f,&sz)&&sz.QuadPart>0&&sz.QuadPart<=262144&&(uint64_t)sz.QuadPart<cap&&ReadFile(f,out,(DWORD)sz.QuadPart,&actual,NULL)&&actual==(DWORD)sz.QuadPart)rc=(int)actual;CloseHandle(f);}}CloseHandle(d);free(u);return rc;}
static int private_write_named(const char *path,const wchar_t *leaf_name,const char *encoded){if(!encoded)return -1;size_t len=strlen(encoded);if(!len||len>262144)return -1;wchar_t root[32768],target[32768],temp[32768],name[128];TOKEN_USER *u=NULL;HANDLE d=history_dir(path,1,root,&u);if(d==INVALID_HANDLE_VALUE){snprintf(status,sizeof status,"History directory check %d (Windows %lu)",history_error,(unsigned long)GetLastError());return -1;}int rc=-1,missing=0,created=0;HANDLE f=INVALID_HANDLE_VALUE;PSECURITY_DESCRIPTOR sd=NULL;if(!history_child(root,leaf_name,target))goto done;HANDLE old=history_file(target,u->User.Sid,&missing);if(old==INVALID_HANDLE_VALUE&&!missing)goto done;if(old!=INVALID_HANDLE_VALUE)CloseHandle(old);sd=history_sd(u->User.Sid,0);if(!sd)goto done;SECURITY_ATTRIBUTES sa={sizeof sa,sd,FALSE};for(int i=0;i<16;i++){if(swprintf(name,128,L".resume-%lu-%llu-%d.tmp",(unsigned long)GetCurrentProcessId(),(unsigned long long)GetTickCount64(),i)<=0||!history_child(root,name,temp))goto done;f=CreateFileW(temp,GENERIC_WRITE,0,&sa,CREATE_NEW,FILE_ATTRIBUTE_NORMAL|FILE_FLAG_OPEN_REPARSE_POINT,NULL);if(f!=INVALID_HANDLE_VALUE){created=1;break;}if(GetLastError()!=ERROR_FILE_EXISTS&&GetLastError()!=ERROR_ALREADY_EXISTS)goto done;}if(!created)goto done;DWORD written=0;BOOL ok=WriteFile(f,encoded,(DWORD)len,&written,NULL)&&written==len&&FlushFileBuffers(f);CloseHandle(f);f=INVALID_HANDLE_VALUE;if(!ok)goto done;int missing2=0;old=history_file(target,u->User.Sid,&missing2);if(old==INVALID_HANDLE_VALUE&&!missing2)goto done;if(old!=INVALID_HANDLE_VALUE)CloseHandle(old);if(!MoveFileExW(temp,target,MOVEFILE_WRITE_THROUGH|(missing2?0:MOVEFILE_REPLACE_EXISTING)))goto done;created=0;rc=0;done:if(f!=INVALID_HANDLE_VALUE)CloseHandle(f);if(created)DeleteFileW(temp);if(sd)LocalFree(sd);CloseHandle(d);free(u);return rc;}
int bv_history_read(const char *path,uint8_t *out,size_t cap){return private_read_named(path,L"resume.json",out,cap);}
int bv_history_write(const char *path,const char *encoded){return private_write_named(path,L"resume.json",encoded);}
/* A one-character preference is stored independently of opt-in playback history. */
static char locale_test_root[32768];
static int language_system(void){wchar_t locale[LOCALE_NAME_MAX_LENGTH]={0};if(GetUserDefaultLocaleName(locale,LOCALE_NAME_MAX_LENGTH)){if((locale[0]==L'r'||locale[0]==L'R')&&(locale[1]==L'u'||locale[1]==L'U'))return 1;if((locale[0]==L'e'||locale[0]==L'E')&&(locale[1]==L's'||locale[1]==L'S'))return 2;}return 0;}
static int language_effective(int pref){return pref==0?language_system():pref-1;}
static int language_root(char out[32768]){if(locale_test_root[0]){snprintf(out,32768,"%s",locale_test_root);return 1;}wchar_t base[32768],root[32768];DWORD n=GetEnvironmentVariableW(L"LOCALAPPDATA",base,32768);if(!n||n>32000||swprintf(root,32768,L"%ls\\bloodvi",base)<=0)return 0;char *utf=utf8_alloc(root);if(!utf)return 0;snprintf(out,32768,"%s",utf);free(utf);return 1;}
static void language_reload(void){char root[32768];uint8_t v[8]={0};ui_preference=0;if(language_root(root)&&private_read_named(root,L"language.txt",v,sizeof v)==1&&v[0]>='0'&&v[0]<='3')ui_preference=v[0]-'0';ui_language=language_effective(ui_preference);}
static void lang_init(int headless){if(headless){ui_preference=1;ui_language=0;const char *v=getenv("BLOODVI_TEST_LANGUAGE");if(v&&!strcmp(v,"ru")){ui_preference=2;ui_language=1;}else if(v&&!strcmp(v,"es")){ui_preference=3;ui_language=2;}return;}language_reload();}
int bv_language(void){return ui_language;}
int bv_language_pref(void){return ui_preference;}
int bv_language_set(int pref){if(pref<0||pref>3)return -1;char root[32768],v[2]={(char)('0'+pref),0};if(!language_root(root)||private_write_named(root,L"language.txt",v)!=0){message("Could not save language preference");return -1;}ui_preference=pref;ui_language=language_effective(pref);return 0;}
int bv_language_test_root(const char *root){if(!root||!*root||strlen(root)>=sizeof locale_test_root)return -1;snprintf(locale_test_root,sizeof locale_test_root,"%s",root);language_reload();return 0;}
#else
int bv_history_backend(void){return 0;}
int bv_history_read(const char *path,uint8_t *out,size_t cap){(void)path;(void)out;(void)cap;return -1;}
int bv_history_write(const char *path,const char *encoded){(void)path;(void)encoded;return -1;}
static void lang_init(int headless){const char *v=getenv(headless?"BLOODVI_TEST_LANGUAGE":"LANG");ui_preference=0;ui_language=v&&!strncmp(v,"ru",2)?1:v&&!strncmp(v,"es",2)?2:0;}
int bv_language(void){return ui_language;}
int bv_language_pref(void){return ui_preference;}
int bv_language_set(int pref){if(pref<0||pref>3)return -1;ui_preference=pref;if(pref==0)lang_init(0);else ui_language=pref-1;return 0;}
int bv_language_test_root(const char *root){(void)root;return -1;}
#endif
int bv_private_dir(const char*path,int enforce){
#ifndef _WIN32
 struct stat st;if(!path||lstat(path,&st)||!S_ISDIR(st.st_mode)||st.st_uid!=getuid())return -1;if((st.st_mode&077)!=0){if(!enforce||chmod(path,0700))return -1;}return 0;
#else
 (void)path;(void)enforce;return -1;
#endif
}
int bv_inject_drop(const char*path){SDL_Event event={0};event.type=SDL_DROPFILE;event.drop.file=SDL_strdup(path);if(!event.drop.file)return -1;int rc=SDL_PushEvent(&event);if(rc<=0)SDL_free(event.drop.file);return rc;}
int bv_set_int(const char*property,int64_t value){return mpv_set_property(mp,property,MPV_FORMAT_INT64,&value);}
int bv_ab_loop(void){const char*cmd[]={"ab-loop",NULL};return mpv_command_async(mp,5,cmd);}
int bv_backstep(void){const char*cmd[]={"frame-back-step",NULL};return mpv_command_async(mp,6,cmd);}

void bv_canvas(int x,int y,int w,int h){bvui_canvas(renderer,x,y,w,h);}
/* Track metadata copied from official mpv node API, bounded to 96 records. */
#define BV_TRACK_LIMIT 96
struct bv_track{int kind;int64_t id;uint32_t flags;int64_t channels;char lang[48],title[192],codec[64];};
static struct bv_track tracks[BV_TRACK_LIMIT];static int tracks_n,tracks_more;
static mpv_node* nf(mpv_node*n,const char*k){if(!n||n->format!=MPV_FORMAT_NODE_MAP||!n->u.list)return NULL;for(int i=0;i<n->u.list->num;i++)if(n->u.list->keys[i]&&!strcmp(n->u.list->keys[i],k))return &n->u.list->values[i];return NULL;}
static const char* ns(mpv_node*n,const char*k){mpv_node*v=nf(n,k);return v&&v->format==MPV_FORMAT_STRING&&v->u.string?v->u.string:"";}
static int64_t ni(mpv_node*n,const char*k){mpv_node*v=nf(n,k);return v&&v->format==MPV_FORMAT_INT64?v->u.int64:0;}
static int nb(mpv_node*n,const char*k){mpv_node*v=nf(n,k);return v&&v->format==MPV_FORMAT_FLAG&&v->u.flag;}
static void clean_text(char*out,size_t cap,const char*in){size_t n=0;if(!in){out[0]=0;return;}for(;*in&&n+1<cap;in++){unsigned char c=(unsigned char)*in;if(c<32||c==127){if(c=='\t'||c=='\n')out[n++]=' ';}else out[n++]=(char)c;}if(n&&*in){size_t k=n;while(k>0&&((unsigned char)out[k-1]&0xc0)==0x80)k--;if(k>0){unsigned char lead=(unsigned char)out[k-1];size_t need=lead>=0xf0?4:lead>=0xe0?3:lead>=0xc0?2:1;if(n-(k-1)<need)n=k-1;}}out[n]=0;}
int bv_track_refresh(void){tracks_n=tracks_more=0;mpv_node root={0};int rc=mpv_get_property(mp,"track-list",MPV_FORMAT_NODE,&root);if(rc<0)return rc;if(root.format!=MPV_FORMAT_NODE_ARRAY||!root.u.list){mpv_free_node_contents(&root);return -1;}for(int i=0;i<root.u.list->num;i++){mpv_node*t=&root.u.list->values[i];const char*type=ns(t,"type");int kind=!strcmp(type,"audio")?1:!strcmp(type,"sub")?2:!strcmp(type,"video")?3:0;int64_t id=ni(t,"id");if(!kind||id<1)continue;if(tracks_n>=BV_TRACK_LIMIT){tracks_more++;continue;}struct bv_track*d=&tracks[tracks_n++];memset(d,0,sizeof*d);d->kind=kind;d->id=id;d->flags=(nb(t,"selected")?1:0)|(nb(t,"external")?2:0)|(nb(t,"default")?4:0)|(nb(t,"forced")?8:0);d->channels=ni(t,"demux-channel-count");clean_text(d->lang,sizeof d->lang,ns(t,"lang"));clean_text(d->title,sizeof d->title,ns(t,"title"));clean_text(d->codec,sizeof d->codec,ns(t,"codec"));}mpv_free_node_contents(&root);return tracks_n;}
int bv_track_more(void){return tracks_more;}
int bv_track_kind(int i){return i>=0&&i<tracks_n?tracks[i].kind:0;}
int64_t bv_track_id(int i){return i>=0&&i<tracks_n?tracks[i].id:0;}
uint32_t bv_track_flags(int i){return i>=0&&i<tracks_n?tracks[i].flags:0;}
int64_t bv_track_channels(int i){return i>=0&&i<tracks_n?tracks[i].channels:0;}
void bv_track_text(int i,int field){if(i<0||i>=tracks_n){prop_text[0]=0;return;}const char*v=field==0?tracks[i].lang:field==1?tracks[i].title:tracks[i].codec;snprintf(prop_text,sizeof prop_text,"%s",v);}
int bv_select_track(int kind,int64_t id){if(kind!=1&&kind!=2)return -1;const char*prop=kind==1?"aid":"sid";if(id==0)return mpv_set_property_string(mp,prop,"no");if(id<1)return -1;for(int i=0;i<tracks_n;i++)if(tracks[i].kind==kind&&tracks[i].id==id)return mpv_set_property(mp,prop,MPV_FORMAT_INT64,&id);return -1;}
static int sub_extension(const char*path){const char*e=strrchr(path,'.');return e&&(!strcasecmp(e,".srt")||!strcasecmp(e,".ass")||!strcasecmp(e,".ssa")||!strcasecmp(e,".vtt"));}
int bv_add_subtitle(const char*path){if(!loaded){message("Open a video before adding subtitles");return -1;}if(!path||!sub_extension(path)){message("Choose a local SRT, ASS, SSA or VTT subtitle");return -1;}char*fullpath=NULL;uint64_t file_size=0;if(file_info(path,&fullpath,&file_size,NULL)<0){message("Subtitle file not found");return -1;}if(file_size==0||file_size>4*1024*1024||!sub_extension(fullpath)){free(fullpath);message("Subtitle must be a regular text file (up to 4 MiB)");return -1;}const char*commands[]={"sub-add",fullpath,"cached",NULL};int rc=mpv_command_async(mp,7,commands);free(fullpath);if(rc<0)playback_error(rc);else message("Loading local subtitle…");return rc;}
