#include "tools_ui.h"

/* ---------- tiny string helpers (freestanding) ---------- */
static void fill16(char *b, char c){ int i; for(i=0;i<LCD_COLS;i++) b[i]=c; b[LCD_COLS]=0; }
static int  put(char *b,int pos,const char *s){ while(*s && pos<LCD_COLS) b[pos++]=*s++; return pos; }
static void put2(char *b,int pos,int v){ if(pos+1<LCD_COLS){b[pos]='0'+(v/10)%10; b[pos+1]='0'+v%10;} }
static void put3(char *b,int pos,int v){ if(pos+2<LCD_COLS){b[pos]='0'+(v/100)%10; b[pos+1]='0'+(v/10)%10; b[pos+2]='0'+v%10;} }
/* field/page indicator. total<10: "f/N" at 13-15. total>=10 but field<10: "f/NN" at
 * 12-15 (col 11 left free so a 5-char value isn't clipped). field>=10: "ff/NN" at 11-15. */
static void put_page(char *b,int cur,int total){
    if(total<10){ b[13]='0'+cur%10; b[14]='/'; b[15]='0'+total%10; }
    else if(cur<10){ b[12]='0'+cur; b[13]='/'; b[14]='0'+total/10; b[15]='0'+total%10; }
    else { b[11]='0'+cur/10; b[12]='0'+cur%10; b[13]='/'; b[14]='0'+total/10; b[15]='0'+total%10; }
}

/* note number -> "C 2" style (C-1 at 0) */
static const char *NN[12]={"C ","C#","D ","D#","E ","F ","F#","G ","G#","A ","A#","B "};
static void put_note(char *b,int pos,int n){
    int oct=n/12-1, pc=n%12;
    if(pos+3<LCD_COLS){ b[pos]=NN[pc][0]; b[pos+1]=NN[pc][1];
        if(oct<0){ b[pos+2]='-'; b[pos+3]='0'-oct; } else { b[pos+2]='0'+oct%10; b[pos+3]=' '; } }
}
/* compact note "C3"/"F#3" (no padding); returns the next column */
static int put_notec(char *b,int pos,int n){
    int oct=n/12-1, pc=((n%12)+12)%12;
    if(pos<LCD_COLS) b[pos++]=NN[pc][0];
    if(NN[pc][1]!=' ' && pos<LCD_COLS) b[pos++]=NN[pc][1];          /* sharp */
    if(pos<LCD_COLS){ if(oct<0){ b[pos++]='-'; } else b[pos++]=(char)('0'+oct%10); }
    return pos;
}

/* ---------- state ---------- */
#define TOOLS_VERSION "v0.99"   /* bump every build */
enum { SCR_MENU, SCR_EUCLID, SCR_ARP, SCR_MELODY, SCR_CHORD, SCR_FEEL, SCR_STYLE, SCR_VARS, SCR_EDIT };
static const char *MENU[] = { "EUCLID", "ARP", "GROOVE", "MELODY", "CHORD", "FEEL", "VARS", "EDIT" };
#define N_MENU 8

/* forward decls: FEEL re-applies to the last generator; see regen_last() */
static void do_generate(void); static void do_arp(void); static void do_melody(void);
static void do_chord(void);    static void do_style(void);
static void drum_sync(void);                 /* drum-EUCLID lane shadow (defined below) */
static int  g_eu_dpad=0;                     /* drum-EUCLID lane the tool is editing */
static void set_flash(uint8_t v); static void regen_last(void);

/* Euclid fields (VALUE-press = generate):
 * ROT  = rotate/shift the whole pattern +/- steps (signed)
 * OCT  = octave range (tone only): each hit picks NOTE..NOTE+OCT octaves
 * LVAR = note-length variation: each hit's GATE is GATE +/- LVAR          */
enum { F_HITS, F_STEPS, F_ROT, F_NOTE, F_SCALE, F_OCT, F_GATE, F_LVAR, F_ACC, F_VEL, F_SFTP, F_SFTV, N_FIELD };
static const char *FNAME[] = { "HITS","STEP","ROT ","NOTE","SCAL","OCT ","LEN ","LVAR","ACC ","VEL ","SFT%","SFTV" };

typedef struct {
    uint8_t screen, menu_sel, active, field, flash, inited;
    int16_t steps, hits, gate, note, clip_len, oct, lvar, rot, vel, sftp, sftv, acc, scale;
} UiState;
static UiState S;

/* ---------- ARP tool: LIVE auto-write; ports moahbeatlab/404tui formats/arp.go ---------- */
enum { AF_SHAPE, AF_MODE, AF_RATE, AF_GATE, AF_OCT, AF_VJIT, AF_TJIT, AF_PROB, AF_KEY, AF_SCALE, AF_LEN, AF_N };
static const char *AFNAME[] = { "SHP ","MODE","RATE","GATE","OCT ","VJIT","TJIT","PROB","KEY ","SCL ","LEN " };
/* per-pad SHAPE: one pad -> NOTE (single) or a chord. TRIAD/7TH/9TH are diatonic (follow
 * SCALE); SUS2..POW are fixed shapes rooted on the pad note. */
enum { ASH_NOTE, ASH_TRIAD, ASH_7TH, ASH_9TH, ASH_SUS2, ASH_SUS4, ASH_MAJ, ASH_MIN, ASH_DIM, ASH_AUG, ASH_POW, ASH_N };
static const char *ASHN[] = { "NOTE ","TRIAD","7TH  ","9TH  ","SUS2 ","SUS4 ","MAJ  ","MIN  ","DIM  ","AUG  ","POW  " };
static const int8_t ASH_FIX[ASH_N][4] = { {0,-1,-1,-1},{0,-1,-1,-1},{0,-1,-1,-1},{0,-1,-1,-1},
   {0,2,7,-1},{0,5,7,-1},{0,4,7,-1},{0,3,7,-1},{0,3,6,-1},{0,4,8,-1},{0,7,-1,-1} };
/* arp MODE (note order); RND/CHORD handled at lay time */
enum { AM_UP, AM_DOWN, AM_UD, AM_DU, AM_RND, AM_PLAYED, AM_CHORD, AM_CONV, AM_PNKY, AM_N };
static const char *AMN[] = { "UP ","DOWN","U/D","D/U","RND","PLAY","CHRD","CONV","PNKY" };
/* Humanize is three independent 0..100 knobs: VJIT=velocity jitter (->+-40), TJIT=micro-timing
 * jitter (->+-20 ticks), PROB=chance each note actually plays (100=every note, lower=more gaps). */
/* RATE sets the clip's step-size grid (+ spacing for 1/4). size byte: 0=1/8 1=1/16 2=1/32 3=1/4T 4=1/8T 5=1/16T */
static const char *ARNAME[]    = { "1/4","1/8","1/8T","1/16","1/16T","1/32" };
static const uint8_t AR_SIZE[] = { 0, 0, 4, 1, 5, 2 };
static const uint8_t AR_SPB[]  = { 8, 8, 12, 16, 24, 32 };   /* steps per bar on that grid */
static const uint8_t AR_SPACE[]= { 2, 1, 1, 1, 1, 1 };       /* arp note every N steps */
#define AR_N 6
/* scale slot 0 = CHR (chord mode); 1..7 index SCIV below */
static const char *SCNAME[] = { "CHR","MAJ","MIN","MNP","MJP","DOR","MIX","BLU" };
#define SC_N 8
static const int8_t SCIV[][7] = {
  {0,2,4,5,7,9,11}, {0,2,3,5,7,8,10}, {0,3,5,7,10,-1,-1}, {0,2,4,7,9,-1,-1},
  {0,2,3,5,7,9,10}, {0,2,4,5,7,9,10}, {0,3,5,6,7,10,-1},
};
static const uint8_t SCLEN[] = { 7,7,5,5,7,7,6 };
static const int8_t CHIV[][5] = {
  {0,4,7,-1,-1},{0,3,7,-1,-1},{0,4,7,10,-1},{0,4,7,11,-1},{0,3,7,10,-1},
  {0,2,7,-1,-1},{0,5,7,-1,-1},{0,3,6,-1,-1},{0,4,8,-1,-1},{0,7,-1,-1,-1},
  {0,4,7,9,-1},{0,4,7,10,14},
};
static const uint8_t CHLEN[] = { 3,3,4,4,4,3,3,3,3,2,4,5 };
static const char *CHNAME[] = { "MAJOR","MINOR","DOM7","MAJ7","MIN7","SUS2","SUS4","DIM","AUG","5TH","6TH","DOM9" };
#define CH_N 12
/* CHD field = chord index (when SCL=CHR) OR scale degree 0..14 (0=whole scale, 1-7 triad, 8-14 7th) */
typedef struct { uint8_t inited, field, shape, mode, rate, scale, flash; int16_t gate, key, oct, bars, hvel, htim, hprob; } ArpState;
static ArpState A;
static int g_arp_deg=0, g_arp_row=0, g_arp_root=36;   /* last pad: scale degree, row, absolute root */
/* semitone offset of a scale-degree index (handles octaves + negatives) */
static int arp_scale_semi(int scale,int degidx){
    const int8_t *iv=SCIV[scale]; int sl=SCLEN[scale], oc=0;
    while(degidx<0){ degidx+=sl; oc--; } oc+=degidx/sl;
    return 12*oc + iv[degidx%sl];
}
/* scale-degree index (0-based) of an absolute note, relative to KEY; chromatic => semitone */
static int arp_note_deg(int note){
    int scale=(A.scale==0)?-1:(A.scale-1), keypc=((A.key%12)+12)%12;
    int rel=(((note-keypc)%12)+12)%12;
    if(scale<0) return rel;
    const int8_t *iv=SCIV[scale]; int sl=SCLEN[scale],i;
    for(i=0;i<sl;i++) if(iv[i]==rel) return i;
    return 0;                                            /* off-scale note -> treat as root */
}
/* pitch classes of the current SHAPE on scale-degree 'deg'. returns count. */
static int arp_shape_pcs(int deg,int *out){
    int n=0,i, keypc=((A.key%12)+12)%12, scale=(A.scale==0)?-1:(A.scale-1);
    #define ADDP(p) do{ int pp=(((p)%12)+12)%12,dp=0,j; for(j=0;j<n;j++) if(out[j]==pp){dp=1;break;} if(!dp&&n<12) out[n++]=pp; }while(0)
    int rootpc = (scale>=0) ? (((keypc+arp_scale_semi(scale,deg))%12+12)%12) : ((keypc+deg)%12);
    if(A.shape==ASH_NOTE){ ADDP(rootpc); }
    else if(A.shape<=ASH_9TH){                                   /* diatonic triad/7th/9th */
        if(scale>=0){ int np=(A.shape==ASH_TRIAD)?3:(A.shape==ASH_7TH)?4:5,k;
            for(k=0;k<np;k++) ADDP(keypc+arp_scale_semi(scale,deg+2*k)); }
        else { static const int8_t MJ[3][5]={{0,4,7,-1,-1},{0,4,7,10,-1},{0,4,7,10,14}};
            const int8_t *f=MJ[A.shape-ASH_TRIAD]; for(i=0;i<5&&f[i]>=0;i++) ADDP(rootpc+f[i]); }
    } else { const int8_t *f=ASH_FIX[A.shape]; for(i=0;i<4&&f[i]>=0;i++) ADDP(rootpc+f[i]); }
    return n;
    #undef ADDP
}

/* ---- tool-owned pad-capture context (no firmware key read) ----
 * Bare pad = a scale note; SHIFT+pad = set root; NOTE+pad1/8 = octave down/up.
 * Pads are 2 octaves of 8 scale degrees (see cap_padnote). g_capt_base = root (pad1).
 * ARP latches a chord in g_capt_note[]; MELODY/EUCLID take the last pad as a single root. */
#define CAPT_MAX 8
#define OCT_LO 24                       /* NOTE+pad octave window: C1 (down) .. */
#define OCT_HI 84                       /* .. C6 (up); strict so roots stay musical */
static int16_t g_capt_base = 36;        /* C of the current octave (C2) */
static int16_t g_capt_note[CAPT_MAX];   /* captured chord notes (absolute) */
static uint8_t g_capt_n = 0;
static int16_t g_capt_last = 36;        /* last pad note pressed (for the feedback banner) */
static uint8_t g_capt_show = 0;         /* 1 = briefly show the pressed note on next render */

/* ---- shared FEEL: groove applied at generate time by EUCLID/ARP/MELODY ---- */
enum { FF_GHOST, FF_ACC, FF_SWING, FF_N };
static const char *FFNAME[] = { "GHST","ACNT","SWNG" };
static const char *FGHOSTN[] = { "NONE","FEW ","MANY" };   /* ghost density */
static const uint16_t FGPROB[] = { 0, 180, 400 };          /* per-mille chance on a free 16th */
/* ACNT = velocity CONTRAST: pushes loud notes louder + soft/ghost notes quieter, around a
 * midpoint, so you hear the dynamics more. 0=off; stronger = more spread. */
#define FACC_N 4
static const char *FACCN[]  = { "OFF","SOFT","MED ","HARD" };
static const uint8_t FACC_MUL[] = { 16, 22, 30, 42 };      /* /16 = x1.0 / x1.4 / x1.9 / x2.6 spread */
#define FACC_MID 84
static const char *FSWINGN[]= { "OFF","54%","57%","60%","63%","66%","70%" };
static const uint8_t FSWINGV[] = { 50, 54, 57, 60, 63, 66, 70 };
#define FSWING_N 7
typedef struct { uint8_t inited, field, ghost, acc, swing; } FeelState;
static FeelState FE;

/* 404tui ChordNotes: pitch classes of a chord/scale-degree on rootpc. scale<0 => CHIV[chd]. */
static int chord_notes(int rootpc, int scale, int chd, int *out){
    int n=0,i;
    #define ADDP(p) do{ int pp=(((p)%12)+12)%12,dp=0,j; for(j=0;j<n;j++) if(out[j]==pp){dp=1;break;} if(!dp&&n<12) out[n++]=pp; }while(0)
    if(scale<0){ const int8_t *iv=CHIV[chd]; for(i=0;i<CHLEN[chd];i++) ADDP(rootpc+iv[i]); }
    else { const int8_t *iv=SCIV[scale]; int sl=SCLEN[scale], deg=chd;
        if(deg<=0){ ADDP(rootpc); }                      /* degree 0 = ROOT only (single note) */
        else { int k=(deg-1)%7, picks[4], pc=3; picks[0]=k;picks[1]=k+2;picks[2]=k+4;
               if(deg>7){picks[3]=k+6;pc=4;}
               for(i=0;i<pc;i++){ int dd=picks[i]; ADDP(rootpc + iv[dd%sl] + 12*(dd/sl)); } }
    }
    return n;
    #undef ADDP
}

/* tiny LCG so variation is fresh each generate */
static uint32_t g_rng = 0x2545F491u;
static int rnd(int n){ g_rng = g_rng*1664525u + 1013904223u; return n>0 ? (int)((g_rng>>8)%(unsigned)n) : 0; }

/* FEEL accent = velocity CONTRAST. Scales each note's velocity away from a midpoint by the
 * ACNT amount, so accents get louder and softs/ghosts get quieter (affects every note incl
 * ghosts). OFF => unchanged. (step kept for signature compatibility.) */
static int feel_vel(int basev,int step){ (void)step;
    if(FE.acc==0) return basev;
    int v = FACC_MID + (basev - FACC_MID) * FACC_MUL[FE.acc] / 16;
    return v<1?1:(v>127?127:v);
}
/* FEEL swing: delay every 2nd 16th. Returns the clip START field (0x40), a signed value in
 * centisteps (100 = one step) - VERIFIED on hardware via record+diff. Offbeat delay =
 * (swing%-50)*2 centisteps (MPC-style): 54%->8, 60%->20, 66%->32, 70%->40. */
