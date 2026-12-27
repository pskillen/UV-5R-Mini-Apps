/* Protocol, native skip durations and temporary tuning, with host hardware doubles. */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "../protocol.c"
uint8_t gScratch[SCRATCH_LEN],gMonBt;
uint32_t gAppsUptimeMs=1;
uint16_t gAppTickMs=10;
BtRaw_t gBtRaw;
Vfo_t gVfo={.freq=14552000,.volume=7,.squelch=3};
static bool connected=true;
static uint8_t output[256];static unsigned out;
static void (*background_cb)(bool);
static bool held;
static unsigned lcd_writes,lcd_clears,freq_draws,name_draws;
static bool progress_blocks[10];
static char progress_text[10];
static uint16_t rssi=60;
static RadioState_t radio_state=RADIO_RX;
void ST7735S_FillRect(uint8_t x,uint8_t y,uint8_t width,uint8_t height,uint16_t color){
 (void)color;assert(x+width<=128&&y+height<=128);lcd_writes++;
 if(x==0&&y==0&&width==128&&height==128)lcd_clears++;
 if(y==111){assert(x>=4&&(x-4)%6==0&&width==5&&height==4);progress_blocks[(x-4)/6]=color==COLOR_INFO;}
}
uint8_t UI_PrintString(const char *text,uint8_t x,uint8_t y,uint16_t fg,uint16_t bg,uint8_t scale){
 (void)text;(void)x;(void)fg;(void)bg;(void)scale;lcd_writes++;
 if(y==47)freq_draws++;
 if(y==25)name_draws++;
 if(y==108){assert(x>=70&&x+strlen(text)*6<=124&&strlen(text)<sizeof progress_text);strcpy(progress_text,text);}
 return 0;
}
void UI_TitleBar(const char *left,const char *right){(void)left;(void)right;lcd_writes++;}
char *UI_FormatFreq(char *b,uint32_t freq){return b+sprintf(b,"%u",freq);}
char *APPS_PutInt(char *b,int value){return b+sprintf(b,"%d",value);}
char *TONE_Format(char *b,uint16_t tone){return b+sprintf(b,"%u",tone);}
uint16_t RADIO_Rssi(void){return rssi;}
void RADIO_ProbeBegin(void){}
uint16_t RADIO_ProbeRssi(uint32_t freq,uint16_t settle){(void)freq;(void)settle;return rssi;}
bool CALIB_Present(void){return false;}
bool BT_IsConnected(void){return connected;}
void BT_Init(BT_ReceiveHandler_t receive){(void)receive;}
void BTPAIR_Enter(void){}
void BTPAIR_Leave(void){}
bool BTPAIR_Key(KEY_Code_t key){return key==KEY_5;}
bool BTPAIR_Tick(char *line,bool *big){strcpy(line,"PAIRED, ENCRYPTED");*big=false;return true;}
int BT_AclSend(const uint8_t *p,uint16_t n,bool first){assert(first&&n>=7&&n<=27);assert(p[2]==4&&p[4]==0x1b&&p[5]==10);memcpy(output+out,p+7,n-7);out+=n-7;return 1;}
RadioState_t RADIO_State(void){return radio_state;}
void RADIO_EndTx(void){}
void RADIO_Apply(void){}
void RADIO_ProbeEnd(void){}
void APP_OwnSide(void){}
void APP_Notify(void){}
void APP_HoldSaves(bool on){held=on;}
static Backup stored;
static unsigned writes;
static bool available=true;
static uint32_t read_backup(uint32_t key,void *buffer,uint32_t size){
 if(key!=SAVED_KEY)return 0;
 assert(size==sizeof stored);
 if(!writes)return 0;
 memcpy(buffer,&stored,size);return size;
}
static uint32_t write_backup(uint32_t key,const void *buffer,uint32_t size){
 assert(key==SAVED_KEY&&size==sizeof stored&&size<=APPDATA_MAX);
 memcpy(&stored,buffer,size);writes++;return size;
}
typedef struct { uint16_t size,rev; uint32_t (*load)(uint32_t,void *,uint32_t);
 uint32_t (*save)(uint32_t,const void *,uint32_t); } StoreV1;
