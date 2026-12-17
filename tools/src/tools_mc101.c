/* On-device platform glue + screen event handler for the TOOLS suite (MC-101 v1.82).
 * Bridges tools_ui.c (portable) to firmware functions. Freestanding, .bss state only. */
#include "tools_ui.h"

#define TOOLS_DEBUG_TRACE 0   /* 1 = trace input events as MIDI CC (dev only); 0 = silent (live) */
#define FW_FN(type, addr) ((type)((addr) | 1u))
#define fw_lcd_putc        FW_FN(void (*)(int,int,uint8_t),               0x60097554u)
#define fw_dt1_write       FW_FN(void (*)(void*,uint32_t,uint32_t,const void*), 0x0101600Au)
#define fw_get_param       FW_FN(int  (*)(int,int,int,int),               0x6009CB2Cu)
#define fw_get_sys_val     FW_FN(int  (*)(int),                           0x6009BFCCu)
#define fw_set_sys_val     FW_FN(void (*)(int,int),                       0x6009BFDCu)
#define fw_get_cur_clip    FW_FN(int  (*)(int),                           0x60054BC0u)
#define fw_get_trk_type    FW_FN(int  (*)(int),                           0x60050D70u)
#define fw_pop_screen      FW_FN(int  (*)(void),                          0x6001D7E0u)
#define fw_mark_clip_dirty FW_FN(void (*)(int,int),                       0x6001A1A2u)
#define fw_sync_core1      FW_FN(void (*)(void*,int,int),                 0x60046434u)
#define fw_seq_get         FW_FN(int  (*)(int,int,int),                   0x6009C89Cu)
/* Inject a MIDI-in note event into the firmware's dispatcher (FUN_6001da18), case 0x20:
 * event[0]=0x20, [1]=status (0x9n on / 0x8n off), [2]=note, [3]=vel. The firmware channel-matches
 * to the track whose Rx Ch == the status channel, then plays on that track's tone (correct state).
 * This is the exact path external MIDI on the track channel uses. */
#define fw_dispatch_event  FW_FN(void (*)(uint16_t*,int,int,int),         0x6001DA18u)
#define SEQ_GRP            0xC5
#define SEQ_STEP_COUNT     0x59D   /* clip's total step count (len); 0x5A0 was last-step of play range (=128) */
#define SYSEX_CTX          (*(void * volatile *)0x60027EC4u)

typedef struct { int16_t type, arg1, arg2, arg3; } UiEvent;
enum { EV_INIT=0, EV_OPEN=1, EV_CLOSE=2, EV_TICK=3, EV_REDRAW=4, EV_BTN_DOWN=5, EV_BTN_UP=6, EV_DIAL=7 };
enum { KEY_SHIFT=0x00, KEY_MEAS_L=0x03, KEY_MEAS_R=0x04, KEY_TEMPO=0x0F,
       KEY_EXIT=0x10, KEY_VALUE=0x11, KEY_NOTE=0x14, KEY_PAD1=0x16, KEY_PAD16=0x25,
       KEY_LEFT1=0x29, KEY_RIGHT1=0x2A };   /* ids from fw button table @0x602CABA4 */

#define fw_midi_pkt_init   FW_FN(void (*)(void*,const uint8_t*), 0x60019FD6u)
#define fw_midi_send       FW_FN(void (*)(int,void*),          0x60019FE0u)
#define fw_midi_pkt_free   FW_FN(void (*)(void*),              0x60019EFAu)
#define fw_push_screen     FW_FN(void (*)(uint16_t),          0x6001D7F8u)
#define fw_is_btn_pressed  FW_FN(int  (*)(int),               0x6001CBD8u)
#define fw_active_screen   FW_FN(int  (*)(void),              0x6001CC44u)
#define MC107_NAV          FW_FN(void (*)(const UiEvent*),    0x60FC5F01u)  /* mc-107 nav_dispatch_event (moved 0x60FB02E9->0x60FC5F00 in upstream drum update) */
#define TOOLS_SCREEN_ID    0x69

/* freestanding memcpy (no libc on device); tools_ui.c uses it for the undo buffers */
__attribute__((used)) void *memcpy(void *d,const void *s,unsigned long n){
    unsigned char *a=d; const unsigned char *b=s; while(n--) *a++=*b++; return d; }

