/* Standalone Nearby: no firmware feature extension or channel storage writes.
 * The NUS protocol/cache and temporary radio context belong to this app.
 * Native scan timing / skip algorithms: Open-UV5R-Mini contributors.
 * See LICENSE-Open-UV5R-Mini.md (MIT + Commons Clause + credit condition). */
#include "nearby.h"
#include <stddef.h>
#include "skip.h"
#include "app/scratch.h"
#include "app/btpair.h"
#include "app/monitor.h"
#include "bt/bt.h"
#include "bt/gatt.h"
#include "driver/extflash.h"
#include "store/calib.h"
#include "store/settings.h"
#include "radio/tones.h"

/* Keep only the displayed values, not a framebuffer. Shared scratch, not
 * permanent firmware RAM. An unchanged stopped repeater causes no LCD writes. */
typedef struct {
 uint32_t freq;
 uint16_t tone;
 uint8_t selected,names,count,mode,squelch,tags,bars,position;
 bool valid;
 char footer[22];
} RadioView;
typedef struct {
 uint8_t cache[NEARBY_MAX*44u];
 ScanSkip_t skips;
 NearbyInfo_t info;
 uint8_t wire_rx[56],wire_tx[56],used,queued,sent,expected;
 bool dirty,recover;
 uint32_t last_request,last_byte,pair_started,hash;
 bool cached,conditional,configured;
 bool owned,request,refresh,extended_settings,hello;
 Vfo_t saved;
 bool running,holding,probe,context;
 int8_t direction;
 uint8_t resume,skip_minutes,cal[64];
 uint16_t noise,dwell;
 uint32_t elapsed,quiet,paint,progress_paint,notice_until,awake;
 char notice[22];
 RadioView shown;
 uint8_t backup[4u+NEARBY_MAX*40u]; /* temporary packed snapshot in borrowed scratch */
} Work;
static Work *lease;
/* Receive callbacks may run while another app has the shared static RAM. */
#define w ((Work *)gBtRaw.own)
static ScanSkip_t *skip_state(void){return &w->skips;}
static bool radio_tune(unsigned index,bool scan);
static void radio_restore(void);
/* The public raw ACL API makes one bounded notification, without BT_Send's
 * two-second wait. The standard upstream NUS handles are declared by gatt.h.
 * No data is sent until an authenticated NUS write supplies HELLO. */