static int feel_micro(int step){
    if(FE.swing==0 || (step&1)==0) return 0;
    return (FSWINGV[FE.swing]-50)*2;
}

static void clampf(void){
    int cap = (S.clip_len>0 && S.clip_len<=MC101_MAX_STEPS) ? S.clip_len : MC101_MAX_STEPS;
    if(S.steps<1)S.steps=1; if(S.steps>cap)S.steps=cap;   /* never more than the clip */
    if(S.hits<0)S.hits=0;    if(S.hits>S.steps)S.hits=S.steps;
    if(S.gate<1)S.gate=1;    if(S.gate>499)S.gate=499;   /* LEN 0.01..4.99 (tie across steps when >1.0) */
    if(S.note<0)S.note=0;    if(S.note>127)S.note=127;
    if(S.oct<0)S.oct=0;      if(S.oct>4)S.oct=4;
    if(S.lvar<0)S.lvar=0;    if(S.lvar>50)S.lvar=50;
    if(S.vel<1)S.vel=1;      if(S.vel>127)S.vel=127;
    if(S.sftp<0)S.sftp=0;    if(S.sftp>100)S.sftp=100;
    if(S.sftv<1)S.sftv=1;    if(S.sftv>127)S.sftv=127;
    if(S.acc<0)S.acc=0;      if(S.acc>S.hits)S.acc=S.hits;   /* accents: euclid subset of hits */
    if(S.scale<0)S.scale=0;  if(S.scale>=SC_N)S.scale=SC_N-1; /* pad scale (0=CHR) */
    { int rmax=S.steps-1; if(rmax<0)rmax=0;
      if(S.rot<-rmax)S.rot=-rmax; if(S.rot>rmax)S.rot=rmax; }   /* shift within one bar */
}

static void euclid_defaults(void){
    int t=plat_cur_track(), c=plat_cur_clip();
    S.clip_len=(int16_t)plat_clip_len(t,c);
    if(!S.inited){                           /* first time only: seed defaults */
        S.steps=S.clip_len; S.hits=(S.clip_len/4)>0?S.clip_len/4:1;
        S.gate=80; S.oct=0; S.lvar=0; S.rot=0; S.note=36;   /* default C2 */
        S.vel=127; S.sftp=0; S.sftv=60; S.acc=0; S.scale=2; S.inited=1; /* full vel, no accents, MIN scale pads */
    }
    if(plat_is_drum()){ g_eu_dpad=plat_cur_pad();       /* start on the pad you selected before opening */
                        S.note=(int16_t)plat_pad_note(g_eu_dpad); }
    S.field=F_HITS; S.flash=0;
    clampf();                                 /* keeps last params, caps steps to this clip */
}

static int fval(int f){ switch(f){case F_HITS:return S.hits;case F_STEPS:return S.steps;case F_ROT:return S.rot;
    case F_GATE:return S.gate;case F_NOTE:return S.note;case F_OCT:return S.oct;case F_LVAR:return S.lvar;
    case F_VEL:return S.vel;case F_SFTP:return S.sftp;case F_SFTV:return S.sftv;case F_ACC:return S.acc;
    case F_SCALE:return S.scale;}return 0; }
static void fadd(int f,int d){ switch(f){case F_HITS:S.hits+=d;break;case F_STEPS:S.steps+=d;break;case F_ROT:S.rot+=d;break;
    case F_GATE:S.gate+=d*5;break;
    case F_NOTE: if(plat_is_drum()){ g_eu_dpad=(g_eu_dpad+16+d)&15; drum_sync(); } else S.note+=d; break; /* drum: dial = pick lane */
    case F_OCT:S.oct+=d;break;case F_LVAR:S.lvar+=d;break;
    case F_VEL:S.vel+=d;break;case F_SFTP:S.sftp+=d*5;break;case F_SFTV:S.sftv+=d;break;
    case F_ACC:S.acc+=d;break;case F_SCALE:S.scale=(int16_t)((S.scale+SC_N+d)%SC_N);break;} clampf(); }
/* a hit is accented when it also lands on the sparser euclid(ACC) layer (classic accent trick) */
static int euc_accent(int step){ return S.acc>0 && euclid_hit(S.steps,S.acc,S.rot,step); }
/* euclid per-hit velocity: with an ACCENT layer, accented hits play at VEL and the rest drop to
 * ~55% (so accents pop even at VEL 127). SFT% then randomly softens on top. Then FEEL. */
static int euc_vel(int step){
    int v=S.vel;
    if(S.acc>0 && !euc_accent(step)) v=(v*55)/100;        /* unaccented hits are quieter */
    if(S.sftp>0 && rnd(100)<S.sftp) v=S.sftv;
    return feel_vel(v,step);
}

/* drum "shadow": the tool owns the clip; each pad keeps its own euclid layer and
 * every generate rebuilds the whole clip by merging all active pads. Notes drawn
 * by hand outside the tool are not preserved (that's the safe, agreed trade-off). */
typedef struct { uint8_t on, hits, gate, lvar; int8_t rot; } DrumLayer;
static DrumLayer g_drum[16];
static int8_t g_last_t=-1, g_last_c=-1, g_last_pad=-1;
/* g_eu_dpad (the drum-EUCLID lane) is declared up top so fadd() can reach it. Captured from
 * pad taps / the PAD dial, since the firmware's selected-pad doesn't update under our screen. */

static int gate_var(int g,int lv){ if(lv>0){ g+=rnd(2*lv+1)-lv; } if(g<1)g=1; if(g>255)g=255; return g; }
static int drum_count(void){ int i,n=0; for(i=0;i<16;i++) if(g_drum[i].on)n++; return n; }

/* keep the shadow coherent: wipe it on clip change, and when you move to another
 * pad load that pad's stored layer so re-generate edits it (not a stale value). */
static void drum_sync(void){
    int t=plat_cur_track(), c=plat_cur_clip(), pad=g_eu_dpad;
    if(t!=g_last_t || c!=g_last_c){
        int i; for(i=0;i<16;i++) g_drum[i].on=0;
        g_last_t=(int8_t)t; g_last_c=(int8_t)c; g_last_pad=-1;
    }
    if(pad!=g_last_pad){
        g_last_pad=(int8_t)pad;
        if(pad>=0 && pad<16 && g_drum[pad].on){
            S.hits=g_drum[pad].hits; S.rot=g_drum[pad].rot;
            S.gate=g_drum[pad].gate; S.lvar=g_drum[pad].lvar; clampf();
        }
    }
}

/* ---------- multi-level UNDO / REDO of mod generations ----------
 * emit() mirrors every written step into g_cur (the live clip mirror). gen_begin()
 * pushes the previous generation onto the UNDO stack and clears REDO. do_undo()
 * pops UNDO -> clip (pushing current to REDO); do_redo() the reverse. Each snapshot
 * carries its track*16+clip, so undo only fires on the clip it belongs to. */
void *memcpy(void *d,const void *s,unsigned long n);
/* Each Snap is ~16 KB. bss must fit 192 KiB of free SDRAM (0x60FD0000..0x60FFFFFF) minus
 * the code blob, so keep the total small: 2 undo + 2 redo + 3 var + g_cur = 8 Snaps ~131 KB. */
#define SNAP_MAX 2
typedef struct { uint8_t valid, size; int16_t tc, count; uint8_t step[MC101_MAX_STEPS][STEP_BYTES]; } Snap;
static uint8_t g_cur[MC101_MAX_STEPS][STEP_BYTES];
static int16_t g_cur_tc=-1, g_cur_count; static uint8_t g_cur_size, g_cur_valid;
static Snap g_undo[SNAP_MAX]; static int g_undo_n=0;
static Snap g_redo[SNAP_MAX]; static int g_redo_n=0;
/* VARIATIONS: per-track banks, 4 slots each. Stored COMPACTLY as note-event lists (not full
 * 16KB clip dumps) so 4 tracks x 4 slots fit the RAM budget. A clip is rebuilt from events on
 * recall (euclid_step_init + euclid_step_set), lossless for anything the tools generate. */
#define VAR_TRACKS 4
#define VAR_SLOTS  4
#define VAR_MAX_EV 512                        /* max note-events per saved variation */
typedef struct { uint8_t step, slot, pitch, vel, gate; int8_t micro; } VEv;  /* 6 bytes */
typedef struct { uint8_t valid, size; uint16_t count, nev; VEv ev[VAR_MAX_EV]; } VPat;
static VPat g_var[VAR_TRACKS][VAR_SLOTS];
typedef struct { uint8_t inited, sel, flash; } VarState;   /* sel 0..3; flash 1=saved 2=recalled 7=empty */
static VarState VR;
static int  g_suppress_undo=0;          /* FEEL re-gen must not push a new undo level */
static uint32_t g_gen_seed;             /* rng seed of the last generation (FEEL replays it) */
static uint8_t  g_last_gen=0;           /* which generator ran last (for regen_last) */
enum { G_NONE, G_EUCLID, G_ARP, G_MELODY, G_CHORD, G_STYLE };

static void emit(int t,int c,int s,const uint8_t d[STEP_BYTES]){
    if(s>=0 && s<MC101_MAX_STEPS) memcpy(g_cur[s],d,STEP_BYTES);
    plat_apply_step(t,c,s,d);
}
static void snap_to_cur(const Snap *sn){     /* copy a stack slot back into the live mirror */
    g_cur_valid=sn->valid; g_cur_size=sn->size; g_cur_tc=sn->tc; g_cur_count=sn->count;
    memcpy(g_cur,sn->step,sizeof(g_cur));
}
/* reserve the next stack slot (dropping the oldest if full). NB: no 16 KB stack temps -
 * everything is built in place; the firmware stack is small, a Snap is ~16 KB. */
static Snap *stk_alloc(Snap *stk,int *n){
    if(*n>=SNAP_MAX){ int i; for(i=1;i<SNAP_MAX;i++) stk[i-1]=stk[i]; *n=SNAP_MAX-1; } /* drop oldest */
    return &stk[(*n)++];
}
static void push_cur(Snap *stk,int *n){      /* snapshot the live mirror onto a stack, in place */
    Snap *d=stk_alloc(stk,n);
    d->valid=g_cur_valid; d->size=g_cur_size; d->tc=g_cur_tc; d->count=g_cur_count;
    memcpy(d->step,g_cur,sizeof(g_cur));
}
/* begin a generation: snapshot the previous one onto UNDO, clear REDO. size 0xFF = keep grid. */
static void gen_begin(int t,int c,int size,int count){
    if(!g_suppress_undo){
        if(g_cur_valid) push_cur(g_undo,&g_undo_n);
        g_redo_n=0;
    }
    g_cur_tc=(int16_t)(t*16+c); g_cur_size=(uint8_t)size; g_cur_count=(int16_t)count; g_cur_valid=1;
}
/* remember the rng seed + which generator, so FEEL can replay the SAME pattern with new feel.
 * A real VALUE press (not a FEEL re-apply) mixes in fresh entropy so every generate differs -
 * this is what moves the ghosts/notes to new spots each time. */
static void gen_mark(uint8_t which){
    if(!g_suppress_undo) g_rng ^= 0x9E3779B9u;   /* FEEL regen keeps the seed; VALUE re-rolls */
    g_gen_seed=g_rng; g_last_gen=which;
}

static void do_generate(void){
    int t=plat_cur_track(), c=plat_cur_clip(), s, drum=plat_is_drum();
    uint8_t step[STEP_BYTES];
    clampf();
    S.flash=1;
    gen_mark(G_EUCLID);
    gen_begin(t,c,0xFF,S.steps);                          /* euclid keeps the clip grid */
    if(drum){                                            /* per-LANE euclid: preserve every OTHER drum */
        int pad=g_eu_dpad, padnote=plat_pad_note(pad), hits=S.hits, rot=S.rot;
        drum_sync();                                     /* clip-change reset + pad-change load */
        if(pad>=0 && pad<16){                            /* remember this lane's euclid (field memory) */
            g_drum[pad].on   = hits>0 ? 1 : 0;
            g_drum[pad].hits = (uint8_t)hits;  g_drum[pad].rot  = (int8_t)rot;
            g_drum[pad].gate = (uint8_t)(S.gate>100?100:S.gate);  g_drum[pad].lvar = (uint8_t)S.lvar;
        }
        for(s=0;s<S.steps;s++){
            int sl, slot=0;
            euclid_step_init(step);
            for(sl=0; sl<SLOTS; sl++){                   /* read the live step, keep notes NOT this lane's */
                int n=plat_step_note(s,sl);
                if(n<0 || n==padnote) continue;          /* empty slot, or this lane's own (old) note */
                if(slot<SLOTS) euclid_step_set(step, slot++, (uint8_t)n,
                                   (uint8_t)plat_step_vel(s,sl), (uint8_t)plat_step_gate(s,sl), 0);
            }
            if(hits>0 && euclid_hit(S.steps, hits, rot, s) && slot<SLOTS){  /* lay this lane's hit on top */
                int dg=gate_var(S.gate, S.lvar); if(dg>100)dg=100;
                euclid_step_set(step, slot++, (uint8_t)padnote, (uint8_t)euc_vel(s), (uint8_t)dg, (int8_t)feel_micro(s));
            }
            emit(t,c,s,step);
        }
    } else {                                             /* melodic: one note per hit, LEN may tie */
        for(s=0;s<S.steps;s++){
            if(!euclid_hit(S.steps, S.hits, S.rot, s)){
                euclid_step_init(step); emit(t,c,s,step); continue;
            }
            int n=S.note, vel=euc_vel(s), L=gate_var(S.gate, S.lvar);  /* L = LEN in centisteps */
            if(S.oct>0){ n += rnd(S.oct+1)*12; if(n>127)n=127; }       /* octave spread */
            int nsteps=(L+99)/100; if(nsteps<1)nsteps=1;              /* steps this note spans */
            int span=1; while(span<nsteps && s+span<S.steps && !euclid_hit(S.steps,S.hits,S.rot,s+span)) span++;
            int k;                                                    /* write primary + ties */
            for(k=0;k<span;k++){
                int eg = (k<span-1) ? 100 : (span==nsteps ? (L-100*(nsteps-1)) : 100);
                if(eg<1)eg=1; if(eg>100)eg=100;
                euclid_step_init(step);
                euclid_step_set(step, 0, (uint8_t)n, (uint8_t)vel, (uint8_t)eg, (int8_t)(k==0?feel_micro(s):0));
                emit(t,c,s+k,step);
            }
            s += span-1;                                              /* skip the tied steps */
        }
    }
    plat_commit(t,c);
}

/* SHIFT+VALUE: drop all layers and empty the whole clip (drum or melodic). */
static int g_chd_cursor=0;   /* CHORD write/target step; user-set via the STEP field (see do_chord) */
static void do_clear(void){
    int t=plat_cur_track(), c=plat_cur_clip(), s;
    int n=plat_clip_len(t,c); if(n<1)n=16; if(n>MC101_MAX_STEPS)n=MC101_MAX_STEPS;
    if(g_cur_count>n && g_cur_count<=MC101_MAX_STEPS) n=g_cur_count;   /* cover the last generation too */
    uint8_t step[STEP_BYTES];
    int i; for(i=0;i<16;i++) g_drum[i].on=0;
    g_last_t=(int8_t)t; g_last_c=(int8_t)c;
    gen_begin(t,c,0xFF,n);                               /* clear is undoable too */
    euclid_step_init(step);
    for(s=0;s<n;s++) emit(t,c,s,step);
    plat_commit(t,c);
    g_last_gen=G_NONE;                                   /* FEEL must not re-fill a cleared clip */
    g_chd_cursor=0;                                      /* CLEAR restarts the chord progression */
    g_capt_n=0;                                          /* CLEAR also drops the ARP latched notes (HELD) */
    set_flash(8);                                        /* current tool shows ">> CLEARED <<" */
}