/* ---- platform hooks required by tools_ui.c ---- */
void plat_lcd_row(int row, const char *t){ int c; for(c=0;c<LCD_COLS;c++) fw_lcd_putc(c,row,(uint8_t)t[c]); }
int  plat_cur_track(void){ int t=fw_get_param(3,0,-1,0); return (t<0||t>3)?0:t; }
int  plat_cur_clip(void){ int c=fw_get_cur_clip(-1); return (c<0||c>15)?0:c; }
int  plat_clip_len(int t,int c){ (void)t;(void)c;
    int last=fw_seq_get(SEQ_GRP,SEQ_STEP_COUNT,-1); if(last<1||last>MC101_MAX_STEPS)last=16; return last; }
int  plat_is_drum(void){ return fw_get_trk_type(plat_cur_track())==1; }
int  plat_cur_pad(void){ int p=fw_get_sys_val(0x63); return (p<0||p>15)?0:p; }
/* MC-101 drum-track pad -> note: fixed layout (verified via probe + rolandmc101 MIDI ref). */
static const uint8_t PAD_NOTE[16] = {
    37,39,42,46,49,51,54,56,   /* pads 1-8  */
    36,38,41,45,48,62,63,64    /* pads 9-16 */
};
int  plat_pad_note(int p){ return PAD_NOTE[(p<0||p>15)?0:p]; }
int  plat_cur_pad_note(void){ return plat_pad_note(plat_cur_pad()); }

static uint32_t clip_step0(int t,int c){ return 0x04000000u + (uint32_t)((t*17+c))*0x20000u + 0x0C000u; }
void plat_apply_step(int t,int c,int s,const uint8_t d[STEP_BYTES]){
    fw_dt1_write(SYSEX_CTX, clip_step0(t,c)+(uint32_t)s*0x80u, STEP_BYTES, d); }
/* Read live clip step slots via the param DB (reverse-engineered from the step-edit screen,
 * FUN_6006a738 / FUN_60031d04): domain = track+0xa1, per-slot ids +0x65a=note +0x66a=vel
 * +0x68a=gate, sub = step, extra = -3 (current clip). Lets drum-EUCLID preserve other lanes. */
int plat_step_note(int step,int slot){ int t=fw_get_param(3,0,-1,0); if(t<0||t>7)t=0;
    return fw_get_param(t+0xA1, slot+0x65A, step, -3); }                 /* -1 = empty slot */
int plat_step_vel(int step,int slot){ int t=fw_get_param(3,0,-1,0); if(t<0||t>7)t=0;
    int v=fw_get_param(t+0xA1, slot+0x66A, step, -3); return (v<1||v>127)?100:v; }
int plat_step_gate(int step,int slot){ int t=fw_get_param(3,0,-1,0); if(t<0||t>7)t=0;
    int g=fw_get_param(t+0xA1, slot+0x68A, step, -3); return (g<1||g>255)?100:g; }
int plat_step_micro(int step,int slot){ int t=fw_get_param(3,0,-1,0); if(t<0||t>7)t=0;
    int m=fw_get_param(t+0xA1, slot+0x67A, step, -3); if(m>127)m-=256; return m; } /* +0x67A = start/micro (signed) */
void plat_commit(int t,int c){ fw_mark_clip_dirty(t,c); fw_sync_core1(SYSEX_CTX,t,c); }
/* clip settings region (0x02<<14) = [step-size byte, count hi-nibble, count lo-nibble]. */
void plat_set_grid(int t,int c,int size,int count){
    uint8_t d[3]; d[0]=(uint8_t)size; d[1]=(uint8_t)((count>>4)&0x0F); d[2]=(uint8_t)(count&0x0F);
    fw_dt1_write(SYSEX_CTX, 0x04000000u + (uint32_t)((t*17+c))*0x20000u + 0x8000u, 3u, d);
}

/* ---- DEBUG MIDI trace: CC on ch16 (0xBF): 0x68=a 0x69=b 0x6A=c 0x6B=0x7F(end).
 * Emitted on ports 0 and 1 so at least one reaches USB. Watch on the PC. ---- */