static int send_start(const uint8_t *data,unsigned len){
 if(!w->hello||!BT_IsConnected())return -1;
 unsigned n=len>GATT_CHUNK?GATT_CHUNK:len;
 uint8_t packet[27]={(uint8_t)(n+3),0,L2CAP_CID_ATT,0,0x1b,GATT_H_TX,0};
 memcpy(packet+7,data,n);
 int sent=BT_AclSend(packet,(uint16_t)(n+7),true);
 return sent>0?(int)n:sent;
}
static uint16_t crc(const uint8_t *p, unsigned n) {
 uint16_t c=0xffff;
 while(n--) {c^=(uint16_t)*p++<<8;for(unsigned j=0;j<8;j++) c=(uint16_t)((c<<1)^((c&0x8000)?0x1021:0));} return c;
}
static uint16_t u16(const uint8_t *p) {return (uint16_t)(p[0]|p[1]<<8);}
static void message(const char *p) {unsigned n=0;while(p[n]&&n<32){w->info.message[n]=p[n];n++;}w->info.message[n]=0;}
static void frame(uint8_t type,uint8_t seq,const uint8_t *p,unsigned n) {
 if(w->queued || n>48)return;
 w->wire_tx[0]='R';w->wire_tx[1]='S';w->wire_tx[2]=1;w->wire_tx[3]=type;w->wire_tx[4]=seq;w->wire_tx[5]=(uint8_t)n;
 if(n)memcpy(w->wire_tx+6,p,n);
 uint16_t c=crc(w->wire_tx,6+n);w->wire_tx[6+n]=(uint8_t)c;w->wire_tx[7+n]=(uint8_t)(c>>8);w->queued=(uint8_t)(8+n);w->sent=0;
}
static bool band(uint32_t f) {return (f>=14400000u&&f<=14800000u)||(f>=43000000u&&f<=45000000u);}
static bool tone(uint16_t t) {return t<=210u || (t>=600u&&t<=2600u);}
static bool valid(const NearbyRecord_t *r) {
 if(!band(r->rx)||!band(r->tx)||(r->rx<20000000u)!=(r->tx<20000000u)||!tone(r->rx_tone)||!tone(r->tx_tone)||r->flags&~7u||r->bearing>179u||r->reserved[1])return false;
 if(r->reserved[0] && (!(r->reserved[0]&NEARBY_ACTIVITY)||(r->reserved[0]&0x40u)||(r->reserved[0]&3u)==3u))return false;
 for(unsigned i=0;i<16;i++)if(r->name[i] && (r->name[i]<32||r->name[i]>126))return false;
 return true;
}
static uint32_t snapshot_hash(void){
 uint32_t hash=0xffffffffu;
 for(unsigned part=0;part<2;part++){
  const uint8_t *bytes=w->cache+(part?NEARBY_MAX*36u:0u);
  unsigned length=w->expected*(part?8u:36u);
  while(length--){
   hash^=*bytes++;
   for(unsigned bit=0;bit<8;bit++)hash=(hash>>1)^((0u-(hash&1u))&0xedb88320u);
  }
 }
 return ~hash;
}
static void publish(void){
 w->request=false;w->cached=true;w->info.ready=true;w->info.loading=false;
 w->info.count=w->info.received=w->expected;
 if(w->info.selected>=w->expected)w->info.selected=0;
 message(w->expected?"Nearby list ready":"No matching repeaters");
}
#define SAVED_KEY 0x52530105u
#define SAVED_MAX 5u
typedef struct {
 NearbyRecord_t rows[SAVED_MAX];
 uint8_t badges[SAVED_MAX*8u];
 uint8_t count,names,units;
} Backup;
_Static_assert(sizeof(Backup)<=APPDATA_MAX,"offline backup exceeds app storage");
static const StorageFeature_t *storage(void){
 const StorageFeature_t *store=SYS_Feature(SYS_FEATURE_STORE,1);
 return store&&store->size>=offsetof(StorageFeature_t,save)+sizeof store->save?store:0;
}
#define SAVED_FULL_KEY 0x52530264u
/* Revision 2's appended member, also when the builder supplies older headers. */
typedef struct {
 uint16_t size,rev;
 uint32_t (*load)(uint32_t,void *,uint32_t);
 uint32_t (*save)(uint32_t,const void *,uint32_t);
 uint32_t (*capacity)(void);
} NearbyStorageV2;
static unsigned store_capacity(const StorageFeature_t *store){
 const NearbyStorageV2 *v2=(const NearbyStorageV2 *)store;
 return store->rev>=2&&store->size>=sizeof *v2?v2->capacity():256u;
}
/* Eight ASCII characters fit exactly in seven bytes. Names contain 16 and
 * badges eight, including zero padding. Every accepted character is 7-bit. */
