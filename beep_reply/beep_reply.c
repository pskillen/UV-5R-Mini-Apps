/* BEEP REPLY v1.9: T9 auto-advance after 1000 ms.
 * Experimental RF app; test with a dummy load.
 * Vibe coded by Rostislav Persion 2026
 */
#include "app/userapp.h"
#define APP_VERSION "1.9"
#define DOT_MS 100u
#define RF_TONE_2100 20u
#define RX_MIN_MS 150u
#define MAX_CALL 12u
#define T9_TIMEOUT_MS 1000u
typedef enum { IDLE, RX_STARTED, WAIT_REPLY, TX_LEAD, TX_MORSE } Phase;
static Phase phase;
static uint32_t stamp, call_start, last_t9_ms, shown_freq;
static uint16_t delay_ms;
static bool redraw, editing, tone_on;
static const char *message;
static char callsign[MAX_CALL+1];
static unsigned call_len, prev_digit, tap, char_pos, element_pos;
static const char *groups[10]={"0","1","ABC2","DEF3","GHI4","JKL5","MNO6","PQRS7","TUV8","WXYZ9"};
static const char *morse[36]={
 ".-","-...","-.-.","-..",".","..-.","--.","....","..",".---",
 "-.-",".-..","--","-.","---",".--.","--.-",".-.","...","-",
 "..-","...-",".--","-..-","-.--","--..",
 "-----",".----","..---","...--","....-",".....","-....","--...","---..","----."
};
static const char *code_for(char c) {
    if(c>='A'&&c<='Z') return morse[c-'A'];
    if(c>='0'&&c<='9') return morse[26+c-'0'];
    return "";
}
static void tone(bool on) {
    if(tone_on!=on) { (void)RADIO_TxTone(RF_TONE_2100,on); tone_on=on; }
}
static void stop_tx(void) {
    tone(false);
    if(phase==TX_LEAD||phase==TX_MORSE) RADIO_EndTx();
}
static void listen(const char *msg) {
    stop_tx(); phase=IDLE; message=msg; redraw=true;
}
static void next_element(uint32_t now) {
    while(char_pos<call_len) {
        const char *code=code_for(callsign[char_pos]);
        if(code[element_pos]) { tone(true); stamp=now; return; }
        ++char_pos; element_pos=0;
    }
    listen("SENT - LISTENING");
}
static void begin_tx(void) {
    if(!call_len||RADIO_Carrier()) { phase=IDLE; message="NO CALL / BUSY"; redraw=true; return; }
    if(RADIO_State()==RADIO_TX||!APP_TuneFreq(APP_Vfo()->freq)) {
        phase=IDLE; message="TX NOT READY"; redraw=true; return;
    }
    if(!RADIO_StartTx()) { phase=IDLE; message="TX REFUSED"; redraw=true; return; }
    tone_on=false; char_pos=element_pos=0;
    phase=TX_LEAD; stamp=gAppsUptimeMs;
    message="TX CALLSIGN"; redraw=true;
}
static void enter(void) {
    unsigned i;
    for(i=0;i<=MAX_CALL;++i) callsign[i]=0;
    call_len=0; prev_digit=10; tap=0; last_t9_ms=0;
    delay_ms=1000; phase=IDLE; stamp=call_start=0;
    shown_freq=APP_Vfo()->freq;
    editing=true; tone_on=false; message="ENTER CALLSIGN"; redraw=true;
}
static void leave(void) { stop_tx(); }
static void digit(unsigned d) {
    uint32_t now=gAppsUptimeMs;
    unsigned n=0; const char *g=groups[d];
    while(g[n]) ++n;
    /* One second without another press commits the current character. */
    if(prev_digit!=10 && (uint32_t)(now-last_t9_ms)>=T9_TIMEOUT_MS)
        prev_digit=10;
    if(prev_digit==d && call_len) {
        tap=(tap+1)%n; callsign[call_len-1]=g[tap];
    } else if(call_len<MAX_CALL) {
        tap=0; callsign[call_len++]=g[0]; callsign[call_len]=0;
    }
    prev_digit=d; last_t9_ms=now; redraw=true;
}
static AppsResult_t key(KEY_Code_t k) {
    if(k==KEY_ACT_EXIT) {
        if(editing) { editing=false; message="LISTENING"; redraw=true; return APPS_STAY; }
        stop_tx(); return APPS_EXIT;
    }
    /* Asterisk deletes the last entered callsign character. */
    if(editing && k==KEY_STAR) {
        if(call_len>0) {
            --call_len;
            callsign[call_len]='\0';
        }
        prev_digit=10;
        tap=0;
        last_t9_ms=0;
        redraw=true;
        return APPS_STAY;
    }
    if(k==KEY_ACT_MENU) {
        if(editing) { editing=false; prev_digit=10; message="LISTENING"; }
        else if(phase==IDLE&&!RADIO_Carrier()) begin_tx();
        redraw=true; return APPS_STAY;
    }
    if(k==KEY_ACT_UP&&delay_ms<3000) { delay_ms+=1000; redraw=true; }
    if(k==KEY_ACT_DOWN&&delay_ms>1000) { delay_ms-=1000; redraw=true; }
    if(editing) {
        if(k==KEY_0) digit(0); else if(k==KEY_1) digit(1);
        else if(k==KEY_2) digit(2); else if(k==KEY_3) digit(3);
        else if(k==KEY_4) digit(4); else if(k==KEY_5) digit(5);
        else if(k==KEY_6) digit(6); else if(k==KEY_7) digit(7);
        else if(k==KEY_8) digit(8); else if(k==KEY_9) digit(9);
    }
    return APPS_STAY;
}
static AppsResult_t tick(bool full) {
    uint32_t now=gAppsUptimeMs;
    bool rx=RADIO_Carrier();
    /* Refresh when the selected VFO frequency changes. */
    if(APP_Vfo()->freq != shown_freq) {
        shown_freq=APP_Vfo()->freq;
        redraw=true;
    }
    if(editing && prev_digit!=10 &&
       (uint32_t)(now-last_t9_ms)>=T9_TIMEOUT_MS) {
        prev_digit=10; /* Next same-key press inserts a new character. */
        redraw=true;
    }
    if(!editing) switch(phase) {
    case IDLE:
        if(rx&&RADIO_State()!=RADIO_TX) { phase=RX_STARTED; call_start=now; message="RECEIVING"; redraw=true; }
        break;
    case RX_STARTED:
        if(!rx) {
            if(now-call_start>=RX_MIN_MS) { phase=WAIT_REPLY; stamp=now; message="REPLY PENDING"; }
            else { phase=IDLE; message="LISTENING"; }
            redraw=true;
        }
        break;
    case WAIT_REPLY:
        if(rx) { phase=RX_STARTED; call_start=now; message="RECEIVING"; redraw=true; }
        else if(now-stamp>=delay_ms) begin_tx();
        break;
    case TX_LEAD:
        if(RADIO_State()!=RADIO_TX) listen("TX DROPPED");
        else if(now-stamp>=150u) { phase=TX_MORSE; next_element(now); }
        break;
    case TX_MORSE:
        if(RADIO_State()!=RADIO_TX) listen("TX INTERRUPTED");
        else {
            const char *code=code_for(callsign[char_pos]);
            if(tone_on&&now-stamp>=((code[element_pos]=='-')?3u*DOT_MS:DOT_MS)) {
                tone(false); stamp=now;
            } else if(!tone_on&&now-stamp>=DOT_MS) {
                ++element_pos;
                if(code[element_pos]) next_element(now);
                else {
                    ++char_pos; element_pos=0;
                    if(char_pos>=call_len) listen("SENT - LISTENING");
                    else { phase=TX_LEAD; stamp=now; }
                }
            }
        }
        break;
    }
    if(full||redraw) {
        char label[22]; char freq[16];
        APPS_FormatMhz(freq, shown_freq);
        char *p=Put(label,"DELAY ");
        p=PutInt(p,delay_ms/1000); Put(p," SEC");
        Clear("BEEP REPLY", "1.9 MONITOR");
        Print(2,message,COLOR_TEXT);
        Print(3,call_len?callsign:"NO CALLSIGN",COLOR_ACCENT);
        Print(4,freq,COLOR_ACCENT);
        Print(5,label,COLOR_INFO);
        Print(6,editing?"T9: 1S AUTO NEXT":"RX MONITOR ACTIVE",COLOR_INFO);
        Print(7,"UP/DN: 1-3 SEC",COLOR_DIM);
        Print(8,"MENU: SAVE / TEST",COLOR_WARN);
        Print(9,"*: DEL  EXIT: LEAVE",COLOR_DIM);
        redraw=false;
    }
    return APPS_STAY;
}
USER_APP("BEEP REPLY",enter,key,tick,leave,"MENU SAVE / TEST\nUP/DN DELAY\nEXIT LEAVE");
