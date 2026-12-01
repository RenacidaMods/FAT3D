#include "menu_render_gpu.h"
#include "menu_shaders.h"
#include "carplans.h"
#include "car.h"
#include "graphics.h"
#include "3d.h"
#include "loadtrak.h" /* g_iTrackLoadGeneration, TRAK_LEN */
#include "roller.h"
#include "debug_overlay.h"
#include "scene_render_gpu.h" /* scene_render_gpu_upload_rgba/_buffer */
#include "game_render_hardware.h" /* game_render_hw_build_car_atlas */
#include "game_scene_shaders.h"    /* game_car_* -- car shine on menu cars */
#include <SDL3_image/SDL_image.h>  /* IMG_Load -- HD menu backgrounds */
#include "menu_font_hd.h"          /* FAT3D: "Modern menu font" letters */
#include "snapshot.h"              /* FAT3D: GPU menu snapshots */
#include "picture_text.h"          /* FAT3D: modern font on 640x400 picture screens */
#include "sound.h"                 /* FAT3D: loadDOS (the race palette for the small results cars) */
#include <string.h>
#include <stdlib.h>
#include <math.h>
#include "menu_art.h"

#define MENU_WIDTH 640
#define MENU_HEIGHT 400
#define MAX_SLOTS 16
#define MAX_BLOCKS_PER_SLOT 256
#define MAX_QUADS_PER_FRAME 1024

typedef struct {
    float position[2];
    float uv[2];
} MenuVertex;

// Pixel uniform block (must match HLSL cbuffer PixelUniforms layout)
typedef struct {
    float alphaMul;
    float transparentR, transparentG, transparentB;
    float replaceFromR, replaceFromG, replaceFromB;
    float replaceToR, replaceToG, replaceToB;
    float _pad0, _pad1;
} PixelUniforms;

// Recorded draw command (deferred — replayed in end_frame)
typedef struct {
    SDL_GPUTexture *texture;
    int vertexOffset;  // offset into vertex array (in vertices)
    int vertexCount;
    MenuDrawLayer layer;
    PixelUniforms uniforms;
    bool smooth;       // HD background: filtered, not nearest
} DrawCommand;

#define MAX_DRAW_COMMANDS 512

// 3D mesh vertex (must match HLSL MeshVertexInput layout: 36 bytes)
typedef struct {
    float position[3];
    float uv[2];
    float color[4];
    float normal[3];   // smoothed corner normal (car shine); unused by menu_mesh shaders
    float edge[2];     // position across the panel (car shine bevel)
    float bevel[3];    // fully blended corner normal, near panel edges
} MeshVertex;

// Loaded mesh GPU buffers
typedef struct {
    SDL_GPUBuffer *vertexBuffer;
    SDL_GPUBuffer *indexBuffer;
    SDL_GPUTexture *texture;
    int indexCount;
    bool loaded;
    bool smooth; // HD car sheet: sample with meshSmoothSampler
    float box[6];  // FAT3D: car meshes: min x, y, z, max x, y, z (without the shadow quad)
} MeshPreview;

typedef enum {
    MESH_PIPELINE_CAR,
    MESH_PIPELINE_TRACK_SHADOW,
    MESH_PIPELINE_TRACK
} eMeshPipeline;

// Recorded mesh draw command (deferred -- replayed in end_frame)
typedef struct {
    SDL_GPUBuffer *vertexBuffer;
    SDL_GPUBuffer *indexBuffer;
    SDL_GPUTexture *texture;
    int indexCount;
    int iFirstIndex;
    float mvp[16];
    float vpX, vpY, vpW, vpH; // viewport in virtual 640x400 coords
    eMeshPipeline ePipeline;
    bool smooth;
    bool shine;               // car: draw with meshPipelineCarShine when Car shine is on
    float shineVS[12];        // its camera position, up and X axis in the car's own coordinates
    float fDark;              // FAT3D: 0 to 1, how much darker (small results cars fading with the screen)
} MeshDrawCommand;

#define MAX_MESH_DRAWS 48   /* FAT3D: 32 small 3D cars on the results tables (team table: 2 a row) */

struct MenuRendererGPU {
    SDL_GPUDevice *device;
    SDL_Window *window;

    SDL_GPUGraphicsPipeline *pipeline;
    SDL_GPUSampler *sampler;
    // Linear + trilinear mipmaps + anisotropic, for HD car sheets: the
    // nearest sampler above skips texels when a 4x sheet is drawn small,
    // leaving jagged edges on the car-select car.
    SDL_GPUSampler *meshSmoothSampler;
    SDL_GPUBuffer *vertexBuffer;
    SDL_GPUTransferBuffer *vertexTransferBuffer;

    // Per-slot textures (front_vga[0..15])
    MenuTexture *slotTextures[MAX_SLOTS];
    int slotTextureCount[MAX_SLOTS];

    // Background textures (full 640x400 raw images)
    SDL_GPUTexture *backgroundTextures[MAX_SLOTS];

    // Frame state
    SDL_GPUCommandBuffer *cmdBuf;
    SDL_GPUTexture *swapchainTexture;
    Uint32 swapchainWidth;
    Uint32 swapchainHeight;

    // Deferred vertex + draw command accumulation
    MenuVertex vertices[MAX_QUADS_PER_FRAME * 6];
    int vertexCount;
    DrawCommand drawCommands[MAX_DRAW_COMMANDS];
    int drawCommandCount;

    // Fade
    SDL_GPUTexture *blackTexture;
    float fadeAlpha;
    float fadeStep;
    int fadeActive;

    // Mesh pipelines (3D previews)
    SDL_GPUGraphicsPipeline *meshPipeline;
    SDL_GPUGraphicsPipeline *meshPipelineTrackShadow;
    SDL_GPUGraphicsPipeline *meshPipelineTrack;
    // The race car shaders (game_car_*), so menu cars get the same car shine.
    SDL_GPUGraphicsPipeline *meshPipelineCarShine;
    bool backgroundHD[MAX_SLOTS];   // backgroundTextures[slot] is an HD replacement
    SDL_GPUTexture *backgroundSharp[MAX_SLOTS];   // FAT3D: "Sharp menu pictures" (menu_art.c)
    SDL_GPUTexture *depthTexture;
    Uint32 depthWidth;
    Uint32 depthHeight;
    SDL_GPUTexture *whiteTexture;
    SDL_GPUTexture *softShadowTex;   // soft contact shadow under menu cars

    // 3D mesh state
    MeshPreview carMesh;
    int loadedCarIdx;       // -1 = no car loaded (avoids per-frame reload)
    bool loadedAdvancedCars; // TEX_OFF_ADVANCED_CARS state when car mesh was built
    MeshPreview smallCarMesh[8];   // FAT3D: the 3D cars on the results tables, designs 0-7
    bool smallCarAdvanced[8];      // TEX_OFF_ADVANCED_CARS state when each was built
    int smallCarTexSlot[8];        // car texture slot loaded for it (0: none), freed with it
    int iLoadedTrackGen;    // g_iTrackLoadGeneration at build; -1 = no mesh (avoids per-frame reload)
    MeshPreview trackMesh;

    // Per-frame mesh draw commands
    MeshDrawCommand meshDraws[MAX_MESH_DRAWS];
    int meshDrawCount;
    MenuDrawLayer currentLayer;

    /* FAT3D: "Modern menu font" (Martian Mono, baked by tools/make_menu_font.py) */
    SDL_GPUTexture *fontHD;
    int fontHDW, fontHDH;
    bool fontHDTried;

    /* FAT3D: GPU menu snapshots have no window; menus draw into this
     * texture instead of a swapchain and are read back. */
    SDL_GPUTexture *offscreen;
    Uint32 offscreenW, offscreenH;

    /* FAT3D: screens drawn as one 640x400 picture, shown with the modern
     * font on top (see picture_text.h). */
    SDL_GPUTexture *picture;
    SDL_GPUTransferBuffer *pictureTransfer;

    /* FAT3D: "Sharp menu pictures" for a picture screen that isn't a menu
     * (the championship winner's animation): smoothed frames, one shown. */
    SDL_GPUTexture *sharpFrames[SHARP_FRAMES_MAX];
    int sharpFrameCount;
    int sharpFrame;

};

//---------------------------------------------------------------------------
// Shader loading helper
//---------------------------------------------------------------------------

static SDL_GPUShader *LoadShader(SDL_GPUDevice *device, SDL_GPUShaderStage stage,
    const unsigned char *spirv, unsigned int spirvSize,
    const unsigned char *msl, unsigned int mslSize,
    int numSamplers, int numUniformBuffers)
{
    SDL_GPUShaderFormat fmts = SDL_GetGPUShaderFormats(device);
    SDL_GPUShaderCreateInfo info = {0};
    info.stage = stage;
    info.num_samplers = numSamplers;
    info.num_uniform_buffers = numUniformBuffers;

    if (fmts & SDL_GPU_SHADERFORMAT_SPIRV) {
        info.format = SDL_GPU_SHADERFORMAT_SPIRV;
        info.code = spirv;
        info.code_size = spirvSize;
        info.entrypoint = "main";
    } else if (fmts & SDL_GPU_SHADERFORMAT_MSL) {
        info.format = SDL_GPU_SHADERFORMAT_MSL;
        info.code = msl;
        info.code_size = mslSize;
        info.entrypoint = "main0";
    } else {
        return NULL;
    }

    return SDL_CreateGPUShader(device, &info);
}

//---------------------------------------------------------------------------
// Projection, quad emit, draw recording
//---------------------------------------------------------------------------

static void FreeMeshPreview(SDL_GPUDevice *dev, MeshPreview *mp, SDL_GPUTexture *whiteTexture);

static void EnsureDepthTexture(MenuRendererGPU *r)
{
    if (r->depthTexture && r->depthWidth == r->swapchainWidth &&
        r->depthHeight == r->swapchainHeight)
        return;

    if (r->depthTexture)
        SDL_ReleaseGPUTexture(r->device, r->depthTexture);

    SDL_GPUTextureCreateInfo dti = {0};
    dti.type = SDL_GPU_TEXTURETYPE_2D;
    dti.format = SDL_GPU_TEXTUREFORMAT_D32_FLOAT;
    dti.width = r->swapchainWidth;
    dti.height = r->swapchainHeight;
    dti.layer_count_or_depth = 1;
    dti.num_levels = 1;
    dti.usage = SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET;
    r->depthTexture = SDL_CreateGPUTexture(r->device, &dti);
    r->depthWidth = r->swapchainWidth;
    r->depthHeight = r->swapchainHeight;
}

static void MakeOrthoProjection(float *m, float l, float r, float b, float t)
{
    memset(m, 0, 16 * sizeof(float));
    m[0]  = 2.0f / (r - l);
    m[5]  = 2.0f / (t - b);
    m[10] = -1.0f;
    m[12] = -(r + l) / (r - l);
    m[13] = -(t + b) / (t - b);
    m[15] = 1.0f;
}

static void EmitQuad(MenuRendererGPU *r, float x, float y, float w, float h,
                     float u0, float v0, float u1, float v1)
{
    if (r->vertexCount + 6 > MAX_QUADS_PER_FRAME * 6) return;
    MenuVertex *v = &r->vertices[r->vertexCount];
    v[0] = (MenuVertex){{x,     y},     {u0, v0}};
    v[1] = (MenuVertex){{x + w, y},     {u1, v0}};
    v[2] = (MenuVertex){{x,     y + h}, {u0, v1}};
    v[3] = (MenuVertex){{x + w, y},     {u1, v0}};
    v[4] = (MenuVertex){{x + w, y + h}, {u1, v1}};
    v[5] = (MenuVertex){{x,     y + h}, {u0, v1}};
    r->vertexCount += 6;
}

// tColor has unusual field order: byR, byB, byG
static float ColorToFloat(uint8 component6bit)
{
    return (float)(component6bit * 255 / 63) / 255.0f;
}

static void RecordDraw(MenuRendererGPU *r, SDL_GPUTexture *texture,
                       float alphaMul, int transparentIdx, const tColor *pal)
{
    if (r->vertexCount == 0 || r->drawCommandCount >= MAX_DRAW_COMMANDS) return;

    DrawCommand *cmd = &r->drawCommands[r->drawCommandCount++];
    cmd->texture = texture;
    cmd->vertexOffset = r->vertexCount - 6; // last EmitQuad wrote 6 verts
    cmd->vertexCount = 6;
    cmd->layer = r->currentLayer;
    cmd->smooth = false;
    memset(&cmd->uniforms, 0, sizeof(cmd->uniforms));
    cmd->uniforms.alphaMul = alphaMul;

    if (transparentIdx >= 0 && pal) {
        const tColor *c = &pal[transparentIdx];
        cmd->uniforms.transparentR = ColorToFloat(c->byR);
        cmd->uniforms.transparentG = ColorToFloat(c->byG); // byG, not byB
        cmd->uniforms.transparentB = ColorToFloat(c->byB); // byB, not byG
    } else {
        cmd->uniforms.transparentR = cmd->uniforms.transparentG = cmd->uniforms.transparentB = -1.0f;
    }
    // Color replacement disabled by default
    cmd->uniforms.replaceFromR = -1.0f;
}

static void RecordDrawWithColorReplace(MenuRendererGPU *r, SDL_GPUTexture *texture,
                                       float alphaMul, uint8 fromIdx, uint8 toIdx,
                                       const tColor *pal)
{
    if (r->vertexCount == 0 || r->drawCommandCount >= MAX_DRAW_COMMANDS) return;

    DrawCommand *cmd = &r->drawCommands[r->drawCommandCount++];
    cmd->texture = texture;
    cmd->vertexOffset = r->vertexCount - 6;
    cmd->vertexCount = 6;
    cmd->layer = r->currentLayer;
    cmd->smooth = false;   /* FAT3D: was left over from earlier frames' commands */
    memset(&cmd->uniforms, 0, sizeof(cmd->uniforms));
    cmd->uniforms.alphaMul = alphaMul;

    // Enable alpha-based transparency discard (shader checks transparentR >= 0)
      cmd->uniforms.transparentR = 0.0f;
    cmd->uniforms.transparentG = 0.0f;
    cmd->uniforms.transparentB = 0.0f;

    // Color replacement: fromIdx -> toIdx
    if (pal) {
        const tColor *fc = &pal[fromIdx];
        cmd->uniforms.replaceFromR = ColorToFloat(fc->byR);
        cmd->uniforms.replaceFromG = ColorToFloat(fc->byG);
        cmd->uniforms.replaceFromB = ColorToFloat(fc->byB);
        const tColor *tc = &pal[toIdx];
        cmd->uniforms.replaceToR = ColorToFloat(tc->byR);
        cmd->uniforms.replaceToG = ColorToFloat(tc->byG);
        cmd->uniforms.replaceToB = ColorToFloat(tc->byB);
    } else {
        cmd->uniforms.replaceFromR = -1.0f;
    }
}

static void RecordDrawSolidColor(MenuRendererGPU *r, SDL_GPUTexture *texture,
                                 uint8 colorIdx, const tColor *pal)
{
    if (r->vertexCount == 0 || r->drawCommandCount >= MAX_DRAW_COMMANDS) return;

    DrawCommand *cmd = &r->drawCommands[r->drawCommandCount++];
    cmd->texture = texture;
    cmd->vertexOffset = r->vertexCount - 6;
    cmd->vertexCount = 6;
    cmd->layer = r->currentLayer;
    memset(&cmd->uniforms, 0, sizeof(cmd->uniforms));
    cmd->uniforms.alphaMul = 1.0f;
    cmd->uniforms.transparentR = -1.0f;
    cmd->uniforms.transparentG = -1.0f;
    cmd->uniforms.transparentB = -1.0f;
    cmd->uniforms.replaceFromR = 1.0f;
    cmd->uniforms.replaceFromG = 1.0f;
    cmd->uniforms.replaceFromB = 1.0f;

    if (pal) {
        const tColor *tc = &pal[colorIdx];
        cmd->uniforms.replaceToR = ColorToFloat(tc->byR);
        cmd->uniforms.replaceToG = ColorToFloat(tc->byG);
        cmd->uniforms.replaceToB = ColorToFloat(tc->byB);
    } else {
        cmd->uniforms.replaceToR = 1.0f;
        cmd->uniforms.replaceToG = 0.0f;
        cmd->uniforms.replaceToB = 0.0f;
    }
}

static void ReplayDrawsLayer(MenuRendererGPU *r, SDL_GPURenderPass *renderPass,
                              MenuDrawLayer minLayer, MenuDrawLayer maxLayer)
{
    float proj[16];
    MakeOrthoProjection(proj, 0, MENU_WIDTH, MENU_HEIGHT, 0);

    SDL_BindGPUGraphicsPipeline(renderPass, r->pipeline);
    SDL_PushGPUVertexUniformData(r->cmdBuf, 0, proj, sizeof(proj));

    SDL_GPUBufferBinding vbb = { .buffer = r->vertexBuffer };
    SDL_BindGPUVertexBuffers(renderPass, 0, &vbb, 1);

    for (int i = 0; i < r->drawCommandCount; i++) {
        DrawCommand *cmd = &r->drawCommands[i];
        if (cmd->layer < minLayer || cmd->layer > maxLayer) continue;

        SDL_PushGPUFragmentUniformData(r->cmdBuf, 0, &cmd->uniforms, sizeof(cmd->uniforms));

        SDL_GPUTextureSamplerBinding tsb = { .texture = cmd->texture,
            .sampler = (cmd->smooth && r->meshSmoothSampler) ? r->meshSmoothSampler : r->sampler };
        SDL_BindGPUFragmentSamplers(renderPass, 0, &tsb, 1);

        SDL_DrawGPUPrimitives(renderPass, cmd->vertexCount, 1, cmd->vertexOffset, 0);
    }
}

