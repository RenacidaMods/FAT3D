#ifndef _ROLLER_INTERP_H
#define _ROLLER_INTERP_H

/* FAT3D: in-between frames.
 *
 * The game moves everything 36 times a second (a tick), but the GPU
 * renderer draws at the monitor's refresh rate, so between ticks it used to
 * draw the same moment several times. With "In-between frames" on, each
 * draw places every car part of the way between its last two ticks, by the
 * clock, and the camera (worked out from the car at draw time) follows.
 * The picture is up to one tick (about 28 ms) behind the simulation. The
 * computer cars' headings are also smoothed (their steering comes in bursts);
 * the players' own cars stay exact.
 *
 * Drawing only: interp_begin_draw() swaps the in-between poses into Car[]
 * and interp_end_draw() puts the real ones back, so the simulation,
 * replays, network play and the software renderer never see them. Jumps
 * (respawns, cars taken out, replay seeks, a new race) snap instead. */

void interp_after_tick(void);     /* after each simulated tick */
void interp_begin_draw(void);     /* just before a race frame is drawn */
void interp_end_draw(void);       /* just after it */
void interp_reset(void);          /* forget the history (new race) */

/* Snapshots: draw this far between the last two ticks (0..1; 1 is the
 * current tick with the smoothed headings), or < 0 for the exact tick as
 * always (--snapshot-inbetween). */
extern float g_fInterpSnapshotFraction;

#endif
