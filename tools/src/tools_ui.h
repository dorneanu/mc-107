/* Portable tool-suite UI: a 16x2 LCD menu + tools, over a tiny platform interface.
 * Same handler compiles for the MC-101 mod (platform = firmware fns) and the host
 * test harness (platform = terminal sim + SysEx write). */
#ifndef TOOLS_UI_H
#define TOOLS_UI_H
#include <stdint.h>
#include "euclid.h"

#define LCD_COLS 16

/* input events the host/firmware feed in */
enum { UI_DIAL_UP, UI_DIAL_DN, UI_NEXT, UI_PREV, UI_ENTER, UI_EXIT, UI_CLEAR, UI_UNDO, UI_REDO, UI_RESET };

/* ---- platform hooks the embedder provides ---- */
void     plat_lcd_row(int row, const char *text16);          /* draw a 16-char row */
int      plat_cur_track(void);                               /* 0..3 */
int      plat_cur_clip(void);                                /* 0..15 */
int      plat_clip_len(int track, int clip);                 /* step count */
int      plat_is_drum(void);                                 /* 1 = drum track */
int      plat_cur_pad(void);                                 /* 0..15 */
int      plat_cur_pad_note(void);                            /* note for the selected pad */
int      plat_pad_note(int pad);                             /* note for any pad 0..15 */
int      plat_step_note(int step, int slot);                 /* live clip: note in a step's slot, -1 = empty */
int      plat_step_vel(int step, int slot);                  /* live clip: that slot's velocity */
int      plat_step_gate(int step, int slot);                 /* live clip: that slot's gate/len */
int      plat_step_micro(int step, int slot);                /* live clip: that slot's start/micro (signed) */
void     plat_dbg(int a, int b, int c);                      /* emit a 3-value trace over MIDI */
void     plat_apply_step(int track, int clip, int step, const uint8_t data[STEP_BYTES]);
void     plat_commit(int track, int clip);                   /* mark dirty + sync to sound engine */
void     plat_set_grid(int track, int clip, int size, int count); /* set clip step-size byte + step count */
void     plat_note(int ch, int note, int vel, int on);      /* live MIDI note on/off (chord preview) */
int      plat_rxch(void);                                    /* current track's MIDI Rx channel (0-15) */
void     plat_pad_leds(int active);                          /* 1 = tint pads to the tool-mode color; 0 = restore */

/* ---- UI state machine ---- */
void tools_ui_open(void);        /* enter the TOOLS main menu */
void tools_ui_input(int ev);     /* feed one input event */
void tools_ui_knob(int knob, int delta);  /* knob 1..4 -> a param (live tweak) */
void tools_ui_render(void);      /* paint both LCD rows for the current state */
int  tools_ui_active(void);      /* 1 while the TOOLS screen owns the UI */
int  tools_ui_wants_pad(void);   /* 1 while the current tool captures pad presses */
int  tools_ui_pad(int pad, int mod); /* feed a pad press; mod 0=bare 1=SHIFT 2=NOTE; ret 1 if consumed */
void tools_ui_pad_up(int pad);       /* feed a pad release (chord-preview note-off) */
void tools_ui_var(int slot, int save); /* clip variation: save(1)/recall(0) slot 0..2 (global combo) */

#endif
