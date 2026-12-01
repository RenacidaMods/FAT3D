#ifndef MENU_RENDER_H
#define MENU_RENDER_H

#include <SDL3/SDL.h>
#include "types.h"
#include "func3.h"

typedef enum {
    MENU_RENDER_GPU,
    MENU_RENDER_SOFTWARE
} MenuRenderMode;

typedef enum {
    MENU_LAYER_BACKGROUND,  // behind 3D preview
    MENU_LAYER_PREVIEW,     // 3D preview (set automatically by draw_*_preview)
    MENU_LAYER_FOREGROUND   // on top of 3D preview
} MenuDrawLayer;

typedef struct MenuRenderer MenuRenderer;

// Lifecycle
MenuRenderer *menu_render_create(SDL_GPUDevice *device, SDL_Window *window);
void menu_render_destroy(MenuRenderer *renderer);

// Mode switching
void menu_render_set_mode(MenuRenderer *renderer, MenuRenderMode mode);
MenuRenderMode menu_render_get_mode(MenuRenderer *renderer);
MenuRenderMode menu_render_get_pending_mode(MenuRenderer *renderer);

// Asset conversion
// GPU menus with HD Textures on: replace the background just loaded into
// slot with ../hd_textures/menu/<name>.png when it exists.
void menu_render_set_hd_background(MenuRenderer *renderer, int slot, const char *name);
int menu_render_load_blocks(MenuRenderer *renderer, int slot,
                            tBlockHeader *blocks, const tColor *palette);

// Frame lifecycle
void menu_render_begin_frame(MenuRenderer *renderer);
void menu_render_end_frame(MenuRenderer *renderer);

// Draw layer control (GPU only; software backend ignores this)
void menu_render_set_layer(MenuRenderer *renderer, MenuDrawLayer layer);

// Draw calls (between begin_frame / end_frame)
void menu_render_background(MenuRenderer *renderer, int slot);
void menu_render_sprite(MenuRenderer *renderer, int slot, int blockIdx,
                        int x, int y, int transparentColorIndex,
                        const tColor *palette);
void menu_render_box(MenuRenderer *renderer, int x, int y, int width,
                     int height, uint8 colorIndex, const tColor *palette);
void menu_render_fill(MenuRenderer *renderer, int x, int y, int width,
                      int height, uint8 colorIndex, const tColor *palette);

/* FAT3D: screens drawn as one 640x400 picture with the modern menu font
 * (see picture_text.h). picture_ready: GPU menus in use and the modern font
 * on and loaded. present_picture: shows the picture through the GPU menu
 * renderer with picture_text's letters on top; 0 if the GPU menus are off. */
int menu_render_picture_ready(MenuRenderer *renderer);
/* FAT3D: "Sharp menu pictures" for the championship winner's animation:
 * smooth every frame once (w x h each, one after another), then say which
 * one is on screen; UpdateSDLWindow shows it while one is active. */
void menu_render_make_sharp_frames(MenuRenderer *renderer, const uint8 *frames, int count,
                                   int w, int h, const tColor *palette);
void menu_render_show_sharp_frame(MenuRenderer *renderer, int frame);
int menu_render_sharp_frame_active(MenuRenderer *renderer);
void menu_render_free_sharp_frames(MenuRenderer *renderer);
/* FAT3D: frees the small 3D cars of the results tables (called by picture_text_end). */
void menu_render_free_small_cars(MenuRenderer *renderer);
int menu_render_present_picture(MenuRenderer *renderer, const uint8 *indexed,
                                const tColor *palette);

// Fade system
void menu_render_begin_fade(MenuRenderer *renderer, int direction, int durationFrames);
int menu_render_fade_active(MenuRenderer *renderer);

// Text rendering
void menu_render_text(MenuRenderer *renderer, int fontSlot, const char *text,
                      const char *mappingTable, int *charVOffsets,
                      int x, int y, uint8 colorReplace, int alignment,
                      const tColor *palette);
void menu_render_scaled_text(MenuRenderer *renderer, int fontSlot,
                             const char *text, const char *mappingTable,
                             int *charVOffsets, int x, int y,
                             uint8 colorReplace, unsigned int alignment,
                             int clipLeft, int clipRight,
                             const tColor *palette);

// 3D mesh previews
void menu_render_load_car_mesh(MenuRenderer *renderer, int carIdx, const tColor *palette);
void menu_render_free_car_mesh(MenuRenderer *renderer);
void menu_render_draw_car_preview(MenuRenderer *renderer, float angle, float distance,
                                  int carYaw,
                                  int destX, int destY, int destW, int destH);

void menu_render_load_track_mesh(MenuRenderer *renderer, const tColor *palette);
void menu_render_draw_track_preview(MenuRenderer *renderer, float cameraZ,
                                    int elevation, int yaw,
                                    int destX, int destY, int destW, int destH);

#endif