static void ReplayMeshDraws(MenuRendererGPU *r, SDL_GPURenderPass *renderPass)
{
    if (!r->meshPipeline || r->meshDrawCount == 0) return;

    // Compute viewport mapping from virtual 640x400 to swapchain pixels.
    SDL_GPUViewport baseVp = {0};
    ROLLERGetPresentViewport(r->swapchainWidth, r->swapchainHeight,
                             (float)MENU_WIDTH / (float)MENU_HEIGHT,
                             &baseVp);
    float baseX = baseVp.x;
    float baseY = baseVp.y;
    float baseW = baseVp.w;
    float baseH = baseVp.h;
    float scaleX = baseW / (float)MENU_WIDTH;
    float scaleY = baseH / (float)MENU_HEIGHT;

    SDL_GPUGraphicsPipeline *curPipeline = NULL;

    for (int i = 0; i < r->meshDrawCount; i++) {
        MeshDrawCommand *cmd = &r->meshDraws[i];
        SDL_GPUGraphicsPipeline *pWantedPipeline = r->meshPipeline;
        bool bShine = cmd->shine && (g_fCarShine > 0.0f || cmd->fDark > 0.0f) && r->meshPipelineCarShine;
        if (cmd->ePipeline == MESH_PIPELINE_TRACK_SHADOW)
            pWantedPipeline = r->meshPipelineTrackShadow;
        else if (cmd->ePipeline == MESH_PIPELINE_TRACK)
            pWantedPipeline = r->meshPipelineTrack;
        else if (bShine)
            pWantedPipeline = r->meshPipelineCarShine;
        if (pWantedPipeline != curPipeline) {
            SDL_BindGPUGraphicsPipeline(renderPass, pWantedPipeline);
            curPipeline = pWantedPipeline;
        }

        // Set sub-viewport for this mesh preview
        SDL_GPUViewport mvp = {0};
        mvp.x = baseX + cmd->vpX * scaleX;
        mvp.y = baseY + cmd->vpY * scaleY;
        mvp.w = cmd->vpW * scaleX;
        mvp.h = cmd->vpH * scaleY;
        mvp.min_depth = 0.0f;
        mvp.max_depth = 1.0f;
        SDL_SetGPUViewport(renderPass, &mvp);

        if (bShine) {
            // game_car_vertex/pixel uniforms: MVP + shine inputs, then the
            // scene pixel block with neutral fog/gamma/colour settings.
            struct { float mvp[16]; float shine[12]; } vu;
            memcpy(vu.mvp, cmd->mvp, sizeof(vu.mvp));
            memcpy(vu.shine, cmd->shineVS, sizeof(vu.shine));
            SDL_PushGPUVertexUniformData(r->cmdBuf, 0, &vu, sizeof(vu));
            struct {
                float fogDensity, gamma, fogStart, saturation;
                float fogColor[4];
                float contrast, brightness;
                float carShine, carGlint, carDark, carSmooth, carBevel, carSun;
                float sunDir[4], camPos[4], shadow[4];   /* world-only fields; shadow[2] = darkening */
            } pu = { 0.0f, 1.0f, 0.0f, 1.0f, {0.7f, 0.75f, 0.8f, 1.0f}, 1.0f, 0.0f,
                     g_fCarShine, g_fCarShineGlint, g_fCarShineDark, g_fCarShineSmooth,
                     g_fCarShineBevel, g_fSunShade,   /* same sun as race cars */
                     {0}, {0}, {0} };
            pu.shadow[2] = cmd->fDark;   /* FAT3D: small results cars fade with the screen */
            SDL_PushGPUFragmentUniformData(r->cmdBuf, 0, &pu, sizeof(pu));
        } else {
            SDL_PushGPUVertexUniformData(r->cmdBuf, 0, cmd->mvp, sizeof(cmd->mvp));
        }

        SDL_GPUSampler *sampler = (cmd->smooth && r->meshSmoothSampler) ? r->meshSmoothSampler : r->sampler;
        SDL_GPUTextureSamplerBinding tsb = { .texture = cmd->texture, .sampler = sampler };
        SDL_BindGPUFragmentSamplers(renderPass, 0, &tsb, 1);

        SDL_GPUBufferBinding vbb = { .buffer = cmd->vertexBuffer };
        SDL_BindGPUVertexBuffers(renderPass, 0, &vbb, 1);

        SDL_GPUBufferBinding ibb = { .buffer = cmd->indexBuffer };
        SDL_BindGPUIndexBuffer(renderPass, &ibb, SDL_GPU_INDEXELEMENTSIZE_32BIT);

        SDL_DrawGPUIndexedPrimitives(renderPass, cmd->indexCount, 1,
                                     cmd->iFirstIndex, 0, 0);
    }
}

// tColor field order: byR, byB, byG — read byG for green, byB for blue
static void IndexedToRGBA(const uint8 *indexed, const tColor *pal, uint8 *rgba, int count)
{
    for (int i = 0; i < count; i++) {
        const tColor *c = &pal[indexed[i]];
        rgba[i * 4 + 0] = (c->byR * 255) / 63;
        rgba[i * 4 + 1] = (c->byG * 255) / 63;
        rgba[i * 4 + 2] = (c->byB * 255) / 63;
        // Bake transparency for palette index 0 into alpha channel.
        // Software display_block compares palette indices, not RGB values;
        // multiple palette entries can share the same RGB, so comparing
        // colors in the shader would incorrectly discard non-transparent pixels.
        rgba[i * 4 + 3] = (indexed[i] == 0) ? 0 : 255;
    }
}

//---------------------------------------------------------------------------
// Create / Destroy
//---------------------------------------------------------------------------

MenuRendererGPU *menu_render_gpu_create(SDL_GPUDevice *device, SDL_Window *window)
{
    MenuRendererGPU *r = calloc(1, sizeof(MenuRendererGPU));
    r->device = device;
    r->window = window;

    // Load shaders
    SDL_GPUShader *vert = LoadShader(device, SDL_GPU_SHADERSTAGE_VERTEX,
        menu_vertex_spirv, menu_vertex_spirv_size,
        menu_vertex_msl, menu_vertex_msl_size,
        0, 1);

    SDL_GPUShader *frag = LoadShader(device, SDL_GPU_SHADERSTAGE_FRAGMENT,
        menu_pixel_spirv, menu_pixel_spirv_size,
        menu_pixel_msl, menu_pixel_msl_size,
        1, 1);

    if (!vert || !frag) {
        SDL_Log("Failed to create menu shaders");
        free(r);
        return NULL;
    }

    // Pipeline
    SDL_GPUGraphicsPipelineCreateInfo pipeInfo = {0};
    pipeInfo.vertex_shader = vert;
    pipeInfo.fragment_shader = frag;
    pipeInfo.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;

    SDL_GPUVertexBufferDescription vbDesc = {0};
    vbDesc.slot = 0;
    vbDesc.pitch = sizeof(MenuVertex);
    vbDesc.input_rate = SDL_GPU_VERTEXINPUTRATE_VERTEX;

    SDL_GPUVertexAttribute attrs[2] = {0};
    attrs[0].location = 0;
    attrs[0].format = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2;
    attrs[0].offset = offsetof(MenuVertex, position);
    attrs[1].location = 1;
    attrs[1].format = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2;
    attrs[1].offset = offsetof(MenuVertex, uv);

    pipeInfo.vertex_input_state.vertex_buffer_descriptions = &vbDesc;
    pipeInfo.vertex_input_state.num_vertex_buffers = 1;
    pipeInfo.vertex_input_state.vertex_attributes = attrs;
    pipeInfo.vertex_input_state.num_vertex_attributes = 2;

    SDL_GPUColorTargetDescription colorTarget = {0};
    /* FAT3D: no window = GPU menu snapshots, drawn into an RGBA texture. */
    colorTarget.format = window ? SDL_GetGPUSwapchainTextureFormat(device, window)
                                : SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
    colorTarget.blend_state.enable_blend = true;
    colorTarget.blend_state.src_color_blendfactor = SDL_GPU_BLENDFACTOR_SRC_ALPHA;
    colorTarget.blend_state.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
    colorTarget.blend_state.color_blend_op = SDL_GPU_BLENDOP_ADD;
    colorTarget.blend_state.src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
    colorTarget.blend_state.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
    colorTarget.blend_state.alpha_blend_op = SDL_GPU_BLENDOP_ADD;

    pipeInfo.target_info.color_target_descriptions = &colorTarget;
    pipeInfo.target_info.num_color_targets = 1;
    pipeInfo.target_info.has_depth_stencil_target = true;
    pipeInfo.target_info.depth_stencil_format = SDL_GPU_TEXTUREFORMAT_D32_FLOAT;
    // depth_stencil_state defaults: depth test/write disabled (2D quads don't need depth)

    r->pipeline = SDL_CreateGPUGraphicsPipeline(device, &pipeInfo);
    SDL_ReleaseGPUShader(device, vert);
    SDL_ReleaseGPUShader(device, frag);

    if (!r->pipeline) {
        SDL_Log("Failed to create menu pipeline: %s", SDL_GetError());
        free(r);
        return NULL;
    }

    // --- Mesh pipeline (3D previews with depth testing) ---
    SDL_GPUShader *meshVert = LoadShader(device, SDL_GPU_SHADERSTAGE_VERTEX,
        menu_mesh_vertex_spirv, menu_mesh_vertex_spirv_size,
        menu_mesh_vertex_msl, menu_mesh_vertex_msl_size,
        0, 1);  // 0 samplers, 1 uniform buffer (MVP)

    SDL_GPUShader *meshFrag = LoadShader(device, SDL_GPU_SHADERSTAGE_FRAGMENT,
        menu_mesh_pixel_spirv, menu_mesh_pixel_spirv_size,
        menu_mesh_pixel_msl, menu_mesh_pixel_msl_size,
        1, 0);  // 1 sampler, 0 uniform buffers

    if (!meshVert || !meshFrag) {
        SDL_Log("Failed to create mesh shaders");
    } else {
        SDL_GPUGraphicsPipelineCreateInfo meshPipeInfo = {0};
        meshPipeInfo.vertex_shader = meshVert;
        meshPipeInfo.fragment_shader = meshFrag;
        meshPipeInfo.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;

        SDL_GPUVertexBufferDescription meshVbDesc = {0};
        meshVbDesc.slot = 0;
        meshVbDesc.pitch = sizeof(MeshVertex);
        meshVbDesc.input_rate = SDL_GPU_VERTEXINPUTRATE_VERTEX;

        SDL_GPUVertexAttribute meshAttrs[3] = {0};
        meshAttrs[0].location = 0;
        meshAttrs[0].format = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3;
        meshAttrs[0].offset = offsetof(MeshVertex, position);
        meshAttrs[1].location = 1;
        meshAttrs[1].format = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2;
        meshAttrs[1].offset = offsetof(MeshVertex, uv);
        meshAttrs[2].location = 2;
        meshAttrs[2].format = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4;
        meshAttrs[2].offset = offsetof(MeshVertex, color);

        meshPipeInfo.vertex_input_state.vertex_buffer_descriptions = &meshVbDesc;
        meshPipeInfo.vertex_input_state.num_vertex_buffers = 1;
        meshPipeInfo.vertex_input_state.vertex_attributes = meshAttrs;
        meshPipeInfo.vertex_input_state.num_vertex_attributes = 3;

        meshPipeInfo.target_info.color_target_descriptions = &colorTarget;
        meshPipeInfo.target_info.num_color_targets = 1;
        meshPipeInfo.target_info.has_depth_stencil_target = true;
        meshPipeInfo.target_info.depth_stencil_format = SDL_GPU_TEXTUREFORMAT_D32_FLOAT;

        meshPipeInfo.depth_stencil_state.enable_depth_test = true;
        meshPipeInfo.depth_stencil_state.enable_depth_write = true;
        meshPipeInfo.depth_stencil_state.compare_op = SDL_GPU_COMPAREOP_LESS;

        meshPipeInfo.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_BACK;
        meshPipeInfo.rasterizer_state.front_face = SDL_GPU_FRONTFACE_COUNTER_CLOCKWISE;
        meshPipeInfo.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;

        r->meshPipeline = SDL_CreateGPUGraphicsPipeline(device, &meshPipeInfo);
        if (!r->meshPipeline)
            SDL_Log("Failed to create mesh pipeline: %s", SDL_GetError());

        // Same state with the race car shaders, for car shine on menu cars.
        SDL_GPUShader *shineVert = LoadShader(device, SDL_GPU_SHADERSTAGE_VERTEX,
            game_car_vertex_spirv, game_car_vertex_spirv_size,
            game_car_vertex_msl, game_car_vertex_msl_size, 0, 1);
        SDL_GPUShader *shineFrag = LoadShader(device, SDL_GPU_SHADERSTAGE_FRAGMENT,
            game_car_pixel_spirv, game_car_pixel_spirv_size,
            game_car_pixel_msl, game_car_pixel_msl_size, 1, 1);
        if (shineVert && shineFrag) {
            SDL_GPUVertexAttribute shineAttrs[6];
            memcpy(shineAttrs, meshAttrs, sizeof(meshAttrs));
            shineAttrs[3] = (SDL_GPUVertexAttribute){ .location = 3, .buffer_slot = 0,
                .format = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3, .offset = offsetof(MeshVertex, normal) };
            shineAttrs[4] = (SDL_GPUVertexAttribute){ .location = 4, .buffer_slot = 0,
                .format = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2, .offset = offsetof(MeshVertex, edge) };
            shineAttrs[5] = (SDL_GPUVertexAttribute){ .location = 5, .buffer_slot = 0,
                .format = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3, .offset = offsetof(MeshVertex, bevel) };
            meshPipeInfo.vertex_input_state.vertex_attributes = shineAttrs;
            meshPipeInfo.vertex_input_state.num_vertex_attributes = 6;
            meshPipeInfo.vertex_shader = shineVert;
            meshPipeInfo.fragment_shader = shineFrag;
            r->meshPipelineCarShine = SDL_CreateGPUGraphicsPipeline(device, &meshPipeInfo);
            meshPipeInfo.vertex_input_state.vertex_attributes = meshAttrs;
            meshPipeInfo.vertex_input_state.num_vertex_attributes = 3;
            if (!r->meshPipelineCarShine)
                SDL_Log("Failed to create menu car shine pipeline: %s", SDL_GetError());
            meshPipeInfo.vertex_shader = meshVert;
            meshPipeInfo.fragment_shader = meshFrag;
        }
        if (shineVert) SDL_ReleaseGPUShader(device, shineVert);
        if (shineFrag) SDL_ReleaseGPUShader(device, shineFrag);

        // Two-sided, depth-tested variant for the track map.  Depth testing is
        // required because track segments can overlap in screen space at loops.
        meshPipeInfo.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
        r->meshPipelineTrack = SDL_CreateGPUGraphicsPipeline(device, &meshPipeInfo);
        if (!r->meshPipelineTrack)
            SDL_Log("Failed to create track mesh pipeline: %s", SDL_GetError());

        // The shadow is submitted before the road and must never populate the
        // depth buffer, so even nearly coplanar low track sections win cleanly.
        meshPipeInfo.depth_stencil_state.enable_depth_write = false;
        r->meshPipelineTrackShadow = SDL_CreateGPUGraphicsPipeline(device, &meshPipeInfo);
        if (!r->meshPipelineTrackShadow)
            SDL_Log("Failed to create track shadow pipeline: %s", SDL_GetError());
    }
    if (meshVert) SDL_ReleaseGPUShader(device, meshVert);
    if (meshFrag) SDL_ReleaseGPUShader(device, meshFrag);

    // Sampler
    SDL_GPUSamplerCreateInfo sampInfo = {0};
    sampInfo.min_filter = SDL_GPU_FILTER_NEAREST;
    sampInfo.mag_filter = SDL_GPU_FILTER_NEAREST;
    sampInfo.address_mode_u = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    sampInfo.address_mode_v = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    r->sampler = SDL_CreateGPUSampler(device, &sampInfo);

    SDL_GPUSamplerCreateInfo smoothInfo = {0};
    smoothInfo.min_filter = SDL_GPU_FILTER_LINEAR;
    smoothInfo.mag_filter = SDL_GPU_FILTER_LINEAR;
    smoothInfo.mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_LINEAR;
    smoothInfo.address_mode_u = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    smoothInfo.address_mode_v = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    smoothInfo.enable_anisotropy = true;
    smoothInfo.max_anisotropy = 16.0f;
    smoothInfo.max_lod = 1000.0f;
    r->meshSmoothSampler = SDL_CreateGPUSampler(device, &smoothInfo);

    // Vertex buffer
    SDL_GPUBufferCreateInfo bufInfo = {0};
    bufInfo.usage = SDL_GPU_BUFFERUSAGE_VERTEX;
    bufInfo.size = sizeof(r->vertices);
    r->vertexBuffer = SDL_CreateGPUBuffer(device, &bufInfo);

    SDL_GPUTransferBufferCreateInfo tbInfo = {0};
    tbInfo.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
    tbInfo.size = sizeof(r->vertices);
    r->vertexTransferBuffer = SDL_CreateGPUTransferBuffer(device, &tbInfo);

    // 1x1 black texture for fade overlay
    uint8 blackPixel[4] = {0, 0, 0, 255};
    r->blackTexture = scene_render_gpu_upload_rgba(device, blackPixel, 1, 1, false);

    // 1x1 white texture for flat-colored meshes (track map)
    uint8 whitePixel[4] = {255, 255, 255, 255};
    r->whiteTexture = scene_render_gpu_upload_rgba(device, whitePixel, 1, 1, false);

    // Soft contact shadow for the car-select and winner-screen cars: white
    // with alpha from a rounded rectangle, darkest under the car and fading
    // to nothing at the quad's edges (the quad reaches 15% past the car's
    // footprint, see menu_render_gpu_load_car_mesh). Drawn tinted black.
    {
        enum { N = 128 };
        uint8 *px = malloc(N * N * 4);
        if (px) {
            const float hx = 0.77f, hz = 0.80f, rr = 0.3f;
            for (int y = 0; y < N; y++) {
                for (int x = 0; x < N; x++) {
                    float pxv = ((float)x + 0.5f) / N * 2.0f - 1.0f;
                    float pyv = ((float)y + 0.5f) / N * 2.0f - 1.0f;
                    float qx = fabsf(pxv) - (hx - rr), qy = fabsf(pyv) - (hz - rr);
                    float ox = qx > 0.0f ? qx : 0.0f, oy = qy > 0.0f ? qy : 0.0f;
                    float sdf = sqrtf(ox * ox + oy * oy) + fminf(fmaxf(qx, qy), 0.0f) - rr;
                    float t = (sdf + 0.35f) / 0.57f;            // 0 inside the core .. 1 at the quad edge
                    t = t < 0.0f ? 0.0f : t > 1.0f ? 1.0f : t;
                    float a = 0.65f * (1.0f - t * t * (3.0f - 2.0f * t));
                    uint8 *o = px + (y * N + x) * 4;
                    o[0] = o[1] = o[2] = 255;
                    o[3] = (uint8)(a * 255.0f + 0.5f);
                }
            }
            r->softShadowTex = scene_render_gpu_upload_rgba(device, px, N, N, true);
            free(px);
        }
    }

    r->loadedCarIdx = -1;
    r->iLoadedTrackGen = -1;

    return r;
}

