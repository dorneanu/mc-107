/* Host test harness: simulate the 16x2 LCD + feed scripted input, emit generated clip.
 * argv[1] = input script (chars): e=ENTER x=EXIT n=NEXT p=PREV +=DIAL_UP -=DIAL_DN
 * argv[2..4] = track clip clip_len  (defaults 2 10 32) */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "tools_ui.h"

static int g_track=2, g_clip=10, g_len=32;
static char row[2][LCD_COLS+1];
static uint8_t gen_steps[MC101_MAX_STEPS][STEP_BYTES]; static int gen_n=0;

void plat_lcd_row(int r,const char*t){ memcpy(row[r],t,LCD_COLS); row[r][LCD_COLS]=0; }
int  plat_cur_track(void){ return g_track; }
int  plat_cur_clip(void){ return g_clip; }
int  plat_clip_len(int t,int c){ (void)t;(void)c; return g_len; }
void plat_apply_step(int t,int c,int s,const uint8_t d[STEP_BYTES]){ (void)t;(void)c; if(s<MC101_MAX_STEPS){memcpy(gen_steps[s],d,STEP_BYTES); if(s+1>gen_n)gen_n=s+1;} }
int plat_is_drum(void){return 0;}
int plat_cur_pad(void){return 0;}
int plat_pad_note(int p){ static const int T[16]={37,39,42,46,49,51,54,56,36,38,41,45,48,62,63,64}; return T[(p<0||p>15)?0:p]; }
int plat_step_note(int s,int sl){ (void)s;(void)sl; return -1; }   /* host: empty clip */
int plat_step_vel(int s,int sl){ (void)s;(void)sl; return 100; }
int plat_step_gate(int s,int sl){ (void)s;(void)sl; return 100; }
int plat_step_micro(int s,int sl){ (void)s;(void)sl; return 0; }
int plat_cur_pad_note(void){return plat_pad_note(plat_cur_pad());}
void plat_dbg(int a,int b,int c){(void)a;(void)b;(void)c;}
void plat_set_grid(int t,int c,int sz,int ct){ (void)t;(void)c;(void)sz; g_len=ct; }
void plat_note(int ch,int note,int vel,int on){ (void)ch;(void)note;(void)vel;(void)on; }
int plat_rxch(void){ return -1; }
void plat_pad_leds(int a){ (void)a; }
void plat_commit(int t,int c){ (void)t;(void)c;
    FILE*f=fopen("/tmp/euclid_out.txt","w"); fprintf(f,"TRACK %d CLIP %d STEPS %d\n",g_track,g_clip,gen_n);
    for(int s=0;s<gen_n;s++){ fprintf(f,"STEP %d ",s); for(int b=0;b<STEP_BYTES;b++) fprintf(f,"%02x",gen_steps[s][b]); fprintf(f,"\n"); }
    fclose(f); printf("   [generated %d steps -> /tmp/euclid_out.txt]\n",gen_n);
}
static void show(const char*what){
    printf("%-14s +----------------+\n",what);
    printf("               |%s|\n",row[0]);
    printf("               |%s|\n",row[1]);
    printf("               +----------------+\n");
}
int main(int argc,char**argv){
    const char*scr = argc>1?argv[1]:"e-----e";
    if(argc>2)g_track=atoi(argv[2]); if(argc>3)g_clip=atoi(argv[3]); if(argc>4)g_len=atoi(argv[4]);
    tools_ui_open(); tools_ui_render(); show("OPEN");
    for(const char*p=scr;*p;p++){
        int ev=-1; const char*nm="";
        switch(*p){case 'e':ev=UI_ENTER;nm="ENTER";break;case 'x':ev=UI_EXIT;nm="EXIT";break;
        case 'n':ev=UI_NEXT;nm="NEXT";break;case 'p':ev=UI_PREV;nm="PREV";break;
        case '+':ev=UI_DIAL_UP;nm="DIAL+";break;case '-':ev=UI_DIAL_DN;nm="DIAL-";break;default:continue;}
        tools_ui_input(ev); tools_ui_render(); show(nm);
    }
    return 0;
}
