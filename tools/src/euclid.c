#include "euclid.h"

/* Even distribution via the simple "bucket" Euclidean algorithm (equivalent to
 * Bjorklund for our purposes): hit when the accumulator rolls over. */
int euclid_pattern(int steps, int hits, int rot, uint8_t *out) {
    int i, placed = 0;
    if (steps <= 0) return 0;
    if (steps > MC101_MAX_STEPS) steps = MC101_MAX_STEPS;
    if (hits < 0) hits = 0;
    if (hits > steps) hits = steps;
    for (i = 0; i < steps; i++) out[i] = 0;
    if (hits == 0) return 0;
    /* Downbeat-aligned Euclidean: a hit on step i whenever (i*hits) mod steps < hits.
     * This always puts a hit on step 0 and spreads the rest as evenly as possible. */
    for (i = 0; i < steps; i++) {
        /* i*hits <= 64*64 = 4096, safe in 32-bit; keeps the mod libgcc-free (freestanding). */
        if (((i * hits) % steps) < hits) {
            int idx = i + (rot % steps);   /* rotate the whole pattern by `rot` steps */
            idx %= steps;
            if (idx < 0) idx += steps;
            out[idx] = 1;
            placed++;
        }
    }
    return placed;
}

static void memset0(uint8_t *p, int n) { int i; for (i=0;i<n;i++) p[i]=0; }

void euclid_build_step(uint8_t step[STEP_BYTES], int on,
                       uint8_t pitch, uint8_t vel, uint8_t gate, int8_t micro) {
    int s;
    memset0(step, STEP_BYTES);
    /* defaults: all slots empty */
    for (s = 0; s < SLOTS; s++) {
        step[0x10 + 2*s]     = 0x0F;      /* pitch hi nibble */
        step[0x10 + 2*s + 1] = 0x0F;      /* pitch lo nibble */
        step[0x30 + s]       = 0x50;      /* velocity (empty marker) */
        step[0x60 + s]       = 0x50;      /* end/gate (empty marker) */
    }
    if (!on) return;
    /* slot 0 = the hit */
    step[0x10] = (uint8_t)((pitch >> 4) & 0x0F);
    step[0x11] = (uint8_t)(pitch & 0x0F);
    step[0x30] = (uint8_t)(vel & 0x7F);
    {
        int st = micro;                   /* start offset, signed byte */
        if (st < 0) st += 0x100;
        step[0x40] = (uint8_t)((st >> 4) & 0x0F);
        step[0x41] = (uint8_t)(st & 0x0F);
    }
    step[0x60] = gate;                     /* 1..100 */
    step[0x70] = 0;                        /* substep */
}

/* O(1) membership test: step s is a hit iff, un-rotating by rot, the source
 * index qualifies under the same downbeat-aligned rule as euclid_pattern(). */
int euclid_hit(int steps, int hits, int rot, int s) {
    int i;
    if (steps <= 0 || hits <= 0) return 0;
    if (hits >= steps) return 1;
    i = ((s - rot) % steps + steps) % steps;
    return ((i * hits) % steps) < hits;
}

void euclid_step_init(uint8_t step[STEP_BYTES]) {
    int s;
    memset0(step, STEP_BYTES);
    for (s = 0; s < SLOTS; s++) {
        step[0x10 + 2*s]     = 0x0F;
        step[0x10 + 2*s + 1] = 0x0F;
        step[0x30 + s]       = 0x50;
        step[0x60 + s]       = 0x50;
    }
}

void euclid_step_set(uint8_t step[STEP_BYTES], int slot,
                     uint8_t pitch, uint8_t vel, uint8_t gate, int8_t micro) {
    int st;
    if (slot < 0 || slot >= SLOTS) return;
    step[0x10 + 2*slot]     = (uint8_t)((pitch >> 4) & 0x0F);
    step[0x10 + 2*slot + 1] = (uint8_t)(pitch & 0x0F);
    step[0x30 + slot]       = (uint8_t)(vel & 0x7F);
    st = micro; if (st < 0) st += 0x100;
    step[0x40 + 2*slot]     = (uint8_t)((st >> 4) & 0x0F);
    step[0x41 + 2*slot]     = (uint8_t)(st & 0x0F);
    step[0x60 + slot]       = gate;
    step[0x70 + slot]       = 0;
}