void menu_render_gpu_destroy(MenuRendererGPU *r)
{
    if (!r) return;
    for (int i = 0; i < MAX_SLOTS; i++)
        menu_render_gpu_free_blocks(r, i);
    if (r->blackTexture) SDL_ReleaseGPUTexture(r->device, r->blackTexture);
    if (r->fontHD) SDL_ReleaseGPUTexture(r->device, r->fontHD);
    if (r->offscreen) SDL_ReleaseGPUTexture(r->device, r->offscreen);
    if (r->picture) SDL_ReleaseGPUTexture(r->device, r->picture);
    menu_render_gpu_free_sharp_frames(r);
    if (r->pictureTransfer) SDL_ReleaseGPUTransferBuffer(r->device, r->pictureTransfer);
    FreeMeshPreview(r->device, &r->carMesh, r->whiteTexture);
    for (int i = 0; i < 8; i++)
        FreeMeshPreview(r->device, &r->smallCarMesh[i], r->whiteTexture);
    FreeMeshPreview(r->device, &r->trackMesh, r->whiteTexture);
    if (r->whiteTexture) SDL_ReleaseGPUTexture(r->device, r->whiteTexture);
    if (r->softShadowTex) SDL_ReleaseGPUTexture(r->device, r->softShadowTex);
    if (r->depthTexture) SDL_ReleaseGPUTexture(r->device, r->depthTexture);
    if (r->meshPipeline) SDL_ReleaseGPUGraphicsPipeline(r->device, r->meshPipeline);
    if (r->meshPipelineTrackShadow) SDL_ReleaseGPUGraphicsPipeline(r->device, r->meshPipelineTrackShadow);
    if (r->meshPipelineTrack) SDL_ReleaseGPUGraphicsPipeline(r->device, r->meshPipelineTrack);
    if (r->meshPipelineCarShine) SDL_ReleaseGPUGraphicsPipeline(r->device, r->meshPipelineCarShine);
    SDL_ReleaseGPUBuffer(r->device, r->vertexBuffer);
    SDL_ReleaseGPUTransferBuffer(r->device, r->vertexTransferBuffer);
    SDL_ReleaseGPUSampler(r->device, r->sampler);
    if (r->meshSmoothSampler) SDL_ReleaseGPUSampler(r->device, r->meshSmoothSampler);
    SDL_ReleaseGPUGraphicsPipeline(r->device, r->pipeline);
    free(r);
}

//---------------------------------------------------------------------------
// Frame lifecycle
//---------------------------------------------------------------------------

/* FAT3D: GPU menu snapshots. Submits the frame and, when the snapshot wants
 * it, copies the offscreen texture back and hands it to the snapshot code. */
static void ReadBackSnapshotFrame(MenuRendererGPU *r)
{
    Uint32 w = r->offscreenW, h = r->offscreenH, size = w * h * 4u;
    SDL_GPUTransferBuffer *tb = NULL;
    if (SnapshotGpuMenuWantsFrame()) {
        SDL_GPUTransferBufferCreateInfo tbi = {0};
        tbi.usage = SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD;
        tbi.size = size;
        tb = SDL_CreateGPUTransferBuffer(r->device, &tbi);
    }
    if (tb) {
        SDL_GPUCopyPass *cp = SDL_BeginGPUCopyPass(r->cmdBuf);
        SDL_GPUTextureRegion src = { .texture = r->offscreen, .w = w, .h = h, .d = 1 };
        SDL_GPUTextureTransferInfo dst = { .transfer_buffer = tb, .pixels_per_row = w, .rows_per_layer = h };
        SDL_DownloadFromGPUTexture(cp, &src, &dst);
        SDL_EndGPUCopyPass(cp);
        SDL_GPUFence *fence = SDL_SubmitGPUCommandBufferAndAcquireFence(r->cmdBuf);
        r->cmdBuf = NULL;
        uint8 *px = NULL;
        if (fence) {
            SDL_WaitForGPUFences(r->device, true, &fence, 1);
            SDL_ReleaseGPUFence(r->device, fence);
            const uint8 *m = SDL_MapGPUTransferBuffer(r->device, tb, false);
            if (m) {
                px = malloc(size);
                if (px) memcpy(px, m, size);
                SDL_UnmapGPUTransferBuffer(r->device, tb);
            }
        }
        SDL_ReleaseGPUTransferBuffer(r->device, tb);
        SnapshotGpuMenuFrameDone(px, (int)w, (int)h);
        free(px);
        return;
    }
    SDL_SubmitGPUCommandBuffer(r->cmdBuf);
    r->cmdBuf = NULL;
    SnapshotGpuMenuFrameDone(NULL, 0, 0);
}

void menu_render_gpu_begin_frame(MenuRendererGPU *r)
{
    r->vertexCount = 0;
    r->drawCommandCount = 0;
    r->meshDrawCount = 0;
    memset(r->meshDraws, 0, sizeof(r->meshDraws));   /* FAT3D: fields a caller doesn't set are 0 */
    r->currentLayer = MENU_LAYER_BACKGROUND;
    r->cmdBuf = NULL;
    r->swapchainTexture = NULL;

    /* FAT3D: GPU menu snapshots draw into an offscreen texture (no window,
     * so the presentation checks below don't apply). */
    if (!r->window) {
        int iW = 1920, iH = 1080;
        SnapshotGpuMenuSize(&iW, &iH);
        if (r->offscreen && (r->offscreenW != (Uint32)iW || r->offscreenH != (Uint32)iH)) {
            SDL_ReleaseGPUTexture(r->device, r->offscreen);
            r->offscreen = NULL;
        }
        if (!r->offscreen) {
            SDL_GPUTextureCreateInfo ti = {0};
            ti.type = SDL_GPU_TEXTURETYPE_2D;
            ti.format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
            ti.width = (Uint32)iW;
            ti.height = (Uint32)iH;
            ti.layer_count_or_depth = 1;
            ti.num_levels = 1;
            ti.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;
            r->offscreen = SDL_CreateGPUTexture(r->device, &ti);
            r->offscreenW = (Uint32)iW;
            r->offscreenH = (Uint32)iH;
        }
        if (!r->offscreen) return;
        r->cmdBuf = SDL_AcquireGPUCommandBuffer(r->device);
        if (!r->cmdBuf) return;
        r->swapchainTexture = r->offscreen;
        r->swapchainWidth = r->offscreenW;
        r->swapchainHeight = r->offscreenH;
        return;
    }

    if (ROLLERGpuPresentationSuspended()) return;

    r->cmdBuf = SDL_AcquireGPUCommandBuffer(r->device);
    if (!r->cmdBuf) return;

    if (!ROLLERTryAcquireGPUSwapchainTexture(r->cmdBuf, r->window,
            &r->swapchainTexture, &r->swapchainWidth, &r->swapchainHeight)
        || !r->swapchainTexture) {
        SDL_CancelGPUCommandBuffer(r->cmdBuf);
        r->cmdBuf = NULL;
        return;
    }
}

void menu_render_gpu_set_layer(MenuRendererGPU *r, MenuDrawLayer layer)
{
    r->currentLayer = layer;
}

void menu_render_gpu_end_frame(MenuRendererGPU *r)
{
    if (!r->cmdBuf) return;

    // Step fade and emit overlay quad (before copy pass so vertices are included)
    if (r->fadeActive) {
        r->fadeAlpha += r->fadeStep;
        if (r->fadeAlpha <= 0.0f) { r->fadeAlpha = 0.0f; r->fadeActive = 0; }
        if (r->fadeAlpha >= 1.0f) { r->fadeAlpha = 1.0f; r->fadeActive = 0; }
    }
    if (r->fadeAlpha > 0.001f && r->blackTexture) {
        EmitQuad(r, 0, 0, MENU_WIDTH, MENU_HEIGHT, 0, 0, 1, 1);
        RecordDraw(r, r->blackTexture, r->fadeAlpha, -1, NULL);
    }

    // Phase 1: Copy pass — upload all accumulated vertex data
    if (r->vertexCount > 0) {
        void *mapped = SDL_MapGPUTransferBuffer(r->device, r->vertexTransferBuffer, true);
        memcpy(mapped, r->vertices, r->vertexCount * sizeof(MenuVertex));
        SDL_UnmapGPUTransferBuffer(r->device, r->vertexTransferBuffer);

        SDL_GPUCopyPass *cp = SDL_BeginGPUCopyPass(r->cmdBuf);
        SDL_GPUTransferBufferLocation tbLoc = { .transfer_buffer = r->vertexTransferBuffer };
        SDL_GPUBufferRegion bufReg = { .buffer = r->vertexBuffer,
                                       .size = r->vertexCount * sizeof(MenuVertex) };
        SDL_UploadToGPUBuffer(cp, &tbLoc, &bufReg, false);
        SDL_EndGPUCopyPass(cp);
    }

    // Phase 2: Render pass — replay all recorded draw commands
    EnsureDepthTexture(r);

    SDL_GPUColorTargetInfo ct = {0};
    ct.texture = r->swapchainTexture;
    ct.load_op = SDL_GPU_LOADOP_CLEAR;
    ct.store_op = SDL_GPU_STOREOP_STORE;
    ct.clear_color = (SDL_FColor){0, 0, 0, 1};

    SDL_GPUDepthStencilTargetInfo dsi = {0};
    dsi.texture = r->depthTexture;
    dsi.load_op = SDL_GPU_LOADOP_CLEAR;
    dsi.store_op = SDL_GPU_STOREOP_DONT_CARE;
    dsi.clear_depth = 1.0f;

    SDL_GPURenderPass *renderPass = SDL_BeginGPURenderPass(r->cmdBuf, &ct, 1,
        r->depthTexture ? &dsi : NULL);

    SDL_GPUViewport vp = {0};
    ROLLERGetPresentViewport(r->swapchainWidth, r->swapchainHeight,
                             (float)MENU_WIDTH / (float)MENU_HEIGHT,
                             &vp);
    SDL_SetGPUViewport(renderPass, &vp);

    // Background 2D draws (behind 3D preview)
    ReplayDrawsLayer(r, renderPass, MENU_LAYER_BACKGROUND, MENU_LAYER_BACKGROUND);

    // 3D mesh draws (car/track previews)
    ReplayMeshDraws(r, renderPass);

    // Restore full viewport for foreground 2D draws
    SDL_SetGPUViewport(renderPass, &vp);

    // Foreground 2D draws (on top of 3D preview)
    ReplayDrawsLayer(r, renderPass, MENU_LAYER_FOREGROUND, MENU_LAYER_FOREGROUND);

    SDL_EndGPURenderPass(renderPass);
    if (!r->window) {
        ReadBackSnapshotFrame(r);
        return;
    }
    debug_overlay_render(ROLLERGetDebugOverlay(), r->cmdBuf,
                         r->swapchainTexture, r->swapchainWidth, r->swapchainHeight);
    SDL_SubmitGPUCommandBuffer(r->cmdBuf);
    r->cmdBuf = NULL;
}

//---------------------------------------------------------------------------
// Asset conversion
//---------------------------------------------------------------------------

int menu_render_gpu_load_blocks(MenuRendererGPU *r, int slot, tBlockHeader *blocks, const tColor *pal,
                               uint32 blocksBytes)
{
    if (!r || slot < 0 || slot >= MAX_SLOTS || !blocks || !pal) return 0;
    menu_render_gpu_free_blocks(r, slot);

    // Count valid sub-blocks
    int count = 0;
    for (int i = 0; i < MAX_BLOCKS_PER_SLOT; i++) {
        if (blocks[i].iWidth <= 0 || blocks[i].iHeight <= 0 || blocks[i].iDataOffset <= 0)
            break;
        if (blocks[i].iWidth > MENU_WIDTH || blocks[i].iHeight > MENU_HEIGHT)
            break;
        count++;
    }

    // Prefer caller-supplied size (captured when pointer was live in mem_blocks).
    // Fall back to getbuffer_size in case the caller passed 0 (unknown).
    uint32 bufSize = blocksBytes ? blocksBytes : getbuffer_size(blocks);

    if (count == 0) {
        // Full-screen background (raw pixels, no block headers)
        int pixCount = MENU_WIDTH * MENU_HEIGHT;
        if (bufSize > 0 && (uint32)pixCount > bufSize)
            pixCount = (int)bufSize;
        uint8 *rgba = calloc(MENU_WIDTH * MENU_HEIGHT, 4);
        if (!rgba) return 0;
        IndexedToRGBA((uint8 *)blocks, pal, rgba, pixCount);
        r->backgroundTextures[slot] = scene_render_gpu_upload_rgba(r->device, rgba, MENU_WIDTH, MENU_HEIGHT, false);
        r->backgroundHD[slot] = false;
        free(rgba);
        if (pixCount == MENU_WIDTH * MENU_HEIGHT) {
            int sw = 0, sh = 0;
            uint8 *sharp = menu_art_make((uint8 *)blocks, MENU_WIDTH, MENU_HEIGHT, pal, &sw, &sh);
            if (sharp) {
                r->backgroundSharp[slot] = scene_render_gpu_upload_rgba(r->device, sharp, sw, sh, true);
                free(sharp);
            }
        }
        return r->backgroundTextures[slot] != NULL;
    }

    r->slotTextures[slot] = calloc(count, sizeof(MenuTexture));
    if (!r->slotTextures[slot])
        return 0;
    r->slotTextureCount[slot] = count;

    for (int i = 0; i < count; i++) {
        int w = blocks[i].iWidth, h = blocks[i].iHeight;
        int pixCount = w * h;
        if (bufSize > 0 && blocks[i].iDataOffset >= 0) {
            uint32 avail = (uint32)blocks[i].iDataOffset < bufSize
                           ? bufSize - (uint32)blocks[i].iDataOffset : 0u;
            if ((uint32)pixCount > avail)
                pixCount = (int)avail;
        }
        uint8 *src = (uint8 *)blocks + blocks[i].iDataOffset;
        uint8 *rgba = calloc(w * h, 4);
        if (!rgba) {
            menu_render_gpu_free_blocks(r, slot);
            return 0;
        }
        if (pixCount > 0)
            IndexedToRGBA(src, pal, rgba, pixCount);
        /* FAT3D: ink box for the modern menu font */
        {
            short l = (short)w, t = (short)h, rr = -1, b = -1;
            bool dark = false;
            for (int p = 0; p < pixCount; p++) {
                if (!src[p]) continue;
                if (src[p] != 0x8F && pal[src[p]].byR + pal[src[p]].byG + pal[src[p]].byB < 24)
                    dark = true;
                short px = (short)(p % w), py = (short)(p / w);
                if (px < l) l = px;
                if (px > rr) rr = px;
                if (py < t) t = py;
                if (py > b) b = py;
            }
            r->slotTextures[slot][i].inkL = l;
            r->slotTextures[slot][i].inkT = t;
            r->slotTextures[slot][i].inkR = rr;
            r->slotTextures[slot][i].inkB = b;
            r->slotTextures[slot][i].outlined = dark;
        }
        r->slotTextures[slot][i].texture = scene_render_gpu_upload_rgba(r->device, rgba, w, h, false);
        r->slotTextures[slot][i].width = w;
        r->slotTextures[slot][i].height = h;
        free(rgba);
        r->slotTextures[slot][i].sharp = NULL;
        if (pixCount == w * h) {
            int sw = 0, sh = 0;
            uint8 *sharp = menu_art_make(src, w, h, pal, &sw, &sh);
            if (sharp) {
                r->slotTextures[slot][i].sharp = scene_render_gpu_upload_rgba(r->device, sharp, sw, sh, true);
                free(sharp);
            }
        }
        if (!r->slotTextures[slot][i].texture) {
            menu_render_gpu_free_blocks(r, slot);
            return 0;
        }
    }
    return count;
}