/* Build the arp note pool: every latched root (or the last pad if none) expanded by SHAPE
 * and stacked over OCT octaves, de-duped and sorted ascending. Returns count (<=64). */
static int arp_build_set(int *set){
    int ns=0,o,i,ri, span=A.oct; if(span<1)span=1; if(span>4)span=4;
    int roots[CAPT_MAX+1], nr=0;
    if(g_capt_n>0){ for(i=0;i<g_capt_n;i++) roots[nr++]=g_capt_note[i]; }   /* latched chord */
    else { int r=(g_arp_root>=0&&g_arp_root<=127)?g_arp_root:A.key; roots[nr++]=r; } /* single pad */
    for(ri=0; ri<nr; ri++){
        int r=roots[ri], pcs[12], npc=arp_shape_pcs(arp_note_deg(r),pcs);
        if(npc<1){ pcs[0]=((r%12)+12)%12; npc=1; }
        for(o=0;o<span;o++) for(i=0;i<npc && ns<64;i++){
            int tgt=pcs[i], nn=r+12*o, j, dup=0;
            while((((nn-tgt)%12)+12)%12) nn++; if(nn<0||nn>127) continue;
            for(j=0;j<ns;j++) if(set[j]==nn){dup=1;break;}
            if(!dup) set[ns++]=nn;
        }
    }
    if(ns==0){ set[0]=(g_arp_root>=0&&g_arp_root<=127)?g_arp_root:A.key; ns=1; }
    for(i=0;i<ns;i++){ int j,m=i; for(j=i+1;j<ns;j++) if(set[j]<set[m])m=j;
        if(m!=i){ int tmp=set[i]; set[i]=set[m]; set[m]=tmp; } }
    return ns;
}
/* ---------- ARP: latched root(s), each expanded by SHAPE and spread over OCT octaves,
 * ordered by MODE, laid across LEN bars at RATE spacing, with HUM jitter. VALUE writes it. */
static void do_arp(void){
    int t=plat_cur_track(), c=plat_cur_clip(), s, i;
    int count=A.bars*AR_SPB[A.rate]; if(count>MC101_MAX_STEPS)count=MC101_MAX_STEPS; if(count<1)count=1;
    gen_mark(G_ARP);
    plat_set_grid(t,c,AR_SIZE[A.rate],count);            /* arp owns its time grid (RATE) + length */
    gen_begin(t,c,AR_SIZE[A.rate],count);
    uint8_t step[STEP_BYTES];
    int set[64], ns=arp_build_set(set), cyc[160], cn=0;
    switch(A.mode){                                      /* ordered cycle per MODE */
      case AM_UP:   for(i=0;i<ns;i++) cyc[cn++]=set[i]; break;
      case AM_DOWN: for(i=ns-1;i>=0;i--) cyc[cn++]=set[i]; break;
      case AM_UD:   for(i=0;i<ns;i++) cyc[cn++]=set[i]; for(i=ns-2;i>0;i--) cyc[cn++]=set[i]; break;
      case AM_DU:   for(i=ns-1;i>=0;i--) cyc[cn++]=set[i]; for(i=1;i<ns-1;i++) cyc[cn++]=set[i]; break;
      case AM_PNKY: if(ns>=2){ for(i=0;i<ns-1 && cn<158;i++){ cyc[cn++]=set[i]; cyc[cn++]=set[ns-1]; } }
                    else cyc[cn++]=set[0]; break;        /* top note between each */
      case AM_CONV: { int lo=0,hi=ns-1; while(lo<=hi && cn<158){ cyc[cn++]=set[lo++]; if(lo<=hi) cyc[cn++]=set[hi--]; } } break;
      default:      for(i=0;i<ns;i++) cyc[cn++]=set[i]; break; /* PLAYED/RND/CHORD handled below */
    }
    if(cn==0){ cyc[0]=set[0]; cn=1; }
    { int spacing=AR_SPACE[A.rate], ai=0;
      int vj=A.hvel*40/100, tj=A.htim*20/100, pr=A.hprob;    /* VJIT->+-40 vel, TJIT->+-20 ticks, PROB=play% */
      for(s=0;s<count;s++){
        euclid_step_init(step);
        int mi=feel_micro(s);                                /* FEEL: swing on odd steps */
        if(tj){ mi+=rnd(2*tj+1)-tj; if(mi<-50)mi=-50; if(mi>50)mi=50; }   /* timing jitter */
        int onbeat=((s % spacing)==0), play=onbeat && !(pr<100 && (int)rnd(100)>=pr);  /* PROB gate */
        if(A.mode==AM_CHORD){                                /* block chord on each RATE step */
            if(play){ int v=feel_vel(110,s); if(vj){v+=rnd(2*vj+1)-vj; if(v<1)v=1; if(v>127)v=127;}
                for(i=0;i<ns && i<SLOTS;i++) euclid_step_set(step,i,(uint8_t)set[i],(uint8_t)v,(uint8_t)A.gate,(int8_t)mi); }
        } else if(play){
            int v=feel_vel(110,s); if(vj){v+=rnd(2*vj+1)-vj; if(v<1)v=1; if(v>127)v=127;}
            int nt = (A.mode==AM_RND)? set[rnd(ns)] : cyc[ai % cn];
            euclid_step_set(step,0,(uint8_t)nt,(uint8_t)v,(uint8_t)A.gate,(int8_t)mi);
        }
        if(onbeat) ai++;                                      /* advance cycle even on a skipped step */
        emit(t,c,s,step);
      } }
    plat_commit(t,c);
}

static void arp_clampf(void){
    if(A.gate<1)A.gate=1; if(A.gate>100)A.gate=100;
    if(A.key<0)A.key=0;   if(A.key>127)A.key=127;
    if(A.oct<1)A.oct=1;   if(A.oct>4)A.oct=4;             /* octave SPAN 1..4 */
    if(A.shape>=ASH_N)A.shape=0; if(A.mode>=AM_N)A.mode=0;
    if(A.rate>=AR_N)A.rate=0; if(A.scale>=SC_N)A.scale=0;
    if(A.bars<1)A.bars=1; if(A.bars>8)A.bars=8;
    if(A.hvel<0)A.hvel=0; if(A.hvel>100)A.hvel=100;
    if(A.htim<0)A.htim=0; if(A.htim>100)A.htim=100;
    if(A.hprob<0)A.hprob=0; if(A.hprob>100)A.hprob=100;
}
static void arp_enter(void){
    if(!A.inited){ A.shape=ASH_TRIAD; A.mode=AM_UP; A.rate=3; A.bars=2; A.scale=1; A.oct=2; A.gate=80; A.key=36;
                   A.hvel=0; A.htim=0; A.hprob=100; A.inited=1; }
    g_arp_deg=0; g_arp_row=0; g_arp_root=A.key; g_capt_n=0; /* clean start: root=KEY, no latch */
    A.field=0; arp_clampf(); do_arp();                    /* write immediately on entering */
}
static void arp_fadd(int d){
    switch(A.field){
      case AF_SHAPE: A.shape=(uint8_t)((A.shape+ASH_N+d)%ASH_N); break;
      case AF_MODE:  A.mode =(uint8_t)((A.mode +AM_N+d)%AM_N); break;
      case AF_RATE:  A.rate =(uint8_t)((A.rate +AR_N+d)%AR_N); break;
      case AF_GATE:  A.gate=(int16_t)(A.gate+d); break;
      case AF_OCT:   A.oct =(int16_t)(A.oct+d);          break;   /* octave span */
      case AF_VJIT:  A.hvel =(int16_t)(A.hvel +d*5); break;       /* velocity jitter % */
      case AF_TJIT:  A.htim =(int16_t)(A.htim +d*5); break;       /* timing jitter % */
      case AF_PROB:  A.hprob=(int16_t)(A.hprob+d*5); break;       /* play chance % */
      case AF_KEY:   A.key =(int16_t)(A.key+d);          break;   /* absolute root note */
      case AF_SCALE: A.scale=(uint8_t)((A.scale+SC_N+d)%SC_N); break;
      case AF_LEN:   A.bars=(int16_t)(A.bars+d); break;
    }
    arp_clampf();
}

/* ---------- MELODY tool: motif generator (ported/trimmed from 404tui core/melody.go) ---------- */
/* PROG = selectable chord progression (field), shared with the CHORD tool. Diatonic scale
 * DEGREES (0=i..6=vii); -1 ends. Chord quality comes from the MODE, so it stays in key. */
/* "1" = tonic across all bars, "15" = I-V; then the fuller sequences. "GEN" (last) = pick a
 * progression from the current GENRE (melody only; CHORD has no genre so it stops before GEN). */
static const char *PROGN[] = { "1","15","1564","i637","251","145","1645","i45","i76","i765","GEN" };
static const int8_t PROG[10][4] = {
  {0,-1,-1,-1},{0,4,-1,-1},{0,4,5,3},{0,5,2,6},{1,4,0,-1},{0,3,4,-1},{0,5,3,4},{0,3,4,-1},{0,6,5,-1},{0,6,5,4} };
#define PROG_REAL 10
#define PROG_GEN  PROG_REAL           /* the "GEN" option value */
#define PROG_N    (PROG_REAL+1)       /* melody prog range incl GEN */
enum { MF_GENRE, MF_PROG, MF_ROLE, MF_KEY, MF_MODE, MF_DENS, MF_LEN, MF_FORM, MF_VOICE, MF_VARI, MF_OCTR, MF_NLEN, MF_N };
static const char *MFNAME[]  = { "GNRE","PROG","ROLE","KEY ","MODE","DENS","BARS","FORM","VOIC","VARI","OCTR","LEN " };
static const char *MFORMN[]  = { "AA'AB","AABB","SAME" };    /* motif form across bars */
#define MFORM_N 3
static const char *MVOICEN[] = { "TRIAD","7TH ","9TH ","SUS2","DUB ","7BOT","ADD9","11TH","69  " };
#define MVOICE_N 9
/* voicing as scale-DEGREE offsets from the chord's degree (stays diatonic/in-key).
 * ADD9=1-3-5-9, 11TH=1-3-5-7-9-11 (6 notes, deep-house), 69=1-3-5-6-9. 99 = unused slot. */
static const int8_t MVOIC[MVOICE_N][6] = {
  {0,2,4,99,99,99}, {0,2,4,6,99,99}, {0,2,4,6,8,99}, {0,1,4,99,99,99}, {0,4,6,9,99,99}, {-1,0,2,4,99,99},
  {0,2,4,8,99,99},  {0,2,4,6,8,10},  {0,2,4,5,8,99} };
static const uint8_t MVLEN[MVOICE_N] = { 3,4,5,3,4,4, 4,6,5 };
/* OCTR = octave-range picker: how far above/below the role's default band the line may roam */
static const char *MOCTRN[]  = { "ROLE","1 UP","2 UP","3 UP","1 DN","WIDE" };
#define MOCTR_N 6
/* GENRE = the FEEL layer (the "how", vs PROG/MODE/VARI = the "what"). Each genre biases
 * swing, articulation (gate) and accent hardness, so the same notes sound house vs techno. */
enum { GN_HOUSE, GN_DEEPH, GN_TECHH, GN_TECHNO, GN_TRANCE, GN_PROG, GN_DUBTC, GN_ACID, GN_N };
static const char *GNAME[] = { "HOUSE","DEEPH","TECHH","TECHNO","TRANCE","PROG","DUBTC","ACID" };
typedef struct { uint8_t swing; int8_t gate; int8_t acc; } Genre;  /* swing 50=straight; gate/acc bias */
static const Genre GEN[GN_N] = {
  /*HOUSE */ {56,  -2,  4}, /*DEEPH */ {58,  10,  0}, /*TECHH */ {54,  -6,  6}, /*TECHNO*/ {50, -18, 10},
  /*TRANCE*/ {50,  14,  4}, /*PROG  */ {52,   6,  2}, /*DUBTC */ {50,  16, -4}, /*ACID  */ {50,  -8, 10} };
/* set at do_melody() start so all three note paths share the genre feel */
static int g_gen_swing=0, g_gen_gate=0, g_gen_acc=0;   /* genre swing/gate/accent bias (gate now set by LEN) */
static int gfix_micro(int stp,int mic){ if(mic==0 && (stp&1) && g_gen_swing>0) mic=g_gen_swing; return mic; }
static int gfix_vel(int v){ if(v>=110){ v+=g_gen_acc; if(v>127)v=127; if(v<1)v=1; } return v; }
/* which PROG each genre picks when PROG=GEN. Indices into PROG[]: 0="1" 1="15" 2="1564" 3="i637" 4="251" 5="145" */
static const uint8_t GEN_PROG[GN_N] = { 2, 3, 1, 0, 3, 4, 0, 0 };
/* HOUSE->1564  DEEPH->i637  TECHH->15  TECHNO->1  TRANCE->i637  PROG->251  DUBTC->1  ACID->1 */
static const int8_t *eff_prog(int sel,int genre){
    int idx = (sel>=PROG_REAL) ? GEN_PROG[(genre>=0&&genre<GN_N)?genre:0] : sel;
    if(idx<0||idx>=PROG_REAL) idx=0;
    return PROG[idx];
}
/* roles (ARP removed - it lives in its own tool). Index order == the enum below. */
enum { MR_BASS, MR_LEAD, MR_STABS, MR_PAD, MR_PLUCK, MR_DRONE, MR_SUB, MR_BROK, MR_PSTAB, MR_N };
static const char *MROLE[]   = { "BASS","LEAD","STABS","PAD","PLUCK","DRONE","SUB","BROK","PSTAB" };
static const int8_t MRLO[]   = { -7,-2,-5,-7, 0,-12,-12,-5,-5 };
static const int8_t MRHI[]   = {  7,12,10, 9,12,  0,  0,10,10 };
/* cap on note length (16ths) per role, so stabs stay short and pads stay long */
static const uint8_t MROLE_MAXLEN[MR_N] = { 2,3,1,16,1,16,8,2,1 };
/* VARI for BASS = bass-pattern/behaviour (rhythm + special pitch handling). */
enum { BP_STYLE, BP_OFFB8, BP_ROLL, BP_OCTAV, BP_303, BP_WALK, MBPAT_N };
static const char *MBPATN[]  = { "STYLE","OFFB8","ROLL","OCTAV","303","WALK" };
/* VARI for every OTHER role = a 16-step rhythm mask with DYNAMICS:
 *   X=accent  x=normal  o=soft  g=ghost(low+randomised vel)  ~=sustain prev note  .=rest
 * Note length = run of '~' after the onset (uncapped), else gap-to-next-onset capped by
 * MROLE_MAXLEN. Ghosts are forced short. So each variant carries its own accent/ghost feel. */
typedef struct { const char *name; const char *mask; } RVar;
static const RVar RV_LEAD[]  = { {"FLOW ","X..x..g.x..x..g."},{"CALL ","X...x.g.X...g..x"},
                                 {"OFFB ","..X...x...X...x."},{"RUN  ","XxxxXxxxXxxxXxxx"},
                                 {"HOOK ","X..g..x...X..g.."} };
static const RVar RV_STABS[] = { {"4OFF ","..X...x...X...x."},{"HOUSE","..X...X...X...X."},
                                 {"SKANK","..Xg..Xg..Xg..Xg"},{"PUSH ","X..x..X..x..X..x"},
                                 {"DUBBY","..X.....g...X..."} };