static void pack_text(uint8_t *out,const uint8_t *in,unsigned n){
 unsigned bits=0,acc=0;
 for(unsigned i=0;i<n;i++){
  acc|=(unsigned)in[i]<<bits;bits+=7;
  if(bits>=8){*out++=(uint8_t)acc;acc>>=8;bits-=8;}
 }
}
static void unpack_text(uint8_t *out,const uint8_t *in,unsigned n){
 unsigned bits=0,acc=0;
 for(unsigned i=0;i<n;i++){
  if(bits<7){acc|=(unsigned)*in++<<bits;bits+=8;}
  out[i]=(uint8_t)(acc&127u);acc>>=7;bits-=7;
 }
}
static void unpack_record(NearbyRecord_t *r,const uint8_t *p){
 memcpy(r,p,18);unpack_text((uint8_t *)r->name,p+18,16);
 r->reserved[0]=p[32];r->reserved[1]=0;
}
static bool load_full(const StorageFeature_t *store){
 unsigned len=store->load(SAVED_FULL_KEY,w->backup,sizeof w->backup);
 uint8_t *b=w->backup;unsigned count=b[0];
 if(len<4||b[3]!=1||!count||count>NEARBY_MAX||len!=4u+count*40u||
    b[2]>1||(b[1]!=12&&b[1]!=16))return false;
 /* Validate everything before replacing the live cache. */
 for(unsigned i=0;i<count;i++){
  NearbyRecord_t r;uint8_t badge[8];const uint8_t *p=b+4+i*40u;
  unpack_record(&r,p);if(!valid(&r))return false;
  unpack_text(badge,p+33,8);
  for(unsigned j=0;j<8;j++)if(badge[j]&&(badge[j]<32||badge[j]>126))return false;
 }
 for(unsigned i=0;i<count;i++){
  NearbyRecord_t r;const uint8_t *p=b+4+i*40u;unpack_record(&r,p);
  memcpy(w->cache+i*36u,&r,36);
  unpack_text(w->cache+NEARBY_MAX*36u+i*8u,p+33,8);
 }
 w->expected=(uint8_t)count;w->info.names=b[1];w->info.units=b[2];
 w->hash=snapshot_hash();w->info.saved=true;publish();return true;
}
static void save_list(void){
 const StorageFeature_t *store=storage();
 if(!store){w->dirty=false;return;}
 unsigned length=4u+w->expected*40u;
 if(store->rev>=2&&store_capacity(store)>=length){
  uint8_t *b=w->backup;b[0]=w->expected;b[1]=w->info.names;b[2]=w->info.units;b[3]=1;
  for(unsigned i=0;i<w->expected;i++){
   const uint8_t *r=w->cache+i*36u;uint8_t *p=b+4+i*40u;
   memcpy(p,r,18);pack_text(p+18,r+18,16);p[32]=r[34];
   pack_text(p+33,w->cache+NEARBY_MAX*36u+i*8u,8);
  }
  w->dirty=store->save(SAVED_FULL_KEY,b,length)!=length;
  w->last_request=gAppsUptimeMs;return;
 }
 Backup backup={0};
 backup.count=w->expected>SAVED_MAX?SAVED_MAX:w->expected;
 backup.names=w->info.names;backup.units=w->info.units;
 memcpy(backup.rows,w->cache,backup.count*36u);
 memcpy(backup.badges,w->cache+NEARBY_MAX*36u,backup.count*8u);
 w->dirty=store->save(SAVED_KEY,&backup,sizeof backup)!=sizeof backup;
 w->last_request=gAppsUptimeMs;
}
static bool load_list(void){
 const StorageFeature_t *store=storage();
 Backup backup;
 if(store&&load_full(store))return true;
 if(!store||store->load(SAVED_KEY,&backup,sizeof backup)!=sizeof backup||
    !backup.count||backup.count>SAVED_MAX||backup.units>1||(backup.names!=12&&backup.names!=16))return false;
 for(unsigned index=0;index<backup.count;index++)if(!valid(&backup.rows[index]))return false;
 for(unsigned index=0;index<backup.count*8u;index++){
  uint8_t ch=backup.badges[index];
  if(ch&&(ch<32||ch>126))return false;
 }
 memcpy(w->cache,backup.rows,backup.count*36u);
 memcpy(w->cache+NEARBY_MAX*36u,backup.badges,backup.count*8u);
 w->expected=backup.count;w->info.names=backup.names;w->info.units=backup.units;
 w->hash=snapshot_hash();w->info.saved=true;publish();
 return true;
}
static void receive_frame(void) {
 uint8_t cmd=w->wire_rx[3],seq=w->wire_rx[4],n=w->wire_rx[5],status=1;const uint8_t *p=w->wire_rx+6;
 if(!w->hello&&(cmd!=1||n))return;
 if(cmd==7 && n==0){uint8_t caps[3]={cmd,0,15};frame(0x80,seq,caps,3);return;}
 if(cmd==1 && n==0) {w->hello=true;w->configured=w->conditional=false;status=0; message("Phone connected"); w->last_request=0;}
 else if(cmd==11 && n==6 && w->conditional && w->cached && w->owned &&
         u16(p)==w->info.query && u16(p+2)==(uint16_t)w->hash && u16(p+4)==w->hash>>16){
  if(w->request){w->info.saved=false;publish();}
  status=0;
 }
 else if(cmd==2 && n==3 && w->owned && (w->request||w->info.loading) && !w->info.active && u16(p)==w->info.query && p[2]<=w->info.limit) {
  w->cached=w->dirty=w->info.saved=false;w->expected=p[2];memset(w->cache+NEARBY_MAX*36u,0,NEARBY_MAX*8u);w->info.count=0;w->info.ready=false;w->info.received=0;w->info.loading=true;status=0;w->request=false;message("Loading nearby list");
 } else if(cmd==3 && n==39 && w->owned && w->info.loading && u16(p)==w->info.query && p[2]<w->expected) {
  NearbyRecord_t r;memcpy(&r,p+3,sizeof r);
  if(valid(&r) && (p[2]==w->info.received || (w->info.received && p[2]==w->info.received-1u))) {
   if(p[2]==w->info.received){memcpy(w->cache+36u*p[2],&r,36);w->info.received++;}status=0;
  }
 } else if(cmd==8 && n>=12 && w->owned && w->info.loading && u16(p)==w->info.query && p[3]>=1 && p[3]<=5 && n==4u+p[3]*8u && p[2]+p[3]<=w->info.received) {
  bool ok=true;for(unsigned i=4;i<n;i++)if(p[i]&&(p[i]<32||p[i]>126))ok=false;
  if(ok){memcpy(w->cache+NEARBY_MAX*36u+p[2]*8u,p+4,n-4);status=0;}
 } else if(cmd==4 && n==2 && w->owned && u16(p)==w->info.query && w->info.received==w->expected && (w->info.loading||w->info.ready)) {
  if(w->info.loading){w->hash=snapshot_hash();publish();w->dirty=true;w->last_request=0;}status=0;
 } else if(((cmd==5 && n==4)||((cmd==9||cmd==10) && n==5 && p[4]<=1)) && p[0]>=1&&p[0]<=100&&u16(p+1)<=10000 && (p[3]==12||p[3]==16)) {
  w->info.limit=p[0];w->info.minimum=u16(p+1);w->info.names=p[3];
  w->configured=true;w->conditional=cmd==10;w->extended_settings=cmd!=5;w->info.units=w->extended_settings?p[4]:0;

  status=0;message("Settings saved");
 } else if(cmd==6 && n && n<=32) {
  for(unsigned i=0;i<n;i++){w->info.message[i]=p[i]>=32&&p[i]<127?(char)p[i]:'?';}
  w->info.message[n]=0;status=0;
 }
 uint8_t reply[3]={cmd,status,16};

 frame(0x80,seq,reply,3);
}
bool NEARBY_Receiving(void){return w->used!=0;}
void NEARBY_Receive(const uint8_t *p,uint16_t n) {
 if(!w||!w->info.enabled)return;
 if(!w->used&&n&&p[0]!='R'){MON_BtReceive(p,n);return;}
 while(n--){uint8_t b=*p++;if(w->used&&gAppsUptimeMs-w->last_byte>1500u)w->used=0;w->last_byte=gAppsUptimeMs;
  if(!w->used&&b!='R')continue;
  if(w->used==1&&b!='S'){w->used=b=='R'?1:0;continue;}
  w->wire_rx[w->used++]=b;
  if(w->used==3&&b!=1){w->used=0;continue;}
  if(w->used==6&&b>48){w->used=0;continue;}
  if(w->used>=8&&w->used==8u+w->wire_rx[5]){if(crc(w->wire_rx,w->used-2)==u16(w->wire_rx+w->used-2)&&!w->queued)receive_frame();w->used=0;}
 }
}
const NearbyInfo_t *NEARBY_Info(void){return &w->info;}
bool NEARBY_Read(unsigned i,NearbyRecord_t *out){if(!w->owned||!w->info.ready||i>=w->info.count||!out)return false;memcpy(out,w->cache+i*36u,36);return true;}
bool NEARBY_Badge(unsigned i,char out[9]){if(!w->owned||!w->info.ready||i>=w->info.count||!out)return false;memcpy(out,w->cache+NEARBY_MAX*36u+i*8u,8);out[8]=0;return out[0]!=0;}
void NEARBY_End(void){w->info.active=false;}
void NEARBY_Invalidate(void){if(w->info.active)radio_restore();w->owned=w->cached=w->dirty=w->info.saved=false;w->info.ready=w->info.loading=false;w->info.count=w->info.received=0;w->request=false;}
void NEARBY_ClearSkips(void){if(w->owned)NB_SKIP_Clear(skip_state(),gAppsUptimeMs);}
bool NEARBY_Skip(unsigned minutes){return w->owned&&w->info.active&&NB_SKIP_Channel(skip_state(),w->info.selected,minutes,gAppsUptimeMs);}
bool NEARBY_Next(int dir,NearbyRecord_t *r){
 if(!w->owned||!w->info.active||!w->info.count)return false;
 NB_SKIP_Tick(skip_state(),gAppsUptimeMs);
 for(unsigned n=0;n<w->info.count;n++){w->info.selected=(uint8_t)((w->info.selected+w->info.count+(dir<0?-1:1))%w->info.count);if(!(skip_state()->map[w->info.selected/8]>>(w->info.selected%8)&1u))return NEARBY_Read(w->info.selected,r);}return false;
}
bool NEARBY_Action(unsigned op,unsigned value){
 if(op==NB_OPEN){if(!w->info.enabled){w->info.limit=40;w->info.minimum=200;w->info.names=12;}w->info.enabled=true;
 w->info.max_names=16;
 gMonBt=1;
 w->pair_started=gAppsUptimeMs;BTPAIR_Enter();BTPAIR_Key(KEY_5);message("Connect RS-NearRepeater");return true;}
 if(op==NB_RESTORE){radio_restore();w->info.active=false;return true;}
 if(op==NB_SCAN||op==NB_TUNE){if(!w->info.ready||!w->info.count||value>=w->info.count||RADIO_State()==RADIO_TX)return false;w->info.selected=(uint8_t)value;if(!radio_tune(value,op==NB_SCAN))return false;w->info.active=true;NEARBY_ClearSkips();return true;}
 if(op==NB_LIST||op==NB_REFRESH){
  if(RADIO_State()==RADIO_TX)return false;
  radio_restore();w->owned=true;NEARBY_ClearSkips();
  w->info.count=w->info.received=0;w->info.ready=false;w->info.loading=false;w->info.query++;if(!w->info.query)w->info.query++;
  w->request=true;w->refresh=op==NB_REFRESH;w->last_request=0;
  if(!w->refresh&&(!BT_IsConnected()||!w->hello||!w->configured)){
   if(w->cached){publish();w->info.saved=true;}
   else if(!load_list())message("Connect phone first");
  }
  else message(w->cached?"Checking cache":"Waiting for phone/GPS");
  return true;
 }
 if(op==NB_LIMIT||op==NB_MINIMUM||op==NB_NAMES||op==NB_UNITS){
  if(op==NB_UNITS&&!w->extended_settings){message("Update phone app for units");return false;}
  if(!BT_IsConnected()||!w->hello||w->queued)return false;
  uint8_t p[5]={w->info.limit,(uint8_t)w->info.minimum,(uint8_t)(w->info.minimum>>8),w->info.names,w->info.units};
  if(op==NB_LIMIT){if(!value||value>100)return false;p[0]=(uint8_t)value;}
  if(op==NB_MINIMUM){if(value>10000)return false;p[1]=(uint8_t)value;p[2]=(uint8_t)(value>>8);}
  if(op==NB_NAMES){if((value!=12&&value!=16)||value>w->info.max_names)return false;p[3]=(uint8_t)value;}
  if(op==NB_UNITS){if(value>1)return false;p[4]=(uint8_t)value;}
  frame(w->extended_settings?0x12:0x11,0,p,w->extended_settings?5:4);message("Saving settings...");return true;
 }
 return false;
}
void NEARBY_Tick(void){
 BT_Init(NEARBY_Receive);
 if(!w||!w->info.enabled)return;
 char pair[22];bool big;BTPAIR_Tick(pair,&big);
 /* The general firmware pairing timer also runs for third-party apps. Start
  * our bounded window through the public pairing UI API each tick; Enter resets
  * only its window, never the in-progress SMP exchange or saved phone keys. */
 if(gAppsUptimeMs-w->pair_started<120000u){
  if(!(pair[0]=='P'&&pair[4]=='E'&&pair[5]=='D')){BTPAIR_Enter();BTPAIR_Key(KEY_5);}
 }else BTPAIR_Leave();
 bool connected=BT_IsConnected();
 if(!connected){
  w->queued=w->sent=w->used=0;w->hello=w->configured=false;
  if(w->info.connected||w->info.loading){
   if(w->cached&&w->request&&!w->refresh)publish();
   if(w->info.loading)w->recover=w->request=true;
   w->info.loading=false;w->last_request=0;
   if(w->info.ready)w->info.saved=true;
   message(w->info.ready?"Offline cached list":"Phone disconnected");
  }
 }
 w->info.connected=connected&&w->hello&&w->configured;
 if(!connected)return;
 if(w->queued&&w->hello){int n=send_start(w->wire_tx+w->sent,(uint16_t)(w->queued-w->sent));if(n>0){w->sent+=(uint8_t)n;if(w->sent==w->queued)w->queued=w->sent=0;}return;}
 if(w->hello&&w->configured&&w->request&&(!w->last_request||gAppsUptimeMs-w->last_request>5000u)){
  uint8_t p[11]={w->info.limit,(uint8_t)w->info.minimum,(uint8_t)(w->info.minimum>>8),w->info.names,w->refresh,(uint8_t)w->info.query,(uint8_t)(w->info.query>>8)};
  if(w->conditional&&w->cached)memcpy(p+7,&w->hash,4);
  frame(0x10,0,p,w->conditional&&w->cached?11:7);w->last_request=gAppsUptimeMs;
 }
}