static void dbg_cc(int port, uint8_t cc, uint8_t val){
    uint8_t pkt[4]; uint32_t mo[8];
    pkt[0]=0x1B; pkt[1]=0xBF; pkt[2]=cc; pkt[3]=(uint8_t)(val & 0x7F);
    fw_midi_pkt_init(mo,pkt); fw_midi_send(port,mo); fw_midi_pkt_free(mo);
}
void plat_dbg(int a,int b,int c){
    int p; for(p=0;p<2;p++){ dbg_cc(p,0x68,(uint8_t)a); dbg_cc(p,0x69,(uint8_t)b);
                             dbg_cc(p,0x6A,(uint8_t)c); dbg_cc(p,0x6B,0x7F); }
}
/* live MIDI note on/off for chord preview. Replicates the firmware's own note-on sender
 * FUN_6002f3e2: USB-MIDI pkt byte0 = 0x19/0x18 (cable 1, CIN note-on/off), status 0x9n/0x8n,
 * then route via fw_midi_send(2) & (4) (its note destinations); also (1) which reaches the
 * engine (CC-reset path). We send to all candidate internal routes; narrow once confirmed. */
/* Pad LEDs: fw_set_led(led_id<=0x2f, color 0..5, brightness). Pad LED IDs == key codes 0x16..0x25.
 * Tint all 16 pads one distinct color so the tool mode is obvious; restore = let the firmware redraw. */
#define fw_set_led         FW_FN(void (*)(int,int,int),  0x6001E6B8u)
#define fw_led_refresh_all FW_FN(void (*)(void*),        0x60097A02u)
#define FW_LED_MGR         ((void*)0x605C4E10u)
#define TOOL_PAD_COLOR     5                              /* distinct "tool mode" color index */
int g_pad_tint = 0;    /* 1 while a tool (not menu) owns the pads -> force pad LEDs to one color */
void plat_pad_leds(int active){
    int i;
    if(active){ for(i=0;i<16;i++) fw_set_led(0x16+i, TOOL_PAD_COLOR, 0xFFFF); }
    else { fw_led_refresh_all(FW_LED_MGR); }             /* restore stock pad LEDs */
}
/* Detour of fw_set_led's entry (patched to b.w here). While g_pad_tint, force any pad LED
 * (id 0x16..0x25) to TOOL_PAD_COLOR so even the firmware's own keyboard-coloring comes out
 * uniform. Then replicate the two overwritten instrs (push; mov r5,r1) and resume at +4. */
__attribute__((naked, used))
void fw_set_led_hook(void){
    __asm volatile(
        "cmp  r0, #0x16\n"
        "blo  1f\n"
        "cmp  r0, #0x25\n"
        "bhi  1f\n"
        "movw r3, #:lower16:g_pad_tint\n"
        "movt r3, #:upper16:g_pad_tint\n"
        "ldr  r3, [r3]\n"
        "cbz  r3, 1f\n"
        "movs r1, #5\n"            /* force color = TOOL_PAD_COLOR */
    "1:\n"
        "push {r4, r5, r6, lr}\n"  /* overwritten instr 1 */
        "mov  r5, r1\n"            /* overwritten instr 2 (r5 = color) */
        "movw r3, #0xe6bd\n"       /* resume at 0x6001e6bc (thumb) */
        "movt r3, #0x6001\n"
        "bx   r3\n"
    );
}
/* current track's MIDI channel via the param DB. id = master-table index; "Track Ch1..8"
 * = ids 219..226. The id is partitioned by DOMAIN into contiguous ranges (dom3:0..~204,
 * dom4:~205..276, ...), so 219+t lives in dom4. Probe dom4 then dom3; return a plausible
 * value (1..16). */
int plat_rxch(void){
    int t=fw_get_param(3,0,-1,0); if(t<0||t>7)t=0;
    int id=219+t, v;
    v=fw_get_param(4,id,-1,0); if(v>=1&&v<=16) return v;
    v=fw_get_param(3,id,-1,0); if(v>=1&&v<=16) return v;
    v=fw_get_param(4,id,t,0);  if(v>=1&&v<=16) return v;
    return v;
}
/* STANDALONE preview: inject the note straight into Core 1's MIDI-in ring buffer (shared SRAM),
 * replicating the firmware enqueue (RXDT_ENQUEUE_WORD). Core 1 then drains it exactly like a
 * received USB-MIDI note and channel-routes it to the track whose Rx Ch == our status channel.
 * ctrl @0x20081FFC: [0]=write idx, [1]=read idx, [2]=space, [5]=counter; buffer @0x20097130 (512
 * words). Word = (vel<<24)|(note<<16)|(status<<8)|CIN  (CIN 0x19 note-on / 0x18 note-off, cable 1). */