static const RVar RV_PAD[]   = { {"HOLD ","X~~~~~~~~~~~~~~~"},{"HALF ","X~~~~~~~x~~~~~~~"},
                                 {"PULSE","o.o.o.o.o.o.o.o."},{"BUILD","o...o...X...X~~~"} };
static const RVar RV_PLUCK[] = { {"DOT  ","..x..x....x..x.."},{"16TH ","xoxoxoxoxoxoxoxo"},
                                 {"ACID ","X~x.x~X.x.X~x.x."},{"TRANC","oXoXoXoXoXoXoXoX"},
                                 {"BOUNC","..X..g..X..g..X."} };
static const RVar RV_SUB[]   = { {"ONE  ","X~~~~~~~~~~~~~~~"},{"TWO  ","X~~~~~~~X~~~~~~~"},
                                 {"PUMP ","X~~~X~~~X~~~X~~~"},{"808  ","X~~~~~~~~~~x.X.."} };
static const RVar RV_BROK[]  = { {"UP16 ","xXxoxXxoxXxoxXxo"},{"TRIP ","X..x..X..x..X..x"},
                                 {"GALOP","XoxxooXoxxooXox."},{"CASCA","X.x.o.x.X.x.o.x."} };
static const RVar RV_PSTAB[] = { {"OFF  ","..X...x...X...x."},{"BEAT4","X...X...X...X..."},
                                 {"GHOST","..Xg..xg..Xg..xg"},{"SLOW ","X~~~~~~~x~~~~~~~"} };
static const RVar RV_HOLD[]  = { {"HOLD ","X~~~~~~~~~~~~~~~"} };
static const RVar *role_vars(int role,int *n){
    switch(role){
      case MR_LEAD:  *n=5; return RV_LEAD;   case MR_STABS: *n=5; return RV_STABS;
      case MR_PAD:   *n=4; return RV_PAD;    case MR_PLUCK: *n=5; return RV_PLUCK;
      case MR_SUB:   *n=4; return RV_SUB;    case MR_BROK:  *n=4; return RV_BROK;
      case MR_PSTAB: *n=4; return RV_PSTAB;  default: *n=1; return RV_HOLD;
    }
}
/* number of VARI options for the current role (BASS has its own set) */
static int mel_nvari(int role){ if(role==MR_BASS) return MBPAT_N; { int n; role_vars(role,&n); return n; } }
/* velocity from a mask dynamics char (ghost/accent randomised so repeats breathe) */
static int mask_vel(char ch){
    switch(ch){ case 'X': return 115+rnd(9); case 'o': return 80; case 'g': return 34+rnd(18);
                default: return 100; }                 /* 'x' / unknown = 100 */
}
/* parse a 16-step dynamics mask into onsets rs[] (step), rl[] (length), rc[] (char). */
static int mask_parse(const char *m,int cap,int *rs,int *rl,char *rc,int maxn){
    int i,nr=0;
    for(i=0;i<16 && nr<maxn;i++){
        char ch=m[i]; if(ch==0) break; if(ch=='.'||ch=='~') continue;   /* onsets only */
        int len=1,j=i+1; while(j<16 && m[j]=='~'){ len++; j++; }         /* explicit sustain */
        if(len==1){ int k=i+1; while(k<16 && m[k]!=0 && m[k]!='X' && m[k]!='x' && m[k]!='o' && m[k]!='g') k++;
                    len=(k<16?k:16)-i; if(len>cap) len=cap; }            /* else gap-to-next, capped */
        if(ch=='g') len=1;                                               /* ghosts stay short */
        rs[nr]=i; rl[nr]=len; rc[nr]=ch; nr++;
    }
    return nr;
}
static const int8_t MMIV[][7]= { {0,2,3,5,7,8,10},{0,2,4,5,7,9,11},{0,2,3,5,7,9,10},
                                 {0,1,3,5,7,8,10},{0,2,3,5,7,8,11},{0,3,5,7,10,-1,-1} };
static const uint8_t MMLEN[] = { 7,7,7,7,7,5 };
static const char *MMNAME[]  = { "MINOR","MAJOR","DORIAN","PHRYG","HRMMIN","PENTA" };
#define MM_N 6
typedef struct { uint8_t inited, field, prog, role, mode, flash, form, voice, vari, octr, genre; int16_t key, dens, bars, nlen; } MelState;
static MelState M;

/* semitone offset from root for a scale-degree index (index may run past the octave) */
static int mel_degsemi(int mode,int degidx){
    const int8_t *iv=MMIV[mode]; int sl=MMLEN[mode], oc=0;
    while(degidx<0){ degidx+=sl; oc--; } oc+=degidx/sl;
    return 12*oc + iv[degidx%sl];
}
/* chord pitch-classes of a voicing on scale degree deg; returns count, fills pc[] */
static int mel_chordpcs(int keypc,int mode,int deg,int voice,int *pc){
    const int8_t *vo=MVOIC[voice]; int nv=MVLEN[voice],i;
    for(i=0;i<nv;i++) pc[i]=(((keypc+mel_degsemi(mode,deg+vo[i]))%12)+12)%12;
    return nv;
}
static int mel_near_pc(int pc,int lo,int hi,int near){
    int best=-1,bd=999,p; pc=((pc%12)+12)%12;
    for(p=lo;p<=hi;p++) if((((p-pc)%12)+12)%12==0){int d=p-near;if(d<0)d=-d;if(d<bd){bd=d;best=p;}}
    return best<0?(near<lo?lo:(near>hi?hi:near)):best;
}
/* nearest note in [lo,hi] whose pitch-class is one of the chord pcs */
static int mel_near_pcs(const int *pc,int np,int lo,int hi,int near){
    int best=-1,bd=999,p,j;
    for(p=lo;p<=hi;p++) for(j=0;j<np;j++) if((((p-pc[j])%12)+12)%12==0){int d=p-near;if(d<0)d=-d;if(d<bd){bd=d;best=p;}}
    return best<0?near:best;
}
static int mel_scaleidx(const int *sc,int n,int note){
    int bi=0,bd=999,i; for(i=0;i<n;i++){int d=sc[i]-note;if(d<0)d=-d;if(d<bd){bd=d;bi=i;}} return bi;
}
/* stack np chord pitch-classes as ascending notes from 'base' into the step's slots */
static void chord_stack(uint8_t *step,const int *pc,int np,int base,int vel,int gate,int micro){
    int cur=base, slot=0, cj;
    for(cj=0; cj<np && slot<SLOTS; cj++){
        int tgt=pc[cj], nn=cur; while((((nn-tgt)%12)+12)%12) nn++; if(nn>127)nn=127;
        euclid_step_set(step,slot++,(uint8_t)nn,(uint8_t)vel,(uint8_t)gate,(int8_t)micro); cur=nn+1;
    }
}
/* a generated note event, for the FEEL (ghost/accent/swing) pass before emit */
typedef struct { int16_t step, pitch; uint8_t vel, len; int8_t micro; } MHit;
static MHit    g_mhit[160];
static uint8_t g_taken[MC101_MAX_STEPS];
static void do_melody(void){
    int t=plat_cur_track(),c=plat_cur_clip(),s,i,b;
    if(plat_is_drum()){ M.flash=2; return; }          /* melodies need a tone track */
    int bars=M.bars; if(bars<1)bars=1;
    int count=bars*16; if(count>MC101_MAX_STEPS)count=MC101_MAX_STEPS; bars=count/16; if(bars<1){bars=1;count=16;}
    gen_mark(G_MELODY);
    if(M.genre>=GN_N)M.genre=0;                        /* GENRE feel for all 3 note paths */
    g_gen_swing=(GEN[M.genre].swing-50)*2; g_gen_gate=GEN[M.genre].gate; g_gen_acc=GEN[M.genre].acc;
    plat_set_grid(t,c,1,count);                       /* 1/16 grid, bars*16 steps */
    gen_begin(t,c,1,count);
    uint8_t step[STEP_BYTES];
    int keypc=((M.key%12)+12)%12, base=M.key;
    int rlo=base+MRLO[M.role], rhi=base+MRHI[M.role];
    switch(M.octr){ case 1: rhi+=12; break; case 2: rhi+=24; break; case 3: rhi+=36; break;  /* OCTR range */
                    case 4: rlo-=12; break; case 5: rlo-=24; rhi+=36; break; }               /* 4=1 dn, 5=wide */
    if(rlo<0)rlo=0; if(rhi>127)rhi=127; if(rhi<rlo)rhi=rlo;
    int scale[48], nsc=0;
    for(i=rlo;i<=rhi && nsc<48;i++){ int rel=(((i-keypc)%12)+12)%12,k; for(k=0;k<MMLEN[M.mode];k++) if(MMIV[M.mode][k]==rel){scale[nsc++]=i;break;} }
    if(nsc==0){ scale[0]=base; nsc=1; }
    int rs[32],rl[32],nr=0; char rc[32];               /* motif rhythm + per-note dynamics char */
    for(i=0;i<32;i++) rc[i]='x';
    if(M.role==MR_BASS){                               /* BASS: VARI picks the bass pattern */
        if(M.vari==BP_ROLL){ for(i=0;i<16;i+=2){rs[nr]=i;rl[nr]=2;nr++;} }                   /* straight 8ths */
        else if(M.vari==BP_303){ for(i=0;i<16;i++){ if(i==0||(int)rnd(100)<62){rs[nr]=i;rl[nr]=1;nr++;} } }  /* acid 16ths, gappy */
        else if(M.vari==BP_WALK){ for(i=0;i<16;i+=4){rs[nr]=i;rl[nr]=4;nr++;} }              /* walking quarters */
        else if(M.vari==BP_OFFB8||M.vari==BP_OCTAV){ int st[4]={2,6,10,14}; for(i=0;i<4;i++){rs[nr]=st[i];rl[nr]=2;nr++;} }
        else { int st[4]={2,6,10,14}; for(i=0;i<4;i++){rs[nr]=st[i];rl[nr]=2;nr++;} if(M.dens>=1){rs[nr]=0;rl[nr]=2;nr++;} if(M.dens>=2){rs[nr]=8;rl[nr]=2;nr++;} }
        for(i=0;i<nr;i++) rc[i]=(rs[i]%4==0)?'X':'x';   /* accent the downbeats */
    } else {                                           /* every other role: VARI = a dynamics mask */
        int nv; const RVar *vs=role_vars(M.role,&nv); int vi=M.vari; if(vi>=nv)vi=0;
        nr=mask_parse(vs[vi].mask, MROLE_MAXLEN[M.role], rs, rl, rc, 32);
        if(M.dens==0 && nr>2){ int w=0,j; for(j=0;j<nr;j++) if(!(j&1)){ rs[w]=rs[j];rl[w]=rl[j];rc[w]=rc[j];w++; } nr=w; } /* thin */
        else if(M.dens>=2 && M.role!=MR_PAD && nr>0 && nr<30){   /* DENS 2 = add a ghost fill */
            int extra=rs[nr-1]+2; if(extra<16){ rs[nr]=extra; rl[nr]=1; rc[nr]='g'; nr++; }
        }
    }
    if(nr<1){ rs[0]=0; rl[0]=2; rc[0]='x'; nr=1; }       /* guarantee at least one note */
    for(i=1;i<nr;i++){int ks=rs[i],kl=rl[i];char kc=rc[i];int j=i-1;
        while(j>=0&&rs[j]>ks){rs[j+1]=rs[j];rl[j+1]=rl[j];rc[j+1]=rc[j];j--;}rs[j+1]=ks;rl[j+1]=kl;rc[j+1]=kc;}
    const int8_t *PR=eff_prog(M.prog,M.genre);       /* genre-aware when PROG=GEN */
    int prog=0; while(prog<4 && PR[prog]>=0) prog++; if(prog<1)prog=1;
    for(s=0;s<count;s++){ euclid_step_init(step); emit(t,c,s,step); }   /* clear all steps */

    if(M.role==MR_DRONE){                              /* DRONE: hold the tonic for the whole clip */
        int nt=mel_near_pc(keypc,rlo,rhi,(rlo+rhi)/2);
        euclid_step_init(step); euclid_step_set(step,0,(uint8_t)nt,100,100,0);
        emit(t,c,0,step); plat_commit(t,c); return;
    }
    if(M.role==MR_STABS || M.role==MR_PAD || M.role==MR_PSTAB){  /* voiced chord stacks */
        int prev=mel_near_pc(keypc,rlo,rhi,(rlo+rhi)/2);
        for(b=0;b<bars;b++){
            int pi=b%prog, deg=PR[pi], pc[7], np=mel_chordpcs(keypc,M.mode,deg,M.voice,pc);
            int isB=(M.form==0&&b%4==3)||(M.form==1&&b%4>=2), nh=nr;
            if(isB && (M.role==MR_STABS||M.role==MR_PSTAB) && nr>1) nh=nr-1;  /* B bar: one stab less */
            for(i=0;i<nh;i++){
                int stp=rs[i], ln=rl[i], bnote=mel_near_pcs(pc,1,rlo,rhi,prev);
                int bv=mask_vel(rc[i]), gate=(M.nlen>255?255:M.nlen);               /* note length (chord: single-step, <=2.55) */
                euclid_step_init(step);
                chord_stack(step, pc, np, bnote, gfix_vel(feel_vel(bv,b*16+stp)), gate, gfix_micro(b*16+stp,feel_micro(b*16+stp)));
                prev=bnote;
                emit(t,c,b*16+stp,step);
            }
        }
        plat_commit(t,c); return;
    }

    /* BASS / LEAD / BROK: a single-line motif with FORM (A A' A B etc.) + FEEL */
    int walk[32],walkB[32],wtmp[32];
    static const int8_t MVa[4]={-2,-1,1,2}, MVb[5]={-2,-1,1,2,3};
    walk[0]=0; for(i=1;i<nr;i++) walk[i]=walk[i-1]+MVa[rnd(4)];
    for(i=0;i<nr;i++) walkB[i]=walk[i];
    for(i=(nr/2<1?1:nr/2);i<nr;i++) walkB[i]=walkB[i-1]+MVb[rnd(5)];
    int nh=0, prev=scale[nsc/2];
    for(i=0;i<count;i++) g_taken[i]=0;
    int is303=(M.role==MR_BASS && M.vari==BP_303);
    for(b=0;b<bars;b++){
        int pi=b%prog, deg=PR[pi], pc[7], np=mel_chordpcs(keypc,M.mode,deg,M.voice,pc);
        int form=b%4; const int *w=walk;
        if(M.form==1 && form>=2) w=walkB;
        else if(M.form==0 && (form==1||form==3)){      /* A' / B: the end of the bar changes */
            int from=nr-1-form/2; if(from<1)from=1;
            for(i=0;i<nr;i++) wtmp[i]=walk[i];
            for(i=from;i<nr;i++) wtmp[i]=wtmp[i-1]+MVa[rnd(4)];
            w=wtmp;
        }
        int first=mel_near_pcs(pc,np,rlo,rhi,prev), fi=mel_scaleidx(scale,nsc,first), lastbar=(b==bars-1);
        for(i=0;i<nr;i++){
            int stp=rs[i], ln=rl[i], strong=(stp%4==0)||(i==0), p;
            if(M.role==MR_SUB){ p=mel_near_pc(pc[0],rlo,rhi,prev); }    /* SUB: the root only */
            else if(M.role==MR_BROK){                                   /* BROK: arpeggiate chord tones up */
                int tgt=pc[i%np], nn=(i==0)?rlo:prev+1;
                while((((nn-tgt)%12)+12)%12) nn++;
                if(nn>rhi){ nn=rlo; while((((nn-tgt)%12)+12)%12) nn++; } p=nn;
            } else if(is303){                                          /* 303: root-heavy with octave pops */
                int rootn=mel_near_pc(pc[0],rlo,rhi,rlo);
                if((int)rnd(100)<32){ int q=rootn+12; p=(q<=rhi)?q:rootn; }
                else if((int)rnd(100)<22){ int j=fi+(rnd(3)-1); if(j<0)j=0; if(j>=nsc)j=nsc-1; p=scale[j]; }
                else p=rootn;
            } else {
                int j=fi+w[i]; if(j<0)j=0; if(j>=nsc)j=nsc-1; p=scale[j];
                if(strong) p=mel_near_pcs(pc,np,rlo,rhi,p);
            }
            if(M.role==MR_BASS && M.vari==BP_OCTAV && (i&1)){ int q=p+12; if(q<=rhi)p=q; }  /* OCTAV: lift offbeats */
            if(lastbar && i==nr-1 && M.role!=MR_BROK && !is303) p=mel_near_pc(keypc,rlo,rhi,prev);  /* resolve home */
            prev=p;
            if(nh<160){ g_mhit[nh].step=(int16_t)(b*16+stp); g_mhit[nh].pitch=(int16_t)p;
                        g_mhit[nh].vel=(uint8_t)mask_vel(rc[i]); g_mhit[nh].len=(uint8_t)ln; g_mhit[nh].micro=0; nh++; }
            g_taken[b*16+stp]=1;
        }
    }
    if(FE.ghost>0){                                    /* ghost notes on free 16ths at the pitch before */
        for(i=1;i<nh;i++){ MHit h=g_mhit[i]; int k=i-1; while(k>=0&&g_mhit[k].step>h.step){g_mhit[k+1]=g_mhit[k];k--;} g_mhit[k+1]=h; }
        int prob=FGPROB[FE.ghost], last=-1;
        for(s=0;s<count && nh<160;s++){
            if(g_taken[s]){ for(i=0;i<nh;i++) if(g_mhit[i].step==s) last=g_mhit[i].pitch; continue; }
            if(last<0 || (s%4)==0 || rnd(1000)>=prob) continue;
            g_mhit[nh].step=(int16_t)s; g_mhit[nh].pitch=(int16_t)last; g_mhit[nh].vel=(uint8_t)(34+rnd(14)); g_mhit[nh].len=1; g_mhit[nh].micro=0; nh++;
        }
    }
    for(i=0;i<nh;i++){ int stp=g_mhit[i].step;       /* FEEL + GENRE: accent + swing */
        g_mhit[i].vel=(uint8_t)gfix_vel(feel_vel(g_mhit[i].vel,stp));
        g_mhit[i].micro=(int8_t)gfix_micro(stp,feel_micro(stp));
    }
    for(i=0;i<nh;i++){ if(g_mhit[i].step>=count) continue;
        int stp=g_mhit[i].step, L=M.nlen, nsteps=(L+99)/100; if(nsteps<1)nsteps=1;  /* LEN steps, tie-spanned */
        int j, nextstp=count;                                           /* sustain only up to the next note */
        for(j=0;j<nh;j++){ int sj=g_mhit[j].step; if(sj>stp && sj<nextstp) nextstp=sj; }
        int span=nsteps; if(stp+span>nextstp)span=nextstp-stp; if(stp+span>count)span=count-stp; if(span<1)span=1;
        int k; for(k=0;k<span;k++){
            int eg=(k<span-1)?100:(span==nsteps?(L-100*(nsteps-1)):100); if(eg<1)eg=1; if(eg>100)eg=100;
            euclid_step_init(step);
            euclid_step_set(step,0,(uint8_t)g_mhit[i].pitch,g_mhit[i].vel,(uint8_t)eg,(int8_t)(k==0?g_mhit[i].micro:0));
            emit(t,c,stp+k,step);
        }
    }
    plat_commit(t,c);
}
static void mel_clampf(void){
    if(M.key<0)M.key=0; if(M.key>127)M.key=127;
    if(M.prog>=PROG_N)M.prog=0; if(M.role>=MR_N)M.role=0; if(M.mode>=MM_N)M.mode=0;
    if(M.dens<0)M.dens=0; if(M.dens>2)M.dens=2;
    if(M.bars<1)M.bars=1; if(M.bars>8)M.bars=8;
    if(M.form>=MFORM_N)M.form=0; if(M.voice>=MVOICE_N)M.voice=0; if(M.octr>=MOCTR_N)M.octr=0;
    if(M.genre>=GN_N)M.genre=0;
    if(M.role>=MR_N)M.role=0;                                          /* defend before mel_nvari */
    { int nv=mel_nvari(M.role); if(nv<1)nv=1; if(M.vari>=nv)M.vari=(uint8_t)(nv-1); } /* VARI count varies by role */
    if(M.nlen<1)M.nlen=1; if(M.nlen>499)M.nlen=499;   /* note length 0.01..4.99 steps (like the unit / CHORD LEN) */
    if(M.field>=MF_N)M.field=(uint8_t)(MF_N-1);
}
static void mel_enter(void){
    if(!M.inited){ M.prog=PROG_GEN; M.role=0; M.mode=0; M.key=36; M.dens=1; M.bars=2; M.form=0; M.voice=0; M.vari=0; M.octr=0; M.genre=0; M.nlen=100; M.inited=1; }
    M.field=0; mel_clampf();          /* do NOT auto-write: the clip changes only on VALUE */
}
static void feel_enter(void){ FE.field=0; }   /* FEEL holds settings used by all generators */
static void feel_fadd(int d){
    switch(FE.field){
      case FF_GHOST: FE.ghost=(uint8_t)((FE.ghost+3+d)%3); break;
      case FF_ACC:   FE.acc  =(uint8_t)((FE.acc+FACC_N+d)%FACC_N);   break;
      case FF_SWING: FE.swing=(uint8_t)((FE.swing+FSWING_N+d)%FSWING_N); break;
    }
    regen_last();   /* re-apply the groove to the last generated clip, same pattern */
}
static void mel_fadd(int d){
    switch(M.field){
      case MF_GENRE: M.genre=(uint8_t)((M.genre+GN_N+d)%GN_N); break;
      case MF_PROG:  M.prog =(uint8_t)((M.prog+PROG_N+d)%PROG_N); break;
      case MF_ROLE:  M.role =(uint8_t)((M.role+MR_N+d)%MR_N); mel_clampf(); break; /* role change re-clamps VARI */
      case MF_KEY:   M.key =(int16_t)(M.key+d); break;
      case MF_MODE:  M.mode=(uint8_t)((M.mode+MM_N+d)%MM_N); break;
      case MF_DENS:  M.dens=(int16_t)(M.dens+d); break;
      case MF_LEN:   M.bars=(int16_t)(M.bars+d); break;
      case MF_FORM:  M.form=(uint8_t)((M.form+MFORM_N+d)%MFORM_N); break;
      case MF_VOICE: M.voice=(uint8_t)((M.voice+MVOICE_N+d)%MVOICE_N); break;
      case MF_VARI:  { int nv=mel_nvari(M.role); if(nv<1)nv=1; M.vari=(uint8_t)((M.vari+nv+d)%nv); } break;
      case MF_OCTR:  M.octr=(uint8_t)((M.octr+MOCTR_N+d)%MOCTR_N); break;
      case MF_NLEN:  M.nlen=(int16_t)(M.nlen+d*5); break;   /* note length 25..200% */
    }
    mel_clampf();
}

