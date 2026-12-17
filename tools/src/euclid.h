/* Portable Euclidean rhythm core + MC-101 clip-step encoder.
 * Shared verbatim between the host test and the on-device mod. No libc deps. */
#ifndef EUCLID_H
#define EUCLID_H
#include <stdint.h>

#define MC101_MAX_STEPS 128
#define STEP_BYTES      128      /* one clip step, SysEx/DT1 layout */
#define SLOTS           16       /* note slots per step */

/* Bjorklund: place `hits` pulses as evenly as possible over `steps`, rotated by `rot`.
 * Writes 1/0 into out[0..steps-1]. Returns number of hits actually placed. */
int euclid_pattern(int steps, int hits, int rot, uint8_t *out);

/* Build one 128-byte step buffer in the MC-101 DT1 layout.
 * If `on` is 0 -> an empty step. If `on` -> a single note at slot 0:
 *   pitch, velocity (1..127), gate (1..100; 100 = tie into next step).
 * Layout: pitch nibble-pair @+0x10/+0x11, vel @+0x30, start @+0x40/+0x41,
 *         end/gate @+0x60, substep @+0x70; empty pitch = 0F 0F, empty vel/end = 0x50. */
void euclid_build_step(uint8_t step[STEP_BYTES], int on,
                       uint8_t pitch, uint8_t vel, uint8_t gate, int8_t micro);

/* Is step `s` a hit for this pattern? O(1), same geometry as euclid_pattern(). */
int euclid_hit(int steps, int hits, int rot, int s);

/* Multi-note step building (for drum tracks: several pads can hit one step).
 * euclid_step_init() makes an empty step; euclid_step_set() fills one slot. */
void euclid_step_init(uint8_t step[STEP_BYTES]);
void euclid_step_set(uint8_t step[STEP_BYTES], int slot,
                     uint8_t pitch, uint8_t vel, uint8_t gate, int8_t micro);

#endif
