# MC-101 Tool-Suite Mod — Project Notes

On-device tool suite for the Roland **MC-101** groovebox (firmware **v1.82**), delivered as
an MC1P `.pat` patch loaded from SD alongside the **mc-107** mod. It adds a menu of
generative/editing tools reachable on the device itself (no PC needed at play time).

## What it is
- Opened on the device with **SHIFT + EXIT** → our screen (ID `0x69`), a 16×2 LCD menu.
- Standalone: runs on the MC-101, loaded from the SD card. The PC/SysEx tooling is only for
  development, reverse-engineering, and flashing.
- Coexists with **mc-107** (companion mod); we chain through its event hook (see Coexistence).

## Tools (menu)
`EUCLID · ARP · GROOVE · MELODY · CHORD · FEEL · VARS · EDIT`

- **EUCLID** — Euclidean rhythm generator. On a **tone** track pads set the root/scale;
  on a **drum** track it's **per-lane**: tap a pad to pick the drum lane, dial HITS/ROT/GATE,
  VALUE generates that lane's rhythm **on top of the existing clip** (read-modify-write, other
  lanes preserved). Row 0 shows `P<n>` = the selected lane.
- **ARP** — one pad = a root; **SHAPE** turns it into a note or chord
  (`NOTE/TRIAD/7TH/9TH/SUS2/SUS4/MAJ/MIN/DIM/AUG/POW`, TRIAD/7TH/9TH are scale-aware).
  **Latch multiple pads** (tap to add/remove, shown as `HELD: C3 F3 C2`). MODE
  (`UP/DOWN/U-D/D-U/RND/PLAY/CHRD/CONV/PNKY`), OCT span 1–4, RATE, GATE, KEY, SCALE, LEN(bars),
  and **HUM** split into **VJIT/TJIT/PROB** (velocity jitter / timing jitter / play-chance).
  VALUE writes the arp; pad press previews the shape.
- **GROOVE** (a.k.a. STYLE) — genre drum grooves (HOUSE/TECHNO/…): STYLE, ENRG (energy),
  BUSY, LEN(bars).
- **MELODY** — motif generator: GENRE, PROG, ROLE, KEY, MODE, DENS, **BARS**, FORM, VOIC,
  VARI, OCTR, **LEN** (absolute note length 0.01–4.99 steps, like the unit/EUCLID; melodic
  roles tie/span, stab/pad roles single-step ≤2.55).
- **CHORD** — diatonic chord tool: KEY, MODE, VOIC, LEN (note length 0.01–4.99), **STEP**
  (dial the target step; VALUE writes the chord there, rest of clip preserved; STEP
  auto-advances). Pads play/preview chords live on the track's tone.
- **FEEL** — shared groove layer (GHOST/ACCENT/SWING) applied by the generators.
- **VARS** — clip **Variations**: per-track 4 slots to save/recall tool-generated patterns.
  Screen: VALUE recall, SHIFT+VALUE save. Global combos in any tool: SHIFT+Pad1–4 recall,
  SHIFT+Pad9–12 save.
- **EDIT** — **bulk note editor**: nudge every note in the clip. Fields VELO/STRT/GATE/TRSP
  are signed deltas (relative, preserves dynamics); VALUE applies the selected delta to all
  notes (every slot per step, so chords move together), repeatable; undoable.

### Common controls (while a tool is open)
- `<` / `>` — move between fields. **VALUE dial** — change the current field. **VALUE press** — generate/apply.
- **SHIFT + VALUE** — clear the clip's notes. **NOTE + VALUE** — reset this tool's settings to
  defaults (keeps the clip notes + KEY/SCALE).
- **SHIFT + pad** — set root/key. **NOTE + pad 1/8** — octave down/up (NOTE held is tracked
  locally). Pads otherwise play/preview or select (tool-specific).

## Build & deploy
```
cd ~/mc101-firmware/mod
python3 build.py            # arm-none-eabi-* -> build/tools.pat   (authoritative build)
```
- Host unit test (portable UI only): `gcc -Wall -O1 -Isrc src/tools_ui.c src/euclid.c test/tools_host.c`
  (the x86 host can't assemble the ARM inline-asm thunk in `tools_mc101.c`; that compile-error
  is a false alarm — trust `build.py`).