/* ---------- CHORD / PROGRESSION tool: write a chord progression into the clip ---------- */
/* CHORD tool v2: pads 9-16 (and 1-8 an octave up) PLAY diatonic chords in KEY+MODE (live
 * MIDI preview); VALUE writes the last-played chord to the clip, re-struck at RATE, held LEN. */
enum { CF_KEY, CF_MODE, CF_VOICE, CF_LEN, CF_STEP, CF_N };
static const char *CFNAME[] = { "KEY ","MODE","VOIC","LEN ","STEP" };
typedef struct { uint8_t inited, field, mode, voice, flash; int16_t key, len; } ChordState;
static ChordState CO;
static int g_chd[8]; static int g_chd_n=0; static int16_t g_chd_root=36; static uint8_t g_chd_deg=0; /* selected chord */
static int g_chd_pad=8;   /* last chord pad pressed (0..15); remembered across re-entry; VALUE writes its chord */
static int g_prev[8]; static int g_prev_n=0, g_prev_ch=0; /* currently-sounding preview notes + channel */

/* stack np chord pitch-classes as ascending absolute notes from 'base' into out[]; ret count */
static int chord_abs(const int *pc,int np,int base,int *out){
    int cur=base, slot=0, cj;
    for(cj=0; cj<np && slot<8; cj++){
        int tgt=pc[cj], nn=cur; while((((nn-tgt)%12)+12)%12) nn++; if(nn>127)nn=127;
        out[slot++]=nn; cur=nn+1;
    }
    return slot;
}
/* absolute root note for a chord pad: diatonic degree (pad&7) of KEY+MODE, row0 hi / row1 lo */
static int chord_pad_root(int pad){
    const int8_t *iv=MMIV[CO.mode]; int L=MMLEN[CO.mode], d=pad&7, row=pad>>3;
    int semi=(d<L)?iv[d]:12, n=CO.key + 12*(1-row) + semi;
    return n<0?0:(n>127?127:n);
}
static void chord_preview_off(void){
    int i; for(i=0;i<g_prev_n;i++) plat_note(g_prev_ch, g_prev[i], 0, 0);
    g_prev_n=0;
}
/* ARP: audition the full latched+shaped set as a block (so you hear what you're holding) */
static void arp_preview(void){
    int set[64], ns=arp_build_set(set), i, ch=plat_cur_track();
    chord_preview_off(); g_prev_ch=ch;
    for(i=0;i<ns && g_prev_n<8;i++){ plat_note(ch,set[i],110,1); g_prev[g_prev_n++]=set[i]; }
}
/* compute (silently) the diatonic chord for a pad; stores it as the current chord */
static void chord_compute(int pad){
    int keypc=((CO.key%12)+12)%12, deg=pad&7, pc[7];
    int np=mel_chordpcs(keypc,CO.mode,deg,CO.voice,pc);
    g_chd_n=chord_abs(pc,np,chord_pad_root(pad),g_chd);
    g_chd_deg=(uint8_t)deg; g_chd_root=(int16_t)(g_chd_n?g_chd[0]:chord_pad_root(pad));
}
static const char *const NOTEPC[12]={"C","C#","D","D#","E","F","F#","G","G#","A","A#","B"};
/* name the current chord from its interval set, e.g. "Cmaj7","F#m7","Gsus4". out >= 10 bytes. */
static void chord_name(char *out){
    int i,m=0,root=((int)g_chd_root)%12; if(root<0)root+=12;
    for(i=0;i<g_chd_n;i++){ int iv=(((g_chd[i]-(int)g_chd_root)%12)+12)%12; m|=1<<iv; }
    int m3=(m>>3)&1,M3=(m>>4)&1,b5=(m>>6)&1,P5=(m>>7)&1,s5=(m>>8)&1,
        six=(m>>9)&1,b7=(m>>10)&1,M7=(m>>11)&1,n9=(m>>2)&1,n11=(m>>5)&1,b9=(m>>1)&1;
    char q[10]; int p=0;
    #define QS(s) do{ const char*_s=(s); while(*_s)q[p++]=*_s++; }while(0)
    if(m3&&b5&&!P5){ if(b7) QS("m7b5"); else if(six) QS("dim7"); else QS("dim"); }
    else if(M3&&s5&&!P5){ QS("aug"); }
    else {
        int sus=0;
        if(m3) QS("m");
        else if(!M3){ if(n9){ QS("sus2"); sus=1; } else if(n11){ QS("sus4"); sus=1; } }
        if(M7){ if(n9) QS("maj9"); else QS("maj7"); }
        else if(b7){ if(n11) QS("11"); else if(n9) QS("9"); else if(b9) QS("7b9"); else QS("7"); }
        else { if(six&&n9) QS("69"); else if(six) QS("6"); else if(n9&&!sus) QS("add9"); }
    }
    #undef QS
    const char *rn=NOTEPC[root]; int o=0;
    out[o++]=rn[0]; if(rn[1]) out[o++]=rn[1];
    for(i=0;i<p;i++) out[o++]=q[i];
    out[o]=0;
}
static int g_dbg_play=0;                                 /* DIAG: counts chord_play calls */
static void chord_play(void){                            /* audition current chord (retrigger) */
    int i, ch=plat_cur_track();                          /* internal engine (port 4) addresses the
                                                          * part by TRACK INDEX 0-3, not external Rx Ch */
    if(ch<0||ch>15) ch=0;
    g_dbg_play++;
    chord_preview_off();
    g_prev_ch=ch;
    for(i=0;i<g_chd_n;i++){ plat_note(ch,g_chd[i],110,1); g_prev[i]=g_chd[i]; }
    g_prev_n=g_chd_n;
}
static void chord_select(int pad){ g_chd_pad=pad; chord_compute(pad); chord_play(); } /* remember pad, select + hear */
/* Progression builder: each VALUE writes the current chord at the next free 1/4 beat (4 steps on
 * the 1/16 grid), appending. Cursor restarts on clip change or CLEAR; stops at clip end. */
static void do_chord(void){
    int t=plat_cur_track(), c=plat_cur_clip(), i, k;
    if(plat_is_drum()){ CO.flash=2; return; }          /* chords need a tone track */
    if(g_chd_n<1) chord_compute(g_chd_pad);            /* nothing picked -> last/default chord */
    int count=plat_clip_len(t,c); if(count<1)count=16; if(count>MC101_MAX_STEPS)count=MC101_MAX_STEPS;
    if(g_chd_cursor>=count) g_chd_cursor=0;             /* past clip end -> wrap (never gets stuck) */
    gen_mark(G_CHORD);
    int L=CO.len, nsteps=(L+99)/100; if(nsteps<1)nsteps=1;
    int span=nsteps; if(g_chd_cursor+span>count) span=count-g_chd_cursor; if(span<1)span=1;
    gen_begin(t,c,0xFF,count);                          /* keep the clip's OWN grid + length; append */
    uint8_t step[STEP_BYTES];
    for(k=0;k<span;k++){
        int eg=(k<span-1)?100:(span==nsteps?(L-100*(nsteps-1)):100); if(eg<1)eg=1; if(eg>100)eg=100;
        euclid_step_init(step);
        for(i=0;i<g_chd_n && i<SLOTS;i++)
            euclid_step_set(step,i,(uint8_t)g_chd[i],(uint8_t)feel_vel(110,g_chd_cursor),
                            (uint8_t)eg,(int8_t)(k==0?feel_micro(g_chd_cursor):0));
        emit(t,c,g_chd_cursor+k,step);
    }
    plat_commit(t,c);
    g_chd_cursor+=nsteps;                               /* advance past this chord (dial STEP to reposition) */
    if(g_chd_cursor>=count) g_chd_cursor=0;
}
static void ch_clampf(void){
    if(CO.key<0)CO.key=0; if(CO.key>127)CO.key=127;
    if(CO.mode>=MM_N)CO.mode=0; if(CO.voice>=MVOICE_N)CO.voice=0;
    if(CO.len<1)CO.len=1; if(CO.len>499)CO.len=499;    /* note length 0.01..4.99 steps (ties) */
    if(g_chd_cursor<0)g_chd_cursor=0; if(g_chd_cursor>=MC101_MAX_STEPS)g_chd_cursor=MC101_MAX_STEPS-1;
}
static void ch_enter(void){
    if(!CO.inited){ CO.key=36; CO.mode=0; CO.voice=0; CO.len=200; CO.inited=1; }
    CO.field=0; ch_clampf();
    g_chd_cursor=0;                                      /* fresh progression each time the tool opens */
    chord_compute(g_chd_pad);                           /* recall the last chord pad (silent, no auto-write) */
}
static void ch_fadd(int d){
    switch(CO.field){
      case CF_KEY:   CO.key =(int16_t)(CO.key+d); break;
      case CF_MODE:  CO.mode=(uint8_t)((CO.mode+MM_N+d)%MM_N); break;
      case CF_VOICE: CO.voice=(uint8_t)((CO.voice+MVOICE_N+d)%MVOICE_N); break;
      case CF_LEN:   CO.len=(int16_t)(CO.len+d*5); break;  /* steps by 0.05 */
      case CF_STEP:  g_chd_cursor+=d; break;               /* target step for the next VALUE */
    }
    ch_clampf();
    chord_compute(g_chd_pad);                           /* keep the last chord in sync (silent) */
}

