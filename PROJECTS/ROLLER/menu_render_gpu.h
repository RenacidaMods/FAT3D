#ifndef MENU_RENDER_GPU_H
#define MENU_RENDER_GPU_H

#include <SDL3/SDL.h>
#include "types.h"
#include "func3.h"
#include "menu_render.h"

typedef struct MenuRendererGPU MenuRendererGPU;

typedef struct {
    SDL_GPUTexture *texture;
    int width;
    int height;
    /* FAT3D: the glyph's ink box (first and last non-transparent column and
     * row), so the modern menu font can sit exactly where each 1995 letter did.
     * inkR < inkL means the block is empty. */
    short inkL, inkT, inkR, inkB;
    bool outlined;   /* FAT3D: has a dark outline (the big menu font) */
    /* FAT3D: "Sharp menu pictures" version (menu_art.c), drawn in the same
     * place with soft edges; NULL if the block isn't one of those pictures. */
    SDL_GPUTexture *sharp;
} MenuTexture;

// Lifecycle
MenuRendererGPU *menu_render_gpu_create(SDL_GPUDevice *device, SDL_Window *window);
void menu_render_gpu_destroy(MenuRendererGPU *renderer);

// Asset conversion
int menu_render_gpu_load_blocks(MenuRendererGPU *renderer, int slot,
                            tBlockHeader *blocks, const tColor *palette,
                            uint32 blocksBytes);
void menu_render_gpu_free_blocks(MenuRendererGPU *renderer, int slot);

// Frame lifecycle
void menu_render_gpu_begin_frame(MenuRendererGPU *renderer);
void menu_render_gpu_end_frame(MenuRendererGPU *renderer);

// Draw layer control
void menu_render_gpu_set_layer(MenuRendererGPU *renderer, MenuDrawLayer layer);

// Draw calls (between begin_frame / end_frame)
void menu_render_gpu_background(MenuRendererGPU *renderer, int slot);
// Replace slot's background with an HD image file (any size, drawn filtered
// over the full screen). Returns 1 if loaded, 0 if absent or unreadable.
int menu_render_gpu_replace_background(MenuRendererGPU *renderer, int slot, const char *path);
void menu_render_gpu_sprite(MenuRendererGPU *renderer, int slot, int blockIdx,
                        int x, int y, int transparentColorIndex,
                        const tColor *palette);
void menu_render_gpu_box(MenuRendererGPU *renderer, int x, int y, int width,
                         int height, uint8 colorIndex, const tColor *palette);
void menu_render_gpu_fill(MenuRendererGPU *renderer, int x, int y, int width,
                          int height, uint8 colorIndex, const tColor *palette);

/* FAT3D: modern menu font. font_ready: the setting is on and the letters
 * loaded. font_char: the modern letter for character c of a 1995 font (bold:
 * the big condensed set), or 0 to keep the 1995 one. present_picture: shows a
 * 640x400 indexed picture with the letters picture_text listed on top. */
bool menu_render_gpu_font_ready(MenuRendererGPU *renderer);
char menu_render_gpu_font_char(bool bBold, const char *mappingTable, char c);
bool menu_render_gpu_present_picture(MenuRendererGPU *renderer, const uint8 *indexed,
                                     const tColor *palette);

// Fade system
void menu_render_gpu_begin_fade(MenuRendererGPU *renderer, int direction, int durationFrames);
int menu_render_gpu_fade_active(MenuRendererGPU *renderer);

// Text rendering
void menu_render_gpu_text(MenuRendererGPU *renderer, int fontSlot, const char *text,
                      const char *mappingTable, int *charVOffsets,
                      int x, int y, uint8 colorReplace, int alignment,
                      const tColor *palette);
void menu_render_gpu_scaled_text(MenuRendererGPU *renderer, int fontSlot,
                             const char *text, const char *mappingTable,
                             int *charVOffsets, int x, int y,
                             uint8 colorReplace, unsigned int alignment,
                             int clipLeft, int clipRight,
                             const tColor *palette);

// 3D mesh previews
void menu_render_gpu_load_car_mesh(MenuRendererGPU *renderer, int carIdx, const tColor *palette);
void menu_render_gpu_free_car_mesh(MenuRendererGPU *renderer);
// FAT3D: frees the small 3D cars of the results tables (picture_text_end).
void menu_render_gpu_free_small_cars(MenuRendererGPU *renderer);

/* FAT3D: "Sharp menu pictures" for a whole-screen animation shown with
 * menu_render_gpu_present_picture (the championship winner): every frame
 * (w x h, one after another) smoothed and uploaded once; then the frame to
 * show instead of the 1995 picture, -1 for none. */
#define SHARP_FRAMES_MAX 16
bool menu_render_gpu_make_sharp_frames(MenuRendererGPU *renderer, const uint8 *frames, int count,
                                       int w, int h, const tColor *pal);
void menu_render_gpu_show_sharp_frame(MenuRendererGPU *renderer, int frame);
bool menu_render_gpu_sharp_frame_active(MenuRendererGPU *renderer);
void menu_render_gpu_free_sharp_frames(MenuRendererGPU *renderer);
void menu_render_gpu_draw_car_preview(MenuRendererGPU *renderer, float angle, float distance,
                                  int carYaw,
                                  int destX, int destY, int destW, int destH);

void menu_render_gpu_load_track_mesh(MenuRendererGPU *renderer, const tColor *palette);
void menu_render_gpu_free_track_mesh(MenuRendererGPU *renderer);
void menu_render_gpu_draw_track_preview(MenuRendererGPU *renderer, float cameraZ,
                                    int elevation, int yaw,
                                    int destX, int destY, int destW, int destH);

#endif