void plat_note(int ch,int note,int vel,int on){
    /* The MIDI-in front-end rewrites the incoming channel to the TRACK INDEX (0-3) before this
     * queue, so the status channel here is the track index, not the Rx Ch (verified: ch14 note
     * arrives as status 0x93 = track 4). Inject on the current track's index. */
    int trk = fw_get_param(3,0,-1,0); if(trk<0||trk>7) trk = 0;
    unsigned int n=(unsigned)(note&0x7F), v=on?((vel&0x7F)?(unsigned)(vel&0x7F):100u):0u;
    unsigned int status=(unsigned)((on?0x90:0x80)|(trk&0x0F));
    unsigned int cin=on?0x19u:0x18u;
    unsigned int word=(v<<24)|(n<<16)|(status<<8)|cin;
    volatile unsigned int *ctrl=(volatile unsigned int*)0x20081FFCu;
    volatile unsigned int *buf =(volatile unsigned int*)0x20097130u;
    unsigned int w=ctrl[0]&0x1FF, nw=(w+1)&0x1FF;
    (void)ch;
    if(nw != (ctrl[1]&0x1FF)){          /* queue not full */
        buf[w]=word; ctrl[0]=nw; ctrl[2]-=1; ctrl[5]+=1;   /* mirror the firmware enqueue */
    }
    return;
}

/* ---- screen event handler: firmware calls this while TOOLS is the active screen ---- */
__attribute__((used, section(".text.entry.tools")))
int tools_screen_event(const UiEvent *ev){
    if(!ev) return 0;                       /* input handled in tools_event_hook */
    if(ev->type==EV_OPEN){ tools_ui_open(); tools_ui_render(); }
    else if(ev->type==EV_REDRAW){ tools_ui_render(); }
    return 0;
}

/* Screen-table descriptor for screen 0x69 -> our handler (bit0 thumb set at build). */
__attribute__((used, section(".rodata.toolsdesc")))
const uint32_t g_tools_desc[4] = { 0u, 0u, 0u, 0u };

/* Central event hook (chains to mc-107). We ONLY: open on SHIFT+TEMPO, and while TOOLS is
 * open grab </> (which mc-107 button_nav would otherwise eat). Everything else chains
 * normally -> no modal desync; pressing another button exits the tool via the screen handler. */
static int g_note_held = 0;   /* NOTE held as octave modifier (tracked here since we swallow NOTE) */

/* ---- Pad-mode normalisation: the firmware pad mode (sysval 0x37 @0x60A8F740:
 * 1=CLIP, 2=SEQ, 3=NOTE keyboard) drives pad blinking + the NOTE keyboard that doubled
 * our previews. While a tool owns the screen we switch to SEQ (2) via the firmware's OWN
 * setter so the full mode transition fires (stops the CLIP blink task, not just the value);
 * the original mode is restored on exit. */
#define PADMODE_ID     0x37
#define PADMODE_SEQ    2
static int g_nm_saved = 0, g_nm_active = 0;
static void notemode_suppress(void){
    if (plat_is_drum()) return;                 /* drum: SEQ would turn the pads into step inputs;
                                                 * leave the mode (EUCLID captures the pads itself) */
    if (!g_nm_active) { int v = fw_get_sys_val(PADMODE_ID);     /* 1=CLIP 2=SEQ 3=NOTE */
        if (v != PADMODE_SEQ) { g_nm_saved = v; fw_set_sys_val(PADMODE_ID, PADMODE_SEQ);
            fw_led_refresh_all(FW_LED_MGR);          /* repaint pads into the SEQ view (kill clip blink) */
            g_nm_active = 1; } }
}
static void notemode_restore(void){
    if (g_nm_active) { fw_set_sys_val(PADMODE_ID, g_nm_saved); fw_led_refresh_all(FW_LED_MGR); g_nm_active = 0; }
}