static void claim_ptt(bool block){
 const InputFeature_t *i=SYS_Feature(SYS_FEATURE_INPUT,INPUT_FEATURE_REV);
 if(i&&i->size>=sizeof *i){if(block)i->claim(INPUT_PTT);else i->release(INPUT_PTT);}
}
/* Read the documented saved settings records. Never write the user's channel,
 * settings or calibration flash. CRC covers the stock slot before using it. */
static void scan_settings(void){
 uint8_t bits[6],r[96];unsigned slot=0;
 w->resume=1;w->skip_minutes=0;
 EXTFLASH_Read(SETTINGS_SET_HDR,bits,sizeof bits);
 while(slot<=SETTINGS_SET_MAX&&!(bits[slot/8]&(1u<<(slot%8))))slot++;
 if(slot<=SETTINGS_SET_MAX){
  EXTFLASH_Read(SETTINGS_SET_LOG+slot*SETTINGS_SET_SLOT,r,sizeof r);
  uint16_t c=0;for(unsigned i=0;i<94;i++){c^=(uint16_t)r[i]<<8;for(unsigned j=0;j<8;j++)c=(uint16_t)((c<<1)^((c&0x8000)?0x1021:0));}
  if(c==u16(r+94)&&r[SET_SCAN_MODE]<=2)w->resume=r[SET_SCAN_MODE];
 }
 EXTFLASH_Read(STORE_LO+8u*32u+27u,r,2);
 if(r[1]=='T'&&r[0]<=3)w->skip_minutes=r[0]*5u;
 EXTFLASH_Read(CALIB_ADDR+0xc0,w->cal,sizeof w->cal);
}
static void apply_record(unsigned index){
 NearbyRecord_t r;if(!NEARBY_Read(index,&r))return;
 w->info.selected=(uint8_t)index;
 gVfo.freq=r.rx;gVfo.tx_freq=r.tx;gVfo.rx_tone=r.rx_tone;gVfo.tx_tone=r.tx_tone;
 gVfo.narrow=(r.flags&1)!=0;gVfo.mod=MOD_FM;gVfo.wfm=false;gVfo.rx_only=false;gVfo.ptt_id=0;
}
static void notice(const char *text){Put(w->notice,text);w->notice_until=gAppsUptimeMs+2000;}
static void probe_end(void){if(w->probe){w->probe=false;RADIO_ProbeEnd();}}
static void radio_restore(void){
 if(!w||!w->context)return;
 /* An exit during a voice tail must stop TX before restoring the old VFO. */
 if(RADIO_State()==RADIO_TX)RADIO_EndTx();
 probe_end();uint8_t volume=gVfo.volume;gVfo=w->saved;gVfo.volume=volume;
 RADIO_Apply();APP_HoldSaves(false);w->context=false;w->running=false;w->info.active=false;
 claim_ptt(true);
}
static bool radio_tune(unsigned index,bool scan){
 if(!w||!w->info.ready||index>=w->info.count||RADIO_State()==RADIO_TX)return false;
 if(!w->context){APP_OwnSide();w->saved=gVfo;APP_HoldSaves(true);w->context=true;scan_settings();}
 probe_end();apply_record(index);RADIO_Apply();
 w->info.active=true;w->running=scan;w->holding=false;w->direction=1;
 w->elapsed=w->quiet=0;w->dwell=60;w->noise=0;w->shown.valid=false;
 claim_ptt(false);return true;
}
/* The same calibrated squelch and rolling noise threshold as native fast scan,
 * limited to the two supported FM repeater bands. Calibration is read-only. */
