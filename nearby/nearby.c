#include "app/userapp.h"
#include "nearby.h"
#include "radio/tones.h"
static const NearbyFeature_t functions={sizeof(NearbyFeature_t),3,NEARBY_Info,NEARBY_Read,NEARBY_Action,NEARBY_Badge};
static const NearbyFeature_t *f=&functions;
static uint8_t page, row, selected;
static bool redraw, pending_scan;
static uint32_t paint, last_state;
static void enter(void){
 NEARBY_Start();
 /* Menus have no active repeater: neither PTT may exit onto a former channel.
  * INPUT_Reset releases these claims on tune/scan exit, with a held-key guard. */
 const InputFeature_t *input=SYS_Feature(SYS_FEATURE_INPUT,INPUT_FEATURE_REV);
 if(input&&input->size>=sizeof *input)input->claim(INPUT_PTT);
 page=row=selected=0;redraw=true;pending_scan=false;
 if(f){f->action(NB_OPEN,0);const NearbyInfo_t *s=f->info();if(s->ready&&s->count&&!s->saved){page=1;selected=s->selected<s->count?s->selected:0;}}
}
static void leave(void){NEARBY_Leave();}
static AppsResult_t key(KEY_Code_t k){
 if(!f)return k==KEY_ACT_EXIT?APPS_EXIT:APPS_STAY;
 const NearbyInfo_t *s=f->info();
 if(s->active){if(RADIO_State()==RADIO_TX)return APPS_STAY;if(k==KEY_ACT_EXIT){f->action(NB_RESTORE,0);page=1;selected=s->selected;redraw=true;}else NEARBY_RadioKey(k);return APPS_STAY;}
 if(k==KEY_ACT_EXIT){if(!page)return APPS_EXIT;page=page==4?2:page==2?1:0;row=0;pending_scan=false;redraw=true;return APPS_STAY;}
 if(k==KEY_0&&(page==2||page==4)){page=page==2?4:2;redraw=true;return APPS_STAY;}
 int d=k==KEY_ACT_UP?-1:k==KEY_ACT_DOWN?1:0;
 if(d){if(page==1&&s->count)selected=(uint8_t)((selected+s->count+d)%s->count);else if(page==0)row=(uint8_t)((row+3+d)%3);else if(page==3)row=(uint8_t)((row+5+d)%5);redraw=true;}
 if(k==KEY_ACT_MENU){
  if(page==0){if(row==2){page=3;row=0;}else{pending_scan=row==0;page=1;selected=0;f->action(NB_LIST,0);}}
  else if(page==1&&s->ready&&s->count)page=2;
  else if(page==2){if(f->action(NB_TUNE,selected))redraw=true;}
  else if(page==3){
   if(row==0)f->action(NB_LIMIT,s->limit>=100?10:s->limit+10);
   if(row==1)f->action(NB_MINIMUM,s->minimum>=1000?0:s->minimum+25);
   if(row==2&&s->max_names>=16)f->action(NB_NAMES,s->names==12?16:12);
   if(row==3)f->action(NB_UNITS,!s->units);
   if(row==4){f->action(NB_REFRESH,0);page=1;selected=0;}
  }redraw=true;
 }
 return APPS_STAY;
}
/* Small fixed-width labels use the existing system font (6 x 8 cell). */
static void text(unsigned x,unsigned y,const char *s,uint16_t color){UI_PrintString(s,(uint8_t)x,(uint8_t)y,color,COLOR_BG,1);}
static void selection(unsigned y,unsigned h){ST7735S_FillRect(0,(uint8_t)y,128,(uint8_t)h,COLOR_BAR);ST7735S_FillRect(0,(uint8_t)y,3,(uint8_t)h,COLOR_ACCENT);}
static void label(unsigned x,unsigned y,const char *s,uint16_t color,bool chosen){UI_PrintString(s,(uint8_t)x,(uint8_t)y,color,chosen?COLOR_BAR:COLOR_BG,1);}
static char *score(char *p,unsigned n){p=PutInt(p,n/100);*p++='.';*p++=(char)('0'+n%100/10);*p++=(char)('0'+n%10);*p=0;return p;}
/* Convert 100 m to tenths of a mile without float, 64-bit math or overflow. */
static char *distance(char *p,unsigned n,unsigned units){const char *suffix=units?"mi":"km";if(units)n=(n*15625u+12573u)/25146u;if(n>=10000)return Put(PutInt(p,n/10),suffix);p=PutInt(p,n/10);*p++='.';*p++=(char)('0'+n%10);return Put(p,suffix);}
static unsigned length(const char *s){unsigned n=0;while(s[n])n++;return n;}
static void name(char *p,const NearbyRecord_t *r,unsigned n){for(unsigned i=0;i<n;i++)p[i]=r->name[i]?r->name[i]:' ';p[n]=0;}
static void footer(const char *hint){ST7735S_FillRect(0,117,128,1,COLOR_BAR);text(4,120,hint,RGB565(255,255,255));}
static void home(const NearbyInfo_t *s){
 const char *items[]={"Scan","List","Settings"};
 for(unsigned i=0;i<3;i++){unsigned y=20+i*29;bool chosen=i==row;if(chosen)selection(y,25);
  UI_PrintString(items[i],8,(uint8_t)(y+5),chosen?COLOR_TEXT:COLOR_DIM,chosen?COLOR_BAR:COLOR_BG,2);}
 text(4,111,s->connected?"PHONE CONNECTED":s->ready&&s->count?"OFFLINE - SAVED LIST":"OPEN PHONE APP",s->connected?COLOR_RX:COLOR_WARN);
}
static void settings(const NearbyInfo_t *s){
 const char *titles[]={"Repeaters","Min score","Name chars","Distance","Refresh repeater list"};char b[22];
 for(unsigned i=0;i<5;i++){unsigned y=21+i*19;bool chosen=i==row;if(chosen)selection(y-3,18);
  label(i==4?1:8,y,titles[i],chosen?COLOR_TEXT:COLOR_DIM,chosen);
  if(i<4){if(i==3)Put(b,s->units?"MI":"KM");else if(i==1)score(b,s->minimum);else PutInt(b,i==0?s->limit:s->names);label(123-length(b)*6,y,b,COLOR_INFO,chosen);}}
 footer(row==4?"MENU refresh":"MENU change");
}
static void list(const NearbyInfo_t *s){
 char b[40];
 if(!s->ready){
  text(4,27,pending_scan?"PREPARING SCAN":"FINDING REPEATERS",COLOR_INFO);
  PutInt(Put(b,"Received "),s->received);text(4,46,b,COLOR_TEXT);
  ST7735S_FillRect(4,61,120,5,COLOR_BAR);if(s->received&&s->limit){unsigned w=120u*s->received/s->limit;ST7735S_FillRect(4,61,(uint8_t)(w>120?120:w),5,COLOR_ACCENT);}
  /* Protocol status is at most 32 characters; wrap instead of clipping it. */
  unsigned n=0;while(n<20&&s->message[n]){b[n]=s->message[n];n++;}b[n]=0;text(4,80,b,COLOR_DIM);if(s->message[n])text(4,91,s->message+n,COLOR_DIM);
  footer("EXIT back");return;
 }
 if(!s->count){text(4,28,"NO MATCHES",COLOR_WARN);text(4,49,"Lower minimum score",COLOR_TEXT);text(4,61,"in Settings",COLOR_TEXT);footer("EXIT back");return;}
 unsigned top=selected/4*4;
 for(unsigned i=top;i<s->count&&i<top+4;i++){
  NearbyRecord_t r;if(!f->read(i,&r))continue;unsigned y=18+(i-top)*22;bool chosen=i==selected;
  if(chosen)selection(y,21);name(b,&r,s->names);label(4,y+2,b,COLOR_TEXT,chosen);
  label(106,y+2,r.rx<30000000u?"VHF":"UHF",COLOR_DIM,chosen);
  if(!f->badge(i,b))Put(b,"NO BADGE");label(4,y+12,b,chosen?COLOR_INFO:COLOR_DIM,chosen);
  distance(b,r.distance,s->units);label(124-length(b)*6,y+12,b,chosen?COLOR_INFO:COLOR_DIM,chosen);
 }
 ST7735S_FillRect(0,105,128,1,COLOR_DIM);
 PutInt(Put(PutInt(Put(b,"Page "),selected/4+1),"/"),(s->count+3)/4);text(4,108,b,COLOR_DIM);
 PutInt(Put(PutInt(b,selected+1),"/"),s->count);text(124-length(b)*6,108,b,COLOR_TEXT);
 footer(s->saved?(s->connected?"SAVED    MENU select":"OFFLINE  MENU select"):"Select with MENU");
}
static void details(const NearbyInfo_t *s){
 NearbyRecord_t r;if(!f->read(selected,&r))return;char b[40];name(b,&r,s->names);text(4,20,b,COLOR_TEXT);
 if(!f->badge(selected,b))Put(b,"NO BADGE");text(4,33,b,COLOR_INFO);distance(b,r.distance,s->units);text(124-length(b)*6,33,b,COLOR_INFO);
 ST7735S_FillRect(4,45,120,1,COLOR_BAR);text(4,49,"RX",COLOR_DIM);score(Put(b,"S "),r.score);text(124-length(b)*6,49,b,COLOR_INFO);UI_FormatFreq(b,r.rx);UI_PrintString(b,4,60,COLOR_TEXT,COLOR_BG,2);
 text(4,81,"TX",COLOR_DIM);UI_FormatFreq(b,r.tx);text(26,81,b,COLOR_TEXT);text(116,81,r.flags&1?"N":"W",COLOR_DIM);
 text(4,95,"TX TONE",COLOR_DIM);TONE_Format(b,r.tx_tone);text(64,95,b,COLOR_INFO);
 text(4,106,"RX TONE",COLOR_DIM);TONE_Format(b,r.rx_tone);text(64,106,b,COLOR_INFO);footer("0 info   MENU tune");
}
static void activity(const NearbyInfo_t *s){
 NearbyRecord_t r;if(!f->read(selected,&r))return;char b[40];name(b,&r,s->names);text(4,20,b,COLOR_TEXT);
 if(!f->badge(selected,b))Put(b,"NO BADGE");text(4,33,b,COLOR_INFO);
 if(!(r.reserved[0]&NEARBY_ACTIVITY)){text(4,55,"Details unavailable",COLOR_WARN);text(4,76,"Refresh phone cache",COLOR_DIM);footer("0 radio  EXIT back");return;}
 unsigned v=r.reserved[0];const char *values[]={((v&3)==2)?"System":((v&3)==1)?"Linked":"--",((v>>2)&3)==3?"AllStar+Echo":((v>>2)&3)==2?"EchoLink":((v>>2)&3)==1?"AllStar":"--",v&16?"Wide":"--",v&32?"2+":"--"};
 const char *keys[]={"Link","Nodes","Area","Nets"};
 for(unsigned i=0;i<4;i++){text(4,51+i*13,keys[i],COLOR_DIM);text(124-length(values[i])*6,51+i*13,values[i],COLOR_TEXT);}
 text(4,107,"-- = not listed",COLOR_DIM);footer("0 radio  EXIT back");
}
static AppsResult_t tick(bool full){
 NEARBY_Tick();NEARBY_RadioTick();
 const NearbyInfo_t *s=f?f->info():0;
 if(s&&pending_scan&&s->ready){pending_scan=false;if(s->count&&f->action(NB_SCAN,0))redraw=true;}
 if(s&&s->active){NEARBY_RadioDraw(full||redraw);redraw=false;return APPS_STAY;}
 if(!full&&!redraw&&gAppsUptimeMs-paint<400)return APPS_STAY;
 paint=gAppsUptimeMs;
 uint32_t state=0;if(s){const uint8_t *p=(const uint8_t *)s;for(unsigned i=0;i<sizeof *s;i++)state=state*33u+p[i];}
 if(!full&&!redraw&&state==last_state)return APPS_STAY;
 last_state=state;redraw=false;
 Clear("NEAR RPTRS",s&&s->saved&&s->ready&&page!=0&&page!=3?"LAST":s&&s->connected?"BT":"");
 if(!f){text(4,30,"Update radio firmware",COLOR_WARN);text(4,48,"Nearby feature needed",COLOR_TEXT);return APPS_STAY;}
 if(page==0)home(s);else if(page==3)settings(s);else if(page==1)list(s);else if(page==4)activity(s);else details(s);
 return APPS_STAY;
}
static bool busy(void){return true;}
USER_APP_FULL("NEAR RPTRS",enter,key,tick,leave,false,true,"MENU SELECT\nDETAILS: 0 ACTIVITY\nUP/DOWN CHOOSE\nSCAN: MENU STOP/START\n0 SKIP, 1 CLEAR SKIPS\nPTT A/B: THIS REPEATER\nUP/DOWN: NEXT/PREV\nTUNED: EXIT TO LIST",busy);