- **Flash:** user puts the SD card in the PC reader and says "mounted", then:
  ```
  udisksctl mount -b /dev/sda1
  cp build/tools.pat /run/media/cyneox/MC-101/firmware/tools/tools.pat
  sync; sha256sum <card path>   # verify
  udisksctl unmount -b /dev/sda1
  ```
  Card SD `firmware.ini` `[c0a]` applies patches **left-to-right**: `mc107-0.pat, tools/tools.pat`
  — tools MUST load **after** mc-107.

## Architecture / key addresses (firmware v1.82, Core 0 = App1_Main @ 0x60000000)
- **Our cave:** `0x60FD0000` (code+rodata+bss). Entry points pinned: `tools_screen_event`
  @`0x60FD0000`, `tools_event_hook` @`0x60FD0020`.
- **Hook:** `0x6001DE66` (central UI event drainer) → `b.w` to our hook. Screen descriptor
  for ID `0x69` at `0x60FC2A90` (screen-table slot, 16-byte entries, base `0x60FC2400`).
- **`build.py` fixed constants are vendor-verified CRCs read from the LIVE device**, NOT from
  `App1_Main_decrypted.bin` (which does **not** byte-match the live firmware). `write` (hook)
  records need the live CRC or boot fails `ERR: C0A PATCH / C0A PAT VERIFY`.

### Coexistence with mc-107 (CRITICAL)
Both patch `0x6001DE66`. Load order mc-107→tools, so our hook owns it and **chains** to
mc-107's nav dispatcher. After the upstream mc-107 **drum update** (`edco/mc-107` HEAD
`05ce084`, pulled 2026-12-07):
- `MC107_NAV` (chain target) moved `0x60FB02E9` → **`0x60FC5F01`** (`tools_mc101.c`).
- Our hook write CRC updated `0xB18CA27E` → **`0x8B476765`** (`build.py`, = crc32 of mc-107's
  new hook bytes `a8f34bd0`).
- Screen slot `0x60FC2A90` = slot `0x69`; mc-107 rebuilds that table and leaves `0x69` zeroed,
  so our descriptor write still verifies. **This tools build REQUIRES the matching new
  `mc107-0.pat`** (`~/repos/mc-107/patches/mc107-0.pat`, sha `1fd2a7f6…`). Flash them together.

### Firmware functions used (Core 0)
- `fw_get_param` `0x6009CB2C` (domain,id,sub,extra) / `fw_set_param` `0x6009CB9C`.
- `fw_get_sys_val` `0x6009BFCC(id)` / `fw_set_sys_val` `0x6009BFDC(id,val)`.
- `fw_push_screen 0x6001D7F8`, `fw_pop_screen 0x6001D7E0`, `fw_active_screen 0x6001CC44`,
  `fw_is_btn_pressed 0x6001CBD8`, `fw_get_trk_type 0x60050D70`, `fw_led_refresh_all 0x60097A02`
  (`FW_LED_MGR 0x605C4E10`), `fw_dt1_write 0x0101600A` (Core-1 ITCM; writes clip steps).

### Reverse-engineered data layouts
- **Live clip-step param API** (per track `t`, current clip): `fw_get_param(t+0xA1, slot+id, step, -3)`
  / `fw_set_param(...)`. Per-slot ids: `+0x64A` flags, **`+0x65A` NOTE** (-1 = empty),
  **`+0x66A` VEL**, **`+0x67A` START/MICRO** (signed), **`+0x68A` GATE**, `+0x69A` ?.
  Slots 0..15 per step. (Found via Ghidra `FUN_6006a738` read loop + `FUN_60031d04` slot init.)
  Exposed as `plat_step_note/vel/gate/micro`. This is how EDIT and drum-EUCLID read the live
  clip and preserve existing content. The logical DT1 address `0x04000000+…` is NOT directly
  readable — only via these params / `fw_dt1_write`.
- **Pad-mode sysval `0x37`** = `*(uint32*)0x60A8F740`: **1=CLIP, 2=SEQ, 3=NOTE**. Tools force
  SEQ on tone tracks (kills the NOTE-keyboard doubling of previews; `fw_set_sys_val(0x37,2)` +
  `fw_led_refresh_all` to repaint pads), restore on exit. **Skipped on drum tracks** (SEQ would
  turn pads into step inputs).