static bool probe_hit(void){
 unsigned sq=gVfo.squelch?gVfo.squelch:1;
 int open=66+10*(int)sq;
 if(CALIB_Present()&&(int)w->cal[9]-(int)w->cal[1]>=16){
  unsigned mhz=gVfo.freq/100000u;
  unsigned offset=mhz>=400?0x20+(mhz-400)/10:0x30+(mhz-130)/5;
  open=(int)w->cal[sq]-(int)w->cal[offset];if(open<0)open=0;
 }
 unsigned level=RADIO_ProbeRssi(gVfo.freq,3200),noise=w->noise/8u;
 w->noise=w->noise?(uint16_t)(w->noise-noise+level):(uint16_t)(level*8u);
 return !gVfo.squelch||((int)level+4>=open&&(!noise||level>=noise+8u||(int)level>=open+24));
}
static bool next_record(void){
 NearbyRecord_t r;
 if(!NEARBY_Next(w->direction,&r)){w->running=false;probe_end();notice("ALL REPEATERS SKIPPED");return false;}
 apply_record(w->info.selected);return true;
}
static void hop(void){
 if(!w->probe){RADIO_ProbeBegin();w->probe=true;}
 for(unsigned i=0;i<4;i++){
  if(!next_record())return;
  if(probe_hit()){
   probe_end();w->elapsed=w->quiet=0;w->holding=false;w->dwell=300;return;
  }
 }

}
void NEARBY_RadioTick(void){
 if(!w)return;
 if(w->recover){
  w->recover=false;
  if(w->request&&!w->refresh&&!w->info.connected&&!w->cached)load_list();
 }
 if(w->dirty&&w->info.ready&&(!w->last_request||gAppsUptimeMs-w->last_request>=6000u)&&RADIO_State()==RADIO_RX)save_list();
 if(!w->info.active)return;
 /* Native scan keeps the display awake. APP_Notify is the public wake API;
  * suppress its announcement blink while retaining normal RX/TX indicators. */
 if(w->running&&gAppsUptimeMs-w->awake>=1000u){APP_Notify();w->awake=gAppsUptimeMs;}
 if(w->awake&&gAppsUptimeMs-w->awake<650u){
  const LightFeature_t *light=SYS_Feature(SYS_FEATURE_LIGHT,LIGHT_FEATURE_REV);
  if(light&&light->size>=sizeof *light)light->led(RADIO_State()==RADIO_TX,RADIO_State()==RADIO_RX_OPEN);
 }
 if(RADIO_State()==RADIO_TX){w->running=false;w->holding=false;w->probe=false;return;}
 NB_SKIP_Tick(&w->skips,gAppsUptimeMs);
 if(!w->running)return;
 if(w->probe){hop();return;}
 w->elapsed+=APP_TICK_MS;
 bool open=RADIO_State()==RADIO_RX_OPEN;
 if(!w->holding){
  if(open){if(w->resume==2){w->running=false;return;}w->holding=true;w->elapsed=w->quiet=0;}
  else if(w->elapsed>=w->dwell){w->elapsed=0;hop();}
 }else{
  w->quiet=open?0:w->quiet+APP_TICK_MS;
  if(w->quiet>=2000||(w->resume==0&&w->elapsed>=5000)){w->holding=false;w->elapsed=0;hop();}
 }
}
void NEARBY_RadioKey(KEY_Code_t key){
 if(!w||!w->info.active||RADIO_State()==RADIO_TX)return;
 if(key==KEY_ACT_MENU){
  w->running=!w->running;w->holding=false;w->elapsed=0;w->dwell=60;
  if(!w->running)probe_end();
 }else if(key==KEY_0){
  if(NEARBY_Skip(w->skip_minutes)){w->holding=false;w->elapsed=0;if(w->running)hop();else if(next_record())RADIO_Apply();notice("REPEATER SKIPPED");}
  else notice("SKIP LIST FULL");
 }else if(key==KEY_1){NEARBY_ClearSkips();notice("SKIPS CLEARED");}
 else if(key==KEY_ACT_UP||key==KEY_ACT_DOWN){
  w->direction=key==KEY_ACT_UP?-1:1;w->holding=false;w->elapsed=0;
  if(w->running)hop();else if(next_record())RADIO_Apply();
 }

}
/* List position, rather than a timer animation: wraps and direction changes
 * follow the scanner, and a held signal leaves progress stationary. */