static const StoreV1 storage_api={sizeof(StoreV1),1,read_backup,write_backup};
static uint8_t large_saved[4004];
static unsigned large_length,large_writes;
static bool extended_store,fail_large;
static uint32_t large_load(uint32_t key,void *buffer,uint32_t size){
 if(key!=SAVED_FULL_KEY)return read_backup(key,buffer,size);
 unsigned len=large_length<size?large_length:size;memcpy(buffer,large_saved,len);return len;
}
static uint32_t large_save(uint32_t key,const void *buffer,uint32_t size){
 assert(key==SAVED_FULL_KEY&&size<=sizeof large_saved);
 if(fail_large)return 0;
 memcpy(large_saved,buffer,size);large_length=size;large_writes++;return size;
}
static uint32_t large_capacity(void){return 4076;}
static const NearbyStorageV2 storage_v2={sizeof(NearbyStorageV2),2,large_load,large_save,large_capacity};
const void *SYS_Feature(uint16_t id,uint16_t rev){
 return available&&id==SYS_FEATURE_STORE&&rev<=2?(extended_store?(const void *)&storage_v2:(const void *)&storage_api):0;
}
void MON_BtReceive(const uint8_t *p,uint16_t n){(void)p;(void)n;}
uint8_t *SCRATCH_Get(uint32_t *n){*n=sizeof gScratch;return gScratch;}
bool APP_Background(void (*cb)(bool)){background_cb=cb;return true;}
void EXTFLASH_Read(uint32_t address,uint8_t *buffer,uint32_t n){(void)address;memset(buffer,0xff,n);}
static void drain(void){for(int i=0;i<25;i++){gAppsUptimeMs+=10;NEARBY_Tick();}}
static int send(unsigned cmd,const void *data,unsigned n,bool corrupt){uint8_t b[56]={82,83,1,(uint8_t)cmd,7,(uint8_t)n};memcpy(b+6,data,n);uint16_t c=crc(b,n+6);b[n+6]=(uint8_t)c;b[n+7]=(uint8_t)(c>>8);if(corrupt)b[n+7]^=1;out=0;for(unsigned i=0;i<n+8;i++)NEARBY_Receive(b+i,1);drain();return out?output[7]:-1;}
int main(void){
 _Static_assert(offsetof(NearbyInfo_t,units)==48,"old info prefix unchanged");
 assert(crc((const uint8_t *)"123456789",9)==0x29b1);
 NEARBY_Start();assert(NEARBY_Action(NB_OPEN,0));assert(send(1,"",0,false)==0);assert(send(7,"",0,false)==0&&output[8]==15);out=0;
 /* Old clients retain their four-byte settings; units require negotiated v2 settings. */
 uint8_t prefs[5]={40,200,0,12,1};const NearbyInfo_t *settings=NEARBY_Info();
 assert(send(5,prefs,4,false)==0&&settings->units==0);assert(!NEARBY_Action(NB_UNITS,1));
 assert(send(9,prefs,5,false)==0&&settings->units==1);out=0;
 assert(NEARBY_Action(NB_UNITS,0));drain();assert(output[3]==0x12&&output[5]==5&&output[10]==0);assert(settings->units==1);
 prefs[4]=2;assert(send(9,prefs,5,false)==1&&settings->units==1);
 prefs[4]=0;assert(send(9,prefs,5,false)==0&&settings->units==0);
 assert(send(5,prefs,4,false)==0);out=0;assert(NEARBY_Action(NB_LIMIT,40));drain();assert(output[3]==0x11&&output[5]==4);
 assert(NEARBY_Action(NB_OPEN,0));out=0;assert(NEARBY_Action(NB_LIST,0));drain();assert(out==15&&output[3]==0x10);
 const NearbyInfo_t *s=NEARBY_Info();uint8_t begin[3]={(uint8_t)s->query,(uint8_t)(s->query>>8),2};assert(send(2,begin,3,false)==0);
 NearbyRecord_t r={.rx=14694000,.tx=14634000,.tx_tone=885,.score=200,.distance=12,.name="TEST REPEATER"};uint8_t body[39]={begin[0],begin[1],0};memcpy(body+3,&r,36);
 assert(send(3,body,39,true)==-1);assert(s->received==0);
 assert(send(3,body,39,false)==0);assert(s->received==1);
 assert(send(3,body,39,false)==0);assert(s->received==1); /* duplicate after lost ACK */
 assert(send(4,begin,2,false)==1);assert(!s->ready); /* no partial list */
 body[2]=1;r.tx=9000000;memcpy(body+3,&r,36);assert(send(3,body,39,false)==1);
 r.tx=14634000;r.reserved[0]=0x83;memcpy(body+3,&r,36);assert(send(3,body,39,false)==1);
 r.reserved[0]=0x40;memcpy(body+3,&r,36);assert(send(3,body,39,false)==1);
 r.reserved[0]=0xBE;memcpy(body+3,&r,36);assert(send(3,body,39,false)==0);uint8_t badges[20]={begin[0],begin[1],0,2};memcpy(badges+4,"OR/4SBWNWA/2----",16);assert(send(8,badges,20,false)==0);
 assert(send(4,begin,2,false)==0);char badge_text[9];assert(NEARBY_Badge(0,badge_text)&&!strcmp(badge_text,"OR/4SBWN"));assert(s->ready&&s->count==2);assert(NEARBY_Read(1,&r)&&r.reserved[0]==0xBE);
 assert(w->cached&&w->hash==0xbd71729eu);
 NEARBY_RadioTick();assert(writes==1&&stored.count==2);
 assert(send(4,begin,2,false)==0);NEARBY_RadioTick();assert(writes==1);
 assert(send(10,prefs,5,false)==0);
 out=0;assert(NEARBY_Action(NB_LIST,0));drain();
 assert(out==19&&output[5]==11&&!s->ready&&w->cached);
 uint8_t same[]={output[11],output[12],0x9e,0x72,0x71,0xbd};
 assert(!memcmp(output+11,same,6));
 same[0]--;assert(send(11,same,6,false)==1&&!s->ready);same[0]++;
 same[5]^=1;assert(send(11,same,6,false)==1&&!s->ready);same[5]^=1;
 assert(send(11,same,6,false)==0&&s->ready&&s->count==2&&!w->request);
 assert(send(11,same,6,false)==0&&NEARBY_Badge(1,badge_text)&&!strcmp(badge_text,"WA/2----"));
 connected=false;drain();assert(NEARBY_Action(NB_LIST,0)&&s->ready&&NEARBY_Read(0,&r));
 connected=true;assert(send(1,"",0,false)==0);assert(send(9,prefs,5,false)==0);
 out=0;assert(NEARBY_Action(NB_LIST,0));drain();assert(out==15&&output[5]==7);
 connected=false;drain();assert(s->ready);
 connected=true;assert(send(1,"",0,false)==0);assert(send(10,prefs,5,false)==0);
 out=0;assert(NEARBY_Action(NB_REFRESH,0));drain();assert(out==19&&output[10]==1);
 memcpy(same,output+11,6);assert(send(11,same,6,false)==0);
 puts("Cache: exact wire CRC, unchanged, stale and duplicate replies, legacy query, offline and refresh passed");
 NEARBY_RadioTick();assert(writes==1);
 assert(NEARBY_Action(NB_SCAN,0));assert(NEARBY_Next(1,&r));assert(s->selected==1);assert(NEARBY_Skip(0));assert(NEARBY_Next(1,&r));assert(s->selected==0);assert(NEARBY_Skip(0));assert(!NEARBY_Next(1,&r));NEARBY_ClearSkips();assert(NEARBY_Next(1,&r));
 /* Native SKIP TIME values: each timed entry expires, session entries persist. */
 for(unsigned minutes=5;minutes<=15;minutes+=5){
  NEARBY_ClearSkips();assert(NEARBY_Skip(minutes));unsigned skipped=s->selected;
  gAppsUptimeMs+=minutes*60000u;assert(NEARBY_Next(1,&r)&&s->selected!=skipped);
  gAppsUptimeMs+=1000;assert(NEARBY_Next(1,&r)&&s->selected==skipped);
 }
 NEARBY_ClearSkips();assert(!NEARBY_Skip(3));assert(NEARBY_Skip(0));unsigned session=s->selected;
 gAppsUptimeMs+=3600000u;assert(NEARBY_Next(1,&r)&&s->selected!=session);NEARBY_ClearSkips();
 /* Regression: stopping a scan must not erase/redraw a stationary screen.
  * Live RSSI, notices, TX frequency and another selected repeater still update. */
 NEARBY_RadioDraw(true);assert(lcd_clears==1&&freq_draws==1&&name_draws==1);
 NEARBY_RadioKey(KEY_ACT_MENU);assert(!w->running);
 gAppsUptimeMs+=150;NEARBY_RadioDraw(false);
 assert(lcd_clears==1&&freq_draws==1&&name_draws==1);
 unsigned stopped_writes=lcd_writes;
 for(unsigned i=0;i<20;i++){gAppsUptimeMs+=150;NEARBY_RadioDraw(false);}
 assert(lcd_writes==stopped_writes);
 rssi=120;gAppsUptimeMs+=150;NEARBY_RadioDraw(false);
 assert(lcd_writes>stopped_writes&&lcd_clears==1&&freq_draws==1&&name_draws==1);
 notice("SKIPS CLEARED");gAppsUptimeMs+=150;NEARBY_RadioDraw(false);
 assert(!strcmp(w->shown.footer,"SKIPS CLEARED"));
 gAppsUptimeMs+=2100;NEARBY_RadioDraw(false);assert(!strcmp(w->shown.footer,"MENU scan  EXIT back"));
 radio_state=RADIO_TX;gAppsUptimeMs+=150;NEARBY_RadioDraw(false);
 assert(w->shown.freq==gVfo.tx_freq&&freq_draws==2&&lcd_clears==1);
 radio_state=RADIO_RX;gAppsUptimeMs+=150;NEARBY_RadioDraw(false);
 assert(w->shown.freq==gVfo.freq&&freq_draws==3&&lcd_clears==1);
 NEARBY_RadioKey(KEY_ACT_DOWN);gAppsUptimeMs+=150;NEARBY_RadioDraw(false);
 assert(name_draws==2&&lcd_clears==1);
 NEARBY_RadioKey(KEY_ACT_MENU);assert(w->running);
 gAppsUptimeMs+=450;NEARBY_RadioDraw(false);assert(!strcmp(w->shown.footer,"MENU stop  0 skip")&&lcd_clears==1);
 NEARBY_RadioDraw(true);assert(lcd_clears==2); /* explicit uncover/full redraw */
 puts("Display: stopped screen stays unchanged; meter, notices, TX and scan resume repaint only their regions");
 /* Progress follows real list movement between the slower detail repaints. */
 unsigned names_before=name_draws,freqs_before=freq_draws;
 apply_record(0);gAppsUptimeMs+=80;NEARBY_RadioDraw(false);
 assert(!strcmp(progress_text,"1 / 2"));
 for(unsigned i=0;i<10;i++)assert(progress_blocks[i]==(i<5));
 assert(next_record()&&s->selected==1);
 unsigned before_progress=lcd_writes;
 gAppsUptimeMs+=79;NEARBY_RadioDraw(false);assert(lcd_writes==before_progress);
 gAppsUptimeMs++;NEARBY_RadioDraw(false);assert(!strcmp(progress_text,"2 / 2"));
 for(unsigned i=0;i<10;i++)assert(progress_blocks[i]);
 assert(next_record()&&s->selected==0);gAppsUptimeMs+=80;NEARBY_RadioDraw(false);
 assert(!strcmp(progress_text,"1 / 2")&&name_draws==names_before&&freq_draws==freqs_before);
 before_progress=lcd_writes;gAppsUptimeMs+=80;NEARBY_RadioDraw(false);
 assert(lcd_writes==before_progress); /* held position does not animate */
 /* Longest count fits beside the blocks; full repaint restores both rows. */
 w->info.count=100;w->info.selected=99;draw_progress(false);
 assert(!strcmp(progress_text,"100 / 100"));
 w->info.count=2;apply_record(0);NEARBY_RadioDraw(true);
 assert(!strcmp(progress_text,"1 / 2"));
 puts("Progress: 80 ms updates, list wrap, held position and 100 / 100 layout passed");
 connected=false;drain();assert(s->ready&&s->active); /* complete snapshot survives link loss */
 NEARBY_Invalidate();assert(!s->ready&&!s->active);assert(!NEARBY_Read(0,&r));assert(!NEARBY_Action(NB_SCAN,0));
 connected=true;assert(send(1,"",0,false)==0);assert(NEARBY_Action(NB_LIST,0));drain();assert(send(2,begin,3,false)==1); /* stale session */
 assert(send(10,prefs,5,false)==0);
 assert(s->saved&&s->ready&&NEARBY_Action(NB_LIST,0));drain();
 uint8_t empty[]={(uint8_t)s->query,(uint8_t)(s->query>>8),0};
 assert(send(2,empty,3,false)==0&&send(4,empty,2,false)==0&&s->ready&&!s->count);
 out=0;assert(NEARBY_Action(NB_LIST,0));drain();assert(out==19&&w->hash==0);
 memcpy(same,output+11,6);assert(send(11,same,6,false)==0&&s->ready&&!s->count);
 out=0;assert(NEARBY_Action(NB_LIST,0));drain();memcpy(same,output+11,6);
 uint8_t partial[]={same[0],same[1],1};
 assert(send(2,partial,3,false)==0&&!w->cached&&!s->ready);
 assert(send(11,same,6,false)==1&&!s->ready);
 connected=false;drain();connected=true;assert(send(1,"",0,false)==0);
 assert(send(10,prefs,5,false)==0&&out==26&&output[16]==7);
 assert(!held&&gVfo.freq==14552000&&gVfo.volume==7);
 NEARBY_Leave();assert(background_cb);background_cb(false);assert(!gBtRaw.own&&!lease);
 connected=false;NEARBY_Start();drain();
 assert(s->ready&&s->saved&&s->count==2&&NEARBY_Badge(1,badge_text)&&!strcmp(badge_text,"WA/2----"));
 assert(NEARBY_Action(NB_LIST,0)&&s->ready&&s->saved&&NEARBY_Action(NB_SCAN,0));
 NEARBY_RadioTick();assert(writes==1);
 assert(NEARBY_Action(NB_RESTORE,0));connected=true;drain();assert(!s->connected);
 assert(NEARBY_Action(NB_LIST,0)&&s->ready&&s->saved);
 assert(send(1,"",0,false)==0&&send(10,prefs,5,false)==0&&s->connected);
 assert(NEARBY_Action(NB_LIST,0));drain();begin[0]=s->query;begin[1]=s->query>>8;begin[2]=7;
 assert(send(2,begin,3,false)==0);
 for(unsigned index=0;index<7;index++){
  memcpy(body,begin,2);body[2]=index;assert(send(3,body,39,false)==0);
 }
 assert(send(4,begin,2,false)==0);NEARBY_RadioTick();assert(writes==2&&stored.count==5);
 connected=false;drain();assert(s->ready&&s->saved&&s->count==7);
 connected=true;assert(send(1,"",0,false)==0&&send(10,prefs,5,false)==0);
 assert(NEARBY_Action(NB_LIST,0));drain();begin[0]=s->query;begin[1]=s->query>>8;
 assert(send(2,begin,3,false)==0);memcpy(body,begin,2);body[2]=0;
 assert(send(3,body,39,false)==0&&s->received==1&&!s->ready);
 connected=false;drain();NEARBY_RadioTick();
 assert(s->ready&&s->saved&&s->count==5&&writes==2&&!w->request);
 NEARBY_Leave();background_cb(false);NEARBY_Start();
 assert(s->ready&&s->saved&&s->count==5&&NEARBY_Read(4,&r)&&!NEARBY_Read(5,&r));
 NEARBY_Leave();background_cb(false);stored.rows[1].rx=1;NEARBY_Start();assert(!s->ready);
 NEARBY_Leave();background_cb(false);available=false;NEARBY_Start();assert(!s->ready);
 NEARBY_Leave();background_cb(false);
 puts("Backup: 5-row cap, cold boot, live disconnect, reconnect, corrupt/absent store, no duplicate writes passed");
 /* Complete compact snapshots preserve all fields, names and badges. */
 available=true;extended_store=true;writes=0;NEARBY_Start();
 for(unsigned count=1;count<=100;count++){
  w->expected=(uint8_t)count;w->info.ready=true;w->info.count=(uint8_t)count;
  w->info.names=16;w->info.units=1;
  uint8_t expected_cache[4400];
  memset(w->cache,0,sizeof w->cache);
  for(unsigned i=0;i<count;i++){
   NearbyRecord_t record={.rx=14600000+i*100,.tx=14660000+i*100,.rx_tone=885,
    .tx_tone=1000,.score=(uint16_t)(200+i),.distance=(uint16_t)(123+i),.flags=3,.bearing=179};
   for(unsigned j=0;j<16;j++)record.name[j]=(char)(32+(i+j)%95);
   record.reserved[0]=0xBE;
   memcpy(w->cache+i*36u,&record,36);
   for(unsigned j=0;j<8;j++)w->cache[3600+i*8+j]=(uint8_t)(j?32+(i+j)%95:0);
  }
  memcpy(expected_cache,w->cache,sizeof expected_cache);
  w->dirty=true;save_list();assert(!w->dirty&&large_length==4+40*count);
  NEARBY_Leave();background_cb(false);NEARBY_Start();
  assert(s->ready&&s->saved&&s->count==count&&s->names==16&&s->units==1);
  assert(!memcmp(w->cache,expected_cache,count*36));
  assert(!memcmp(w->cache+3600,expected_cache+3600,count*8));
 }
 assert(large_length==4004&&large_writes==100);
 unsigned saved_writes=large_writes;NEARBY_RadioTick();assert(large_writes==saved_writes);
 fail_large=true;w->dirty=true;save_list();assert(w->dirty&&large_writes==saved_writes);
 fail_large=false;save_list();assert(!w->dirty&&large_writes==saved_writes+1);
 /* A truncated snapshot must not replace the existing cache. */
 large_length--;assert(!load_full((const StorageFeature_t *)&storage_v2)&&s->count==100);
 large_length++;large_saved[3]=2;assert(!load_full((const StorageFeature_t *)&storage_v2));
 large_saved[3]=1;
 assert(NEARBY_Action(NB_SCAN,99)&&s->selected==99);NEARBY_RadioKey(KEY_ACT_MENU);
 assert(!w->running&&gVfo.freq==14609900);
 NEARBY_Leave();background_cb(false);
 puts("Full backup: every count 1–100, exact 16-character names/fields/badges, reboot, retry, offline tune and malformed snapshots passed");
 printf("App scratch bytes: %zu\n",sizeof(Work));
 puts("Nearby: fragmented frames, retries, bounds, CRC, partial commit, stale session, offline scan and scratch eviction passed");return 0;
}
