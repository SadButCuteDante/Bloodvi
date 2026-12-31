#ifndef BLOODVI_UI_PRIMITIVES_H
#define BLOODVI_UI_PRIMITIVES_H
#include <SDL2/SDL.h>
#include <stdint.h>
void bvui_round(SDL_Renderer *renderer,int x,int y,int w,int h,int radius,uint32_t color,int alpha);
void bvui_glyph(SDL_Renderer *renderer,int glyph,int cx,int cy,int size,uint32_t color);
void bvui_clear(void);
void bvui_canvas(SDL_Renderer *renderer,int x,int y,int w,int h);
void bvui_scale(float scale);
#endif