static void draw_progress(bool full){
 RadioView *v=&w->shown;
 unsigned position=w->info.selected+1u,count=w->info.count;
 unsigned blocks=count?(position*10u+count-1u)/count:0;
 unsigned previous=v->count?(v->position*10u+v->count-1u)/v->count:0;
 for(unsigned i=0;i<10;i++)if(full||(i<blocks)!=(i<previous))
  ST7735S_FillRect((uint8_t)(4+6*i),111,5,4,i<blocks?COLOR_INFO:COLOR_BAR);
 if(full||position!=v->position||count!=v->count){
  char b[10];char *end=PutInt(Put(PutInt(b,position)," / "),count);
  if(!full)ST7735S_FillRect(70,108,54,8,COLOR_BG);
  UI_PrintString(b,(uint8_t)(124-(end-b)*6),108,COLOR_INFO,COLOR_BG,1);
 }
 v->position=(uint8_t)position;v->count=(uint8_t)count;
 w->progress_paint=gAppsUptimeMs;
}
void NEARBY_RadioDraw(bool full){
 if(!w||!w->info.active)return;
 full|=!w->shown.valid;
 if(!full&&gAppsUptimeMs-w->paint<(w->running?400u:120u)){
  if(w->running&&gAppsUptimeMs-w->progress_paint>=80u)draw_progress(false);
  return;
 }
 w->paint=gAppsUptimeMs;
 char b[40],n[17];NearbyRecord_t r;if(!NEARBY_Read(w->info.selected,&r))return;
 RadioView *v=&w->shown;
 full|=!v->valid;
 uint8_t mode=w->running?1:RADIO_State()==RADIO_TX?2:0;
 const char *status=mode==1?"SCAN":mode==2?"TX":"RX";
 uint32_t freq=mode==2?gVfo.tx_freq:gVfo.freq;
 uint8_t tags=(gVfo.narrow?1u:0u)|(gVfo.power==POWER_HIGH?2u:0u)|(w->info.saved?4u:0u)|(w->info.connected?8u:0u);
 if(full)Clear("NEAR RPTRS",status);
 else if(mode!=v->mode)UI_TitleBar("NEAR RPTRS",status);
 if(full||v->selected!=w->info.selected||v->names!=w->info.names){
  if(!full)ST7735S_FillRect(4,25,120,8,COLOR_BG);
  memcpy(n,r.name,w->info.names);n[w->info.names]=0;
  UI_PrintString(n,4,25,COLOR_TEXT,COLOR_BG,1);
 }
 if(full||((v->tags^tags)&12u)){
  if(!full)ST7735S_FillRect(4,36,120,8,COLOR_BG);
  if(tags&4u)UI_PrintString(w->info.connected?"SAVED LIST":"OFFLINE - SAVED LIST",4,36,COLOR_WARN,COLOR_BG,1);
 }
 if(full||v->freq!=freq){
  if(!full)ST7735S_FillRect(4,47,120,16,COLOR_BG);
  UI_FormatFreq(b,freq);UI_PrintString(b,4,47,COLOR_TEXT,COLOR_BG,2);
 }
 if(full||v->squelch!=gVfo.squelch||v->tags!=tags){
  if(!full)ST7735S_FillRect(4,74,124,8,COLOR_BG);
  PutInt(Put(b,"SQ "),gVfo.squelch);UI_PrintString(b,4,74,COLOR_DIM,COLOR_BG,1);
  UI_PrintString(gVfo.narrow?"FM N":"FM W",49,74,COLOR_DIM,COLOR_BG,1);
  UI_PrintString(gVfo.power==POWER_HIGH?"HIGH":"LOW",99,74,COLOR_DIM,COLOR_BG,1);
 }
 if(full||v->tone!=r.tx_tone){
  if(!full)ST7735S_FillRect(4,87,78,8,COLOR_BG);
  TONE_Format(b,r.tx_tone);UI_PrintString(b,4,87,COLOR_INFO,COLOR_BG,1);
 }
 unsigned rssi=RADIO_Rssi();
 unsigned bars=w->probe?0:rssi>140?7:rssi<56?0:(rssi-56)/12;
 for(unsigned i=0;i<7;i++)if(full||(i<bars)!=(i<v->bars))
  ST7735S_FillRect((uint8_t)(5+17*i),103,14,5,i<bars?COLOR_RX:COLOR_BAR);
 draw_progress(full);
 if(full)ST7735S_FillRect(0,117,128,1,COLOR_BAR);
 const char *bottom=w->running?"MENU stop  0 skip":"MENU scan  EXIT back";
 if((int32_t)(w->notice_until-gAppsUptimeMs)>0)bottom=w->notice;
 unsigned same=0;while(bottom[same]&&bottom[same]==v->footer[same])same++;
 if(full||bottom[same]!=v->footer[same]){
  if(!full)ST7735S_FillRect(4,120,124,8,COLOR_BG);
  UI_PrintString(bottom,4,120,RGB565(255,255,255),COLOR_BG,1);
  Put(v->footer,bottom);
 }
 v->freq=freq;v->tone=r.tx_tone;v->selected=w->info.selected;v->names=w->info.names;
 v->mode=mode;v->squelch=gVfo.squelch;v->tags=tags;v->bars=(uint8_t)bars;v->valid=true;
}
static void background(bool run){
 if(!lease)return;
 if(!run){if(gBtRaw.own==lease){gBtRaw.own=0;BT_Init(gMonBt?MON_BtReceive:0);}lease=0;return;}
 if(gBtRaw.own!=lease)return;
 NEARBY_Tick();
}
void NEARBY_Start(void){
 if(!lease){uint32_t len;uint8_t *mem=SCRATCH_Get(&len);if(len<sizeof(Work))return;
  /* A fresh lease needs the phone preferences again. A bonded phone reconnects
   * automatically; do not leave an old Android handshake attached to new RAM. */
  if(BT_IsConnected())BT_Init(0);
  lease=(Work *)mem;memset(lease,0,sizeof *lease);}
 gBtRaw.own=lease;w->info.enabled=true;w->owned=true;
 if(!w->info.limit){w->info.limit=40;w->info.minimum=200;w->info.names=12;w->info.max_names=16;load_list();}
 gMonBt=1;BT_Init(NEARBY_Receive);
}
void NEARBY_Leave(void){
 if(!w)return;
 radio_restore();
 /* Retain the link/cache with the documented scratch/background lease. The
  * system cancels it when another app needs Bluetooth or scratch RAM. */
 if(!APP_Background(background)){gBtRaw.own=0;BT_Init(MON_BtReceive);lease=0;}
}
