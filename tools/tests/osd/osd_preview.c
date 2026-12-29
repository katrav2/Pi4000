/* osd_preview.c — Pi4000: draws the F11 menu with the real aga_hvs.c code
 * (aarch64, run under qemu-aarch64) into a picture. ./run_osd_preview.sh
 * args: lang (0 German, 1 English) level area/row row out.ppm. SPDX-License-Identifier: MIT */
#include "aga_hvs.c"
#include <stdio.h>
#include <stdlib.h>
/* nicer stubs for text producers */
uintptr_t mmu_virt2phys(uintptr_t a){ (void)a; return (uintptr_t)-1; }    /* no AmigaOS to look at */
void bm_osd_kick_text(char *b, int n){ (void)n; strcpy(b,"Kickstart 3.1 (40.68)"); }
void bm_osd_hd_text(int u, char *b, int n){ (void)n; static const char *t[4]={"[Workbench]","[Games]","[RTG]","Off"}; strcpy(b,t[u&3]); }
void bm_hd_status(char *b, int n, int en){ (void)n;(void)en; strcpy(b,"bmhd.device ok"); }
int bm_osd_chip_kb(void){return 2048;} int bm_osd_z2_mb(void){return getenv("OSD_Z2")?8:0;} int bm_osd_z3_mb(void){return 128;} int bm_osd_nfloppy(void){return 2;} int bm_osd_nfloppy_boot(void){return 2;}
int bm_osd_sd_ok(void){return 1;} int bm_osd_clock_pct(void){return 80;} int bm_osd_clock_mhz(void){return 960;}
static const char *fl[]={"Workbench","Turrican_2.adf","Lemmings.adf","Monkey_Island_1.adf","Monkey_Island_2.adf","Speedball_2.adf"};
int bm_flp_count(void){return 6;} const char *bm_flp_name(int e){return fl[e%6];} int bm_flp_is_dir(int e){return e==0;}
int bm_flp_at_root(void){return 1;} const char *bm_flp_dir(void){return "adf";} const char *bm_flp_drive_name(int d){return d?"":"Turrican_2.adf";}
/* WLAN stubs: a list of networks, a password */
static bm_wlan_net_t wn[5]={{"FRITZ!Box 7590 XY",-48,1,6},{"Telekom-AB12",-62,1,1},{"Nachbars WLAN",-71,1,11},{"Cafe Gast",-80,0,1},{"Vodafone-0815",-83,1,6}};
int bm_wlan_count(void){return 5;} const bm_wlan_net_t *bm_wlan_net(int i){return i>=0&&i<5?&wn[i]:0;}
int bm_wlan_state(void){return BM_WLAN_CONNECTED;} const char *bm_wlan_ssid(void){return "FRITZ!Box 7590 XY";}
int bm_net_ip(char *o){strcpy(o,"192.168.178.42");return 1;} const char *bm_net_smb_password(void){return "amiga";} int bm_wlan_cfg_on(void){return 1;}
const char *bm_wlan_error(void){return "";} int bm_wlan_scanning(void){return 0;}
/* DH1's choice list (level 13), with a name too long for the window */
static const char *hc[]={"Off","[Games]","[Mods]","MyOS39.hdf","[OS31]","ProTracker-SimpleTracker-v0.13-RTG-Edition.hdf","[tools]","WB31.hdf","WHD_Games.hdf"};
int bm_osd_hd_choices(void){return 9;} int bm_osd_hd_get(int u){(void)u;return 0;}
void bm_osd_hd_choice_text(int i,char*b,int n){ int k=0; const char*s=hc[i%9]; while(s[k]&&k<n-1){b[k]=s[k];k++;} b[k]=0; }
static uint32_t img[800*286];
static void dump(const char *fn, int sx, int sy){
  FILE *f=fopen(fn,"wb"); fprintf(f,"P6 %d %d 255\n",800*sx,286*sy);
  for(int y=0;y<286*sy;y++)for(int x=0;x<800*sx;x++){uint32_t c=img[(y/sy)*800+x/sx];fputc(c>>16&255,f);fputc(c>>8&255,f);fputc(c&255,f);}
  fclose(f);}