void menu_render_gpu_free_blocks(MenuRendererGPU *r, int slot)
{
    if (slot < 0 || slot >= MAX_SLOTS) return;
    if (r->slotTextures[slot]) {
        for (int i = 0; i < r->slotTextureCount[slot]; i++) {
            if (r->slotTextures[slot][i].texture)
                SDL_ReleaseGPUTexture(r->device, r->slotTextures[slot][i].texture);
            if (r->slotTextures[slot][i].sharp)
                SDL_ReleaseGPUTexture(r->device, r->slotTextures[slot][i].sharp);
        }
        free(r->slotTextures[slot]);
        r->slotTextures[slot] = NULL;
        r->slotTextureCount[slot] = 0;
    }
    if (r->backgroundTextures[slot]) {
        SDL_ReleaseGPUTexture(r->device, r->backgroundTextures[slot]);
        r->backgroundTextures[slot] = NULL;
        r->backgroundHD[slot] = false;
    }
    if (r->backgroundSharp[slot]) {
        SDL_ReleaseGPUTexture(r->device, r->backgroundSharp[slot]);
        r->backgroundSharp[slot] = NULL;
    }
}

//---------------------------------------------------------------------------
// Draw calls
//---------------------------------------------------------------------------

void menu_render_gpu_background(MenuRendererGPU *r, int slot)
{
    if (slot < 0 || slot >= MAX_SLOTS || !r->backgroundTextures[slot]) return;
    SDL_GPUTexture *tex = r->backgroundTextures[slot];
    bool smooth = r->backgroundHD[slot];
    if (g_bModernMenuArt && r->backgroundSharp[slot] && !r->backgroundHD[slot]) {
        tex = r->backgroundSharp[slot];          /* a texture pack's picture comes first */
        smooth = true;
    }
    EmitQuad(r, 0, 0, MENU_WIDTH, MENU_HEIGHT, 0, 0, 1, 1);
    int before = r->drawCommandCount;
    RecordDraw(r, tex, 1.0f, -1, NULL);
    if (r->drawCommandCount > before)
        r->drawCommands[r->drawCommandCount - 1].smooth = smooth;
}

int menu_render_gpu_replace_background(MenuRendererGPU *r, int slot, const char *path)
{
    if (!r || slot < 0 || slot >= MAX_SLOTS || !path) return 0;
    SDL_PathInfo info;
    if (!SDL_GetPathInfo(path, &info) || info.type != SDL_PATHTYPE_FILE) return 0;
    SDL_Surface *loaded = IMG_Load(path);
    if (!loaded) {
        SDL_Log("HD-TEX: can't read %s: %s", path, SDL_GetError());
        return 0;
    }
    SDL_Surface *rgba = SDL_ConvertSurface(loaded, SDL_PIXELFORMAT_RGBA32);
    SDL_DestroySurface(loaded);
    if (!rgba) return 0;
    int w = rgba->w, h = rgba->h;
    uint8 *px = malloc((size_t)w * h * 4);
    if (px) {
        for (int y = 0; y < h; y++)
            memcpy(px + (size_t)y * w * 4, (const uint8 *)rgba->pixels + (size_t)y * rgba->pitch, (size_t)w * 4);
    }
    SDL_DestroySurface(rgba);
    SDL_GPUTexture *tex = px ? scene_render_gpu_upload_rgba(r->device, px, w, h, false) : NULL;
    free(px);
    if (!tex) return 0;
    if (r->backgroundTextures[slot])
        SDL_ReleaseGPUTexture(r->device, r->backgroundTextures[slot]);
    r->backgroundTextures[slot] = tex;
    r->backgroundHD[slot] = true;
    SDL_Log("HD-TEX: menu background slot %d from %s (%dx%d)", slot, path, w, h);
    return 1;
}

static void menu_render_gpu_solid_quad(MenuRendererGPU *r, int x, int y,
                                       int width, int height, uint8 colorIdx,
                                       const tColor *pal);

void menu_render_gpu_sprite(MenuRendererGPU *r, int slot, int blockIdx, int x, int y,
                        int transparentIdx, const tColor *pal)
{
    if (slot < 0 || slot >= MAX_SLOTS) return;
    if (!r->slotTextures[slot] || blockIdx >= r->slotTextureCount[slot]) return;
    MenuTexture *mt = &r->slotTextures[slot][blockIdx];
    if (!mt->texture) return;
    if (g_bModernMenuArt && mt->sharp) {
        /* FAT3D: the sharp picture in the same place, filtered, with soft
         * edges. Drawn without see-through, the 1995 block showed index 0 in
         * its palette colour: lay that colour down first. */
        if (transparentIdx < 0 && pal)
            menu_render_gpu_solid_quad(r, x, y, mt->width, mt->height, 0, pal);
        EmitQuad(r, (float)x, (float)y, (float)mt->width, (float)mt->height, 0, 0, 1, 1);
        int before = r->drawCommandCount;
        RecordDraw(r, mt->sharp, 1.0f, -1, NULL);
        if (r->drawCommandCount > before) {
            DrawCommand *cmd = &r->drawCommands[r->drawCommandCount - 1];
            cmd->smooth = true;
            cmd->uniforms.transparentR = cmd->uniforms.transparentG = cmd->uniforms.transparentB = -2.0f;
        }
        return;
    }
    EmitQuad(r, (float)x, (float)y, (float)mt->width, (float)mt->height, 0, 0, 1, 1);
    RecordDraw(r, mt->texture, 1.0f, transparentIdx, pal);
}

static void menu_render_gpu_solid_quad(MenuRendererGPU *r, int x, int y,
                                       int width, int height, uint8 colorIdx,
                                       const tColor *pal)
{
    if (!r->whiteTexture || width <= 0 || height <= 0) return;
    EmitQuad(r, (float)x, (float)y, (float)width, (float)height, 0, 0, 1, 1);
    RecordDrawSolidColor(r, r->whiteTexture, colorIdx, pal);
}

void menu_render_gpu_box(MenuRendererGPU *r, int x, int y, int width,
                         int height, uint8 colorIdx, const tColor *pal)
{
    int x2;
    int y2;

    if (!r || width <= 1 || height <= 1)
        return;

    x2 = x + width - 1;
    y2 = y + height - 1;
    if (x2 < 0 || y2 < 0 || x >= MENU_WIDTH || y >= MENU_HEIGHT)
        return;

    if (x < 0)
        x = 0;
    if (y < 0)
        y = 0;
    if (x2 >= MENU_WIDTH)
        x2 = MENU_WIDTH - 1;
    if (y2 >= MENU_HEIGHT)
        y2 = MENU_HEIGHT - 1;
    if (x2 <= x || y2 <= y)
        return;

    width = x2 - x + 1;
    height = y2 - y + 1;
    menu_render_gpu_solid_quad(r, x, y, width, 1, colorIdx, pal);
    menu_render_gpu_solid_quad(r, x, y2, width, 1, colorIdx, pal);
    if (height > 2) {
        menu_render_gpu_solid_quad(r, x, y + 1, 1, height - 2, colorIdx, pal);
        menu_render_gpu_solid_quad(r, x2, y + 1, 1, height - 2, colorIdx, pal);
    }
}

/* Solid filled rectangle (menu_render_gpu_box above is outline-only, matching
 * SW's box_screen -- this is the separate primitive for a filled area, e.g.
 * a volume bar's fill portion). */
void menu_render_gpu_fill(MenuRendererGPU *r, int x, int y, int width,
                          int height, uint8 colorIdx, const tColor *pal)
{
    int x2;
    int y2;

    if (!r || width <= 0 || height <= 0)
        return;

    x2 = x + width - 1;
    y2 = y + height - 1;
    if (x2 < 0 || y2 < 0 || x >= MENU_WIDTH || y >= MENU_HEIGHT)
        return;

    if (x < 0)
        x = 0;
    if (y < 0)
        y = 0;
    if (x2 >= MENU_WIDTH)
        x2 = MENU_WIDTH - 1;
    if (y2 >= MENU_HEIGHT)
        y2 = MENU_HEIGHT - 1;
    if (x2 < x || y2 < y)
        return;

    menu_render_gpu_solid_quad(r, x, y, x2 - x + 1, y2 - y + 1, colorIdx, pal);
}

//---------------------------------------------------------------------------
// Text rendering
//---------------------------------------------------------------------------

//---------------------------------------------------------------------------
// FAT3D: "Modern menu font"
//
// Martian Mono letters (menu_font_hd.h) drawn in place of the 1995 menu font.
// Each letter keeps the original's spacing: it is centred on the old letter's
// ink, sits on the old baseline (the bottom of the font's H) and has the old
// capital height, squeezed sideways only if it would be wider than the old
// letter's block. So every line keeps its length, alignment and position.
// Only letters, digits and plain punctuation change; anything else (accented
// letters, the arrows and symbols some codes hold) keeps its 1995 glyph.
//---------------------------------------------------------------------------

static short s_fontHDIndex[MENU_FONT_HD_SETS][128];
static bool s_fontHDIndexBuilt;

static void FontHDBuildIndex(void)
{
    if (s_fontHDIndexBuilt) return;
    memset(s_fontHDIndex, -1, sizeof(s_fontHDIndex));
    for (int i = 0; i < MENU_FONT_HD_GLYPH_COUNT; i++) {
        const MenuFontHDGlyph *hg = &menu_font_hd_glyphs[i];
        if (hg->set < MENU_FONT_HD_SETS)
            s_fontHDIndex[hg->set][(unsigned char)hg->ch & 127] = (short)i;
    }
    s_fontHDIndexBuilt = true;
}

/* The letters, loaded once (whatever the setting: picture screens drawn
 * with the setting on keep their modern letters until they close). */
static bool FontHDLoad(MenuRendererGPU *r)
{
    if (!r->fontHD && !r->fontHDTried) {
        r->fontHDTried = true;
        FontHDBuildIndex();
        SDL_IOStream *io = SDL_IOFromConstMem(menu_font_hd_png, menu_font_hd_png_size);
        SDL_Surface *loaded = io ? IMG_Load_IO(io, true) : NULL;
        SDL_Surface *rgba = loaded ? SDL_ConvertSurface(loaded, SDL_PIXELFORMAT_RGBA32) : NULL;
        if (loaded) SDL_DestroySurface(loaded);
        if (rgba) {
            int w = rgba->w, h = rgba->h;
            uint8 *px = malloc((size_t)w * h * 4);
            if (px) {
                for (int y = 0; y < h; y++)
                    memcpy(px + (size_t)y * w * 4, (const uint8 *)rgba->pixels + (size_t)y * rgba->pitch, (size_t)w * 4);
                r->fontHD = scene_render_gpu_upload_rgba(r->device, px, w, h, true);
                r->fontHDW = w;
                r->fontHDH = h;
                free(px);
            }
            SDL_DestroySurface(rgba);
        }
        if (!r->fontHD)
            SDL_Log("Modern menu font: could not load the letters (%s); using the 1995 font", SDL_GetError());
    }
    return r->fontHD != NULL;
}

static bool FontHDReady(MenuRendererGPU *r)
{
    return g_bModernMenuFont && FontHDLoad(r);
}

bool menu_render_gpu_font_ready(MenuRendererGPU *r)
{
    return r && FontHDReady(r);
}

/* The modern letter (from letter set `set`) for one character of menu text,
 * or NULL to keep the 1995 glyph. The 1995 fonts have capitals only, so a
 * small letter that maps to the same glyph as its capital is drawn as the
 * capital. */
static const MenuFontHDGlyph *FontHDGlyph(int set, const char *mappingTable, char c)
{
    unsigned char u = (unsigned char)c;
    if (u >= 'a' && u <= 'z' && mappingTable && mappingTable[u] == mappingTable[u - 32])
        u = (unsigned char)(u - 32);
    if (u >= 128 || s_fontHDIndex[set][u] < 0) return NULL;
    return &menu_font_hd_glyphs[s_fontHDIndex[set][u]];
}

char menu_render_gpu_font_char(bool bBold, const char *mappingTable, char c)
{
    FontHDBuildIndex();
    const MenuFontHDGlyph *hd = FontHDGlyph(bBold ? MENU_FONT_HD_BOLD : MENU_FONT_HD_NARROW,
                                            mappingTable, c);
    return hd ? hd->ch : 0;
}

/* Capital height and baseline of a 1995 font, from its H (in glyph pixels;
 * the baseline is measured from the text's y). For an outlined font (the big
 * one) the one-pixel outline is left out. False if the font has no H. */
static bool FontHDMetrics(MenuRendererGPU *r, int fontSlot, const char *mappingTable,
                          const int *charVOffsets, int *pCap, int *pBase, bool *pOutlined)
{
    uint8 idx = (uint8)mappingTable['H'];
    if (idx >= r->slotTextureCount[fontSlot]) return false;
    const MenuTexture *g = &r->slotTextures[fontSlot][idx];
    if (g->inkR < g->inkL || g->inkB < g->inkT) return false;
    int o = g->outlined ? 1 : 0;
    *pCap = g->inkB - g->inkT + 1 - 2 * o;
    *pBase = (charVOffsets ? charVOffsets[idx] : 0) + g->inkB + 1 - o;
    *pOutlined = g->outlined;
    return *pCap >= 3;
}

/* One modern letter: its ink's left edge at inkX, on baseline baseY, sx and
 * sy menu pixels per atlas pixel, tinted (cr, cg, cb). */
static void FontHDEmit(MenuRendererGPU *r, const MenuFontHDGlyph *hd, float inkX, float baseY,
                       float sx, float sy, float cr, float cg, float cb)
{
    const float M = (float)MENU_FONT_HD_MARGIN;
    float inkW = (float)(hd->x1 - hd->x0), inkH = (float)(hd->y1 - hd->y0);
    float u0 = ((float)hd->ax - M) / (float)r->fontHDW;
    float v0 = ((float)hd->ay - M) / (float)r->fontHDH;
    float u1 = ((float)hd->ax + inkW + M) / (float)r->fontHDW;
    float v1 = ((float)hd->ay + inkH + M) / (float)r->fontHDH;

    int before = r->vertexCount;
    EmitQuad(r, inkX - M * sx, baseY + ((float)hd->y0 - M) * sy,
             (inkW + 2.0f * M) * sx, (inkH + 2.0f * M) * sy, u0, v0, u1, v1);
    if (r->vertexCount == before) return;          /* no room for the quad */
    if (r->drawCommandCount > 0) {
        /* Same texture, layer and tint as the draw just before (and its
         * quads end where this one starts): add the letter to that draw. */
        DrawCommand *prev = &r->drawCommands[r->drawCommandCount - 1];
        if (prev->texture == r->fontHD && prev->smooth && prev->layer == r->currentLayer &&
            prev->vertexOffset + prev->vertexCount == before &&
            prev->uniforms.transparentR < -1.5f &&
            prev->uniforms.replaceToR == cr && prev->uniforms.replaceToG == cg &&
            prev->uniforms.replaceToB == cb) {
            prev->vertexCount += 6;
            return;
        }
    }
    if (r->drawCommandCount >= MAX_DRAW_COMMANDS) return;
    DrawCommand *cmd = &r->drawCommands[r->drawCommandCount++];
    cmd->texture = r->fontHD;
    cmd->vertexOffset = r->vertexCount - 6;
    cmd->vertexCount = 6;
    cmd->layer = r->currentLayer;
    cmd->smooth = true;                            /* filtered, with mipmaps */
    memset(&cmd->uniforms, 0, sizeof(cmd->uniforms));
    cmd->uniforms.alphaMul = 1.0f;
    cmd->uniforms.transparentR = -2.0f;            /* soft edges: keep the letter's alpha */
    cmd->uniforms.transparentG = -2.0f;
    cmd->uniforms.transparentB = -2.0f;
    cmd->uniforms.replaceFromR = 1.0f;             /* the letters are white: tint them */
    cmd->uniforms.replaceFromG = 1.0f;
    cmd->uniforms.replaceFromB = 1.0f;
    cmd->uniforms.replaceToR = cr;
    cmd->uniforms.replaceToG = cg;
    cmd->uniforms.replaceToB = cb;
}

static void FontHDColour(const tColor *pal, uint8 idx, float *pR, float *pG, float *pB)
{
    if (!pal) { *pR = *pG = *pB = 1.0f; return; }
    *pR = ColorToFloat(pal[idx].byR);
    *pG = ColorToFloat(pal[idx].byG);
    *pB = ColorToFloat(pal[idx].byB);
}

/* The plain menu font: one modern letter in the block of 1995 glyph g (block
 * top-left at cellX, drawn `scale` times its size), centred on the old ink,
 * squeezed sideways only if it would be wider than the old block. */
static void FontHDDraw(MenuRendererGPU *r, const MenuFontHDGlyph *hd, const MenuTexture *g,
                       float cellX, float baseY, float capPx, float scale,
                       uint8 colorReplace, const tColor *pal)
{
    float s = capPx / (float)MENU_FONT_HD_CAP;     /* menu pixels per atlas pixel */
    float inkW = (float)(hd->x1 - hd->x0);
    float avail = (float)g->width * scale;
    float sx = s;
    if (inkW * sx > avail && inkW > 0.0f)
        sx = avail / inkW;
    float cx = (g->inkR >= g->inkL) ? cellX + (float)(g->inkL + g->inkR + 1) * 0.5f * scale
                                    : cellX + avail * 0.5f;
    float cr, cg, cb;
    FontHDColour(pal, colorReplace, &cr, &cg, &cb);
    FontHDEmit(r, hd, cx - inkW * 0.5f * sx, baseY, sx, s, cr, cg, cb);
}

/* The big outlined font is proportional, so its lines are laid out whole:
 * evenly spaced modern letters with a black outline, aligned like the
 * original line and squeezed only if longer than it. widthLimit and the
 * alignment are the original line's (as drawn: scaled lines pass their
 * scaled width, capital height and glyphScale). */