/* ---------- DRUM STYLE tool: genre grooves as 16-step lanes (404tui style format) ----------
 * lane chars: X accent, x hit, o soft, g ghost, . rest. INTENS gates lanes by their 'from'. */
typedef struct { uint8_t note, from, gate; const char *hits; } DLane;  /* note = GM drum note */
typedef struct { const char *name; const DLane *lanes; uint8_t n; } DStyle;
static const DLane L_HOUSE[]   = { {36,0,70,"x...x...x...x..."},{39,12,70,"....x.......x..."},
  {46,22,92,"..x...x...x...x."},{42,40,50,"x.x.x.x.x.x.x.x."},{54,60,70,"...x..x....x..x."} };
static const DLane L_TECHNO[]  = { {36,0,70,"x...x...x...x..."},{39,35,70,"....x.......x..."},
  {42,10,50,"..x...x...x...x."},{54,40,60,"x.x.x.x.x.x.x.x."},{46,55,90,"..x...x...x...x."} };
static const DLane L_DEEPH[]   = { {36,0,72,"x...x...x...x..."},{39,15,70,"....x.......x..."},
  {42,25,50,"..x...x...x...x."},{54,45,55,"o.ooo.ooo.ooo.oo"},{46,60,90,"..o...o...o...o."} };
static const DLane L_TECHH[]   = { {36,0,70,"x...x...x...x..."},{39,10,70,"....x.......x..."},
  {42,20,50,"x.x.x.x.x.x.x.x."},{54,35,65,"...x..x...x..x.."},{46,50,90,"..x...x...x...x."} };
static const DLane L_GARAGE[]  = { {36,0,70,"x.....x...x....."},{38,10,70,"....x.......x..."},
  {42,20,50,"x.x.x.x.x.x.x.x."},{39,35,70,"....x.......x..."},{46,55,90,"..o...o...o...o."} };
static const DLane L_TRANCE[]  = { {36,0,70,"x...x...x...x..."},{39,15,70,"....x.......x..."},
  {46,25,92,"..x...x...x...x."},{42,40,50,"x.x.x.x.x.x.x.x."},{54,60,65,"...x..x...x..x.."} };
static const DStyle DSTYLE[] = {
  {"HOUSE", L_HOUSE,5},{"TECHNO",L_TECHNO,5},{"DEEPH", L_DEEPH,5},
  {"TECHH", L_TECHH,5},{"GARAGE",L_GARAGE,5},{"TRANCE",L_TRANCE,5} };
#define DSTY_N 6
enum { DF_STYLE, DF_INTENS, DF_BUSY, DF_LEN, DF_N };
static const char *DFNAME[] = { "STYL","ENRG","BUSY","LEN " };   /* ENRG=energy: which lanes play */
typedef struct { uint8_t inited, field, style, flash; int16_t intens, busy, bars; } DStyleState;
static DStyleState DS;

/* kick/snare lanes stay dead-straight (no swing) and never get dropped by BUSY */
static int lane_is_anchor(int note){ return note==36||note==38||note==40; }
static void do_style(void){
    int t=plat_cur_track(), c=plat_cur_clip(), s, li;
    if(!plat_is_drum()){ DS.flash=2; return; }        /* grooves need a drum track */
    int bars=DS.bars; if(bars<1)bars=1;
    int count=bars*16; if(count>MC101_MAX_STEPS)count=MC101_MAX_STEPS;
    gen_mark(G_STYLE);
    plat_set_grid(t,c,1,count);                         /* 1/16 grid */
    gen_begin(t,c,1,count);
    uint8_t step[STEP_BYTES];
    const DStyle *st=&DSTYLE[DS.style];
    static const uint8_t XP[3]={49,51,56};              /* extra perc pads (crash/ride/clap-ish) */
    for(s=0;s<count;s++){
        int slot=0, sm=s%16; euclid_step_init(step);
        for(li=0; li<st->n; li++){
            const DLane *L=&st->lanes[li];
            if(DS.intens < L->from) continue;           /* lane enters at its energy */
            int anchor=lane_is_anchor(L->note);
            char ch=L->hits[sm]; int play=(ch!='.'&&ch!=0);
            if(!anchor){                                 /* BUSY re-rolls hats/perc each VALUE press */
                if(!play){ if((sm&1) && DS.busy>0 && (int)rnd(100) < DS.busy/3){ ch='g'; play=1; } }  /* add ghost 16ths */
                else if(ch=='o' && (int)rnd(100) > DS.busy+45){ play=0; }                             /* thin soft hits */
            }
            if(!play) continue;
            int v = ch=='X'?122 : ch=='x'?102 : ch=='o'?80 : 48;   /* g ghost = 48 */
            int mi = anchor?0:feel_micro(s);             /* swing skips kick/snare */
            if(slot<SLOTS) euclid_step_set(step,slot++,L->note,(uint8_t)feel_vel(v,s),L->gate,(int8_t)mi);
        }
        if(DS.intens>=70){                               /* high energy brings in extra pads/fills */
            int k; for(k=0;k<3 && slot<SLOTS;k++)
                if(sm==(4+k*4) && (int)rnd(100) < DS.busy)
                    euclid_step_set(step,slot++,XP[k],(uint8_t)feel_vel(72,s),60,(int8_t)feel_micro(s));
        }
        emit(t,c,s,step);
    }
    plat_commit(t,c);
}
static void ds_clampf(void){
    if(DS.style>=DSTY_N)DS.style=0;
    if(DS.intens<0)DS.intens=0; if(DS.intens>100)DS.intens=100;
    if(DS.busy<0)DS.busy=0; if(DS.busy>100)DS.busy=100;
    if(DS.bars<1)DS.bars=1; if(DS.bars>8)DS.bars=8;
}
static void ds_enter(void){
    if(!DS.inited){ DS.style=0; DS.intens=60; DS.busy=40; DS.bars=2; DS.inited=1; }
    DS.field=0; ds_clampf(); do_style();
}
static void ds_fadd(int d){
    switch(DS.field){
      case DF_STYLE:  DS.style=(uint8_t)((DS.style+DSTY_N+d)%DSTY_N); break;
      case DF_INTENS: DS.intens=(int16_t)(DS.intens+d*5); break;
      case DF_BUSY:   DS.busy=(int16_t)(DS.busy+d*5); break;
      case DF_LEN:    DS.bars=(int16_t)(DS.bars+d); break;
    }
    ds_clampf();
}

/* ---------- EDIT tool: bulk NUDGE every note in the clip (relative, preserves dynamics).
 * Reads the live clip (plat_step_*), adds the selected field's signed delta to all notes,
 * rewrites each step preserving everything else. VALUE applies; press again to nudge more. */
enum { EF_VELO, EF_STRT, EF_GATE, EF_TRSP, EF_N };
static const char *EFNAME[] = { "VELO","STRT","GATE","TRSP" };
typedef struct { uint8_t inited, field, flash; int16_t velo, strt, gate, trsp; } EditState;
static EditState E;
static void edit_clampf(void){
    if(E.velo<-127)E.velo=-127; if(E.velo>127)E.velo=127;
    if(E.strt<-50)E.strt=-50;   if(E.strt>50)E.strt=50;
    if(E.gate<-255)E.gate=-255; if(E.gate>255)E.gate=255;
    if(E.trsp<-24)E.trsp=-24;   if(E.trsp>24)E.trsp=24;
}
static void edit_enter(void){ E.field=0; E.velo=0; E.strt=0; E.gate=0; E.trsp=0; E.inited=1; }
static void edit_fadd(int d){
    switch(E.field){
      case EF_VELO: E.velo=(int16_t)(E.velo+d);   break;
      case EF_STRT: E.strt=(int16_t)(E.strt+d);   break;
      case EF_GATE: E.gate=(int16_t)(E.gate+d*5); break;
      case EF_TRSP: E.trsp=(int16_t)(E.trsp+d);   break;
    }
    edit_clampf();
}
static void do_edit(void){
    int t=plat_cur_track(), c=plat_cur_clip(), s, sl;
    int count=plat_clip_len(t,c); if(count<1)count=16; if(count>MC101_MAX_STEPS)count=MC101_MAX_STEPS;
    gen_begin(t,c,0xFF,count);                               /* snapshot for UNDO; keep grid */
    uint8_t step[STEP_BYTES];
    for(s=0;s<count;s++){
        int slot=0;
        euclid_step_init(step);
        for(sl=0; sl<SLOTS; sl++){
            int n=plat_step_note(s,sl); if(n<0) continue;    /* empty slot */
            int v=plat_step_vel(s,sl), g=plat_step_gate(s,sl), mi=plat_step_micro(s,sl);
            switch(E.field){
              case EF_VELO: v+=E.velo; break;
              case EF_STRT: mi+=E.strt; break;
              case EF_GATE: g+=E.gate; break;
              case EF_TRSP: n+=E.trsp; break;
            }
            if(v<1)v=1; if(v>127)v=127;  if(g<1)g=1; if(g>255)g=255;
            if(mi<-50)mi=-50; if(mi>50)mi=50;  if(n<0)n=0; if(n>127)n=127;
            if(slot<SLOTS) euclid_step_set(step,slot++,(uint8_t)n,(uint8_t)v,(uint8_t)g,(int8_t)mi);
        }
        emit(t,c,s,step);
    }
    plat_commit(t,c);
    g_last_gen=G_NONE;                                       /* EDIT is not a FEEL generator */
    E.flash=1;
}

/* ---------- API ---------- */
/* set the current tool's flash banner (3=undo, 4=nothing) */
static void set_flash(uint8_t v){
    switch(S.screen){ case SCR_ARP:A.flash=v;break; case SCR_MELODY:M.flash=v;break;
      case SCR_CHORD:CO.flash=v;break; case SCR_STYLE:DS.flash=v;break;
      case SCR_VARS:VR.flash=v;break; case SCR_EDIT:E.flash=v;break; default:S.flash=v; }
}
/* write a snapshot back to the clip (grid + its steps) */
static void restore_snap(int t,int c,const Snap *sn){
    int s;
    if(sn->size!=0xFF) plat_set_grid(t,c,sn->size,sn->count);
    for(s=0;s<sn->count && s<MC101_MAX_STEPS;s++) plat_apply_step(t,c,s,sn->step[s]);
    plat_commit(t,c);
}
/* UNDO: pop the last generation of THIS clip, push current onto REDO. flash 3=UNDO 4=none */
static void do_undo(void){
    int t=plat_cur_track(), c=plat_cur_clip(), tc=t*16+c;
    if(g_undo_n<=0 || g_undo[g_undo_n-1].tc!=tc){ set_flash(4); return; }
    push_cur(g_redo,&g_redo_n);                       /* current -> redo (in place) */
    { Snap *u=&g_undo[--g_undo_n]; restore_snap(t,c,u); snap_to_cur(u); }
    set_flash(3);
}
/* REDO: pop REDO, push current onto UNDO. flash 6=REDO 5=none */
static void do_redo(void){
    int t=plat_cur_track(), c=plat_cur_clip(), tc=t*16+c;
    if(g_redo_n<=0 || g_redo[g_redo_n-1].tc!=tc){ set_flash(5); return; }
    push_cur(g_undo,&g_undo_n);                        /* current -> undo (in place) */
    { Snap *r=&g_redo[--g_redo_n]; restore_snap(t,c,r); snap_to_cur(r); }
    set_flash(6);
}
/* FEEL tweak: replay the last generator with the same seed, suppressing a new undo level */
static void regen_last(void){
    if(g_last_gen==G_NONE) return;
    g_rng=g_gen_seed; g_suppress_undo=1;
    switch(g_last_gen){
      case G_EUCLID: do_generate(); break; case G_ARP:   do_arp();   break;
      case G_MELODY: do_melody();  break; case G_CHORD: do_chord(); break;
      case G_STYLE:  do_style();   break;
    }
    g_suppress_undo=0;
}
/* ---------- VARIATIONS: per-track banks of 4 slots, compact event storage ----------
 * SAVE extracts the live mirror (last generated clip) into this TRACK's slot as a note-event
 * list. RECALL rebuilds the clip from events into the CURRENT clip (undoable). */
static void var_save(int slot){
    int tk=plat_cur_track(), tc=tk*16+plat_cur_clip(), s,sl;
    if(slot<0||slot>=VAR_SLOTS) return;
    if(!g_cur_valid || g_cur_tc!=tc){ VR.flash=7; return; } /* only the current clip's generated pattern */
    VPat *v=&g_var[tk&3][slot];
    v->size=g_cur_size; v->count=(uint16_t)g_cur_count; v->nev=0;
    for(s=0;s<g_cur_count && s<MC101_MAX_STEPS;s++) for(sl=0;sl<SLOTS;sl++){
        uint8_t ph=g_cur[s][0x10+2*sl], pl=g_cur[s][0x11+2*sl];
        if(ph==0x0F && pl==0x0F) continue;                 /* empty slot */
        if(v->nev>=VAR_MAX_EV){ s=MC101_MAX_STEPS; break; }/* truncate huge clips gracefully */
        VEv *e=&v->ev[v->nev++];
        e->step=(uint8_t)s; e->slot=(uint8_t)sl;
        e->pitch=(uint8_t)(((ph&0xF)<<4)|(pl&0xF));
        e->vel=(uint8_t)(g_cur[s][0x30+sl]&0x7F);
        e->gate=g_cur[s][0x60+sl];
        { int st=((g_cur[s][0x40+2*sl]&0xF)<<4)|(g_cur[s][0x41+2*sl]&0xF); if(st>=128)st-=256; e->micro=(int8_t)st; }
    }
    v->valid=1; VR.flash=1;
}
static void var_recall(int slot){
    int tk=plat_cur_track(), c=plat_cur_clip(), s, ei=0;
    uint8_t step[STEP_BYTES];
    if(slot<0||slot>=VAR_SLOTS) return;
    VPat *v=&g_var[tk&3][slot];
    if(!v->valid){ VR.flash=7; return; }
    gen_begin(tk,c,v->size,v->count);                      /* push current onto undo, clear redo */
    if(v->size!=0xFF) plat_set_grid(tk,c,v->size,v->count);
    for(s=0;s<v->count && s<MC101_MAX_STEPS;s++){
        euclid_step_init(step);
        while(ei<v->nev && v->ev[ei].step==s){ VEv *e=&v->ev[ei];
            euclid_step_set(step,e->slot,e->pitch,e->vel,e->gate,e->micro); ei++; }
        emit(tk,c,s,step);                                 /* mirrors into g_cur */
    }
    plat_commit(tk,c);
    g_last_gen=G_NONE;                                     /* a recalled clip is not a generator for FEEL */
    VR.flash=2;
}
static void var_enter(void){ VR.sel=0; VR.flash=0; VR.inited=1; }
/* global pad combo while TOOLS is open: SHIFT+Pad1-4 recall this TRACK's slot 1-4, Pad9-12 save.
 * One-frame overlay on whatever screen is up, so you get feedback mid-jam. */