void bm_padset_get(uint8_t *m){ static const uint8_t x[17]={1,2,3,4,5,6,12,13,7,8,9,10,11,29,30,31,32}; memcpy(m,x,17); } int bm_padset_has(void){return 1;} int bm_padset_named(void){return 1;} volatile int bm_pad_own; void bm_padset_put(uint32_t k,const uint8_t*m){(void)k;(void)m;}
int bm_pp_count(void){return 2;} int bm_pp_current(void){return getenv("OSD_PP")?0:-1;} int bm_pp_changed(void){return 0;} int bm_pp_find(const char*n){return strcmp(n,"Shooter")?-1:0;} int bm_pp_save(const char*n){(void)n;return 0;} int bm_pp_delete(void){return 0;} const char*bm_pp_name(int i){return i<0?"":"Shooter";}
/* v1.94: the update window (level 15): UPD_STATE, UPD_PC, UPD_RED, UPD_SURE */
static int ev(const char*n,int d){ return getenv(n)?atoi(getenv(n)):d; }
int bm_upd_state(void){ return ev("UPD_STATE",0); } int bm_upd_busy(void){ return bm_upd_state()>=BM_UPD_QUIET; } int bm_upd_percent(void){ return ev("UPD_PC",0); } int bm_upd_error(void){ return ev("UPD_ERR",0); }
int bm_upd_going_back(void){return 0;} int bm_upd_settings_lost(void){ return ev("UPD_RED",0); } const char *bm_upd_version(void){return "1.95";} const char *bm_upd_previous(void){return "1.93";}
const char *bm_upd_line(int i){ static const char *l[]={"Vv1.95","HBluetooth controllers on the Raspberry Pi 500 (by hrwath, thank you!)","-Pair a controller in F11 -> Bluetooth, as on the other models. It comes back by itself after a restart.","-One controller at a time for now. A second one is refused while the first is connected, and the menu says so.","HSound","-Pseudo stereo no longer crackles.","Vv1.94","-The update from the menu: look, read what is new, install.","-Copying to the share does not stop any more.","-A fifth thing.","-A sixth thing."}; return i<11?l[i]:0; }
const char *bm_osd_cpuspeed_name(int en){return "Full";} static int g_en; int bm_osd_lang_en(void){return g_en;}
int main(int argc,char**argv){
  int lang=argc>1?atoi(argv[1]):0, lvl=argc>2?atoi(argv[2]):0, cat=argc>3?atoi(argv[3]):0, row=argc>4?atoi(argv[4]):0;
  g_en=lang; if(getenv("OSD_OWN")){ extern volatile int bm_pad_fire,bm_pad_fire2,bm_pad_auto,bm_pad_green,bm_pad_yellow,bm_pad_rew,bm_pad_ffw,bm_pad_play,bm_pad_l2,bm_pad_r2,bm_pad_sel,bm_pad_home; bm_pad_own=1; bm_pad_fire=1; bm_pad_fire2=2; bm_pad_auto=4; bm_pad_green=3; bm_pad_yellow=4; bm_pad_rew=5; bm_pad_ffw=6; bm_pad_play=10; bm_pad_l2=7; bm_pad_r2=8; bm_pad_sel=9; bm_pad_home=13; } if(getenv("OSD_CD32")){ extern volatile int bm_pad_green, bm_pad_yellow, bm_pad_menu; bm_pad_cd32=1; bm_pad_green=3; bm_pad_yellow=4; bm_pad_menu=4; }
  for(int i=0;i<800*286;i++) img[i]=0xFF606060;
  struct osd_fb f={0}; f.d=img; f.pitch=800; f.sx=1; f.sy=1; f.bw=800; f.bh=286; f.x0=80; f.y0=15; f.w=640; f.h=256;
  if(getenv("OSD_VH")) f.h=atoi(getenv("OSD_VH"));      /* a lower picture (NTSC, small screens) */
  osd_open=1; if(lvl==7){ osd_direct=4; welcome_mb=30419; help_page=cat; } else if(lvl==8){ osd_direct=3; welcome_mb=30419; } else if(lvl==10){ osd_direct=5; } else if(lvl==11){ osd_direct=6; wl_row=row; } else if(lvl==13){ osd_show(1, OI_CAT_DRIVES, 1); osd_pick=1; osd_pick_row=row; } else if(lvl==12){ osd_direct=7; strcpy(wl_ssid,"FRITZ!Box 7590 XY"); strcpy(wl_pw,"geheim#123"); wl_pwlen=10; } else if(lvl==14){ osd_show(1, OI_CAT_PAD, 2); osd_direct=8; strcpy(pn_name,"Shooter"); pn_len=7; } else if(lvl==15){ osd_direct=9; upd_sel=ev("UPD_SEL",0); upd_sure=ev("UPD_SURE",0); upd_top=row; } else if(lvl==9){ osd_direct=1; flp_drive=cat; flp_row=row; } else { osd_show(lvl, lvl? OI_CAT_SYSTEM+cat : 0, row); if(!lvl) osd_row=cat; }
  /* v1.70: the controller setup is area 10 */
  if(getenv("OSD_PAD")){ if(getenv("OSD_CD32")) bm_pad_cd32=1;  bm_ps_key=0x045e028e; bm_ps_kind=1; }
  if(getenv("OSD_ALL")){ ps_begin(OI_PS_UP,1); ps_dev=bm_ps_key; for(int i=0;i<10;i++){ ps_src[ps_index(osd_learn)]=i<4?31-i%2:i-3; ps_next(); } osd_row=3+osd_learn-OI_PS_UP; }
  osd_draw(&f);
  if(getenv("OSD_MEAS")){ struct osd_meas m={1<<30,1<<30,-(1<<30),-(1<<30),0}; struct osd_fb g=f; g.m=&m; osd_draw(&g);
    printf("%s %d %d\n",argv[5]?argv[5]:"o",m.x1-m.x0,m.y1-m.y0); }
  dump(argv[5]?argv[5]:"o.ppm",2,4);
  return 0; }