- **Selected drum pad** = `fw_get_sys_val(0x63)`; it does NOT update while our screen is active,
  so drum-EUCLID captures pads itself (`g_eu_dpad`).
- **Live note preview** = inject a MIDI word into Core-1's RX ring: ctrl@`0x20081FFC`,
  buf@`0x20097130` (512 words, idx&0x1FF); word `(vel<<24)|(note<<16)|(status<<8)|CIN`,
  status `0x90|track_index` (track_index=`fw_get_param(3,0,-1,0)`), CIN `0x19`/`0x18`.
  This is SOUND only (Core 1); the recorder is on Core 0, so previews do **not** record.

## Source files (`src/`)
- `tools_ui.c` — portable UI state machine + all tools (compiles for device and host test).
- `tools_ui.h` — platform interface (`plat_*`) + UI event enum.
- `tools_mc101.c` — device glue: firmware fn bindings, the event hook, pad routing, note
  injection, clip step read (`plat_step_*`), pad-mode suppression.
- `euclid.c/.h` — step/clip helpers (`euclid_step_init/set`, `euclid_hit`, STEP_BYTES, SLOTS=16).
- `build.py` — reproducible build → `build/tools.pat` (records + mkpatch).

## Current state
- Tools **v0.99** (sha `e0663004…`) built; device last flashed **v0.98** (`813cef78…`).
- Companion: new **mc-107** (`1fd2a7f6…`, drum build) — flashed together with tools.
- Card backup of the pre-update pair: `~/mc101-firmware/dumps/card-backup-20261207/`.

## Done this effort (highlights)
- CHORD: fixed the 9th-voicing bug (was missing the 5th); verified all voicings; stopped it
  resizing the clip; added the dialable **STEP** target (first-write honored).
- Octave range C1–C4 via NOTE+Pad1/8 (NOTE tracked locally).
- ARP full redesign (root+SHAPE, multi-note latch with on-screen notes, MODE/OCT/RATE,
  split HUM knobs).
- mc-107 upstream merge + full compatibility re-point (hook CRC + nav address), flashed together.
- NOTE/CLIP pad-mode overlap solved (SEQ on tone, untouched on drum, LED repaint).
- Drum-EUCLID per-pad lane selection **and** read-modify-write so it preserves the existing clip.
- MELODY absolute note **LEN** (0.01–4.99) + settings **RESET** (NOTE+VALUE).
- New **EDIT** tool (bulk velocity/start/gate/transpose nudge across the whole clip).

## Open items / TODO
- **Real-time performance recording** — play in a tool while armed → recorded at the playhead.
  Blocker: preview is Core-1 (sound), recorder is Core-0 (sequencer); need the Core-0 input
  path. `FUN_60034ab0` is a step-cursor record entry (not free-running).
- **EDIT micro round-trip** — `plat_step_micro` (`+0x67A`) read/write not yet verified; if a
  VELO nudge shifts note timing, the param scale differs from the step byte.
- Apply the clip read-modify-write to ARP/MELODY so they too layer instead of overwrite.
- Live arp (real-time, needs a clock tick). Drum-EUCLID bank-awareness vs mc-107 `drum_bank`.

## Constraints / conventions
- MC-101 over SysEx is **read-only** except authorized writes to scratch clips. Scratch clips:
  track 1/clip 9, track 2/clip 11 (device numbering); track 4 used for live testing.
- Keep Roland firmware / boot-ROM files **out of git**; never share them.
- Do not work around safety denials (e.g. the debugger POKE was blocked — we used on-device
  reads + the firmware's own writers instead).
- Dev RE tooling: Ghidra via `~/mc101-firmware/ghidra/gvenv/bin/python` with
  `GHIDRA_INSTALL_DIR=/opt/ghidra` (filter the harmless JPype "Java slot is null" startup noise);
  `scratchpad/dc.py` decompiles by address. Live memory peek: `scratchpad/mcdbg.py <hexaddr>`
  over USB-MIDI (`hw:1,0,0`) via the Note-127 debugger `.pat`.
