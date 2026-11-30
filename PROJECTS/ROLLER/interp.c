#include "interp.h"
#include "roller.h"
#include "3d.h"
#include "car.h"
#include "replay.h"
#include "moving.h"
#include "sound.h"
#include "snapshot.h"
#include "game_render.h"
#include "net_sim_seam.h"
#include <SDL3/SDL.h>
#include <math.h>
#include <string.h>

/* FAT3D: in-between frames (see interp.h). */

float g_fInterpSnapshotFraction = -1.0f;

/* A car moves at most about 750 world units a tick at top speed; a bigger
 * jump in one tick is a teleport (respawn, cheat, replay seek). Angles are
 * 0..16383 for a full turn; a car never turns 60 degrees in one tick. */
#define INTERP_SNAP_DIST2   (4000.0f * 4000.0f)
#define INTERP_SNAP_ANGLE   2730

typedef struct {
    tNetWorldPose pose;     /* world space */
    int iPitchDyn, iRollDyn, iPitchCam, iRollCam;
    int iLives;
    int bAlive;
} InterpSample;

typedef struct {
    tVec3 pos;
    int16 nYaw, nPitch, nRoll;
    int   nActualYaw;
    int   iPitchDyn, iRollDyn, iPitchCam, iRollCam;
} InterpSaved;

static InterpSample s_prev[MAX_CARS], s_cur[MAX_CARS];
static int          s_bHavePrev[MAX_CARS];   /* prev and cur are a smooth pair */
static int          s_bHaveCur[MAX_CARS];
static int          s_iLastGameFrame = -1000000;
static uint64       s_ullCurTickNs;          /* when the current tick was due */
static InterpSaved  s_saved[MAX_CARS];
static int          s_bApplied[MAX_CARS];

static int angle_diff(int a, int b)
{
    return ((a - b + 8192) & 16383) - 8192;   /* a - b, the short way round */
}

static int angle_lerp(int a, int b, float t)
{
    return (a + (int)lroundf((float)angle_diff(b, a) * t)) & 16383;
}

static int small_lerp(int a, int b, float t)
{
    return a + (int)lroundf((float)(b - a) * t);
}

static int take_sample(int i, InterpSample *pS)
{
    const tCar *pCar = &Car[i];
    if (!NetSimLegacyToWorld(pCar, &pS->pose))
        return 0;
    pS->iPitchDyn = pCar->iPitchDynamicOffset;
    pS->iRollDyn  = pCar->iRollDynamicOffset;
    pS->iPitchCam = pCar->iPitchCameraOffset;
    pS->iRollCam  = pCar->iRollCameraOffset;
    pS->iLives    = pCar->byLives;
    pS->bAlive    = pCar->fHealth > 0.0f;
    return 1;
}

static int is_jump(const InterpSample *a, const InterpSample *b)
{
    float dx = b->pose.position.fX - a->pose.position.fX;
    float dy = b->pose.position.fY - a->pose.position.fY;
    float dz = b->pose.position.fZ - a->pose.position.fZ;
    if (dx * dx + dy * dy + dz * dz > INTERP_SNAP_DIST2) return 1;
    if (abs(angle_diff(b->pose.nYaw,   a->pose.nYaw))   > INTERP_SNAP_ANGLE) return 1;
    if (abs(angle_diff(b->pose.nPitch, a->pose.nPitch)) > INTERP_SNAP_ANGLE) return 1;
    if (abs(angle_diff(b->pose.nRoll,  a->pose.nRoll))  > INTERP_SNAP_ANGLE) return 1;
    if (a->iLives != b->iLives) return 1;              /* taken out */
    if (!a->bAlive && b->bAlive) return 1;             /* respawned */
    return 0;
}

void interp_reset(void)
{
    memset(s_bHavePrev, 0, sizeof(s_bHavePrev));
    memset(s_bHaveCur, 0, sizeof(s_bHaveCur));
    s_iLastGameFrame = -1000000;
}

void interp_after_tick(void)
{
    if (game_frame == s_iLastGameFrame)
        return;                                   /* nothing was simulated */
    int bNext = game_frame == s_iLastGameFrame + 1;
    s_iLastGameFrame = game_frame;

    /* The tick was due when the timer queued it: the last queued tick,
     * less the ones still waiting. Using the timer's even spacing (not when
     * the main loop got round to it) keeps the motion even. */
    uint64 ullInterval = ullTickIntervalNs;
    int iPending = SDL_GetAtomicInt(&iTicksPending);
    if (iPending < 0) iPending = 0;
    uint64 ullStamp = ullLastTickTimeNs;
    uint64 ullBack = (uint64)iPending * ullInterval;
    s_ullCurTickNs = ullStamp > ullBack ? ullStamp - ullBack : ullStamp;
    if (!s_ullCurTickNs) s_ullCurTickNs = SDL_GetTicksNS();

    for (int i = 0; i < MAX_CARS; i++) {
        InterpSample sample;
        if (i >= numcars || !take_sample(i, &sample)) {
            s_bHavePrev[i] = s_bHaveCur[i] = 0;
            continue;
        }
        s_bHavePrev[i] = bNext && s_bHaveCur[i] && !is_jump(&s_cur[i], &sample);
        s_prev[i] = s_cur[i];
        s_cur[i] = sample;
        s_bHaveCur[i] = 1;
    }
}