static void FontHDDrawOutlinedLine(MenuRendererGPU *r, int fontSlot, const char *text,
                                   const char *mappingTable, int *charVOffsets, float x, int y,
                                   float baseY, float widthLimit, int alignment, float capPx,
                                   float glyphScale, uint8 colorReplace, const tColor *pal)
{
    float s = capPx / (float)MENU_FONT_HD_CAP;
    float adv = (float)menu_font_hd_advance[MENU_FONT_HD_WIDE] * s;
    int count = r->slotTextureCount[fontSlot];

    float w = 0.0f;
    for (const char *p = text; *p; p++) {
        if (*p == '\n') continue;
        uint8 idx = mappingTable[(uint8)*p];
        if (idx == 0xFF) { w += adv; continue; }
        if (idx >= count) continue;
        w += FontHDGlyph(MENU_FONT_HD_WIDE, mappingTable, *p)
             ? adv : (float)(r->slotTextures[fontSlot][idx].width + 1) * glyphScale;
    }
    float k = (w > widthLimit && w > 0.0f) ? widthLimit / w : 1.0f;
    float startX = x;
    if (alignment == 1) startX = x - w * k * 0.5f;
    else if (alignment == 2) startX = x - w * k;

    float cr, cg, cb;
    FontHDColour(pal, colorReplace, &cr, &cg, &cb);
    /* All the outlines first, so no outline covers a neighbouring letter. */
    for (int pass = 0; pass < 2; pass++) {
        float pen = startX;
        for (const char *p = text; *p; p++) {
            if (*p == '\n') continue;
            uint8 idx = mappingTable[(uint8)*p];
            if (idx == 0xFF) { pen += adv * k; continue; }
            if (idx >= count) continue;
            MenuTexture *g = &r->slotTextures[fontSlot][idx];
            const MenuFontHDGlyph *hd = FontHDGlyph(MENU_FONT_HD_WIDE, mappingTable, *p);
            if (hd) {
                const MenuFontHDGlyph *ol = FontHDGlyph(MENU_FONT_HD_WIDE_OUTLINE, mappingTable, *p);
                if (pass == 0 && ol)
                    FontHDEmit(r, ol, pen + (float)ol->x0 * s * k, baseY, s * k, s, 0.0f, 0.0f, 0.0f);
                else if (pass == 1)
                    FontHDEmit(r, hd, pen + (float)hd->x0 * s * k, baseY, s * k, s, cr, cg, cb);
                pen += adv * k;
            } else {
                if (pass == 1 && g->texture) {
                    int cy = y + (charVOffsets ? charVOffsets[idx] : 0);
                    EmitQuad(r, pen, (float)cy, (float)g->width * glyphScale,
                             (float)g->height * glyphScale, 0, 0, 1, 1);
                    RecordDrawWithColorReplace(r, g->texture, 1.0f, 0x8F, colorReplace, pal);
                }
                pen += (float)(g->width + 1) * glyphScale * k;
            }
        }
    }
}

void menu_render_gpu_text(MenuRendererGPU *r, int fontSlot, const char *text,
                      const char *mappingTable, int *charVOffsets,
                      int x, int y, uint8 colorReplace, int alignment,
                      const tColor *pal)
{
    if (!text || fontSlot < 0 || fontSlot >= MAX_SLOTS || !r->slotTextures[fontSlot])
        return;

    // Pass 1: measure width
    int totalWidth = 0;
    for (const char *p = text; *p; p++) {
        if (*p == '\n') continue;
        uint8 idx = mappingTable[(uint8)*p];
        if (idx == 0xFF) { totalWidth += 8; continue; }
        if (idx < r->slotTextureCount[fontSlot])
            totalWidth += r->slotTextures[fontSlot][idx].width + 1;
    }
    if (totalWidth > 0) totalWidth--;

    // Apply alignment
    int curX = x;
    if (alignment == 1) curX = x - totalWidth / 2;
    else if (alignment == 2) curX = x - totalWidth;

    int hdCap = 0, hdBase = 0;
    bool bOutlined = false;
    bool bHD = FontHDReady(r) && FontHDMetrics(r, fontSlot, mappingTable, charVOffsets,
                                                &hdCap, &hdBase, &bOutlined);
    if (bHD && bOutlined) {
        FontHDDrawOutlinedLine(r, fontSlot, text, mappingTable, charVOffsets, (float)x, y,
                               (float)(y + hdBase), (float)totalWidth, alignment, (float)hdCap,
                               1.0f, colorReplace, pal);
        return;
    }

    // Pass 2: render glyphs
    for (const char *p = text; *p; p++) {
        if (*p == '\n') continue;
        uint8 idx = mappingTable[(uint8)*p];
        if (idx == 0xFF) { curX += 8; continue; }
        if (idx >= r->slotTextureCount[fontSlot]) continue;

        MenuTexture *g = &r->slotTextures[fontSlot][idx];
        if (!g->texture) continue;

        int cy = y + (charVOffsets ? charVOffsets[idx] : 0);
        const MenuFontHDGlyph *hd = bHD ? FontHDGlyph(MENU_FONT_HD_NARROW, mappingTable, *p) : NULL;

        if (hd) {
            FontHDDraw(r, hd, g, (float)curX, (float)(y + hdBase), (float)hdCap, 1.0f,
                       colorReplace, pal);
        } else if (g_bModernMenuArt && g->sharp) {
            /* FAT3D: a font block with a sharp picture (the menus' purple
             * highlight, drawn as '~'); it has no text colour to replace */
            EmitQuad(r, (float)curX, (float)cy, (float)g->width, (float)g->height,
                     0, 0, 1, 1);
            int before = r->drawCommandCount;
            RecordDraw(r, g->sharp, 1.0f, -1, NULL);
            if (r->drawCommandCount > before) {
                DrawCommand *cmd = &r->drawCommands[r->drawCommandCount - 1];
                cmd->smooth = true;
                cmd->uniforms.transparentR = cmd->uniforms.transparentG = cmd->uniforms.transparentB = -2.0f;
            }
        } else {
            EmitQuad(r, (float)curX, (float)cy, (float)g->width, (float)g->height,
                     0, 0, 1, 1);
            RecordDrawWithColorReplace(r, g->texture, 1.0f, 0x8F, colorReplace, pal);
        }

        curX += g->width + 1;
    }
}

void menu_render_gpu_scaled_text(MenuRendererGPU *r, int fontSlot, const char *text,
                             const char *mappingTable, int *charVOffsets,
                             int x, int y, uint8 colorReplace,
                             unsigned int alignment, int clipLeft, int clipRight,
                             const tColor *pal)
{
    if (!text || fontSlot < 0 || fontSlot >= MAX_SLOTS || !r->slotTextures[fontSlot])
        return;

    // Measure unscaled width
    int totalWidth = 0;
    for (const char *p = text; *p; p++) {
        uint8 idx = (uint8)mappingTable[(uint8)*p];
        if (idx < r->slotTextureCount[fontSlot])
            totalWidth += r->slotTextures[fontSlot][idx].width + 1;
    }
    if (totalWidth > 0) totalWidth--;

    // Scale factor
    int avail = clipRight - clipLeft;
    float scale = 1.0f;
    if (totalWidth > avail && avail > 0)
        scale = (float)avail / (float)totalWidth;

    float scaledWidth = totalWidth * scale;

    // Alignment
    float startX = (float)x;
    if (alignment == 1) startX = x - scaledWidth / 2.0f;
    else if (alignment == 2) startX = x - scaledWidth;

    int hdCap = 0, hdBase = 0;
    bool bOutlined = false;
    bool bHD = FontHDReady(r) && FontHDMetrics(r, fontSlot, mappingTable, charVOffsets,
                                                &hdCap, &hdBase, &bOutlined);
    /* The H's baseline in a scaled line: its offset is unscaled, its pixels are. */
    int hIdx = (uint8)mappingTable['H'];
    float hdBaseScaled = bHD ? (float)(charVOffsets ? charVOffsets[hIdx] : 0)
                               + (float)(hdBase - (charVOffsets ? charVOffsets[hIdx] : 0)) * scale
                             : 0.0f;

    if (bHD && bOutlined) {
        /* FAT3D: the 1995 letters outside clipLeft..clipRight are skipped
         * (the graphics page's PERSPECTIVE CORRECTION loses "PERS" under the
         * left panel); the modern line is squeezed to fit there instead,
         * keeping its alignment point. */
        float limit = scaledWidth, room;
        if (alignment == 2)
            room = (float)(x - clipLeft);
        else if (alignment == 1)
            room = 2.0f * fminf((float)(x - clipLeft), (float)(clipRight - x));
        else
            room = (float)(clipRight - x);
        if (room > 0.0f && room < limit)
            limit = room;
        FontHDDrawOutlinedLine(r, fontSlot, text, mappingTable, charVOffsets, (float)x, y,
                               (float)y + hdBaseScaled, limit, (int)alignment,
                               (float)hdCap * scale, scale, (uint8)colorReplace, pal);
        return;
    }

    // Render scaled glyphs
    float curX = startX;
    for (const char *p = text; *p; p++) {
        if (*p == '\n') continue;
        uint8 idx = (uint8)mappingTable[(uint8)*p];
        if (idx == 0xFF) { curX += 8 * scale; continue; }
        if (idx >= r->slotTextureCount[fontSlot]) continue;

        MenuTexture *g = &r->slotTextures[fontSlot][idx];
        if (!g->texture) { curX += scale; continue; }

        float cw = g->width * scale;
        float ch = g->height * scale;
        int cy = y + (charVOffsets ? charVOffsets[idx] : 0);

        if (curX + cw >= clipLeft && curX <= clipRight) {
            const MenuFontHDGlyph *hd = bHD ? FontHDGlyph(MENU_FONT_HD_NARROW, mappingTable, *p) : NULL;
            if (hd) {
                FontHDDraw(r, hd, g, curX, (float)y + hdBaseScaled, (float)hdCap * scale, scale,
                           (uint8)colorReplace, pal);
            } else {
                EmitQuad(r, curX, (float)cy, cw, ch, 0, 0, 1, 1);
                RecordDrawWithColorReplace(r, g->texture, 1.0f, 0x8F,
                                           (uint8)colorReplace, pal);
            }
        }

        curX += cw + scale;
    }
}

//---------------------------------------------------------------------------
// Fade system
//---------------------------------------------------------------------------

//---------------------------------------------------------------------------
// FAT3D: screens drawn as one 640x400 picture (results tables and the like),
// shown with the modern font on top. See picture_text.h.
//---------------------------------------------------------------------------

/* One bold line (font4 / font5): evenly spaced modern letters, aligned like
 * the original line and squeezed only if longer than it. */
static void PictureBoldLine(MenuRendererGPU *r, const PictureTextGlyph *g, int n, const tColor *pal)
{
    float s = (float)g->nCap / (float)MENU_FONT_HD_CAP;
    float adv = (float)menu_font_hd_advance[MENU_FONT_HD_BOLD] * s;
    float w = adv * (float)n;
    float limit = (float)g->nLineW;
    float k = (w > limit && w > 0.0f) ? limit / w : 1.0f;
    float pen = (float)g->nLineX;
    if (g->byAlign == 1) pen -= w * k * 0.5f;
    else if (g->byAlign == 2) pen -= w * k;
    for (int i = 0; i < n; i++, pen += adv * k) {
        const MenuFontHDGlyph *hd = (g[i].ch == ' ') ? NULL
            : FontHDGlyph(MENU_FONT_HD_BOLD, NULL, g[i].ch);
        if (!hd) continue;
        float cr, cg, cb;
        FontHDColour(pal, g[i].byColour, &cr, &cg, &cb);
        /* centred in its advance, like a monospaced font sets it */
        float inkW = (float)(hd->x1 - hd->x0);
        float x = pen + (adv - inkW * s) * 0.5f * k;
        FontHDEmit(r, hd, x, (float)g->nBaseY, s * k, s, cr, cg, cb);
    }
}

static const MeshPreview *SmallCarMesh(MenuRendererGPU *r, int iDesign);
static void QueueSmallCar(MenuRendererGPU *r, const MeshPreview *m,
                          float x, float y, float w, float h, float fDark);

bool menu_render_gpu_present_picture(MenuRendererGPU *r, const uint8 *indexed, const tColor *pal)
{
    if (!r || !indexed || !pal) return false;
    /* FAT3D: the 3D cars this screen needs, built before the frame records
     * anything (making GPU buffers mid-frame isn't safe: scene_render_gpu.c,
     * prepare_frame_textures). */
    {
        const PictureTextGlyph *pg = picture_text_glyphs();
        int pn = picture_text_count();
        for (int i = 0; i < pn; i++)
            if (pg[i].byKind == PICTURE_TEXT_CAR)
                SmallCarMesh(r, (int)pg[i].ch);
    }
    const Uint32 W = MENU_WIDTH, H = MENU_HEIGHT;
    if (!r->picture) {
        SDL_GPUTextureCreateInfo ti = {0};
        ti.type = SDL_GPU_TEXTURETYPE_2D;
        ti.format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
        ti.width = W;
        ti.height = H;
        ti.layer_count_or_depth = 1;
        ti.num_levels = 1;
        ti.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER;
        r->picture = SDL_CreateGPUTexture(r->device, &ti);
    }
    if (!r->pictureTransfer) {
        SDL_GPUTransferBufferCreateInfo tbi = {0};
        tbi.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
        tbi.size = W * H * 4u;
        r->pictureTransfer = SDL_CreateGPUTransferBuffer(r->device, &tbi);
    }
    if (!r->picture || !r->pictureTransfer) return false;

    /* The picture screens fade with the palette, not with the menu fade. */
    float fadeAlpha = r->fadeAlpha;
    int fadeActive = r->fadeActive;
    r->fadeAlpha = 0.0f;
    r->fadeActive = 0;

    /* FAT3D: how far the screen has faded (the picture and the letters fade
     * with the palette itself; the 3D cars and a sharp frame by this). */
    float fLit = 1.0f;
    {
        int iNow = 0, iFull = 0;
        for (int c = 0; c < 256; c++) {
            iNow += pal[c].byR + pal[c].byG + pal[c].byB;
            iFull += palette[c].byR + palette[c].byG + palette[c].byB;
        }
        if (iFull > 0 && iNow < iFull) fLit = (float)iNow / (float)iFull;
    }
    SDL_GPUTexture *sharp = menu_render_gpu_sharp_frame_active(r) ? r->sharpFrames[r->sharpFrame] : NULL;

    menu_render_gpu_begin_frame(r);
    if (r->cmdBuf && sharp) {
        EmitQuad(r, 0, 0, (float)W, (float)H, 0, 0, 1, 1);
        int before = r->drawCommandCount;
        RecordDraw(r, sharp, 1.0f, -1, NULL);
        if (r->drawCommandCount > before)
            r->drawCommands[r->drawCommandCount - 1].smooth = true;
        if (fLit < 1.0f && r->blackTexture) {
            EmitQuad(r, 0, 0, (float)W, (float)H, 0, 0, 1, 1);
            RecordDraw(r, r->blackTexture, 1.0f - fLit, -1, NULL);
        }
    } else if (r->cmdBuf) {
        uint8 *px = SDL_MapGPUTransferBuffer(r->device, r->pictureTransfer, true);
        if (px) {
            for (Uint32 i = 0; i < W * H; i++) {
                /* The 1995 results backgrounds (result.bm and friends) have a
                 * damaged last column, stray specks of other colours; scaled
                 * up they show as a dotted line down the right edge. That
                 * column is drawn as a copy of the one beside it. */
                Uint32 src = (i % W == W - 1) ? i - 1 : i;
                const tColor *c = &pal[indexed[src]];
                px[i * 4 + 0] = (uint8)((c->byR * 255) / 63);
                px[i * 4 + 1] = (uint8)((c->byG * 255) / 63);
                px[i * 4 + 2] = (uint8)((c->byB * 255) / 63);
                px[i * 4 + 3] = 255;
            }
            SDL_UnmapGPUTransferBuffer(r->device, r->pictureTransfer);
            SDL_GPUCopyPass *cp = SDL_BeginGPUCopyPass(r->cmdBuf);
            SDL_GPUTextureTransferInfo src = { .transfer_buffer = r->pictureTransfer };
            SDL_GPUTextureRegion dst = { .texture = r->picture, .w = W, .h = H, .d = 1 };
            SDL_UploadToGPUTexture(cp, &src, &dst, true);
            SDL_EndGPUCopyPass(cp);
        }
        EmitQuad(r, 0, 0, (float)W, (float)H, 0, 0, 1, 1);
        RecordDraw(r, r->picture, 1.0f, -1, NULL);

        const PictureTextGlyph *g = picture_text_glyphs();
        int n = picture_text_count();
        if (n > 0 && FontHDLoad(r)) {
            for (int i = 0; i < n; ) {
                if (g[i].byKind == PICTURE_TEXT_CAR) {
                    /* A small car picture: the car's 3D model (else the 1995 picture). */
                    QueueSmallCar(r, SmallCarMesh(r, (int)g[i].ch), (float)g[i].nCellX, (float)g[i].nBaseY,
                                  (float)g[i].nCellW, (float)g[i].nCap, 1.0f - fLit);
                    i++;
                    continue;
                }
                if (g[i].byKind == PICTURE_TEXT_SKULL) {
                    /* The skull: outline, bones, skull and its shading stacked in the icon's box. */
                    static const char acLayer[4] = { 's', 'b', 'S', 'h' };
                    const uint8 abyTint[4] = { g[i].byTint3, g[i].byTint2, g[i].byColour, g[i].byTint2 };
                    for (int l = 0; l < 4; l++) {
                        const MenuFontHDGlyph *hd = FontHDGlyph(MENU_FONT_HD_TITLE, NULL, acLayer[l]);
                        if (!hd || hd->x1 <= hd->x0 || hd->y1 <= hd->y0) continue;
                        float sx = (float)g[i].nCellW / (float)(hd->x1 - hd->x0);
                        float sy = (float)g[i].nCap / (float)(hd->y1 - hd->y0);
                        float cr, cg, cb;
                        FontHDColour(pal, abyTint[l], &cr, &cg, &cb);
                        FontHDEmit(r, hd, (float)g[i].nCellX, (float)(g[i].nBaseY + g[i].nCap), sx, sy, cr, cg, cb);
                    }
                    i++;
                    continue;
                }
                if (g[i].byKind == PICTURE_TEXT_TITLE) {
                    /* A results title: the whole word stretched to the 1995 letters. */
                    const MenuFontHDGlyph *hd = FontHDGlyph(MENU_FONT_HD_TITLE, NULL, g[i].ch);
                    if (hd && hd->x1 > hd->x0 && hd->y1 > hd->y0) {
                        float sx = (float)g[i].nCellW / (float)(hd->x1 - hd->x0);
                        float sy = (float)g[i].nCap / (float)(hd->y1 - hd->y0);
                        float cr, cg, cb;
                        FontHDColour(pal, g[i].byColour, &cr, &cg, &cb);
                        FontHDEmit(r, hd, (float)g[i].nCellX, (float)g[i].nBaseY, sx, sy, cr, cg, cb);
                    }
                    i++;
                    continue;
                }
                if (g[i].byKind == PICTURE_TEXT_BOLD) {
                    int j = i + 1;
                    while (j < n && g[j].nLine == g[i].nLine) j++;
                    PictureBoldLine(r, &g[i], j - i, pal);
                    i = j;
                    continue;
                }
                /* The plain font: one letter in its old block, as in the menus. */
                const MenuFontHDGlyph *hd = FontHDGlyph(MENU_FONT_HD_NARROW, NULL, g[i].ch);
                if (hd) {
                    float s = (float)g[i].nCap / (float)MENU_FONT_HD_CAP;
                    float inkW = (float)(hd->x1 - hd->x0);
                    float sx = s;
                    if (inkW * sx > (float)g[i].nCellW && inkW > 0.0f)
                        sx = (float)g[i].nCellW / inkW;
                    float cx = (g[i].nInkR >= g[i].nInkL)
                        ? (float)g[i].nCellX + (float)(g[i].nInkL + g[i].nInkR + 1) * 0.5f
                        : (float)g[i].nCellX + (float)g[i].nCellW * 0.5f;
                    float cr, cg, cb;
                    FontHDColour(pal, g[i].byColour, &cr, &cg, &cb);
                    FontHDEmit(r, hd, cx - inkW * 0.5f * sx, (float)g[i].nBaseY, sx, s, cr, cg, cb);
                }
                i++;
            }
        }
    }
    menu_render_gpu_end_frame(r);

    r->fadeAlpha = fadeAlpha;
    r->fadeActive = fadeActive;
    return true;
}

