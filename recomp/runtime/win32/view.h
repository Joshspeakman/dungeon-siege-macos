/* The camera's views with a controller: the game's own, over the shoulder, through the hero's eyes (view.c). */
#ifndef VIEW_H
#define VIEW_H
#include "go.h"
enum { VIEW_CLASSIC, VIEW_SHOULDER, VIEW_FIRST, VIEWS };
int view_on(void);                                                  /* one of the two is chosen and can be shown */
int view_heading(Ctx *c, V3 *fwd);                                  /* its direction along the ground (world); 0: the game's own camera is on */
void view_for(int who);                                             /* the player whose camera the next questions are about */
int view_camera(Ctx *c, V3 *at, V3 *dir, float *tx, float *ty);                         /* the camera of the last frame, when it was one of these; 0: the game's own */
int view_shared(void);                                              /* three or four play: everybody has to stay in one picture */
int view_next(void);                                                /* the next one; which that is */
void view_turn(int who, double radians);                            /* another player's camera, in their half of the screen */
void view_turned(float radians);                                    /* the camera's turn this frame, of keys, trackpad and stick together (hooks.c) */
void view_frame(Ctx *c);                                            /* once a frame, before anything asks the camera (camera.c) */
void view_drawn(Ctx *c);                                             /* the game asks for its messages: the last frame is drawn (user32.c PeekMessageA) */
#endif