static uint8_t g_var_ovl=0, g_var_ovl_slot=0;   /* g_var_ovl = VR.flash code to show (1/2/7) */
void tools_ui_var(int slot, int save){
    if(!S.active || slot<0 || slot>=VAR_SLOTS) return;
    if(save) var_save(slot); else var_recall(slot);
    g_var_ovl=VR.flash; g_var_ovl_slot=(uint8_t)slot; VR.flash=0;
}

/* flash line into b. 1/else=ok, 2=warn, 3=UNDO, 4=no-undo, 5=no-redo, 6=REDO.
 * UNDO/REDO show remaining depth: "UNDO  U2 R1" = 2 undo left, 1 redo available. */
static void put_flash(char *b, unsigned v, const char *ok, const char *warn){
    int u=g_undo_n>9?9:g_undo_n, r=g_redo_n>9?9:g_redo_n;
    switch(v){
      case 3: put(b,0,"UNDO  U"); b[7]='0'+u; put(b,9,"R"); b[10]='0'+r; break;
      case 6: put(b,0,"REDO  U"); b[7]='0'+u; put(b,9,"R"); b[10]='0'+r; break;
      case 4: put(b,0,">>  NO UNDO  <<"); break;
      case 5: put(b,0,">>  NO REDO  <<"); break;
      case 8: put(b,0,">>  CLEARED  <<"); break;
      case 9: put(b,0,">>   RESET   <<"); break;
      case 2: put(b,0,warn); break;
      default: put(b,0,ok); break;
    }
}
void tools_ui_open(void){ S.active=1; S.screen=SCR_MENU; S.menu_sel=0; }
int  tools_ui_active(void){ return S.active; }

/* A screen captures pads when it has notes to pick: ARP, MELODY, CHORD, and EUCLID
 * (tone = set the root; drum = pick which lane to generate, since the firmware's
 * selected-pad doesn't update under our screen). */
int  tools_ui_wants_pad(void){
    return S.active && (S.screen==SCR_ARP || S.screen==SCR_MELODY || S.screen==SCR_CHORD ||
                        S.screen==SCR_EUCLID);
}
/* Current pad layout scale: fills iv/L with the active scale's degrees; returns 0
 * for a chromatic layout (ARP chord mode / EUCLID). */
static int cap_scale(const int8_t **iv,int *L){
    if(S.screen==SCR_ARP && A.scale>0){ *iv=SCIV[A.scale-1]; *L=SCLEN[A.scale-1]; return 1; }
    if(S.screen==SCR_EUCLID && S.scale>0){ *iv=SCIV[S.scale-1]; *L=SCLEN[S.scale-1]; return 1; }
    if(S.screen==SCR_MELODY){ *iv=MMIV[M.mode]; *L=MMLEN[M.mode]; return 1; }
    if(S.screen==SCR_CHORD){ *iv=MMIV[CO.mode]; *L=MMLEN[CO.mode]; return 1; }
    return 0;
}
/* Pad -> absolute note. The 16 pads are TWO octaves of 8: pads 1-8 are the scale
 * degrees in one octave, pads 9-16 the same degrees an octave up (pad i+8 = pad i +12).
 * g_capt_base is the note of pad 1 (the root). Chromatic layout = 8 semitones/row. */
static int cap_padnote(int p){
    const int8_t *iv; int L, row=p>>3, d=p&7, semi;
    if(cap_scale(&iv,&L)) semi = (d<L) ? iv[d] : 12;   /* 8th pad (or beyond) = octave */
    else semi = d;                                     /* chromatic within the row */
    int n = g_capt_base + 12*(1-row) + semi;           /* row0 (pads1-8)=HIGHER, row1 (9-16)=LOWER */
    return n<0?0:(n>127?127:n);
}
static int16_t g_padnote[16];   /* note each held pad is previewing (0 = none), for note-off */
/* Apply a pad press. mod: 0=bare (a note), 1=SHIFT (set root/key), 2=NOTE (octave).
 * Returns 1 if the tool consumed it, 0 to let the firmware handle the pad. */
int  tools_ui_pad(int pad, int mod){
    if(!S.active || pad<0 || pad>15 || !tools_ui_wants_pad()) return 0;
    if(mod==2){                                        /* NOTE+Pad1 = oct down, +Pad8 = oct up */
        int dir = (pad==7)?1 : (pad==0)?-1 : 0;
        if(S.screen==SCR_CHORD){                        /* chord: shift CO.key, re-sound in new octave */
            if(dir){ int v=CO.key+12*dir;
                if(v>=OCT_LO && v<=OCT_HI){ CO.key=(int16_t)v; g_capt_base=(int16_t)v;
                    chord_compute(g_chd_pad); chord_play(); } }
            g_capt_last=CO.key; g_capt_show=2; return 1;
        }
        if(dir){
            int nb=g_capt_base+12*dir;
            if(nb>=OCT_LO && nb<=OCT_HI){               /* STRICT octave window C1..C6 */
                g_capt_base=(int16_t)nb;
                /* shift the tool's root NOW, hard-clamped to the same window so it can't drift out */
                #define OCTK(k) do{ int v=(k)+12*dir; if(v<OCT_LO)v=OCT_LO; if(v>OCT_HI)v=OCT_HI; (k)=(int16_t)v; }while(0)
                if(S.screen==SCR_ARP){ OCTK(A.key); { int v=g_arp_root+12*dir; if(v>=12&&v<=108) g_arp_root=v;
                    int i; for(i=0;i<g_capt_n;i++){ int w=g_capt_note[i]+12*dir; if(w>=12&&w<=108) g_capt_note[i]=(int16_t)w; } } arp_preview(); }
                else if(S.screen==SCR_MELODY){ OCTK(M.key); }
                else { OCTK(S.note); }
                #undef OCTK
            }
        }
        g_capt_last=g_capt_base; g_capt_show=2;         /* 2 = show octave feedback */
        return 1;
    }
    if(mod==1){                                        /* SHIFT+pad = set root (pitch class) */
        g_capt_base = (int16_t)((g_capt_base/12)*12 + (pad%12));
        if(S.screen==SCR_ARP){ A.key=g_capt_base; A.field=AF_KEY; g_arp_deg=0; g_arp_root=g_capt_base; g_capt_n=0; } /* new key clears the latch */
        else if(S.screen==SCR_MELODY){ M.key=g_capt_base; M.field=MF_KEY; }
        else if(S.screen==SCR_CHORD){ CO.key=g_capt_base; CO.field=CF_KEY; chord_compute(g_chd_pad); }
        else { S.note=g_capt_base; S.field=F_NOTE; }
        g_capt_last=g_capt_base; g_capt_show=1;
        return 1;
    }
    if(S.screen==SCR_CHORD){ chord_select(pad); return 1; }  /* pads PLAY a diatonic chord (live) */
    if(S.screen==SCR_EUCLID && plat_is_drum()){        /* drum: tap picks the lane to generate for */
        g_eu_dpad=pad; drum_sync();                    /* load this pad's stored euclid layer */
        { int dn=plat_pad_note(pad); plat_note(plat_cur_track(), dn, 110, 1); g_padnote[pad]=(int16_t)dn; } /* audition */
        g_capt_show=0; return 1;                       /* no note banner; screen already shows P<n> */
    }
    int note=cap_padnote(pad);                         /* bare pad = a scale note */
    if(S.screen==SCR_ARP){                              /* ARP: toggle this note into the latch, preview */
        int i,f=-1; for(i=0;i<g_capt_n;i++) if(g_capt_note[i]==note){f=i;break;}
        if(f>=0){ for(;f<g_capt_n-1;f++) g_capt_note[f]=g_capt_note[f+1]; g_capt_n--; }  /* tap again = remove */
        else if(g_capt_n<CAPT_MAX) g_capt_note[g_capt_n++]=(int16_t)note;
        g_arp_deg=pad&7; g_arp_row=pad>>3; g_arp_root=note; A.field=AF_SHAPE;
        arp_preview();                                  /* audition the full latched set */
        g_capt_last=(int16_t)note; g_capt_show=1; return 1;
    }
    if(S.screen==SCR_MELODY){ M.key=(int16_t)note; M.field=MF_KEY; }
    else { S.note=(int16_t)note; S.field=F_NOTE; }
    g_capt_last=(int16_t)note; g_capt_show=1;         /* briefly show the pressed note */
    if(pad>=0 && pad<16){ plat_note(plat_cur_track(), note, 110, 1); g_padnote[pad]=(int16_t)note; } /* live preview */
    return 1;
}
/* pad release: stop the live preview note(s) for the current tool */
void tools_ui_pad_up(int pad){
    if(!S.active) return;
    if(S.screen==SCR_CHORD || S.screen==SCR_ARP){ chord_preview_off(); return; } /* chord/arp: all shape notes off */
    if(pad>=0 && pad<16 && g_padnote[pad]>0){                          /* single-note tools: note off */
        plat_note(plat_cur_track(), g_padnote[pad], 0, 0); g_padnote[pad]=0;
    }
}
void tools_ui_knob(int knob,int delta){ (void)knob;(void)delta; }  /* knobs deferred */

void tools_ui_input(int ev){
    if(!S.active) return;
    if(ev==UI_UNDO){ if(S.screen!=SCR_MENU && S.screen!=SCR_FEEL) do_undo(); return; }
    if(ev==UI_REDO){ if(S.screen!=SCR_MENU && S.screen!=SCR_FEEL) do_redo(); return; }
    if(ev==UI_RESET){   /* NOTE+VALUE: reset this tool's settings to defaults; KEEP the clip + KEY/SCALE */
        switch(S.screen){
          case SCR_EUCLID: S.hits=(S.clip_len/4)>0?S.clip_len/4:1; S.rot=0; S.gate=80; S.lvar=0; S.oct=0;
                           S.vel=127; S.sftp=0; S.sftv=60; S.acc=0; clampf(); break;
          case SCR_ARP:    A.shape=ASH_TRIAD; A.mode=AM_UP; A.rate=3; A.bars=2; A.oct=2; A.gate=80;
                           A.hvel=0; A.htim=0; A.hprob=100; arp_clampf(); break;
          case SCR_CHORD:  CO.voice=0; CO.len=200; ch_clampf(); break;
          case SCR_MELODY: M.prog=PROG_GEN; M.role=0; M.dens=1; M.bars=2; M.form=0; M.voice=0;
                           M.vari=0; M.octr=0; M.genre=0; M.nlen=100; mel_clampf(); break;
          case SCR_STYLE:  DS.intens=60; DS.busy=40; DS.bars=2; ds_clampf(); break;
          case SCR_EDIT:   E.velo=0; E.strt=0; E.gate=0; E.trsp=0; break;   /* clear the nudges */
          default: return;
        }
        set_flash(9); return;
    }
    if(S.screen==SCR_MENU){
        switch(ev){
        case UI_DIAL_DN: case UI_PREV: if(S.menu_sel>0)S.menu_sel--; break;
        case UI_DIAL_UP: case UI_NEXT: if(S.menu_sel<N_MENU-1)S.menu_sel++; break;
        case UI_ENTER:
            if(S.menu_sel==0){ S.screen=SCR_EUCLID; euclid_defaults(); }
            else if(S.menu_sel==1){ S.screen=SCR_ARP; arp_enter(); }
            else if(S.menu_sel==2){ S.screen=SCR_STYLE; ds_enter(); }
            else if(S.menu_sel==3){ S.screen=SCR_MELODY; mel_enter(); }
            else if(S.menu_sel==4){ S.screen=SCR_CHORD; ch_enter(); }
            else if(S.menu_sel==5){ S.screen=SCR_FEEL; feel_enter(); }
            else if(S.menu_sel==6){ S.screen=SCR_VARS; var_enter(); }
            else if(S.menu_sel==7){ S.screen=SCR_EDIT; edit_enter(); }
            break;
        case UI_EXIT:    S.active=0; break;
        }
    } else if(S.screen==SCR_ARP){     /* pad = root+SHAPE; dial changes a value; VALUE writes the arp */
        switch(ev){
        case UI_NEXT:    A.field=(uint8_t)((A.field+1)%AF_N); break;
        case UI_PREV:    A.field=(uint8_t)((A.field+AF_N-1)%AF_N); break;
        case UI_DIAL_UP: arp_fadd(+1); break;    /* dial just changes the value... */
        case UI_DIAL_DN: arp_fadd(-1); break;
        case UI_ENTER:   do_arp(); A.flash=1; break;   /* ...VALUE writes the arp to the clip */
        case UI_CLEAR:   do_clear(); break;      /* SHIFT+VALUE = clear the clip */
        case UI_EXIT:    chord_preview_off(); S.screen=SCR_MENU; break;
        }
    } else if(S.screen==SCR_MELODY){   /* motif generator; VALUE = (re)generate */
        switch(ev){
        case UI_NEXT:    M.field=(uint8_t)((M.field+1)%MF_N); break;
        case UI_PREV:    M.field=(uint8_t)((M.field+MF_N-1)%MF_N); break;
        case UI_DIAL_UP: mel_fadd(+1); break;
        case UI_DIAL_DN: mel_fadd(-1); break;
        case UI_ENTER:   do_melody(); M.flash=1; break;
        case UI_CLEAR:   do_clear(); break;
        case UI_EXIT:    S.screen=SCR_MENU; break;
        }
    } else if(S.screen==SCR_CHORD){    /* chord-progression writer; VALUE = (re)generate */
        switch(ev){
        case UI_NEXT:    CO.field=(uint8_t)((CO.field+1)%CF_N); break;
        case UI_PREV:    CO.field=(uint8_t)((CO.field+CF_N-1)%CF_N); break;
        case UI_DIAL_UP: ch_fadd(+1); break;
        case UI_DIAL_DN: ch_fadd(-1); break;
        case UI_ENTER:   do_chord(); CO.flash=1; break;
        case UI_CLEAR:   do_clear(); break;
        case UI_EXIT:    chord_preview_off(); S.screen=SCR_MENU; break;
        }
    } else if(S.screen==SCR_STYLE){    /* drum groove generator; VALUE = (re)generate */
        switch(ev){
        case UI_NEXT:    DS.field=(uint8_t)((DS.field+1)%DF_N); break;
        case UI_PREV:    DS.field=(uint8_t)((DS.field+DF_N-1)%DF_N); break;
        case UI_DIAL_UP: ds_fadd(+1); break;
        case UI_DIAL_DN: ds_fadd(-1); break;
        case UI_ENTER:   do_style(); DS.flash=1; break;
        case UI_CLEAR:   do_clear(); break;
        case UI_EXIT:    S.screen=SCR_MENU; break;
        }
    } else if(S.screen==SCR_FEEL){     /* shared groove settings (no generate of its own) */
        switch(ev){
        case UI_NEXT:    FE.field=(uint8_t)((FE.field+1)%FF_N); break;
        case UI_PREV:    FE.field=(uint8_t)((FE.field+FF_N-1)%FF_N); break;
        case UI_DIAL_UP: feel_fadd(+1); break;
        case UI_DIAL_DN: feel_fadd(-1); break;
        case UI_EXIT:    S.screen=SCR_MENU; break;
        }
    } else if(S.screen==SCR_VARS){     /* clip variations: pick A/B/C, VALUE=recall, SHIFT+VALUE=save */
        switch(ev){
        case UI_NEXT: case UI_DIAL_UP: VR.sel=(uint8_t)((VR.sel+1)%VAR_SLOTS); VR.flash=0; break;
        case UI_PREV: case UI_DIAL_DN: VR.sel=(uint8_t)((VR.sel+VAR_SLOTS-1)%VAR_SLOTS); VR.flash=0; break;
        case UI_ENTER:   var_recall(VR.sel); break;   /* VALUE = recall selected slot */
        case UI_CLEAR:   var_save(VR.sel);   break;   /* SHIFT+VALUE = save current clip to slot */
        case UI_EXIT:    S.screen=SCR_MENU; break;
        }
    } else if(S.screen==SCR_EDIT){     /* bulk note nudge; VALUE applies the selected field's delta */
        switch(ev){
        case UI_NEXT:    E.field=(uint8_t)((E.field+1)%EF_N); break;
        case UI_PREV:    E.field=(uint8_t)((E.field+EF_N-1)%EF_N); break;
        case UI_DIAL_UP: edit_fadd(+1); break;
        case UI_DIAL_DN: edit_fadd(-1); break;
        case UI_ENTER:   do_edit(); break;
        case UI_CLEAR:   do_clear(); break;      /* SHIFT+VALUE = clear the clip */
        case UI_EXIT:    S.screen=SCR_MENU; break;
        }
    } else { /* SCR_EUCLID */
        switch(ev){
        case UI_NEXT:    S.field=(uint8_t)((S.field+1)%N_FIELD); break;
        case UI_PREV:    S.field=(uint8_t)((S.field+N_FIELD-1)%N_FIELD); break;
        case UI_DIAL_UP: fadd(S.field,+1); break;
        case UI_DIAL_DN: fadd(S.field,-1); break;
        case UI_ENTER:   do_generate(); break;   /* VALUE press = generate immediately */
        case UI_CLEAR:   do_clear(); break;      /* SHIFT+VALUE = clear clip + layers */
        case UI_EXIT:    S.screen=SCR_MENU; break;
        }
    }
}