static float draw_fraction(void)
{
    if (!g_bInBetweenFrames)
        return -1.0f;
    if (g_bSnapshotMode)
        return g_fInterpSnapshotFraction;
    if (paused || game_req)
        return -1.0f;
    if (replaytype == 2 && replayspeed != 256)    /* fast, slow or reversed replays */
        return -1.0f;
    if (!g_pGameRenderer || game_render_get_mode(g_pGameRenderer) != GAME_RENDER_GPU)
        return -1.0f;                             /* the software renderer is tick-paced */
    uint64 ullInterval = ullTickIntervalNs;
    if (!ullInterval)
        return -1.0f;
    uint64 ullNow = SDL_GetTicksNS();
    if (ullNow <= s_ullCurTickNs)
        return 0.0f;
    double d = (double)(ullNow - s_ullCurTickNs) / (double)ullInterval;
    return d >= 1.0 ? 1.0f : (float)d;
}

void interp_begin_draw(void)
{
    memset(s_bApplied, 0, sizeof(s_bApplied));
    float t = draw_fraction();
    if (t < 0.0f || t >= 1.0f)
        return;                                   /* the current tick, as always */
    for (int i = 0; i < MAX_CARS && i < numcars; i++) {
        if (!s_bHavePrev[i])
            continue;
        tCar *pCar = &Car[i];
        const InterpSample *a = &s_prev[i], *b = &s_cur[i];
        /* Only if the car is still where the last tick left it (a replay or
         * the frontend may have moved it since). */
        InterpSample now;
        if (!take_sample(i, &now) || memcmp(&now.pose, &b->pose, sizeof(now.pose)) != 0)
            continue;

        InterpSaved *sv = &s_saved[i];
        sv->pos = pCar->pos;
        sv->nYaw = pCar->nYaw;  sv->nPitch = pCar->nPitch;  sv->nRoll = pCar->nRoll;
        sv->nActualYaw = pCar->nActualYaw;
        sv->iPitchDyn = pCar->iPitchDynamicOffset;  sv->iRollDyn = pCar->iRollDynamicOffset;
        sv->iPitchCam = pCar->iPitchCameraOffset;   sv->iRollCam = pCar->iRollCameraOffset;

        tNetWorldPose pose;
        pose.position.fX = a->pose.position.fX + (b->pose.position.fX - a->pose.position.fX) * t;
        pose.position.fY = a->pose.position.fY + (b->pose.position.fY - a->pose.position.fY) * t;
        pose.position.fZ = a->pose.position.fZ + (b->pose.position.fZ - a->pose.position.fZ) * t;
        pose.nYaw       = (int16)angle_lerp(a->pose.nYaw,       b->pose.nYaw,       t);
        pose.nPitch     = (int16)angle_lerp(a->pose.nPitch,     b->pose.nPitch,     t);
        pose.nRoll      = (int16)angle_lerp(a->pose.nRoll,      b->pose.nRoll,      t);
        pose.nActualYaw = (int16)angle_lerp(a->pose.nActualYaw, b->pose.nActualYaw, t);
        if (!NetSimWorldToLegacy(&pose, pCar))    /* into the car's current chunk */
            continue;
        pCar->iPitchDynamicOffset = small_lerp(a->iPitchDyn, b->iPitchDyn, t);
        pCar->iRollDynamicOffset  = small_lerp(a->iRollDyn,  b->iRollDyn,  t);
        pCar->iPitchCameraOffset  = small_lerp(a->iPitchCam, b->iPitchCam, t);
        pCar->iRollCameraOffset   = small_lerp(a->iRollCam,  b->iRollCam,  t);
        s_bApplied[i] = 1;
    }
}

void interp_end_draw(void)
{
    for (int i = 0; i < MAX_CARS; i++) {
        if (!s_bApplied[i])
            continue;
        tCar *pCar = &Car[i];
        const InterpSaved *sv = &s_saved[i];
        pCar->pos = sv->pos;
        pCar->nYaw = sv->nYaw;  pCar->nPitch = sv->nPitch;  pCar->nRoll = sv->nRoll;
        pCar->nActualYaw = sv->nActualYaw;
        pCar->iPitchDynamicOffset = sv->iPitchDyn;  pCar->iRollDynamicOffset = sv->iRollDyn;
        pCar->iPitchCameraOffset  = sv->iPitchCam;  pCar->iRollCameraOffset  = sv->iRollCam;
        s_bApplied[i] = 0;
    }
}