void menu_render_gpu_begin_fade(MenuRendererGPU *r, int direction, int durationFrames)
{
    /* FAT3D: GPU menu snapshots are screenshots: no fades, like the
     * software scene snapshots. */
    if (!r->window) {
        r->fadeAlpha = 0.0f;
        r->fadeActive = 0;
        return;
    }
    if (durationFrames <= 0) durationFrames = 32;
    if (direction == 0) {
        // Fade out: overlay goes from transparent to opaque
        r->fadeStep = 1.0f / (float)durationFrames;
    } else {
        // Fade in: overlay goes from opaque to transparent
        r->fadeAlpha = 1.0f;
        r->fadeStep = -1.0f / (float)durationFrames;
    }
    r->fadeActive = 1;
}

int menu_render_gpu_fade_active(MenuRendererGPU *r) { return r->fadeActive; }

//---------------------------------------------------------------------------
// 4x4 matrix helpers (column-major, matching GPU convention)
// Column-major: m[col*4 + row], i.e. m[0..3]=col0, m[4..7]=col1, etc.
//---------------------------------------------------------------------------

static void Mat4Multiply(float *out, const float *a, const float *b)
{
    float tmp[16];
    for (int c = 0; c < 4; c++) {
        for (int r = 0; r < 4; r++) {
            tmp[c * 4 + r] =
                a[0 * 4 + r] * b[c * 4 + 0] +
                a[1 * 4 + r] * b[c * 4 + 1] +
                a[2 * 4 + r] * b[c * 4 + 2] +
                a[3 * 4 + r] * b[c * 4 + 3];
        }
    }
    memcpy(out, tmp, sizeof(tmp));
}

static void MakePerspective(float *m, float fovY, float aspect, float zNear, float zFar)
{
    memset(m, 0, 16 * sizeof(float));
    float f = 1.0f / tanf(fovY * 0.5f);
    m[0]  = f / aspect;
    m[5]  = f;
    m[10] = zFar / (zNear - zFar);
    m[11] = -1.0f;
    m[14] = (zNear * zFar) / (zNear - zFar);
}

static void MakeLookAt(float *m, float eyeX, float eyeY, float eyeZ,
                        float atX, float atY, float atZ)
{
    // Forward = normalize(at - eye)
    float fx = atX - eyeX, fy = atY - eyeY, fz = atZ - eyeZ;
    float flen = sqrtf(fx*fx + fy*fy + fz*fz);
    if (flen < 1e-6f) flen = 1.0f;
    fx /= flen; fy /= flen; fz /= flen;

    // Right = normalize(cross(forward, up))  where up = (0, 1, 0)
    // cross(f, (0,1,0)) = (-fz, 0, fx)
    float rx = -fz, ry = 0.0f, rz = fx;
    float rlen = sqrtf(rx*rx + ry*ry + rz*rz);
    if (rlen < 1e-6f) rlen = 1.0f;
    rx /= rlen; ry /= rlen; rz /= rlen;

    // True up = cross(right, forward)
    float ux = ry * fz - rz * fy;
    float uy = rz * fx - rx * fz;
    float uz = rx * fy - ry * fx;

    // Column-major view matrix
    m[0] = rx;   m[4] = ry;   m[8]  = rz;   m[12] = -(rx*eyeX + ry*eyeY + rz*eyeZ);
    m[1] = ux;   m[5] = uy;   m[9]  = uz;   m[13] = -(ux*eyeX + uy*eyeY + uz*eyeZ);
    m[2] = -fx;  m[6] = -fy;  m[10] = -fz;  m[14] =  (fx*eyeX + fy*eyeY + fz*eyeZ);
    m[3] = 0.0f; m[7] = 0.0f; m[11] = 0.0f; m[15] = 1.0f;
}

static void FreeMeshPreview(SDL_GPUDevice *dev, MeshPreview *mp, SDL_GPUTexture *whiteTexture)
{
    if (mp->vertexBuffer) { SDL_ReleaseGPUBuffer(dev, mp->vertexBuffer); mp->vertexBuffer = NULL; }
    if (mp->indexBuffer)  { SDL_ReleaseGPUBuffer(dev, mp->indexBuffer);  mp->indexBuffer  = NULL; }
    // Don't release whiteTexture — it's shared
    if (mp->texture && mp->texture != whiteTexture)
        game_render_hw_release_car_atlas(dev, mp->texture);   /* may be a shared car sheet */
    mp->texture = NULL;
    mp->indexCount = 0;
    mp->smooth = false;
    mp->loaded = false;
}

//---------------------------------------------------------------------------
// 3D mesh previews — car
//---------------------------------------------------------------------------

// Car texture sheet: shared with the race renderer (game_render_hw_build_car_atlas),
// which also handles HD replacement tiles.
static SDL_GPUTexture *BuildCarTextureAtlas(MenuRendererGPU *r, int carIdx,
                                            const tColor *pal,
                                            int *outNumTiles, int *outAtlasH,
                                            int *outScale)
{
    return game_render_hw_build_car_atlas(r->device, carIdx, pal, outNumTiles, outAtlasH, outScale);
}

/* Builds car design carIdx's menu mesh into *out (empty on entry). FAT3D:
 * split out of menu_render_gpu_load_car_mesh so the results tables can keep
 * several cars. Creates GPU buffers and textures, so it must run outside a
 * frame being recorded (see prepare_frame_textures in scene_render_gpu.c). */
static bool BuildCarMesh(MenuRendererGPU *r, int carIdx, const tColor *pal, MeshPreview *out)
{
    bool wantAdvanced = (textures_off & TEX_OFF_ADVANCED_CARS) != 0;
    if (carIdx < 0 || carIdx > CAR_DESIGN_DEATH) return false;

    tCarDesign *design = &CarDesigns[carIdx];
    int numPols = design->byNumPols;
    int numCoords = design->byNumCoords;
    tVec3 *coords = design->pCoords;
    tPolygon *pols = design->pPols;
    tAnimation *pAnms = design->pAnms;
    if (!coords || !pols || numPols == 0) return false;

    // Build texture atlas from car texture data
    int numTiles = 0, atlasH = 0, atlasScale = 1;
    SDL_GPUTexture *atlas = BuildCarTextureAtlas(r, carIdx, pal,
                                                 &numTiles, &atlasH, &atlasScale);
    bool hasAtlas = (atlas != NULL && numTiles > 0);
    float fAtlasH = hasAtlas ? (float)atlasH : 1.0f;
    /* HD sheets are sampled with filtering and mipmaps, which reach past a
     * tile's edge into its neighbour on the sheet (a square outline round
     * the see-through wheel corners). Pull each tile's UVs 2 HD texels in;
     * the original-size sheet keeps its exact mapping. */
    float insetU = atlasScale > 1 ? 2.0f / (256.0f * atlasScale) : 0.0f;
    float insetV = atlasScale > 1 ? 2.0f / (fAtlasH * atlasScale) : 0.0f;

    // White pixel UV (center of bottom row, for flat-colored polygons)
    float whiteU = hasAtlas ? 0.5f / 256.0f : 0.0f;
    float whiteV = hasAtlas ? (atlasH - 0.5f) / fAtlasH : 0.0f;

    // Each quad: up to 3 faces (front + BACK reversed + FLIP_BACKFACE reversed),
    // each a grid from game_render_hw_write_car_quad, plus the shadow quad
    _Static_assert(sizeof(MeshVertex) == GAME_RENDER_HW_CAR_VERTEX_FLOATS * sizeof(float),
                   "game_render_hw_write_car_quad writes GAME_RENDER_HW_CAR_VERTEX_FLOATS-float vertices");
    // Smoothed and bevel corner normals for car shine, game coordinates (swizzled below).
    float (*cornerN)[4][3] = calloc((size_t)numPols, sizeof(*cornerN));
    float (*cornerB)[4][3] = calloc((size_t)numPols, sizeof(*cornerB));
    if (cornerN && cornerB)
        game_render_hw_car_corner_normals(carIdx, cornerN, cornerB);
    else {
        free(cornerN); free(cornerB);
        cornerN = NULL; cornerB = NULL;
    }
    MeshVertex *vertices = calloc((size_t)numPols * 3 * GAME_RENDER_HW_QUAD_VERTS + 4, sizeof(MeshVertex));
    uint32 *indices = calloc((size_t)numPols * 3 * GAME_RENDER_HW_QUAD_INDICES + 6, sizeof(uint32));
    int vertCount = 0, idxCount = 0;

    tCarColorRemap *remap = &car_flat_remap[carIdx];

    for (int p = 0; p < numPols; p++) {
        uint32 tex = pols[p].uiTex;
        if (tex & SURFACE_FLAG_SKIP_RENDER) continue;

        // Resolve animation texture lookups (use frame 0 for menu preview)
        if ((tex & CAR_FLAG_ANMS_LOOKUP) && pAnms) {
            tex = pAnms[(uint8)tex].framesAy[0];
        }

        bool isTextured = hasAtlas && (tex & SURFACE_FLAG_APPLY_TEXTURE) &&
                          (uint8)tex < numTiles;

        float u0, u1, v0, v1;
        float cr, cg, cb, ca;

        if (isTextured) {
            // Textured polygon — compute UV rect for tile in atlas
            uint8 tileIdx = (uint8)tex;
            int col = tileIdx % 4;
            int row = tileIdx / 4;
            u0 = (col * 64.0f) / 256.0f;
            u1 = ((col + 1) * 64.0f) / 256.0f;
            v0 = (row * 64.0f) / fAtlasH;
            v1 = ((row + 1) * 64.0f) / fAtlasH;
            u0 += insetU; u1 -= insetU; v0 += insetV; v1 -= insetV;

            if (tex & SURFACE_FLAG_FLIP_HORIZ) {
                float tmp = u0; u0 = u1; u1 = tmp;
            }
            if (tex & SURFACE_FLAG_FLIP_VERT) {
                float tmp = v0; v0 = v1; v1 = tmp;
            }

            // Vertex color = white (texture provides all color)
            cr = cg = cb = ca = 1.0f;
        } else {
            // Flat-colored polygon — palette color via vertex color
            uint8 colorIdx = (uint8)tex;
            if (wantAdvanced &&
                !(tex & SURFACE_FLAG_APPLY_TEXTURE) &&
                remap->uiColorFrom != 0xFFFFFFFF &&
                colorIdx == (uint8)remap->uiColorFrom)
                colorIdx = (uint8)remap->uiColorTo;

            const tColor *c = &pal[colorIdx];
            cr = (c->byR * 255.0f / 63.0f) / 255.0f;
            cg = (c->byG * 255.0f / 63.0f) / 255.0f;
            cb = (c->byB * 255.0f / 63.0f) / 255.0f;
            ca = 1.0f;

            // UV points to white pixel in atlas
            u0 = u1 = whiteU;
            v0 = v1 = whiteV;
        }

        int baseVert = vertCount;

        // UV mapping matches game's startsx/startsy defaults:
        // v0 → (right, top), v1 → (left, top),
        // v2 → (left, bottom), v3 → (right, bottom)
        float uvs[4][2] = {
            { u1, v0 }, { u0, v0 }, { u0, v1 }, { u1, v1 }
        };

        float pos[4][3], col[4] = { cr, cg, cb, ca }, nrm[4][3] = {{0}}, bev[4][3] = {{0}};
        for (int v = 0; v < 4; v++) {
            uint8 vi = pols[p].verts[v];
            if (vi >= numCoords) vi = 0;
            // Game uses Z-up (X=forward, Y=lateral, Z=up);
            // GPU pipeline uses Y-up (X=right, Y=up, Z=depth)
            pos[v][0] = coords[vi].fY;   // GPU X = model lateral
            pos[v][1] = coords[vi].fZ;   // GPU Y = model up
            pos[v][2] = coords[vi].fX;   // GPU Z = model forward
            if (cornerN) {
                nrm[v][0] = cornerN[p][v][1];
                nrm[v][1] = cornerN[p][v][2];
                nrm[v][2] = cornerN[p][v][0];
                bev[v][0] = cornerB[p][v][1];
                bev[v][1] = cornerB[p][v][2];
                bev[v][2] = cornerB[p][v][0];
            }
        }

        // Triangles (0,1,2) and (0,2,3), as a grid
        game_render_hw_write_car_quad(vertices[baseVert].position, &indices[idxCount],
                                      (uint32)baseVert, pos, uvs, col, nrm, bev, false);
        vertCount += GAME_RENDER_HW_QUAD_VERTS;
        idxCount  += GAME_RENDER_HW_QUAD_INDICES;

        // Back face for BACK-only (no FLIP_BACKFACE) polygons.
        // FLIP_BACKFACE polygons (with or without BACK) are handled in the loop below.
        if ((tex & SURFACE_FLAG_BACK) && !(pols[p].uiTex & SURFACE_FLAG_FLIP_BACKFACE) && design->pBacks) {
            uint32 backTex = design->pBacks[p];

            float bu0, bu1, bv0, bv1;
            float bcr, bcg, bcb;
            bool backIsTextured = hasAtlas && (backTex & SURFACE_FLAG_APPLY_TEXTURE) &&
                                  (uint8)backTex < numTiles;
            if (backIsTextured) {
                uint8 btile = (uint8)backTex;
                int bcol = btile % 4, brow = btile / 4;
                bu0 = (bcol * 64.0f) / 256.0f;
                bu1 = ((bcol + 1) * 64.0f) / 256.0f;
                bv0 = (brow * 64.0f) / fAtlasH;
                bv1 = ((brow + 1) * 64.0f) / fAtlasH;
                bu0 += insetU; bu1 -= insetU; bv0 += insetV; bv1 -= insetV;
                if (backTex & SURFACE_FLAG_FLIP_HORIZ) { float t = bu0; bu0 = bu1; bu1 = t; }
                if (backTex & SURFACE_FLAG_FLIP_VERT)  { float t = bv0; bv0 = bv1; bv1 = t; }
                bcr = bcg = bcb = 1.0f;
            } else {
                uint8 colorIdx = (uint8)backTex;
                if (wantAdvanced &&
                    !(backTex & SURFACE_FLAG_APPLY_TEXTURE) &&
                    remap->uiColorFrom != 0xFFFFFFFF &&
                    colorIdx == (uint8)remap->uiColorFrom)
                    colorIdx = (uint8)remap->uiColorTo;
                const tColor *bc = &pal[colorIdx];
                bcr = (bc->byR * 255.0f / 63.0f) / 255.0f;
                bcg = (bc->byG * 255.0f / 63.0f) / 255.0f;
                bcb = (bc->byB * 255.0f / 63.0f) / 255.0f;
                bu0 = bu1 = whiteU;
                bv0 = bv1 = whiteV;
            }

            // Same UV layout as front; reversed winding makes it visible from the other side.
            float back_uvs[4][2] = {
                { bu1, bv0 }, { bu0, bv0 }, { bu0, bv1 }, { bu1, bv1 }
            };

            int backBase = vertCount;
            float bcol[4] = { bcr, bcg, bcb, 1.0f };
            // pos[] still holds this polygon's corners from the front face

            // Reversed winding: (0,2,1) and (0,3,2), as a grid
            game_render_hw_write_car_quad(vertices[backBase].position, &indices[idxCount],
                                          (uint32)backBase, pos, back_uvs, bcol, nrm, bev, true);
            vertCount += GAME_RENDER_HW_QUAD_VERTS;
            idxCount  += GAME_RENDER_HW_QUAD_INDICES;
        }
    }

    /* FLIP_BACKFACE pass: reversed-winding quad, matching game_render_hardware.c logic.
       - FLIP_BACKFACE + BACK: reversed polygon uses pBacks[p] (explicit back texture)
       - FLIP_BACKFACE only:   reversed polygon uses same resolved texture as front face */
    for (int p = 0; p < numPols; p++) {
        uint32 rawFront = pols[p].uiTex;
        if (rawFront & SURFACE_FLAG_SKIP_RENDER) continue;
        if (!(rawFront & SURFACE_FLAG_FLIP_BACKFACE)) continue;

        uint32 tex;
        if (rawFront & SURFACE_FLAG_BACK) {
            if (!design->pBacks) continue;
            tex = design->pBacks[p];
        } else {
            tex = rawFront;
            if ((tex & CAR_FLAG_ANMS_LOOKUP) && pAnms)
                tex = pAnms[(uint8)tex].framesAy[0];
        }
        if (tex & SURFACE_FLAG_SKIP_RENDER) continue;

        bool isTextured = hasAtlas && (tex & SURFACE_FLAG_APPLY_TEXTURE) &&
                          (uint8)tex < numTiles;

        float u0, u1, v0, v1;
        float cr, cg, cb;

        if (isTextured) {
            uint8 tileIdx = (uint8)tex;
            int col = tileIdx % 4, row = tileIdx / 4;
            u0 = (col * 64.0f) / 256.0f;
            u1 = ((col + 1) * 64.0f) / 256.0f;
            v0 = (row * 64.0f) / fAtlasH;
            v1 = ((row + 1) * 64.0f) / fAtlasH;
            u0 += insetU; u1 -= insetU; v0 += insetV; v1 -= insetV;
            if (tex & SURFACE_FLAG_FLIP_HORIZ) { float t = u0; u0 = u1; u1 = t; }
            if (tex & SURFACE_FLAG_FLIP_VERT)  { float t = v0; v0 = v1; v1 = t; }
            cr = cg = cb = 1.0f;
        } else {
            uint8 colorIdx = (uint8)tex;
            if (wantAdvanced &&
                !(tex & SURFACE_FLAG_APPLY_TEXTURE) &&
                remap->uiColorFrom != 0xFFFFFFFF &&
                colorIdx == (uint8)remap->uiColorFrom)
                colorIdx = (uint8)remap->uiColorTo;
            const tColor *c = &pal[colorIdx];
            cr = (c->byR * 255.0f / 63.0f) / 255.0f;
            cg = (c->byG * 255.0f / 63.0f) / 255.0f;
            cb = (c->byB * 255.0f / 63.0f) / 255.0f;
            u0 = u1 = whiteU;
            v0 = v1 = whiteV;
        }

        /* Reversed vertex order (3,2,1,0) makes the quad visible from the back side. */
        float uvs[4][2] = {
            { u1, v0 }, { u0, v0 }, { u0, v1 }, { u1, v1 }
        };
        int baseVert = vertCount;
        float pos[4][3], col[4] = { cr, cg, cb, 1.0f }, nrm[4][3] = {{0}}, bev[4][3] = {{0}};
        for (int v = 0; v < 4; v++) {
            uint8 vi = pols[p].verts[3 - v];
            if (vi >= numCoords) vi = 0;
            pos[v][0] = coords[vi].fY;
            pos[v][1] = coords[vi].fZ;
            pos[v][2] = coords[vi].fX;
            if (cornerN) {
                nrm[v][0] = cornerN[p][3 - v][1];
                nrm[v][1] = cornerN[p][3 - v][2];
                nrm[v][2] = cornerN[p][3 - v][0];
                bev[v][0] = cornerB[p][3 - v][1];
                bev[v][1] = cornerB[p][3 - v][2];
                bev[v][2] = cornerB[p][3 - v][0];
            }
        }
        game_render_hw_write_car_quad(vertices[baseVert].position, &indices[idxCount],
                                      (uint32)baseVert, pos, uvs, col, nrm, bev, false);
        vertCount += GAME_RENDER_HW_QUAD_VERTS;
        idxCount  += GAME_RENDER_HW_QUAD_INDICES;
    }

    // Shadow quad: semi-transparent ground plane computed from mesh bounding box
    {
        float minX = 1e18f, maxX = -1e18f;
        float minY = 1e18f;
        float minZ = 1e18f, maxZ = -1e18f;
        for (int c = 0; c < numCoords; c++) {
            float gx = coords[c].fX, gy = coords[c].fY, gz = coords[c].fZ;
            // GPU X = game Y, GPU Y = game Z, GPU Z = game X
            if (gy < minX) minX = gy;
            if (gy > maxX) maxX = gy;
            if (gz < minY) minY = gz;
            if (gx < minZ) minZ = gx;
            if (gx > maxZ) maxZ = gx;
        }
        // Place shadow at the bottom of the car, reaching 15% past its
        // footprint so the soft texture (softShadowTex) can fade out.
        float shadowY = minY;
        float padX = (maxX - minX) * 0.15f, padZ = (maxZ - minZ) * 0.15f;
        float shadowCorners[4][3] = {
            { minX - padX, shadowY, minZ - padZ },
            { minX - padX, shadowY, maxZ + padZ },
            { maxX + padX, shadowY, maxZ + padZ },
            { maxX + padX, shadowY, minZ - padZ },
        };
        static const float shadowUV[4][2] = { {0, 0}, {0, 1}, {1, 1}, {1, 0} };
        int shadowBase = vertCount;
        /* FAT3D: the car's size, for the small results cars (before the shadow). */
        for (int k = 0; k < 3; k++) { out->box[k] = 1e30f; out->box[3 + k] = -1e30f; }
        for (int vi = 0; vi < vertCount; vi++)
            for (int k = 0; k < 3; k++) {
                if (vertices[vi].position[k] < out->box[k]) out->box[k] = vertices[vi].position[k];
                if (vertices[vi].position[k] > out->box[3 + k]) out->box[3 + k] = vertices[vi].position[k];
            }
        for (int v = 0; v < 4; v++) {
            MeshVertex *mv = &vertices[vertCount++];
            mv->position[0] = shadowCorners[v][0];
            mv->position[1] = shadowCorners[v][1];
            mv->position[2] = shadowCorners[v][2];
            mv->uv[0] = shadowUV[v][0];
            mv->uv[1] = shadowUV[v][1];
            mv->color[0] = 0.0f;
            mv->color[1] = 0.0f;
            mv->color[2] = 0.0f;
            mv->color[3] = 1.0f;
        }
        // CCW winding when viewed from above (+Y)
        indices[idxCount++] = shadowBase + 0;
        indices[idxCount++] = shadowBase + 1;
        indices[idxCount++] = shadowBase + 2;
        indices[idxCount++] = shadowBase + 0;
        indices[idxCount++] = shadowBase + 2;
        indices[idxCount++] = shadowBase + 3;
    }

    if (idxCount > 0) {
        out->vertexBuffer = scene_render_gpu_upload_buffer(r->device,
            SDL_GPU_BUFFERUSAGE_VERTEX, vertices, vertCount * sizeof(MeshVertex));
        out->indexBuffer = scene_render_gpu_upload_buffer(r->device,
            SDL_GPU_BUFFERUSAGE_INDEX, indices, idxCount * sizeof(uint32));
        out->texture = atlas ? atlas : r->whiteTexture;
        out->smooth = atlas && atlasScale > 1;
        out->indexCount = idxCount;
        out->loaded = true;
    } else if (atlas) {
        game_render_hw_release_car_atlas(r->device, atlas);
    }

    free(vertices);
    free(indices);
    free(cornerN);
    free(cornerB);
    return out->loaded;
}