__attribute__((used, section(".text.entry.hook")))
void tools_event_hook(const UiEvent *ev){
    /* (Pad-color override removed: mc107 owns pad LED coloring via its own fw_set_led hook;
     * we keep its informative scale colors rather than fight it.) */
    if (g_nm_active && fw_active_screen() != TOOLS_SCREEN_ID) notemode_restore();  /* left tools -> restore NOTE mode */
    if (!ev) { MC107_NAV(ev); return; }
#if TOOLS_DEBUG_TRACE   /* OFF for live use: otherwise every press spams MIDI CC to connected gear */
    if (ev->type==EV_BTN_DOWN||ev->type==EV_BTN_UP||ev->type==EV_DIAL)
        plat_dbg(ev->type, ev->arg1, ev->arg2);
#endif
    if (ev->type == EV_BTN_DOWN && ev->arg1 == KEY_EXIT
        && fw_is_btn_pressed(KEY_SHIFT) && fw_active_screen() != TOOLS_SCREEN_ID) {
        fw_push_screen(TOOLS_SCREEN_ID);   /* SHIFT+EXIT opens TOOLS (consumed, so no tap-BPM) */
        notemode_suppress();               /* kill the firmware's NOTE keyboard while tools run */
        return;
    }
    if (fw_active_screen() == TOOLS_SCREEN_ID) {
        /* Pads: tool-owned capture. SHIFT+pad=root, NOTE+pad1/8=octave, bare=note.
         * If the tool consumes it (ARP/MELODY/tone-EUCLID) swallow; else let the pad
         * behave normally (drum-track pad select / menu). NOTE acts as modifier only. */
        if ((ev->type==EV_BTN_DOWN||ev->type==EV_BTN_UP) &&
            ev->arg1>=KEY_PAD1 && ev->arg1<=KEY_PAD16) {
            int pad = ev->arg1 - KEY_PAD1;           /* 0..15 */
            /* Global per-track VARIATION combos (any TOOLS screen): SHIFT+Pad1-4 recall this
             * track's slot 1-4, SHIFT+Pad9-12 save. Swallow both edges; other SHIFT+pads = set-root. */
            if (fw_is_btn_pressed(KEY_SHIFT) && ((pad>=0&&pad<=3)||(pad>=8&&pad<=11))) {
                if (ev->type==EV_BTN_DOWN) {
                    if (pad<=3) tools_ui_var(pad, 0); else tools_ui_var(pad-8, 1);
                    tools_ui_render();
                }
                return;
            }
            if (ev->type==EV_BTN_DOWN) {
                int mod = fw_is_btn_pressed(KEY_SHIFT)?1 : (g_note_held?2:0);  /* NOTE tracked locally */
                if (tools_ui_pad(pad, mod)) { tools_ui_render(); return; }
                MC107_NAV(ev); return;
            }
            if (tools_ui_wants_pad()) { tools_ui_pad_up(pad); return; }  /* release -> preview note-off, swallow */
            MC107_NAV(ev); return;
        }
        if (ev->arg1==KEY_NOTE && tools_ui_wants_pad() &&
            (ev->type==EV_BTN_DOWN||ev->type==EV_BTN_UP)) {
            g_note_held = (ev->type==EV_BTN_DOWN);   /* track NOTE-held for the octave modifier */
            return;                                  /* swallow: no firmware NOTE-mode toggle */
        }
        int ours = (ev->arg1==KEY_MEAS_L||ev->arg1==KEY_MEAS_R||ev->arg1==KEY_LEFT1||
                    ev->arg1==KEY_RIGHT1||ev->arg1==KEY_VALUE||ev->arg1==KEY_EXIT);
        if (ev->type == EV_BTN_DOWN) {
            switch (ev->arg1) {
            case KEY_MEAS_L: case KEY_LEFT1:  tools_ui_input(fw_is_btn_pressed(KEY_SHIFT)?UI_UNDO:UI_PREV);  break;
            case KEY_MEAS_R: case KEY_RIGHT1: tools_ui_input(fw_is_btn_pressed(KEY_SHIFT)?UI_REDO:UI_NEXT);  break;
            case KEY_VALUE:  tools_ui_input(fw_is_btn_pressed(KEY_SHIFT)?UI_CLEAR:(g_note_held?UI_RESET:UI_ENTER)); break; /* VALUE=gen, SHIFT+VALUE=clear notes, NOTE+VALUE=reset settings */
            case KEY_EXIT:   tools_ui_input(UI_EXIT);
                             if(!tools_ui_active()){ fw_pop_screen(); return; }
                             break;
            default:         MC107_NAV(ev); return;  /* chain: PLAY plays & tool stays; screen-change buttons exit naturally */
            }
            tools_ui_render();
            return;
        }
        if (ev->type == EV_BTN_UP) { if(ours) return; MC107_NAV(ev); return; }
        if (ev->type == EV_DIAL) {
            if (ev->arg1==0){ tools_ui_input(ev->arg2>0?UI_DIAL_UP:UI_DIAL_DN); tools_ui_render(); }
            return;                         /* consume dial while open */
        }
    }
    MC107_NAV(ev);                          /* not our screen / other event: behave like mc-107 */
}