void tools_ui_render(void){
    char r0[LCD_COLS+1], r1[LCD_COLS+1];
    if(!S.active) return;
    fill16(r0,' '); fill16(r1,' ');
    if(g_var_ovl){                         /* one-frame overlay for a global variation combo */
        int f=g_var_ovl, ct=plat_cur_track()+1, cc=plat_cur_clip()+1; g_var_ovl=0;
        put(r0,0,"T"); r0[1]='0'+ct%10; put(r0,3,"VAR "); r0[7]=(char)('1'+g_var_ovl_slot); /* "T1 VAR 1" */
        put(r0,10,"C"); put2(r0,11,cc);                                 /* clip too */
        put(r1,0, f==1?">>   SAVED   <<" : f==2?">>  RECALLED <<" : ">> NO PATTERN <<");
        plat_lcd_row(0,r0); plat_lcd_row(1,r1); return;
    }
    if(g_capt_show){                       /* brief feedback: the note/octave from a pad press */
        int oct = (g_capt_show==2);
        g_capt_show=0;
        if(!oct && S.screen==SCR_ARP){           /* ARP: show the latched chord + shape */
            int i,p=6; put(r0,0,"HELD:");
            if(g_capt_n==0) put(r0,6,"(none)");
            else { for(i=0;i<g_capt_n && i<3;i++){ p=put_notec(r0,p,g_capt_note[i]); if(p<15)r0[p++]=' '; }
                   if(g_capt_n>3 && p<16) r0[p]='+'; }
            put(r1,0,"SHAPE "); put(r1,6,ASHN[A.shape]);
        } else {
            put(r0,0, oct?"OCTAVE:":"PAD NOTE:"); put_note(r0,11,g_capt_last);
        }
        plat_lcd_row(0,r0); plat_lcd_row(1,r1); return;
    }
    if(S.screen==SCR_MENU){
        int L=0; while(TOOLS_VERSION[L])L++;
        put(r0,0,"TOOLS:");
        put(r0,LCD_COLS-L,TOOLS_VERSION);          /* version, right-aligned */
        put(r1,0,"<"); put(r1,2,MENU[S.menu_sel]);
        r1[11]='0'+(S.menu_sel+1); r1[12]='/'; r1[13]='0'+N_MENU; put(r1,LCD_COLS-1,">");
    } else if(S.screen==SCR_ARP){
        int ct=plat_cur_track()+1, cc=plat_cur_clip()+1;
        put(r0,0,"ARP T"); r0[5]='0'+ct%10; r0[6]='C'; put2(r0,7,cc);
        if(g_capt_n>0){ int i,p=9; for(i=0;i<g_capt_n && i<3 && p<15;i++) p=put_notec(r0,p,g_capt_note[i]); /* held notes, e.g. C3F3C2 */
                        if(g_capt_n>3 && p<16) r0[p]='+'; }
        else put(r0,11,ASHN[A.shape]);                        /* nothing held -> show the SHAPE */
        if(A.flash){ put_flash(r1, A.flash, ">>  ARP SET  <<", ">>  ARP SET  <<"); A.flash=0; plat_lcd_row(0,r0); plat_lcd_row(1,r1); return; }
        put(r1,0,">"); put(r1,1,AFNAME[A.field]); r1[5]=0x3a;
        switch(A.field){
          case AF_SHAPE: put(r1,7,ASHN[A.shape]); break;
          case AF_MODE:  put(r1,7,AMN[A.mode]);   break;
          case AF_RATE:  put(r1,7,ARNAME[A.rate]); break;
          case AF_GATE:  put3(r1,7,A.gate);        break;
          case AF_OCT:   r1[7]='0'+(A.oct%10); put(r1,9,"OCT"); break;
          case AF_VJIT:  put3(r1,7,A.hvel);  break;
          case AF_TJIT:  put3(r1,7,A.htim);  break;
          case AF_PROB:  put3(r1,7,A.hprob); break;
          case AF_KEY:   put_note(r1,7,A.key);     break;     /* e.g. "C 3", "F#1" */
          case AF_SCALE: put(r1,7,SCNAME[A.scale]); break;
          case AF_LEN:   put2(r1,7,A.bars); put(r1,9,"BAR"); break;
        }
        put_page(r1, A.field+1, AF_N);
    } else if(S.screen==SCR_MELODY){
        int ct=plat_cur_track()+1, cc=plat_cur_clip()+1;
        put(r0,0,"MEL T"); r0[5]='0'+ct%10; r0[6]='C'; put2(r0,7,cc);
        put(r0,10,GNAME[M.genre<GN_N?M.genre:0]);               /* row0 shows the GENRE */
        if(M.flash){ put_flash(r1, M.flash, ">>  MELODY   <<", ">> TONE ONLY <<"); M.flash=0; plat_lcd_row(0,r0); plat_lcd_row(1,r1); return; }
        put(r1,0,">"); put(r1,1,MFNAME[M.field]); r1[5]=0x3a;
        switch(M.field){
          case MF_GENRE: put(r1,7,GNAME[M.genre<GN_N?M.genre:0]); break;
          case MF_PROG:  put(r1,7,PROGN[M.prog]);   break;
          case MF_ROLE:  put(r1,7,MROLE[M.role]);   break;
          case MF_KEY:   put_note(r1,7,M.key);      break;
          case MF_MODE:  put(r1,7,MMNAME[M.mode]);  break;
          case MF_DENS:  put3(r1,7,M.dens);         break;
          case MF_LEN:   put2(r1,7,M.bars); put(r1,9,"BAR"); break;
          case MF_FORM:  put(r1,7,MFORMN[M.form]);  break;
          case MF_VOICE: put(r1,7,MVOICEN[M.voice]); break;
          case MF_VARI:  if(M.role==MR_BASS) put(r1,7,MBPATN[M.vari]);
                         else { int nv; const RVar *vs=role_vars(M.role,&nv); put(r1,7,vs[M.vari<nv?M.vari:0].name); } break;
          case MF_OCTR:  put(r1,7,MOCTRN[M.octr]);  break;
          case MF_NLEN:  { int g=M.nlen; r1[7]='0'+(g/100)%10; r1[8]='.'; r1[9]='0'+(g/10)%10; r1[10]='0'+g%10; } break;
        }
        put_page(r1, M.field+1, MF_N);
    } else if(S.screen==SCR_CHORD){
        int ct=plat_cur_track()+1;
        put(r0,0,"CHD T"); r0[5]='0'+ct%10;
        { char nm[12]; chord_name(nm); put(r0,7,nm); }   /* the exact chord being played, e.g. "Cmaj7" */
        r0[14]='0'+(g_chd_n%10); r0[15]='0'+(g_dbg_play%10);  /* DIAG: note-count + play-counter */
        if(CO.flash){ put_flash(r1, CO.flash, ">>  CHORDS   <<", ">> TONE ONLY <<"); CO.flash=0; plat_lcd_row(0,r0); plat_lcd_row(1,r1); return; }
        put(r1,0,">"); put(r1,1,CFNAME[CO.field]); r1[5]=0x3a;
        switch(CO.field){
          case CF_KEY:   put_note(r1,7,CO.key);       break;
          case CF_MODE:  put(r1,7,MMNAME[CO.mode]);   break;
          case CF_VOICE: put(r1,7,MVOICEN[CO.voice]); break;
          case CF_LEN:   { int g=CO.len; r1[7]='0'+(g/100)%10; r1[8]='.'; r1[9]='0'+(g/10)%10; r1[10]='0'+g%10; } break;
          case CF_STEP:  put3(r1,7,g_chd_cursor+1); break;   /* 1-based target step for next VALUE */
        }
        put_page(r1, CO.field+1, CF_N);
    } else if(S.screen==SCR_STYLE){
        int ct=plat_cur_track()+1, cc=plat_cur_clip()+1;
        put(r0,0,"GRV T"); r0[5]='0'+ct%10; r0[6]='C'; put2(r0,7,cc); put(r0,10,DSTYLE[DS.style].name);
        if(DS.flash){ put_flash(r1, DS.flash, ">>  GROOVE   <<", ">> DRUM ONLY <<"); DS.flash=0; plat_lcd_row(0,r0); plat_lcd_row(1,r1); return; }
        put(r1,0,">"); put(r1,1,DFNAME[DS.field]); r1[5]=0x3a;
        switch(DS.field){
          case DF_STYLE:  put(r1,7,DSTYLE[DS.style].name); break;
          case DF_INTENS: put3(r1,7,DS.intens);           break;
          case DF_BUSY:   put3(r1,7,DS.busy);             break;
          case DF_LEN:    put2(r1,7,DS.bars); put(r1,9,"BAR"); break;
        }
        put_page(r1, DS.field+1, DF_N);
    } else if(S.screen==SCR_FEEL){
        put(r0,0,"FEEL (all gens)");
        put(r1,0,">"); put(r1,1,FFNAME[FE.field]); r1[5]=0x3a;
        switch(FE.field){
          case FF_GHOST: put(r1,7,FGHOSTN[FE.ghost]); break;
          case FF_ACC:   put(r1,7,FACCN[FE.acc]);     break;
          case FF_SWING: put(r1,7,FSWINGN[FE.swing]); break;
        }
        put_page(r1, FE.field+1, FF_N);
    } else if(S.screen==SCR_VARS){
        int ct=plat_cur_track()+1, cc=plat_cur_clip()+1, tk=plat_cur_track()&3, i;
        put(r0,0,"VARS T"); r0[6]='0'+ct%10; r0[7]='C'; put2(r0,8,cc);
        put(r0,11,"SLOTS");                              /* this TRACK's 4 variation slots */
        if(VR.flash){
            if(VR.flash==1) put(r1,0,">>   SAVED   <<");
            else if(VR.flash==2) put(r1,0,">>  RECALLED <<");
            else if(VR.flash==7) put(r1,0,">> NO PATTERN <<");
            else put_flash(r1, VR.flash, "", "");        /* 3/4/5/6 = UNDO/no-undo/no-redo/REDO */
            VR.flash=0; plat_lcd_row(0,r0); plat_lcd_row(1,r1); return; }
        /* row1: slots 1-4 for THIS track. cursor '>', filled = "1*" (note count tier), empty "1-".
         * SHIFT+Pad1-4 recall, SHIFT+Pad9-12 save (or VALUE/SHIFT+VALUE on the selected slot). */
        for(i=0;i<VAR_SLOTS;i++){
            int col=i*4; r1[col]=(i==VR.sel)?'>':' '; r1[col+1]=(char)('1'+i);
            r1[col+2]= g_var[tk][i].valid ? '*' : '-';
        }
    } else if(S.screen==SCR_EDIT){
        int ct=plat_cur_track()+1, cc=plat_cur_clip()+1;
        put(r0,0,"EDIT T"); r0[6]='0'+ct%10; r0[7]='C'; put2(r0,8,cc); put(r0,11,"NUDGE");
        if(E.flash){ put_flash(r1, E.flash, ">>  NUDGED   <<", ">>  NUDGED   <<"); E.flash=0; plat_lcd_row(0,r0); plat_lcd_row(1,r1); return; }
        put(r1,0,">"); put(r1,1,EFNAME[E.field]); r1[5]=0x3a;
        { int v = E.field==EF_VELO?E.velo : E.field==EF_STRT?E.strt : E.field==EF_GATE?E.gate : E.trsp;
          r1[7]=(v<0)?'-':'+'; { int a=v<0?-v:v; put3(r1,8,a); } }
        put_page(r1, E.field+1, EF_N);
    } else {
        int ct=plat_cur_track()+1, cc=plat_cur_clip()+1, drum=plat_is_drum();
        if(drum) drum_sync();                     /* reset on clip change, load current pad's layer */
        /* row0: "EUC T2C09 S16" or drum "E T2C09P11 S16" */
        if(drum){
            put(r0,0,"E T"); r0[3]='0'+ct%10; r0[4]='C'; put2(r0,5,cc);
            r0[7]='P'; put2(r0,8,g_eu_dpad+1); put(r0,10," L"); put2(r0,12,drum_count()); /* selected lane + active layers */
        } else {
            put(r0,0,"EUC T"); r0[5]='0'+ct%10; r0[6]='C'; put2(r0,7,cc);
            put(r0,9," S"); put2(r0,11,S.steps);
        }
        /* row1: flash, else current field + value (+ active-layer count on drums) */
        if(S.flash){ put_flash(r1, S.flash, ">> GENERATED <<", ">>  CLEARED  <<"); S.flash=0;
                     plat_lcd_row(0,r0); plat_lcd_row(1,r1); return; }
        if(S.field==F_NOTE && drum){
            put(r1,0,">PAD :"); put2(r1,7,g_eu_dpad+1);   /* drum: show selected lane */
        } else {
            put(r1,0,">"); put(r1,1,FNAME[S.field]); r1[5]=0x3a;
            if(S.field==F_NOTE) put_note(r1,7,S.note);
            else if(S.field==F_SCALE) put(r1,7,SCNAME[S.scale]);
            else if(S.field==F_ROT){ int v=S.rot; if(v<0){r1[7]='-';v=-v;} put3(r1,8,v); }
            else if(S.field==F_GATE){ int g=S.gate;        /* LEN as decimal steps "1.50" */
                r1[7]='0'+(g/100)%10; r1[8]='.'; r1[9]='0'+(g/10)%10; r1[10]='0'+g%10; }
            else put3(r1,7,fval(S.field));
        }
        put_page(r1, S.field+1, N_FIELD);
    }
    plat_lcd_row(0,r0); plat_lcd_row(1,r1);
}