void menu_render_gpu_load_car_mesh(MenuRendererGPU *r, int carIdx, const tColor *pal)
{
    bool wantAdvanced = (textures_off & TEX_OFF_ADVANCED_CARS) != 0;
    if (r->loadedCarIdx == carIdx && r->carMesh.loaded && r->loadedAdvancedCars == wantAdvanced) return;
    menu_render_gpu_free_car_mesh(r);
    if (BuildCarMesh(r, carIdx, pal, &r->carMesh)) {
        r->loadedCarIdx = carIdx;
        r->loadedAdvancedCars = wantAdvanced;
    }
}

/* FAT3D: the small 3D car of design iDesign (0-7) for the results tables,
 * built on first use and kept (rebuilt if Advanced cars changes). NULL if it
 * can't be built (the caller then draws the 1995 picture). */
/* The race palette (PALETTE.PAL): the results screens' own palettes colour
 * the cars' flat panels wrongly. Falls back to the current palette. */
static const tColor *SmallCarPalette(void)
{
    static tColor s_aPal[256];
    static bool s_bLoaded;
    if (!s_bLoaded) {
        void *pData = NULL;
        if (loadDOS("palette.pal", &pData) && pData) {
            const uint8 *pRaw = (const uint8 *)pData;
            for (int i = 0; i < 256; i++) {
                s_aPal[i].byR = pRaw[i * 3 + 0];
                s_aPal[i].byG = pRaw[i * 3 + 1];
                s_aPal[i].byB = pRaw[i * 3 + 2];
            }
            free(pData);
            s_bLoaded = true;
        }
    }
    return s_bLoaded ? s_aPal : palette;
}

static const MeshPreview *SmallCarMesh(MenuRendererGPU *r, int iDesign)
{
    if (iDesign < 0 || iDesign >= 8) return NULL;
    bool wantAdvanced = (textures_off & TEX_OFF_ADVANCED_CARS) != 0;
    MeshPreview *m = &r->smallCarMesh[iDesign];
    if (m->loaded && r->smallCarAdvanced[iDesign] == wantAdvanced) return m;
    FreeMeshPreview(r->device, m, r->whiteTexture);
    /* The car's textures: the race frees them before the results screens,
     * so load them into a free slot (as the winner screen does) for as long
     * as it takes to build the mesh. The atlas builder finds a car's slot
     * through car_texmap, set for the build and put back. */
    int iType = CarDesigns[iDesign].carType;
    int iSlot = (iType >= 0 && iType < 16) ? car_texs_loaded[iType] : -1;
    bool bLoadedHere = false;
    if (iSlot < 1 || iSlot > 16 || !cartex_vga[iSlot - 1]) {
        iSlot = 0;
        for (int s = 16; s >= 1 && !iSlot; s--)
            if (!cartex_vga[s - 1]) iSlot = s;
        if (iSlot && iType >= 0) {
            LoadCarTexture(iType, (uint8)iSlot);
            bLoadedHere = cartex_vga[iSlot - 1] != NULL;
        }
    }
    int iSavedMap = car_texmap[iDesign];
    car_texmap[iDesign] = iSlot;
    bool bBuilt = BuildCarMesh(r, iDesign, SmallCarPalette(), m);
    car_texmap[iDesign] = iSavedMap;
    /* Kept until the screen ends: the atlas builder shares atlases by slot,
     * so each car keeps its own slot while its mesh lives. */
    if (bLoadedHere)
        r->smallCarTexSlot[iDesign] = iSlot;
    if (!bBuilt) return NULL;
    r->smallCarAdvanced[iDesign] = wantAdvanced;
    return m;
}

bool menu_render_gpu_make_sharp_frames(MenuRendererGPU *r, const uint8 *frames, int count,
                                       int w, int h, const tColor *pal)
{
    menu_render_gpu_free_sharp_frames(r);
    if (!r || !frames || !pal || count < 1 || count > SHARP_FRAMES_MAX) return false;
    for (int i = 0; i < count; i++) {
        int sw = 0, sh = 0;
        /* 2x: the frames are soft once smoothed, and there are a dozen */
        uint8 *rgba = menu_art_make_picture(frames + (size_t)i * w * h, w, h, pal, 2, &sw, &sh);
        if (!rgba) break;
        r->sharpFrames[i] = scene_render_gpu_upload_rgba(r->device, rgba, sw, sh, true);
        free(rgba);
        if (!r->sharpFrames[i]) break;
        r->sharpFrameCount = i + 1;
    }
    if (r->sharpFrameCount != count) {
        menu_render_gpu_free_sharp_frames(r);
        return false;
    }
    return true;
}

void menu_render_gpu_show_sharp_frame(MenuRendererGPU *r, int frame)
{
    if (r) r->sharpFrame = frame;
}

bool menu_render_gpu_sharp_frame_active(MenuRendererGPU *r)
{
    return r && g_bModernMenuArt && g_iCRTFilterMode == 0 &&
           r->sharpFrame >= 0 && r->sharpFrame < r->sharpFrameCount && r->sharpFrames[r->sharpFrame];
}

void menu_render_gpu_free_sharp_frames(MenuRendererGPU *r)
{
    if (!r) return;
    for (int i = 0; i < SHARP_FRAMES_MAX; i++) {
        if (r->sharpFrames[i]) SDL_ReleaseGPUTexture(r->device, r->sharpFrames[i]);
        r->sharpFrames[i] = NULL;
    }
    r->sharpFrameCount = 0;
    r->sharpFrame = -1;
}

void menu_render_gpu_free_small_cars(MenuRendererGPU *r)
{
    if (!r) return;
    for (int i = 0; i < 8; i++) {
        if (r->smallCarMesh[i].loaded)
            FreeMeshPreview(r->device, &r->smallCarMesh[i], r->whiteTexture);
        if (r->smallCarTexSlot[i] > 0) {
            fre((void **)&cartex_vga[r->smallCarTexSlot[i] - 1]);
            /* and its block count, or the next race's InitRemaps reads the
             * empty slot (crashed after the winner screen, 1/12/2026) */
            num_textures[r->smallCarTexSlot[i] - 1] = 0;
            r->smallCarTexSlot[i] = 0;
        }
    }
}

/* FAT3D: a small 3D car filling the 1995 small car picture's box (x, y, w, h
 * in 640x400 menu pixels), at the picture's angle: from the car's side, nose
 * to the right, a little from above (exactly side on). */
#define SMALL_CAR_AZIMUTH  (-1.5707963f)  /* radians round the car from behind: exactly side on */
#define SMALL_CAR_ELEVATION 0.30f    /* radians above level */
#define SMALL_CAR_FOV       0.20f    /* vertical field of view: nearly flat, like the pictures */
#define SMALL_CAR_FILL      1.00f    /* car length across the box's width */
static void QueueSmallCar(MenuRendererGPU *r, const MeshPreview *m,
                          float x, float y, float w, float h, float fDark)
{
    if (!m || !m->loaded || r->meshDrawCount >= MAX_MESH_DRAWS || w <= 0.0f || h <= 0.0f) return;
    float az = SMALL_CAR_AZIMUTH, el = SMALL_CAR_ELEVATION;
    float cx = 0.5f * (m->box[0] + m->box[3]);
    float cy = 0.5f * (m->box[1] + m->box[4]);
    float cz = 0.5f * (m->box[2] + m->box[5]);
    float lenX = m->box[3] - m->box[0], lenZ = m->box[5] - m->box[2];
    float halfLen = 0.5f * (lenZ > lenX ? lenZ : lenX);

    /* A viewport twice the box's size round its centre, so no part of the
     * car is cut off; the car is fitted to the box itself. */
    float pw = w * 2.0f, ph = h * 3.0f;
    float aspect = pw / ph;
    float tanHalf = tanf(0.5f * SMALL_CAR_FOV);
    float dist = halfLen / (SMALL_CAR_FILL * (w / pw) * tanHalf * aspect);
    float ex = cx + dist * cosf(el) * sinf(az);
    float ey = cy + dist * sinf(el);
    float ez = cz - dist * cosf(el) * cosf(az);

    float view[16], proj[16], mvp[16];
    MakeLookAt(view, ex, ey, ez, cx, cy, cz);
    MakePerspective(proj, SMALL_CAR_FOV, aspect, dist * 0.25f, dist * 4.0f);
    Mat4Multiply(mvp, proj, view);

    MeshDrawCommand *cmd = &r->meshDraws[r->meshDrawCount++];
    cmd->vertexBuffer = m->vertexBuffer;
    cmd->indexBuffer = m->indexBuffer;
    cmd->texture = m->texture;
    cmd->smooth = m->smooth;
    cmd->shine = true;
    memset(cmd->shineVS, 0, sizeof(cmd->shineVS));
    cmd->shineVS[0] = ex; cmd->shineVS[1] = ey; cmd->shineVS[2] = ez;   /* no model turn */
    cmd->shineVS[5] = 1.0f;                                           /* up */
    cmd->shineVS[8] = 1.0f;                                           /* X axis */
    cmd->indexCount = m->indexCount > 6 ? m->indexCount - 6 : m->indexCount;   /* no shadow */
    cmd->iFirstIndex = 0;
    memcpy(cmd->mvp, mvp, sizeof(mvp));
    cmd->vpX = x + 0.5f * w - 0.5f * pw;
    cmd->vpY = y + 0.5f * h - 0.5f * ph;
    cmd->vpW = pw;
    cmd->vpH = ph;
    cmd->ePipeline = MESH_PIPELINE_CAR;
    cmd->fDark = fDark > 1e-4f ? fDark : 1e-4f;   /* > 0: always the shine pipeline */
}

void menu_render_gpu_free_car_mesh(MenuRendererGPU *r)
{
    FreeMeshPreview(r->device, &r->carMesh, r->whiteTexture);
    r->loadedCarIdx = -1;
}

void menu_render_gpu_draw_car_preview(MenuRendererGPU *r, float angle, float distance,
                                  int carYaw,
                                  int destX, int destY, int destW, int destH)
{
    if (!r->carMesh.loaded || r->meshDrawCount >= MAX_MESH_DRAWS) return;

    // Convert TRIG angle (0-16383) to radians
    float rad = angle * (2.0f * 3.14159265f / 16384.0f);

    // Game uses Z-up: camera at world(-dist*cos, 0, dist*sin)
    // After Z-up to Y-up conversion: X=lateral, Y=up, Z=forward
    float eyeX = 0.0f;                       // world Y (lateral) = 0
    float eyeY = distance * sinf(rad);        // world Z (up) = dist*sin
    float eyeZ = -distance * cosf(rad);       // world X (forward) = -dist*cos

    // Build model rotation from car yaw (rotation around Y axis in GPU space)
    // Negate to match game's rotation convention (original DrawCar rotates
    // X' = cos*X - sin*Y; column-major layout inverts without negation)
    float yawRad = -(float)carYaw * (2.0f * 3.14159265f / 16384.0f);
    float cy = cosf(yawRad), sy = sinf(yawRad);
    float model[16] = {
         cy,  0.0f, sy,  0.0f,
        0.0f, 1.0f, 0.0f, 0.0f,
        -sy,  0.0f, cy,  0.0f,
        0.0f, 0.0f, 0.0f, 1.0f
    };

    float view[16], proj[16], mv[16], mvp[16];
    MakeLookAt(view, eyeX, eyeY, eyeZ, 0.0f, 0.0f, 0.0f);
    float aspect = (float)destW / (float)destH;
    float fov = 2.0f * atanf(81.0f / (float)VIEWDIST);
    MakePerspective(proj, fov, aspect, 1.0f, distance * 4.0f);
    Mat4Multiply(mv, view, model);      // view * model
    Mat4Multiply(mvp, proj, mv);        // proj * view * model

    // Expand viewport to full width and bottom to avoid clipping, compensate in MVP
    int padLeft = destX;
    int padRight = MENU_WIDTH - (destX + destW);
    int totalW = destW + padLeft + padRight;
    float Sx = (float)destW / (float)totalW;
    float Tx = (float)(padLeft - padRight) / (float)totalW;
    for (int j = 0; j < 4; j++)
        mvp[j * 4] = Sx * mvp[j * 4] + Tx * mvp[j * 4 + 3];

    int padBottom = MENU_HEIGHT - (destY + destH);
    int totalH = destH + padBottom;
    float Sy = (float)destH / (float)totalH;
    float Ty = (float)padBottom / (float)totalH;
    for (int j = 0; j < 4; j++)
        mvp[j * 4 + 1] = Sy * mvp[j * 4 + 1] + Ty * mvp[j * 4 + 3];

    MeshDrawCommand *cmd = &r->meshDraws[r->meshDrawCount++];
    cmd->vertexBuffer = r->carMesh.vertexBuffer;
    cmd->indexBuffer = r->carMesh.indexBuffer;
    cmd->texture = r->carMesh.texture;
    cmd->smooth = r->carMesh.smooth;
    // Car shine inputs in the mesh's own (Y-up) coordinates: the model is a
    // rotation about Y, so its inverse is the transpose (R^T(r,c) = model[r*4+c]).
    cmd->shine = true;
    {
        float eye[3] = { eyeX, eyeY, eyeZ };
        memset(cmd->shineVS, 0, sizeof(cmd->shineVS));
        for (int rr = 0; rr < 3; rr++) {
            cmd->shineVS[rr]     = model[rr * 4 + 0] * eye[0] + model[rr * 4 + 1] * eye[1] + model[rr * 4 + 2] * eye[2];
            cmd->shineVS[4 + rr] = model[rr * 4 + 1];   // up: R^T * (0, 1, 0)
            cmd->shineVS[8 + rr] = model[rr * 4 + 0];   // X axis: R^T * (1, 0, 0)
        }
    }
    // The shadow quad is the mesh's last 6 indices: drawn below as its own
    // command with the soft shadow texture.
    cmd->indexCount = r->carMesh.indexCount > 6 ? r->carMesh.indexCount - 6 : r->carMesh.indexCount;
    cmd->iFirstIndex = 0;
    memcpy(cmd->mvp, mvp, sizeof(mvp));
    cmd->vpX = (float)(destX - padLeft);
    cmd->vpY = (float)destY;
    cmd->vpW = (float)totalW;
    cmd->vpH = (float)totalH;
    cmd->ePipeline = MESH_PIPELINE_CAR;

    if (r->softShadowTex && r->carMesh.indexCount > 6 && r->meshDrawCount < MAX_MESH_DRAWS) {
        MeshDrawCommand *sh = &r->meshDraws[r->meshDrawCount++];
        *sh = *cmd;
        sh->texture = r->softShadowTex;
        sh->smooth = true;
        sh->shine = false;
        sh->iFirstIndex = r->carMesh.indexCount - 6;
        sh->indexCount = 6;
    }
}

//---------------------------------------------------------------------------
// 3D mesh previews — track map
//---------------------------------------------------------------------------

void menu_render_gpu_load_track_mesh(MenuRendererGPU *r, const tColor *pal)
{
    // Called every frame by screens that show the preview; only rebuild when
    // the track data has actually been reloaded. Keyed on the loadtrack()
    // generation rather than TrackLoad because community tracks all share
    // the TRACK_LOAD_COMMUNITY index.
    if (r->iLoadedTrackGen == g_iTrackLoadGeneration)
        return;

    menu_render_gpu_free_track_mesh(r);

    if (TRAK_LEN <= 0) return;

    // Compute track center, bounding box, and height range (matching original show_3dmap)
    float accX = 0, accY = 0, accZ = 0;
    float bbMinX = 1e18f, bbMinY = 1e18f, bbMinZ = 1e18f;
    float bbMaxX = -1e18f, bbMaxY = -1e18f, bbMaxZ = -1e18f;
    float minZ = 1e18f, maxZ = -1e18f;
    for (int i = 0; i < TRAK_LEN; i++) {
        accX += TrakPt[i].pointAy[0].fX + TrakPt[i].pointAy[4].fX;
        accY += TrakPt[i].pointAy[0].fY + TrakPt[i].pointAy[4].fY;
        accZ += TrakPt[i].pointAy[0].fZ + TrakPt[i].pointAy[4].fZ;
        for (int p = 0; p <= 4; p += 4) {
            float px = TrakPt[i].pointAy[p].fX;
            float py = TrakPt[i].pointAy[p].fY;
            float pz = TrakPt[i].pointAy[p].fZ;
            if (px < bbMinX) bbMinX = px; if (px > bbMaxX) bbMaxX = px;
            if (py < bbMinY) bbMinY = py; if (py > bbMaxY) bbMaxY = py;
            if (pz < bbMinZ) bbMinZ = pz; if (pz > bbMaxZ) bbMaxZ = pz;
        }
        if (TrakPt[i].pointAy[2].fZ < minZ) minZ = TrakPt[i].pointAy[2].fZ;
        if (TrakPt[i].pointAy[2].fZ > maxZ) maxZ = TrakPt[i].pointAy[2].fZ;
    }
    float div = 1.0f / (float)(2 * TRAK_LEN);
    float cenX = -accX * div;
    float cenY = -accY * div;
    float cenZ = -accZ * div;
    float zRange = maxZ - minZ;
    if (zRange < 1.0f) zRange = 1.0f;

    // Expanded bounding box with 10% margin (matching original)
    float expandX = (bbMaxX - bbMinX) * 0.1f;
    float expandY = (bbMaxY - bbMinY) * 0.1f;
    float floorMinX = bbMinX - expandX;
    float floorMaxX = bbMaxX + expandX;
    float floorMinY = bbMinY - expandY;
    float floorMaxY = bbMaxY + expandY;
    float bbZRange = bbMaxZ - bbMinZ;
    if (bbZRange < 100.0f) bbZRange = 100.0f;
    float floorZ = bbMinZ - bbZRange * 0.4f;

    // One quad per 2-chunk segment + 1 floor quad.  show_3dmap() includes the
    // final segment and joins it back to chunk zero.
    int numSegments = (TRAK_LEN + 1) / 2;
    MeshVertex *vertices = calloc(numSegments * 4 + 4, sizeof(MeshVertex));
    uint32 *indices = calloc(numSegments * 6 + 6, sizeof(uint32));
    int vertCount = 0, idxCount = 0;

    // Floor quad: semi-transparent plane at bottom of bounding box (color index 2)
    {
        float fr = 0.0f, fg = 0.0f, fb = 0.0f;
        float floorCorners[4][3] = {
            { floorMinY + cenY, floorZ + cenZ, floorMinX + cenX },
            { floorMaxY + cenY, floorZ + cenZ, floorMinX + cenX },
            { floorMaxY + cenY, floorZ + cenZ, floorMaxX + cenX },
            { floorMinY + cenY, floorZ + cenZ, floorMaxX + cenX },
        };
        for (int v = 0; v < 4; v++) {
            MeshVertex *mv = &vertices[vertCount++];
            mv->position[0] = floorCorners[v][0];
            mv->position[1] = floorCorners[v][1];
            mv->position[2] = floorCorners[v][2];
            mv->uv[0] = 0.0f; mv->uv[1] = 0.0f;
            mv->color[0] = fr; mv->color[1] = fg; mv->color[2] = fb;
            mv->color[3] = 0.5f;
        }
        indices[idxCount++] = 0; indices[idxCount++] = 2; indices[idxCount++] = 1;
        indices[idxCount++] = 0; indices[idxCount++] = 3; indices[idxCount++] = 2;
    }

    for (int seg = 0; seg < numSegments; seg++) {
        int chunk = seg * 2;
        int nextChunk = chunk + 2;
        if (nextChunk >= TRAK_LEN) nextChunk = 0;

        // A map segment is omitted only when every drivable strip has the
        // legacy skip-render flag (for example, the gap beneath a jump).
        if ((TrakColour[chunk][TRAK_COLOUR_LEFT_LANE] & SURFACE_FLAG_SKIP_RENDER) != 0
            && (TrakColour[chunk][TRAK_COLOUR_CENTER] & SURFACE_FLAG_SKIP_RENDER) != 0
            && (TrakColour[chunk][TRAK_COLOUR_RIGHT_LANE] & SURFACE_FLAG_SKIP_RENDER) != 0)
            continue;

        // Height-based color gradient (palette 128-139, matching original)
        float heightCalc = (maxZ - TrakPt[chunk].pointAy[2].fZ) * 15.0f / zRange;
        int colorIdx = 143 - (int)heightCalc;
        if (colorIdx > 139) colorIdx = 139;
        if (colorIdx < 128) colorIdx = 128;
        if (chunk == 0) colorIdx = 143;

        const tColor *c = &pal[colorIdx];
        float cr = c->byR / 63.0f;
        float cg = c->byG / 63.0f;
        float cb = c->byB / 63.0f;

        // Quad spanning full track width: pointAy[4] to pointAy[0]
        // Vertex order matches original: next[4], next[0], cur[0], cur[4]
        tVec3 *pts[4] = {
            &TrakPt[nextChunk].pointAy[4],
            &TrakPt[nextChunk].pointAy[0],
            &TrakPt[chunk].pointAy[0],
            &TrakPt[chunk].pointAy[4],
        };

        int baseVert = vertCount;
        for (int v = 0; v < 4; v++) {
            MeshVertex *mv = &vertices[vertCount++];
            // Apply centering + Z-up to Y-up swap
            float gx = pts[v]->fX + cenX;
            float gy = pts[v]->fY + cenY;
            float gz = pts[v]->fZ + cenZ;
            mv->position[0] = gy;   // GPU X = game Y (lateral)
            mv->position[1] = gz;   // GPU Y = game Z (up)
            mv->position[2] = gx;   // GPU Z = game X (forward)
            mv->uv[0] = 0.0f;
            mv->uv[1] = 0.0f;
            mv->color[0] = cr;
            mv->color[1] = cg;
            mv->color[2] = cb;
            mv->color[3] = 1.0f;
        }

        indices[idxCount++] = baseVert + 0;
        indices[idxCount++] = baseVert + 1;
        indices[idxCount++] = baseVert + 2;
        indices[idxCount++] = baseVert + 0;
        indices[idxCount++] = baseVert + 2;
        indices[idxCount++] = baseVert + 3;
    }

    if (idxCount > 0) {
        r->trackMesh.vertexBuffer = scene_render_gpu_upload_buffer(r->device,
            SDL_GPU_BUFFERUSAGE_VERTEX, vertices, vertCount * sizeof(MeshVertex));
        r->trackMesh.indexBuffer = scene_render_gpu_upload_buffer(r->device,
            SDL_GPU_BUFFERUSAGE_INDEX, indices, idxCount * sizeof(uint32));
        r->trackMesh.texture = r->whiteTexture;
        r->trackMesh.indexCount = idxCount;
        // Only latch on full success so a failed upload retries next frame
        // instead of drawing with a NULL buffer.
        r->trackMesh.loaded = r->trackMesh.vertexBuffer && r->trackMesh.indexBuffer;
        if (r->trackMesh.loaded)
            r->iLoadedTrackGen = g_iTrackLoadGeneration;
    }

    free(vertices);
    free(indices);
}

void menu_render_gpu_free_track_mesh(MenuRendererGPU *r)
{
    FreeMeshPreview(r->device, &r->trackMesh, r->whiteTexture);
    r->iLoadedTrackGen = -1;
}

void menu_render_gpu_draw_track_preview(MenuRendererGPU *r, float cameraZ,
                                    int elevation, int yaw,
                                    int destX, int destY, int destW, int destH)
{
    if (!r->trackMesh.loaded || r->meshDrawCount > MAX_MESH_DRAWS - 2) return;

    // Convert TRIG angles to radians
    float yawRad = (float)yaw * (2.0f * 3.14159265f / 16384.0f);
    float elevRad = (float)elevation * (2.0f * 3.14159265f / 16384.0f);

    // Camera position: match original show_3dmap
    // Original: worldx = -fZ*tcos[elev], worldy = 0, worldz = fZ*tsin[elev]
    // Game→GPU: GPU_X = game_Y, GPU_Y = game_Z, GPU_Z = game_X
    // Camera orbit by +yaw with -Z forward matches original's vertex rotation
    float camDist = cameraZ;
    float horizDist = camDist * cosf(elevRad);
    float eyeX = horizDist * sinf(yawRad);
    float eyeY = camDist * sinf(elevRad);
    float eyeZ = -horizDist * cosf(yawRad);

    float view[16], proj[16], mvp[16];
    MakeLookAt(view, eyeX, eyeY, eyeZ, 0.0f, 0.0f, 0.0f);
    float aspect = (float)destW / (float)destH;
    float fov = 2.0f * atanf(81.0f / (float)VIEWDIST);
    // Track cameras are hundreds of thousands of world units away (and zoom
    // out to ten million during transitions).  A 1-unit near plane collapses
    // distinct overpasses into nearly identical depth-buffer values.  Keep a
    // conservative 100:1 camera-to-near ratio, bounded by the legacy clip
    // distance, to retain useful precision throughout the zoom animation.
    float fNearPlane = camDist * 0.01f;
    if (fNearPlane < 80.0f) fNearPlane = 80.0f;
    MakePerspective(proj, fov, aspect, fNearPlane, camDist * 8.0f);
    Mat4Multiply(mvp, proj, view);

    // Expand viewport to full width and bottom to avoid clipping, compensate in MVP
    int padLeft = destX;
    int padRight = MENU_WIDTH - (destX + destW);
    int totalW = destW + padLeft + padRight;
    float Sx = (float)destW / (float)totalW;
    float Tx = (float)(padLeft - padRight) / (float)totalW;
    for (int j = 0; j < 4; j++)
        mvp[j * 4] = Sx * mvp[j * 4] + Tx * mvp[j * 4 + 3];

    int padBottom = MENU_HEIGHT - (destY + destH);
    int totalH = destH + padBottom;
    float Sy = (float)destH / (float)totalH;
    float Ty = (float)padBottom / (float)totalH;
    for (int j = 0; j < 4; j++)
        mvp[j * 4 + 1] = Sy * mvp[j * 4 + 1] + Ty * mvp[j * 4 + 3];

    MeshDrawCommand *pShadowCommand = &r->meshDraws[r->meshDrawCount++];
    pShadowCommand->vertexBuffer = r->trackMesh.vertexBuffer;
    pShadowCommand->indexBuffer = r->trackMesh.indexBuffer;
    pShadowCommand->texture = r->trackMesh.texture;
    pShadowCommand->indexCount = 6;
    pShadowCommand->iFirstIndex = 0;
    memcpy(pShadowCommand->mvp, mvp, sizeof(mvp));
    pShadowCommand->vpX = (float)(destX - padLeft);
    pShadowCommand->vpY = (float)destY;
    pShadowCommand->vpW = (float)totalW;
    pShadowCommand->vpH = (float)totalH;
    pShadowCommand->ePipeline = MESH_PIPELINE_TRACK_SHADOW;
    pShadowCommand->smooth = false;
    pShadowCommand->shine = false;

    MeshDrawCommand *pTrackCommand = &r->meshDraws[r->meshDrawCount++];
    *pTrackCommand = *pShadowCommand;
    pTrackCommand->indexCount = r->trackMesh.indexCount - 6;
    pTrackCommand->iFirstIndex = 6;
    pTrackCommand->ePipeline = MESH_PIPELINE_TRACK;
}
