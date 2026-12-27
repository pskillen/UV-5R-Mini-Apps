/* TNC BLE 0.6 (KD8IAY, @jpontius): a KISS TNC for APRS phone apps (aprs.fi iOS over BLE) and Reticulum, with
 * a working 1200/2200 receive (2x sampling, own HDLC decoder, FX.25 repair). A fork of RNS TNC 0.4 by
 * @elpiters666 (MegaTheLEGEND/UV-5R-Mini-Apps rns_tnc), which keeps its credit below.
 *
 * Open-UV5R-Mini: RNS TNC — a KISS modem for Reticulum. Proposal and green
 * light: MegaTheLEGEND/UV-5R-Mini-Apps issue #16 ("[PROPOSAL] RNS-TNC app").
 *
 * A PC or phone runs RNS (Sideband) and speaks standard KISS over the programming
 * cable (app/serial.h: 115200 8N1, the SerialFeature_t session, SERIAL_RING bytes
 * of buffering) or over the radio's BLE serial link (bt/bt.h: Nordic UART Service,
 * 20-byte notifications). The link is an app option: key 4 swaps cable <-> BLE.
 * 0.4k1 (KD8IAY): a third link, APRS: the BLE KISS TNC service phone APRS apps use
 * (aprs.fi iOS), an own GATT server; see kb_* below.
 * This app moves frames between that host link and the air:
 *
 *   TX   KISS data frame -> CRC-16 FCS appended (local ax25_fcs) -> 40 ms quiet
 *        on the cable -> CSMA (RADIO_Carrier + persistence/slottime) ->
 *        RADIO_TxRefusal gate -> RADIO_StartTx + own Bell 202 AFSK keying
 *        (1200/2200 through the BK4819 single-tone generator, see the NRFB
 *        workaround in send_afsk) + RADIO_EndTx.
 *   RX   1200/2200 (mode 0): the BK4819 FSK modem only samples (bit clock at
 *        2400, ~2 kB windows, synced on the flags); the app decodes both
 *        sample streams (NRZI, HDLC, FCS) and mends FX.25 blocks (RS), see
 *        dx_* and fx_*. 1200/2400 (mode 1): FSKRX_Poll, the firmware's own
 *        decoder. Either -> KISS-escaped -> host write (cable SerialFeature,
 *        BLE BT_Send, or the APRS link's own GATT server).
 *
 * Design notes:
 *   - Frames ride raw (no AX.25 header): AX25_RxBit validates only the HDLC
 *     framing, a minimum length (AX25_MIN_FRAME, 18 B) and the FCS (ax25.c,
 *     AX25_RxBit) — it does not parse addresses — so a raw RNS packet (>= 18 B)
 *     round-trips fine. The RX modem's FIFO is FSKRX_LEN (250) bytes after the
 *     sync word, so payload + FCS must stay inside it with bit-stuffing
 *     headroom: the KISS payload is capped at PAYLOAD_MAX (224 B), air frame
 *     <= 226 B. The host's interface declares RNS MTU 224 (RNS's absolute
 *     minimum is 219, Reticulum.py:93).
 *   - The app API does not export the core's SERIAL_* functions, AX25_Fcs or
 *     APP_TxRefusal (only names in src/module/modules.def are linked into an
 *     app): the cable is the SerialFeature_t table (SYS_FEATURE_SERIAL), the
 *     FCS is local, and the radio's own refusal is RADIO_TxRefusal()/
 *     RADIO_StartTx(). SERIALGUARD's 40 ms quiet after the last cable byte is
 *     waited by the app itself; programming/update still take the cable first
 *     (the serial claim ends), and a refused key is counted in DEN and
 *     answered with READY so the host never stalls.
 *   - Nothing is written to flash while the modem runs: the 1-byte RX-mode
 *     setting is stored only when the user changes it. TXDELAY/P/SLOTTIME/
 *     TXTAIL arrive from the host as KISS commands at connect time, like on
 *     any TNC.
 *   - Flow control (Reticulum's KISS READY, 0x0F, with the 0x01 parameter byte
 *     the stock host needs): one frame in flight. The app answers READY when a
 *     frame has been transmitted or dropped, so the ring never overflows as
 *     long as the host paces its writes (the reference interface in host/
 *     sends <= 192 bytes per 20 ms).
 *   - BLE uses the core's public Bluetooth API (BT_Init/BT_Send/BT_IsConnected,
 *     bt/bt.h), which an app may call without an APP_BT flag. The receive
 *     handler runs in the main loop (BTLE_Tick) and copies into a 256-byte
 *     app ring; the tick feeds kiss_byte. Pair the PC once with the radio's
 *     BLUETOOTH ON (menu) or BT SERIAL's 5 pairing mode; ENABLE_BT_PAIRED_ONLY
 *     is on by default, so a paired host reconnects encrypted.
 *   - Foreground only: a background app has no serial session, so the modem
 *     runs while the app is open. Tune the radio to an amateur packet
 *     frequency first; the app uses the current VFO. leave() shuts the modem
 *     down and background ticks do nothing (see s_open).
 */

#include "app/userapp.h"
#include "app/monitor.h"
#include "bt/bt.h"
#include "driver/bk4819.h"
#include "radio/ax25.h"
#include "radio/fskrx.h"
#include "app/scratch.h"

#define APP_VERSION "0.6"
#define APP_WARN    "Experimental. Tested on one NRFB radio. It transmits on the current channel when the phone app sends."

#define AFSK_MARK_HZ  1200u                   /* Bell 202: mark 1200 Hz, space 2200 Hz */
#define AFSK_SPACE_HZ 2200u

/* ------------------------------------------------------------------ KISS */
#define KISS_FEND     0xC0u
#define KISS_FESC     0xDBu
#define KISS_TFEND    0xDCu
#define KISS_TFESC    0xDDu

#define KISS_DATA     0x00u
#define KISS_TXDELAY  0x01u        /* 10 ms units */
#define KISS_P        0x02u        /* 0..255, 255 = transmit whenever free */
#define KISS_SLOTTIME 0x03u        /* 10 ms units */
#define KISS_TXTAIL   0x04u        /* 10 ms units; the tail itself is send_afsk's */
#define KISS_READY    0x0Fu        /* Reticulum flow control */

#define FRAME_MAX     AX25_MAX_FRAME          /* an air frame fits in here */
#define PAYLOAD_MAX   224u                    /* KISS payload cap: payload + FCS <= 226
                                                 must fit FSKRX_LEN (250) with stuffing
                                                 headroom; >= RNS's minimum MTU (219) */
#define ESC_MAX       36u                     /* escape scratch, see kiss_send */
#define READ_MAX      64u
#define DRAIN_MAX     8u                      /* read chunks per tick, ring catches up */
#define PRE_MAX       150u                    /* ~1 s of preamble flags at most */
#define RX_POLL_MAX   2u                      /* frames taken from FSKRX per tick */

#define BT_RING       256u                    /* BLE receive ring, one KISS frame
                                                 with escaping fits (host paces) */
#define MODE_KEY      0x524E5331u             /* "RNS1", bit0 RX mode, bit1 BLE, bit2 APRS (KISS BLE) */

/* Mode 0 is the BK4819 FSKRX Bell 202 set-up (REG_58 0x3FC3, 1200/2200 Hz);
 * mode 1 is the alternate FFSK 1200/2400 set-up. */
static const char *const MODE_NAME[2] = { "1200/2200", "1200/2400" };

#define C_WHITE       0xFFFFu
#define C_GRAY        0x8C71u
#define C_RED         0xF800u
#define C_INFO        0x7E5Fu                    /* theme INFO (120,200,255) */
#define C_RX          0x06EAu                    /* theme RX (0,220,80) */
#define C_TX          0xF945u                    /* theme TX (255,40,40) */

/* ------------------------------------------------------------- state (RAM) */
static uint8_t  s_frame[FRAME_MAX];      /* accepted KISS payload, FCS appended */
static uint8_t  s_esc[ESC_MAX];          /* escape scratch for writes to host */
static uint16_t s_len;                   /* air length incl FCS, while s_air */
static bool     s_air;                   /* a frame is queued for the air */
static uint32_t s_next_check;            /* the next CSMA slot to test */

static void dx_reset(void);
/* 1200/2200 receive (the app's own, see dx_*): the chip samples at 2400 (REG_72), in ~2 kB windows (REG_5D bits 7-5),
 * synced on the flags as they look at 2400 (FFFC). 1200/2400 keeps the firmware's own receive. */
static uint8_t  s_os;                    /* 1: the app's receive is on (1200/2200), 0: the firmware's */
static uint16_t s_fxfix;                 /* FX.25: bytes mended */
#define SY_FLAGS 0xFFFCu                 /* two flags at 2 samples a bit */
static uint8_t  s_rxmode;                /* 0: Bell 202 1200/2200, 1: FFSK 1200/2400 */

/* KISS parameters, set by the host (defaults until then) */
static uint16_t s_txdelay_ms;
static uint8_t  s_persist;
static uint16_t s_slot_ms;
static uint16_t s_txtail_ms;             /* accepted and shown; tail is send_afsk's */

/* KISS parser */
static bool     s_inframe, s_gotcmd, s_escd, s_over, s_skip;
static uint8_t  s_cmd, s_param;
static uint16_t s_pos;

/* link and counters */
static const SerialFeature_t *s_ser;     /* system's serial session, 0 when absent */
static const char *s_why;                /* why the last frame was refused, on the screen */
static bool     s_open, s_claimed, s_redraw;
static uint8_t  s_link_seen = 0xFFu;     /* last link state drawn (title/status row) */
static uint32_t s_last_rx;               /* gAppsUptimeMs of the last cable byte seen */
static uint32_t s_rx, s_in, s_airframes, s_drops, s_denied, s_wfail;

/* host link: cable (SerialFeature) or BLE NUS (BT_Init/BT_Send) */
static bool     s_bt;
static bool     s_kb;                    /* host link = APRS: KISS over BLE, own GATT server (0.4k1) */
static uint8_t  s_btrx[BT_RING];         /* bytes from the BLE receive handler */
static volatile uint16_t s_bthead, s_bttail;
static volatile bool s_btover;           /* ring overflow: resync at the next FEND */

/* --------------------------------------------------------------- helpers */
static const SerialFeature_t *serial(void)
{
    const SerialFeature_t *f = (const SerialFeature_t *)SYS_Feature(SYS_FEATURE_SERIAL, SERIAL_FEATURE_REV);
    const uint16_t need = (uint16_t)(offsetof(SerialFeature_t, release) + sizeof(f->release));

    return f && f->size >= need ? f : 0;
}

/* CRC-16/X.25, low byte first on the air: the core's AX25_Fcs is not in the
 * app API, and AX25_RxBit accepts any >= AX25_MIN_FRAME payload with this FCS. */
static uint16_t ax25_fcs(const uint8_t *p, unsigned n)
{
    uint16_t crc = 0xFFFFu;

    while (n--) {
        crc ^= *p++;
        for (int k = 0; k < 8; k++)
            crc = (crc & 1u) ? (uint16_t)((crc >> 1) ^ 0x8408u) : (uint16_t)(crc >> 1);
    }
    return (uint16_t)~crc;
}
static char *put_str(char *o, const char *s)
{
    while (*s)
        *o++ = *s++;
    *o = 0;
    return o;
}

static char *put_u32(char *o, uint32_t v, unsigned digits)
{
    unsigned d;
    for (d = digits; d; d--) {
        o[d - 1] = (char)('0' + (v % 10u));
        v /= 10u;
    }
    o += digits;
    *o = 0;
    return o;
}

static const StorageFeature_t *store(void)
{
    const StorageFeature_t *st = (const StorageFeature_t *)SYS_Feature(SYS_FEATURE_STORE, APPDATA_FEATURE_REV);
    return st && st->size >= sizeof *st ? st : 0;
}

static void save_mode(void)
{
    const StorageFeature_t *st = store();
    uint8_t m = (uint8_t)((s_rxmode & 1u) | (s_bt ? 2u : 0u) | (s_kb ? 4u : 0u));

    if (st)                              /* the only flash write: on user action */
        st->save(MODE_KEY, &m, 1);
}

static void kiss_reset(void)
{
    s_inframe = false;
    s_gotcmd = false;
    s_escd = false;
    s_over = false;
    s_skip = false;
    s_pos = 0;
    s_cmd = 0;
    s_param = 0;
}

/* BLE receive handler (bt/bt.h): called from BTLE_Tick in the main loop.
 * Only copies bytes; the tick drains the ring into kiss_byte. */
static void bt_rx(const uint8_t *d, uint16_t n)
{
    if (s_btover)
        return;
    for (uint16_t i = 0; i < n; i++) {
        uint16_t h = (uint16_t)((s_bthead + 1u) & (BT_RING - 1u));
        if (h == s_bttail) {
            s_btover = true;
            return;
        }
        s_btrx[s_bthead] = d[i];
        s_bthead = h;
    }
}

/* ------------------------------------------- APRS link: KISS over BLE (own GATT server)
 * The de facto "BLE KISS TNC" service that phone APRS apps look for (aprs.fi iOS, RadioMail;
 * the same UUIDs as the ESP32 adapters tomasgeci/kiss-ble-uart-tnc and islandmagic/bb-link):
 *   service 00000001-ba2a-46c9-ae49-01b0961f68bb
 *   0002    phone -> radio   write / write without response   KISS bytes in
 *   0003    radio -> phone   notify (CCCD)                      KISS bytes out
 * An app-owned GATT server through gBtRaw (bt/bt.h), patterned on BITCHAT's link.cpp: the
 * controller's ACL packets and HCI events come to kb_acl/kb_evt, which only copy them into a
 * ring; the tick parses L2CAP/ATT and answers. One link, ATT MTU 23 (20-byte notifications,
 * KISS is a byte stream so the phone joins them), no pairing. Buffers live in the 16 KB
 * scratch RAM (an app has 1536 bytes of its own); everything is foreground only. */
#define KB_RING   1024u                 /* callbacks -> tick: [kind][len][handle lo][hi][data] */
#define KB_OUT    2048u                 /* KISS stream to the phone, sent as notifications */
#define KB_CTLN   6u                    /* queued ATT answers / L2CAP replies */
#define KB_INFL   4u                    /* ACL packets in the controller at most */
#define KB_MTU    23u                   /* what we send: answers and 20-byte notifications */
#define KB_RXMTU  185u                  /* what the phone may send us in one ATT packet */
enum { KB_ACL_FIRST = 1, KB_ACL_MORE, KB_UP, KB_DOWN };
enum { H_GAP = 1, H_NAME_DECL, H_NAME, H_SVC, H_IN_DECL, H_IN, H_OUT_DECL, H_OUT, H_CCCD, H_LAST = H_CCCD };

typedef struct {
    volatile uint16_t rw, rr;           /* ring write/read */
    volatile uint16_t done;             /* our packets the controller finished (0x13 events) */
    volatile uint16_t handle;           /* the link's connection handle */
    volatile uint8_t  lost, up_seen;
    uint8_t  ring[KB_RING];
    uint8_t  out[KB_OUT];
    uint16_t out_r, out_w;
    uint8_t  ctl[KB_CTLN][4 + KB_MTU + 4]; /* [len lo][len hi][cid lo][cid hi][payload] */
    uint8_t  ctl_n;
    uint8_t  l2[KB_RXMTU + 8];
    uint16_t l2_n;
    uint16_t sent;
    uint32_t sent_ms;
    bool     up, cccd, adv;
} KissBle_t;

static KissBle_t *s_kbw;                /* in the scratch RAM while the APRS link is on */
static uint16_t   s_kb_bytes;           /* bytes the phone wrote (screen) */
static uint8_t    s_kb_eop, s_kb_ewhy;  /* the last request refused, and why (screen) */

/* advertising: flags, the 128-bit service UUID, the name; exactly 31 bytes (no scan response for an app) */
static const uint8_t KB_ADV[31] = {
    2, 0x01, 0x06,
    17, 0x07, 0xBB, 0x68, 0x1F, 0x96, 0xB0, 0x01, 0x49, 0xAE, 0xC9, 0x46, 0x2A, 0xBA, 0x01, 0x00, 0x00, 0x00,
    9, 0x09, 'U', 'V', '5', 'R', ' ', 'T', 'N', 'C',
};
static const uint8_t KB_SVC[16]  = { 0xBB, 0x68, 0x1F, 0x96, 0xB0, 0x01, 0x49, 0xAE, 0xC9, 0x46, 0x2A, 0xBA, 0x01, 0x00, 0x00, 0x00 };
static const uint8_t KB_GAPS[2]  = { 0x00, 0x18 };
static const uint8_t KB_NAMED[5] = { 0x02, H_NAME, 0, 0x00, 0x2A };
static const uint8_t KB_NAMEV[8] = { 'U', 'V', '5', 'R', ' ', 'T', 'N', 'C' };
/* characteristic declarations: properties, value handle, the 128-bit UUID */
static const uint8_t KB_IND[19]  = { 0x04, H_IN, 0, 0xBB, 0x68, 0x1F, 0x96, 0xB0, 0x01, 0x49, 0xAE, 0xC9, 0x46, 0x2A, 0xBA, 0x02, 0x00, 0x00, 0x00 };
static const uint8_t KB_OUTD[19] = { 0x10, H_OUT, 0, 0xBB, 0x68, 0x1F, 0x96, 0xB0, 0x01, 0x49, 0xAE, 0xC9, 0x46, 0x2A, 0xBA, 0x03, 0x00, 0x00, 0x00 };

/* the attribute table, handles 1..H_LAST: 16-bit type (0 = 128-bit, from the declaration before it), value, readable */
static uint16_t kb_type(unsigned h)
{
    static const uint16_t T[H_LAST] = { 0x2800, 0x2803, 0x2A00, 0x2800, 0x2803, 0, 0x2803, 0, 0x2902 };
    return T[h - 1u];
}

static const uint8_t *kb_value(unsigned h, unsigned *len, bool *readable)
{
    static uint8_t cccd[2];
    *readable = true;
    switch (h) {
        case H_GAP:      *len = 2;  return KB_GAPS;
        case H_NAME_DECL:*len = 5;  return KB_NAMED;
        case H_NAME:     *len = 8;  return KB_NAMEV;
        case H_SVC:      *len = 16; return KB_SVC;
        case H_IN_DECL:  *len = 19; return KB_IND;
        case H_OUT_DECL: *len = 19; return KB_OUTD;
        case H_CCCD:     cccd[0] = s_kbw && s_kbw->cccd ? 1u : 0u; cccd[1] = 0; *len = 2; return cccd;
        default:         *len = 0; *readable = false; return 0;   /* H_IN, H_OUT: not readable */
    }
}

static const uint8_t *kb_uuid128(unsigned h)  /* the 128-bit type of a characteristic's value */
{
    return h == H_IN ? KB_IND + 3 : h == H_OUT ? KB_OUTD + 3 : 0;
}

/* ---- controller side: only copy (runs inside the controller's call) */
static void kb_put(uint8_t kind, uint16_t handle, const uint8_t *p, unsigned n)
{
    KissBle_t *W = (KissBle_t *)gBtRaw.own;
    uint16_t w;

    if (!W)
        return;
    w = W->rw;
    if ((uint16_t)(w - W->rr) + n + 4u > KB_RING) {
        W->lost = 1;
        return;
    }
    W->ring[w++ & (KB_RING - 1u)] = kind;
    W->ring[w++ & (KB_RING - 1u)] = (uint8_t)n;
    W->ring[w++ & (KB_RING - 1u)] = (uint8_t)handle;
    W->ring[w++ & (KB_RING - 1u)] = (uint8_t)(handle >> 8);
    for (unsigned i = 0; i < n; i++)
        W->ring[w++ & (KB_RING - 1u)] = p[i];
    W->rw = w;
}

static bool kb_acl(const uint8_t *p, uint16_t size)
{
    unsigned n = size < 4u ? 0u : (unsigned)(p[2] | p[3] << 8);

    if (n && n + 4u <= size && n <= 251u)
        kb_put((p[1] & 0x30u) == 0x10u ? KB_ACL_MORE : KB_ACL_FIRST, (uint16_t)((p[0] | p[1] << 8) & 0x0FFFu), p + 4, n);
    return true;
}

/* true: the event is about our link (taken). Others go on to the system. */
static bool kb_evt(const uint8_t *p, uint16_t n)
{
    KissBle_t *W = (KissBle_t *)gBtRaw.own;
    unsigned h;

    if (!W || n < 3u)
        return false;
    if (p[0] == 0x3E && n >= 14u && p[2] == 0x01) {          /* LE Connection Complete, for our advertising */
        if (!p[3] && !W->up_seen) {                          /* one link: we advertise again only after it goes */
            W->handle = (uint16_t)((p[4] | p[5] << 8) & 0x0FFFu);
            W->up_seen = 1;
            kb_put(KB_UP, W->handle, p, 0);
        }
        return true;
    }
    if (!W->up_seen)
        return false;
    if (p[0] == 0x13) {                                      /* Number Of Completed Packets */
        bool ours = false;
        for (unsigned i = 0; i < p[2] && 7u + 4u * i <= n; i++) {
            const uint8_t *e = p + 3 + 4 * i;
            if ((unsigned)((e[0] | e[1] << 8) & 0x0FFFu) == W->handle) {
                W->done = (uint16_t)(W->done + (e[2] | e[3] << 8));
                ours = true;
            }
        }
        return ours;
    }
    if (p[0] == 0x05 && n >= 6u) {                           /* Disconnection Complete */
        h = (unsigned)((p[3] | p[4] << 8) & 0x0FFFu);
        if (h != W->handle)
            return false;
        kb_put(KB_DOWN, (uint16_t)h, p, 0);
        return true;
    }
    if (p[0] == 0x3E && n >= 6u && (p[2] == 0x03 || p[2] == 0x04))   /* connection update, remote features */
        h = (unsigned)((p[4] | p[5] << 8) & 0x0FFFu);
    else if (p[0] == 0x3E && n >= 5u && p[2] == 0x07)                /* data length change */
        h = (unsigned)((p[3] | p[4] << 8) & 0x0FFFu);
    else if ((p[0] == 0x08 || p[0] == 0x30) && n >= 5u)              /* encryption change / key refresh */
        h = (unsigned)((p[3] | p[4] << 8) & 0x0FFFu);
    else
        return false;
    return h == W->handle;
}

/* ---- our side (the tick) */
static void kb_ctl(uint16_t cid, const uint8_t *p, unsigned n)   /* queue an L2CAP frame of at most 27 bytes */
{
    KissBle_t *W = s_kbw;
    uint8_t *f;

    if (!W || W->ctl_n >= KB_CTLN || n > KB_MTU + 4u)
        return;
    f = W->ctl[W->ctl_n++];
    f[0] = (uint8_t)n;
    f[1] = 0;
    f[2] = (uint8_t)cid;
    f[3] = 0;
    for (unsigned i = 0; i < n; i++)
        f[4 + i] = p[i];
}

static void kb_err(uint8_t op, unsigned h, uint8_t why)
{
    if (why != 0x0A) {                   /* "not found" ends every search: normal */
        s_kb_eop = op;
        s_kb_ewhy = why;
        s_redraw = true;
    }
    uint8_t e[5] = { 0x01, op, (uint8_t)h, (uint8_t)(h >> 8), why };
    kb_ctl(4, e, 5);
}

static bool kb_same(const uint8_t *a, const uint8_t *b, unsigned n)
{
    while (n--)
        if (*a++ != *b++)
            return false;
    return true;
}

static void kb_att(const uint8_t *p, unsigned n)
{
    uint8_t o[KB_MTU];
    uint8_t op = p[0];
    unsigned a = n >= 3u ? (unsigned)(p[1] | p[2] << 8) : 0u, b = n >= 5u ? (unsigned)(p[3] | p[4] << 8) : 0u;
    unsigned k, len, h;
    bool rd;
    const uint8_t *v;

    switch (op) {
    case 0x02:                                               /* Exchange MTU: the phone may write up to 182 bytes at once */
        o[0] = 0x03; o[1] = (uint8_t)KB_RXMTU; o[2] = 0;
        kb_ctl(4, o, 3);
        return;
    case 0x04:                                               /* Find Information */
        if (n < 5u || !a || a > b) { kb_err(op, a, 0x01); return; }
        k = 2;
        for (h = a; h <= b && h <= H_LAST; h++) {
            bool big = kb_type(h) == 0;
            if (k == 2)
                o[1] = big ? 2 : 1;
            else if ((o[1] == 2) != big)
                break;
            if (k + (big ? 18u : 4u) > KB_MTU)
                break;
            o[k++] = (uint8_t)h; o[k++] = 0;
            if (big) {
                const uint8_t *u = kb_uuid128(h);
                for (unsigned i = 0; i < 16; i++)
                    o[k++] = u[i];
            } else {
                o[k++] = (uint8_t)kb_type(h); o[k++] = (uint8_t)(kb_type(h) >> 8);
            }
        }
        if (k == 2) { kb_err(op, a, 0x0A); return; }
        o[0] = 0x05;
        kb_ctl(4, o, k);
        return;
    case 0x06:                                               /* Find By Type Value: a service by its UUID */
        if (n < 7u || !a || a > b) { kb_err(op, a, 0x01); return; }
        k = 1;
        if ((p[5] | p[6] << 8) == 0x2800) {
            if (a <= H_GAP && b >= H_GAP && n - 7u == 2u && kb_same(p + 7, KB_GAPS, 2)) {
                o[k++] = H_GAP; o[k++] = 0; o[k++] = H_NAME; o[k++] = 0;
            }
            if (a <= H_SVC && b >= H_SVC && n - 7u == 16u && kb_same(p + 7, KB_SVC, 16)) {
                o[k++] = H_SVC; o[k++] = 0; o[k++] = H_LAST; o[k++] = 0;
            }
        }
        if (k == 1) { kb_err(op, a, 0x0A); return; }
        o[0] = 0x07;
        kb_ctl(4, o, k);
        return;
    case 0x10:                                               /* Read By Group Type: the services */
        if (n < 7u || !a || a > b) { kb_err(op, a, 0x01); return; }
        if (n != 7u || (p[5] | p[6] << 8) != 0x2800) { kb_err(op, a, 0x10); return; }
        k = 2;
        if (a <= H_GAP && b >= H_GAP) {
            o[1] = 6;
            o[k++] = H_GAP; o[k++] = 0; o[k++] = H_NAME; o[k++] = 0; o[k++] = KB_GAPS[0]; o[k++] = KB_GAPS[1];
        } else if (a <= H_SVC && b >= H_SVC) {
            o[1] = 20;
            o[k++] = H_SVC; o[k++] = 0; o[k++] = H_LAST; o[k++] = 0;
            for (unsigned i = 0; i < 16; i++)
                o[k++] = KB_SVC[i];
        }
        if (k == 2) { kb_err(op, a, 0x0A); return; }
        o[0] = 0x11;
        kb_ctl(4, o, k);
        return;
    case 0x08:                                               /* Read By Type */
        if ((n != 7u && n != 21u) || !a || a > b) { kb_err(op, a, n != 7u && n != 21u ? 0x04 : 0x01); return; }
        k = 2;
        for (h = a; h <= b && h <= H_LAST; h++) {
            bool match = n == 7u ? kb_type(h) == (unsigned)(p[5] | p[6] << 8)
                                 : kb_type(h) == 0 && kb_same(kb_uuid128(h), p + 5, 16);
            if (!match)
                continue;
            v = kb_value(h, &len, &rd);
            if (!rd) {
                if (k == 2) { kb_err(op, h, 0x02); return; }
                break;
            }
            if (len > KB_MTU - 4u)
                len = KB_MTU - 4u;
            if (k == 2)
                o[1] = (uint8_t)(2u + len);
            else if (o[1] != 2u + len || k + 2u + len > KB_MTU)
                break;
            o[k++] = (uint8_t)h; o[k++] = 0;
            for (unsigned i = 0; i < len; i++)
                o[k++] = v[i];
        }
        if (k == 2) { kb_err(op, a, 0x0A); return; }
        o[0] = 0x09;
        kb_ctl(4, o, k);
        return;
    case 0x0A:                                               /* Read */
    case 0x0C:                                               /* Read Blob */
        if (n < 3u || (op == 0x0C && n < 5u) || !a || a > H_LAST) { kb_err(op, a, 0x01); return; }
        v = kb_value(a, &len, &rd);
        if (!rd) { kb_err(op, a, 0x02); return; }
        {
            unsigned at = op == 0x0C ? b : 0u;
            if (at > len) { kb_err(op, a, 0x07); return; }
            o[0] = (uint8_t)(op + 1u);
            k = 1;
            for (unsigned i = at; i < len && k < KB_MTU; i++)
                o[k++] = v[i];
            kb_ctl(4, o, k);
        }
        return;
    case 0x12:                                               /* Write Request */
    case 0x52:                                               /* Write Command */
        if (n < 3u)
            return;
        if (a == H_CCCD && n >= 4u) {
            s_kbw->cccd = (p[3] & 1u) != 0;
            s_redraw = true;
        } else if (a == H_IN) {
            bt_rx(p + 3, (uint16_t)(n - 3u));            /* into the same ring the BLE serial link uses */
            s_kb_bytes = (uint16_t)(s_kb_bytes + n - 3u);
            s_redraw = true;
        } else {
            if (op == 0x12)
                kb_err(op, a, a && a <= H_LAST ? 0x03 : 0x01);
            return;
        }
        if (op == 0x12) {
            o[0] = 0x13;
            kb_ctl(4, o, 1);
        }
        return;
    case 0x1E:                                               /* Handle Value Confirmation */
        return;
    default:
        if (!(op & 0x40) && !(op & 1u))                      /* a request we don't do */
            kb_err(op, 0, 0x06);
        return;
    }
}

static void kb_l2cap(const uint8_t *f, unsigned n)          /* one whole L2CAP frame: header + n bytes */
{
    unsigned cid = (unsigned)(f[2] | f[3] << 8);
    const uint8_t *p = f + 4;

    if (!n)
        return;
    if (cid == 4)
        kb_att(p, n);
    else if (cid == 6 && p[0] == 0x01) {                     /* SMP pairing request: not supported */
        const uint8_t no[2] = { 0x05, 0x05 };
        kb_ctl(6, no, 2);
    } else if (cid == 5 && n >= 4u && !(p[0] & 1u)) {        /* a signaling request we don't know: reject */
        const uint8_t rej[6] = { 0x01, p[1], 2, 0, 0, 0 };
        kb_ctl(5, rej, 6);
    }
}

static bool kb_link_up(void)
{
    return s_kbw && s_kbw->up;
}

static bool kb_ready(void)                                   /* a phone is there and listens */
{
    return kb_link_up() && s_kbw->cccd;
}

/* the KISS stream to the phone */
static bool kb_out(const uint8_t *b, unsigned n)
{
    KissBle_t *W = s_kbw;

    if (!kb_ready() || (unsigned)(uint16_t)(W->out_w - W->out_r) + n > KB_OUT)
        return false;
    for (unsigned i = 0; i < n; i++)
        W->out[W->out_w++ & (KB_OUT - 1u)] = b[i];
    return true;
}

static void kb_pump(void)                                    /* answers first, then notifications, as credits allow */
{
    KissBle_t *W = s_kbw;
    static uint8_t pkt[4 + 4 + KB_MTU];

    if (!W || !W->up)
        return;
    for (;;) {
        unsigned infl = (uint16_t)(W->sent - W->done), n;
        if (infl >= KB_INFL) {
            if (gAppsUptimeMs - W->sent_ms > 1000u)
                W->done = W->sent;                           /* its word never came: don't wait for ever */
            return;
        }
        if (W->ctl_n) {
            uint8_t *f = W->ctl[0];
            n = f[0];
            for (unsigned i = 0; i < 4u + n; i++)
                pkt[4 + i] = f[i];
            W->ctl_n--;
            for (unsigned j = 0; j < W->ctl_n; j++)
                for (unsigned i = 0; i < sizeof W->ctl[0]; i++)
                    W->ctl[j][i] = W->ctl[j + 1][i];
        } else if (W->cccd && W->out_w != W->out_r) {
            unsigned have = (uint16_t)(W->out_w - W->out_r), k = have > KB_MTU - 3u ? KB_MTU - 3u : have;
            n = 3u + k;
            pkt[4] = (uint8_t)n; pkt[5] = 0; pkt[6] = 4; pkt[7] = 0;
            pkt[8] = 0x1B; pkt[9] = H_OUT; pkt[10] = 0;
            for (unsigned i = 0; i < k; i++)
                pkt[11 + i] = W->out[W->out_r++ & (KB_OUT - 1u)];
        } else
            return;
        pkt[0] = (uint8_t)W->handle;
        pkt[1] = (uint8_t)(W->handle >> 8);                 /* flags 00: first and only packet */
        pkt[2] = (uint8_t)(4u + n);
        pkt[3] = 0;
        W->sent++;
        W->sent_ms = gAppsUptimeMs;
        (void)le_hci_send_acl_packet(pkt, (uint16_t)(8u + n));
    }
}

static void kb_service(void)                                 /* the tick: what the controller left, then send */
{
    KissBle_t *W = s_kbw;

    if (!W)
        return;
    while (W->rr != W->rw) {
        uint16_t r = W->rr;
        uint8_t kind = W->ring[r & (KB_RING - 1u)];
        unsigned n = W->ring[(r + 1u) & (KB_RING - 1u)];
        uint16_t h = (uint16_t)(W->ring[(r + 2u) & (KB_RING - 1u)] | W->ring[(r + 3u) & (KB_RING - 1u)] << 8);
        r = (uint16_t)(r + 4u);
        if (kind == KB_UP) {
            if (W->up)                                       /* one link only */
                (void)ll_hci_disconnect(h, 0x13);
            else {
                W->up = true;
                W->cccd = false;
                W->adv = false;
                W->ctl_n = 0;
                W->l2_n = 0;
                W->out_r = W->out_w = 0;
                W->sent = W->done = 0;
                s_redraw = true;
            }
        } else if (kind == KB_DOWN) {
            if (h == W->handle && W->up) {
                W->up = false;
                W->cccd = false;
                W->up_seen = 0;
                s_redraw = true;
            }
        } else if (W->up && h == W->handle) {
            if (kind == KB_ACL_FIRST)
                W->l2_n = 0;
            if ((kind == KB_ACL_MORE && !W->l2_n) || W->l2_n + n > sizeof W->l2)
                W->l2_n = 0;                                 /* a piece of a dropped frame, or too long */
            else
                for (unsigned i = 0; i < n; i++)
                    W->l2[W->l2_n++] = W->ring[(r + i) & (KB_RING - 1u)];
            if (W->l2_n >= 4u) {
                unsigned want = 4u + (unsigned)(W->l2[0] | W->l2[1] << 8);
                if (W->l2_n >= want) {
                    W->l2_n = 0;
                    kb_l2cap(W->l2, want - 4u);
                }
            }
        }
        W->rr = (uint16_t)(r + n);
    }
    if (W->lost) {
        W->lost = 0;
        W->l2_n = 0;
    }
    if (!W->up && !W->adv) {                                 /* to be found again */
        W->adv = BT_Raw(true);
        s_redraw = true;
    }
    gBtRaw.links = W->up ? 1u : 0u;
    kb_pump();
}

static bool kb_start(void)
{
    uint32_t len = 0;
    uint8_t *mem = SCRATCH_Get(&len);

    if (!mem || len < sizeof(KissBle_t) || gBtRaw.acl)       /* no room, or another app has its own server */
        return false;
    s_kbw = (KissBle_t *)mem;
    memset(s_kbw, 0, sizeof *s_kbw);
    gBtRaw.adv = KB_ADV;
    gBtRaw.adv_len = sizeof KB_ADV;
    gBtRaw.addr = 1;                                         /* a static address of this radio's own: the phone finds it again */
    gBtRaw.ver = 1;                                          /* BT_Raw, and the serial link goes on beside it */
    gBtRaw.acl = kb_acl;
    gBtRaw.evt = kb_evt;
    gBtRaw.own = s_kbw;
    s_kb_bytes = 0;
    s_kb_eop = s_kb_ewhy = 0;
    s_kbw->adv = BT_Raw(true);
    if (!s_kbw->adv) {
        gBtRaw.acl = 0;
        gBtRaw.evt = 0;
        gBtRaw.adv = 0;
        gBtRaw.ver = 0;
        gBtRaw.addr = 0;
        gBtRaw.own = 0;
        s_kbw = 0;
        return false;
    }
    return true;
}

static void kb_stop(void)
{
    KissBle_t *W = s_kbw;

    if (!W || gBtRaw.acl != kb_acl)
        return;
    if (W->up) {
        (void)ll_hci_disconnect(W->handle, 0x13);
        for (int i = 0; i < 25; i++) {                       /* it gets to say so */
            BT_LeReport_t none;
            SYSTEM_WatchdogClear();
            SYSTEM_DelayMs(10);
            (void)BT_LePoll(&none);
        }
    }
    gBtRaw.acl = 0;
    gBtRaw.evt = 0;
    BT_Raw(false);
    gBtRaw.adv = 0;
    gBtRaw.adv_len = 0;
    gBtRaw.ver = 0;
    gBtRaw.addr = 0;
    gBtRaw.links = 0;
    gBtRaw.own = 0;
    s_kbw = 0;
}

/* --------------------------------------------------------- KISS to host */
static void out_write(const uint8_t *b, unsigned n)
{
    if (s_kb) {
        if (!kb_out(b, n))
            s_wfail++;
        return;
    }
    if (s_bt) {
        if (!BT_IsConnected() || BT_Send(b, (uint16_t)n) != 0)
            s_wfail++;
        return;
    }
    if (!s_ser || s_ser->write(b, (uint16_t)n) != n)
        s_wfail++;
}

static void kiss_ready(void)
{
    /* FEND 0x0F 0x01 FEND: the stock host's read loop acts on the byte after
     * the READY command (KISSInterface.py:336), so the parameter is required */
    const uint8_t b[4] = { KISS_FEND, KISS_READY, 0x01u, KISS_FEND };
    if (s_kb)
        return;                          /* APRS apps don't know Reticulum's READY */
    out_write(b, 4u);
}

static void kiss_send(const uint8_t *d, unsigned n)
{
    unsigned k = 0, i;
    s_esc[k++] = KISS_FEND;
    s_esc[k++] = KISS_DATA;
    for (i = 0; i < n; i++) {
        uint8_t c = d[i];
        if (c == KISS_FEND) {
            s_esc[k++] = KISS_FESC;
            s_esc[k++] = KISS_TFEND;
        } else if (c == KISS_FESC) {
            s_esc[k++] = KISS_FESC;
            s_esc[k++] = KISS_TFESC;
        } else
            s_esc[k++] = c;
        /* flush before the scratch could take another 2-byte escape */
        if (k >= ESC_MAX - 2u)
            out_write(s_esc, k), k = 0;
    }
    s_esc[k++] = KISS_FEND;
    out_write(s_esc, k);
}

/* --------------------------------------------------------------- air TX */
/* Workaround for NRFB 1.0.26 (BK4819 0x4829): RADIO_SendAfsk calls
 * BK4819_TxMonitor(true), whose REG_48 = 0xB8A2 write kills the tone
 * modulation on the air (it drops the carrier to an unmodulated state).
 * RADIO_TxTone(17, false) takes the same single-tone TxToneMode path with the
 * monitor off; the Bell 202 bit stream is keyed directly on REG_71/REG_72,
 * using the same pacing and AX.25 HDLC/NRZI rules as the core. */
static uint16_t tone_word(uint16_t hz)
{
    return (uint16_t)(((uint32_t)hz * 1032444u + 50000u) / 100000u);
}

static void air_tx_start(Ax25Tx_t *t, const uint8_t *frame, unsigned len, unsigned pre, unsigned post)
{
    t->p = frame;
    t->n = (uint16_t)len;
    t->i = 0;
    t->pre = (uint16_t)(pre ? pre : 1u);
    t->post = (uint16_t)(post ? post : 1u);
    t->bit = 8;
    t->ones = 0;
    t->flag = t->stuff = t->done = false;
    t->level = true;
}

static int air_tx_next(Ax25Tx_t *t)
{
    int b;

    if (t->stuff) {
        t->stuff = false;
        t->ones = 0;
        b = 0;
    } else {
        if (t->bit >= 8u) {
            if (t->pre) {
                t->pre--;
                t->byte = 0x7Eu;
                t->flag = true;
            } else if (t->i < t->n) {
                t->byte = t->p[t->i++];
                t->flag = false;
            } else if (t->post) {
                t->post--;
                t->byte = 0x7Eu;
                t->flag = true;
            } else {
                t->done = true;
                return -1;
            }
            t->bit = 0;
        }
        b = t->byte >> t->bit++ & 1;
        if (t->flag)
            t->ones = 0;
        else if (b) {
            if (++t->ones == 5u)
                t->stuff = true;
        } else
            t->ones = 0;
    }
    if (!b)
        t->level = !t->level;
    return t->level ? 1 : 0;
}

static bool send_afsk(const uint8_t *frame, unsigned len, unsigned pre)
{
    Ax25Tx_t t;
    const uint16_t mark = tone_word(AFSK_MARK_HZ), space = tone_word(AFSK_SPACE_HZ);
    uint32_t t0, tps = SYSTEM_TicksPerSec(), k = 0;
    int lv;

    if (!RADIO_TxTone(17, false))
        return false;
    air_tx_start(&t, frame, len, pre, 3u);
    t0 = SYSTEM_Raw();
    while ((lv = air_tx_next(&t)) >= 0) {
        BK4819_WriteRegister(BK4819_REG_71, lv ? mark : space);
        BK4819_WriteRegister(BK4819_REG_72, 0);
        k++;
        while (SYSTEM_Raw() - t0 < k * (tps / 8u) / 150u)  /* k / 1200 s */
            ;
        if (!(k & 63u))
            SYSTEM_WatchdogClear();
    }
    RADIO_TxToneOff();
    return true;
}

/* --------------------------------------------------------- KISS from host */
static void air_send(void)
{
    unsigned pre = ((uint32_t)s_txdelay_ms * 3u + 19u) / 20u;  /* 1 flag = 6.67 ms */
    bool ok;
    if (pre < 8u)
        pre = 8u;
    if (pre > PRE_MAX)
        pre = PRE_MAX;
    s_why = RADIO_TxRefusal();           /* band/TX lock/calibration/RX mode */
    if (s_why) {                         /* refuse this frame, keep the host moving */
        s_air = false;
        s_denied++;
        kiss_ready();
        s_redraw = true;
        return;
    }
    FSKRX_Stop();                        /* half duplex: modem off while we transmit */
    ok = RADIO_StartTx();
    if (ok) {
        ok = send_afsk(s_frame, s_len, pre);
        if (!ok)
            s_why = "SEND FAIL";
        RADIO_EndTx();
    } else
        s_why = "START REFUSED";
    FSKRX_Start(s_rxmode);
    s_air = false;
    if (ok) {
        s_airframes++;
        s_why = 0;
    } else
        s_denied++;
    kiss_ready();                        /* the host may send the next frame */
    s_redraw = true;
}

static void csma(void)
{
    uint32_t now = gAppsUptimeMs;
    if ((int32_t)(now - s_next_check) < 0)
        return;
    if ((uint32_t)(now - s_last_rx) < 40u) {  /* SERIALGUARD's 40 ms quiet: wait
                                                * out cable traffic before keying */
        s_next_check = now + 20u;
        return;
    }
    if (RADIO_Carrier()) {
        s_next_check = now + (uint32_t)s_slot_ms;
        return;
    }
    if (s_persist >= 255u || (uint32_t)Random(256) < (uint32_t)s_persist)
        air_send();
    else
        s_next_check = now + (uint32_t)s_slot_ms;
}

static void frame_end(void)
{
    if (!s_gotcmd)
        return;                          /* empty frame */
    if (s_cmd != KISS_DATA) {
        if (s_pos == 1u) {
            uint8_t v = s_param;
            switch (s_cmd) {
                case KISS_TXDELAY:  s_txdelay_ms = (uint16_t)v * 10u; break;
                case KISS_P:        s_persist    = v;                  break;
                case KISS_SLOTTIME: s_slot_ms    = (uint16_t)v * 10u; break;
                case KISS_TXTAIL:   s_txtail_ms  = (uint16_t)v * 10u; break;
                default: break;      /* READY probe, FULLDUPLEX, SETHARDWARE: ignored */
            }
            s_redraw = true;
        }
        return;
    }
    /* a data frame */
    s_in++;
    if (s_skip || s_over || s_pos == 0u) {
        s_drops++;
        kiss_ready();                    /* never leave the host waiting on a drop */
        s_redraw = true;
        return;
    }
    {
        uint16_t f = ax25_fcs(s_frame, s_pos);
        s_frame[s_pos++] = (uint8_t)f;
        s_frame[s_pos++] = (uint8_t)(f >> 8u);
    }
    s_len = s_pos;
    s_air = true;
    s_next_check = gAppsUptimeMs;        /* CSMA starts on the next tick */
}

static void kiss_byte(uint8_t b)
{
    if (b == KISS_FEND) {
        if (s_inframe)
            frame_end();
        s_inframe = true;
        s_gotcmd = false;
        s_escd = false;
        s_over = false;
        s_skip = false;
        s_pos = 0;
        return;
    }
    if (!s_inframe)
        return;                          /* garbage between frames */
    if (!s_gotcmd) {
        s_cmd = b & 0x0Fu;               /* low nibble is the command, high the port */
        s_gotcmd = true;
        s_skip = s_cmd == KISS_DATA && s_air;   /* one frame in flight: skip it */
        return;
    }
    if (s_skip)
        return;
    if (b == KISS_FESC) {
        s_escd = true;
        return;
    }
    if (s_escd) {
        if (b == KISS_TFEND)
            b = KISS_FEND;
        else if (b == KISS_TFESC)
            b = KISS_FESC;
        s_escd = false;
    }
    if (s_cmd == KISS_DATA) {
        if (s_pos >= PAYLOAD_MAX)        /* room for the FCS and the RX modem's
                                          * FIFO stays (see PAYLOAD_MAX) */
            s_over = true;
        else
            s_frame[s_pos++] = b;
    } else if (s_pos == 0u) {            /* parameter commands carry one byte */
        s_param = b;
        s_pos = 1u;
    }
}

/* ------------------------------------------------------------------ UI */
#if MON_ENABLE
/* Bench diagnostics over the monitor: "!app stat" shows the BK4819 FSK modem counters. */
static char *put_hex4(char *o, uint16_t v)
{
    static const char d[] = "0123456789ABCDEF";
    *o++ = d[(v >> 12) & 15u];
    *o++ = d[(v >> 8) & 15u];
    *o++ = d[(v >> 4) & 15u];
    *o++ = d[v & 15u];
    return o;
}

static bool mon(const char *a)
{
    char b[120], *o;
    const FskRxStat_t *st = FSKRX_Stat();

    if (a[0] == 's' && a[1] == 't' && a[2] == 'a' && a[3] == 't' && (!a[4] || a[4] == ' ')) {
        o = put_str(b, "@fsk syncs ");
        o = APPS_PutInt(o, st->syncs);
        o = put_str(o, " done ");
        o = APPS_PutInt(o, st->done);
        o = put_str(o, " words ");
        o = APPS_PutInt(o, st->words);
        o = put_str(o, " frames ");
        o = APPS_PutInt(o, st->frames);
        o = put_str(o, " bad ");
        o = APPS_PutInt(o, st->bad);
        o = put_str(o, " order ");
        o = APPS_PutInt(o, st->order == 0xFF ? -1 : st->order);
        MON_Line(b);
        return true;
    }
    if (a[0] == 'r' && a[1] == 'a' && a[2] == 'w' && (!a[3] || a[3] == ' ')) {
        uint16_t w[FSKRX_RAW];
        unsigned n = FSKRX_Raw(w), i;

        for (i = 0; i < n; i += 16u) {
            o = put_str(b, "@fsk raw ");
            for (unsigned k = 0; k < 16u && i + k < n; k++) {
                if (k)
                    *o++ = ' ';
                o = put_hex4(o, w[i + k]);
            }
            *o = 0;
            MON_Line(b);
        }
        return true;
    }
    return false;
}
#endif

/* Reticulum logo, 32x32 one bit per pixel (white ink on the app background),
 * derived from markqvist/Reticulum docs/source/graphics/rns_logo_256.webp.
 * Copyright (c) 2016-2026 Mark Qvist; Reticulum License
 * (https://markqvist.github.io/Reticulum/manual/license.html). */
static const uint8_t RNS_LOGO[32][4] = {
    { 0x00, 0x00, 0x00, 0x00 },
    { 0x00, 0x00, 0x00, 0x00 },
    { 0x00, 0x07, 0xE0, 0x00 },
    { 0x00, 0x3F, 0xFC, 0x00 },
    { 0x00, 0xF0, 0x0F, 0x00 },
    { 0x01, 0xD0, 0x03, 0x80 },
    { 0x03, 0x10, 0x00, 0xC0 },
    { 0x06, 0x00, 0x00, 0x60 },
    { 0x0C, 0x0C, 0x00, 0x30 },
    { 0x0C, 0x0C, 0x00, 0x30 },
    { 0x18, 0x01, 0xD3, 0x98 },
    { 0x18, 0xC1, 0xFD, 0x18 },
    { 0x10, 0xC1, 0xD4, 0x8C },
    { 0x30, 0x00, 0x01, 0x8C },
    { 0x30, 0x04, 0x00, 0x0C },
    { 0x30, 0x0F, 0x00, 0x0C },
    { 0x30, 0x0F, 0x00, 0x0C },
    { 0x30, 0x0C, 0x00, 0x0C },
    { 0x30, 0x00, 0x00, 0x0C },
    { 0x10, 0x00, 0x00, 0x0C },
    { 0x18, 0x00, 0x00, 0x18 },
    { 0x18, 0x00, 0x00, 0x18 },
    { 0x0C, 0x83, 0x0C, 0x38 },
    { 0x0C, 0x07, 0x00, 0x30 },
    { 0x06, 0x0B, 0x70, 0x60 },
    { 0x03, 0x00, 0x70, 0xC0 },
    { 0x0F, 0xC0, 0x23, 0x80 },
    { 0x0C, 0xF0, 0x0F, 0x00 },
    { 0x0C, 0x3F, 0xFE, 0x00 },
    { 0x00, 0x0F, 0xF0, 0x00 },
    { 0x00, 0x00, 0x00, 0x00 },
    { 0x00, 0x00, 0x00, 0x00 },
};

#define LOGO_X 95u
#define LOGO_Y 95u
static void draw_logo(void)
{
    ST7735S_SetWindow(LOGO_X, LOGO_Y, 32u, 32u);
    for (uint8_t row = 0; row < 32u; row++)
        for (uint8_t col = 0; col < 32u; col++)
            ST7735S_PushPixel((RNS_LOGO[row][col >> 3] >> (7u - (col & 7u))) & 1u ? C_INFO : COLOR_BG);
    ST7735S_End();
}

static char *put_dbm(char *o, int dbm)
{
    if (dbm < 0) {
        *o++ = '-';
        dbm = -dbm;
    } else
        *o++ = '+';
    if (dbm > 999)
        dbm = 999;
    *o++ = (char)('0' + dbm / 100);
    *o++ = (char)('0' + dbm / 10 % 10);
    *o++ = (char)('0' + dbm % 10);
    *o = 0;
    return o;
}

static uint8_t link_state(void)
{
    if (s_kb)
        return !s_kbw ? 7u : kb_ready() ? 8u : kb_link_up() ? 9u : 10u;
    if (s_bt)
        return !BT_IsAvailable() ? 1u : BT_IsConnected() ? 2u : 3u;
    return !s_ser ? 4u : s_claimed ? 5u : 6u;
}

static const char *link_title(void)
{
    if (s_kb)
        return !s_kbw ? "NO APRS" : kb_ready() ? "APRS OK" : "APRS ...";
    if (s_bt) {
        if (!BT_IsAvailable())
            return "NO BLE";
        return BT_IsConnected() ? "BLE OK" : "BLE ...";
    }
    if (!s_ser)
        return "NO SER";
    return s_claimed ? "CABLE" : "NO LINK";
}

static void draw(void)
{
    char b[24], fb[12], *o;
    const FskRxStat_t *st = FSKRX_Stat();
    int dbm = (int)(RADIO_Rssi() / 2u) - 160;
    const char *msg;

    Clear("TNC BLE", link_title());

    APPS_FormatMhz(fb, APP_Vfo()->freq);
    o = put_str(b, fb);
    o = put_str(o, "  RX ");
    o = put_str(o, MODE_NAME[s_rxmode & 1u]);
    Print(0, b, C_WHITE);

    o = put_str(b, s_air ? "CSMA WAIT" : "IDLE");
    o = put_str(o, "  RSSI ");
    o = put_dbm(o, dbm);
    Print(1, b, s_air ? C_GRAY : C_WHITE);

    o = put_str(b, "RX ");
    o = put_u32(o, s_rx, 6);
    o = put_str(o, "  TX ");
    o = put_u32(o, s_airframes, 6);
    Print(2, b, C_WHITE);

    o = put_str(b, "IN ");
    o = put_u32(o, s_in, 6);
    o = put_str(o, "  DRP ");
    o = put_u32(o, s_drops, 4);
    Print(3, b, C_WHITE);

    o = put_str(b, "DEN ");
    o = put_u32(o, s_denied, 4);
    o = put_str(o, " WFAIL ");
    o = put_u32(o, s_wfail, 5);
    Print(4, b, (s_denied || s_wfail) ? C_RED : C_WHITE);

    o = put_str(b, "TD");
    o = put_u32(o, s_txdelay_ms, 3);
    o = put_str(o, " P");
    o = put_u32(o, s_persist, 3);
    o = put_str(o, " SL");
    o = put_u32(o, s_slot_ms, 4);
    o = put_str(o, " T");
    o = put_u32(o, s_txtail_ms, 3);
    Print(5, b, C_GRAY);

    msg = s_why;
    if (!msg && s_kb)
        msg = !s_kbw ? "BLE IN USE" : kb_link_up() ? 0 : "FIND: UV5R TNC";
    if (!msg && s_kb && kb_link_up()) {  /* what the phone sent, and the last thing refused */
        static const char HEX[] = "0123456789ABCDEF";
        char d[24], *q = put_str(d, "PH ");
        q = put_u32(q, s_kb_bytes, 5);
        q = put_str(q, s_kbw->cccd ? "B N" : "B -");
        if (s_kb_eop) {
            *q++ = ' '; *q++ = 'E';
            *q++ = HEX[s_kb_eop >> 4]; *q++ = HEX[s_kb_eop & 15u];
            *q++ = '/'; *q++ = HEX[s_kb_ewhy >> 4]; *q++ = HEX[s_kb_ewhy & 15u];
            *q = 0;
        }
        Print(6, d, s_kb_eop ? C_RED : C_GRAY);
        msg = "";                        /* already drawn */
    }
    if (!msg && s_bt) {
        if (!BT_IsAvailable())
            msg = "NO BLUETOOTH";
        else if (!BT_IsConnected())
            msg = "PAIR: BLUETOOTH ON";
    }
    if (!(s_kb && !s_why && kb_link_up()))
        Print(6, msg ? msg : "", s_why ? C_RED : C_GRAY);

    /* bottom left: FSKRX counters and a short key hint; the logo is on the right */
    o = put_str(b, "SYNC ");
    o = put_u32(o, st ? st->syncs : 0u, 5);
    UI_PrintString(b, 2, 93, C_GRAY, COLOR_BG, 1);
    o = put_str(b, "BAD ");
    o = put_u32(o, st ? st->bad : 0u, 5);
    UI_PrintString(b, 2, 104, st && st->bad ? C_RED : C_GRAY, COLOR_BG, 1);
    o = put_str(b, "FX25 FIX ");
    o = put_u32(o, s_fxfix, 5);
    UI_PrintString(b, 2, 115, C_GRAY, COLOR_BG, 1);

    draw_logo();
}

/* ------------------------------------------------------------ app hooks */
static void rx_arm(void)
{
    s_os = s_rxmode == 0u;
    dx_reset();
    FSKRX_Start(s_rxmode);
    FSKRX_SetSync(s_os ? SY_FLAGS : 0u, s_os ? SY_FLAGS : 0u);   /* 0: the firmware's own */
}

static void enter(void)
{
    const StorageFeature_t *st = store();
    uint8_t m = 0;

    s_open = true;
#if MON_ENABLE
    gMonApp = mon;
#endif
    s_air = false;
    s_len = 0;
    s_next_check = 0;
    s_inframe = false;
    s_gotcmd = false;
    s_escd = false;
    s_over = false;
    s_skip = false;
    s_pos = 0;
    s_cmd = 0;
    s_txdelay_ms = 300u;
    s_persist = 63u;
    s_slot_ms = 300u;
    s_txtail_ms = 30u;
    s_rx = 0;
    s_in = 0;
    s_airframes = 0;
    s_drops = 0;
    s_denied = 0;
    s_wfail = 0;
    s_why = 0;
    s_rxmode = 0;
    s_bt = false;
    s_kb = false;
    s_kbw = 0;
    s_link_seen = 0xFFu;
    if (st && st->load(MODE_KEY, &m, 1) == 1) {
        s_rxmode = m & 1u;
        s_bt = (m & 2u) != 0;
        s_kb = !s_bt && (m & 4u) != 0;
    }
    s_ser = serial();
    s_bthead = s_bttail = 0;
    s_btover = false;
    s_last_rx = gAppsUptimeMs - 40u;     /* quiet before the first frame */
    if (s_kb) {
        s_claimed = false;
        (void)kb_start();
    } else if (s_bt) {
        s_claimed = false;
        if (BT_IsAvailable())
            BT_Init(bt_rx);
    } else {
        s_claimed = s_ser && s_ser->claim();
    }
    rx_arm();
    s_redraw = true;
}

static void leave(void)
{
    /* the app may keep ticking in the background: stay inert and give the
     * radio back (a background app has no serial session anyway) */
    s_open = false;
    if (s_os) {                          /* give the firmware its own sync word back */
        s_os = 0;
        FSKRX_SetSync(0, 0);
    }
#if MON_ENABLE
    gMonApp = 0;
#endif
    if (s_kb)
        kb_stop();
    s_kb = false;
    if (s_bt && BT_IsAvailable())
        BT_Init(0);                      /* core restarts the monitor link if BLUETOOTH ON */
    if (s_ser)
        s_ser->release();
    s_ser = 0;
    s_claimed = false;
    s_bt = false;
    FSKRX_Stop();
}

static AppsResult_t key(KEY_Code_t k)
{
    switch (k) {
        case KEY_EXIT:
            return APPS_EXIT;
        case KEY_STAR:
            s_rxmode = (uint8_t)(s_rxmode ^ 1u);
            rx_arm();
            save_mode();
            s_redraw = true;
            break;
        case KEY_4: {                    /* host link: cable <-> BLE */
            uint8_t rm = s_rxmode;           /* kiss_reset reloads the saved mode: keep the one on screen */
            s_bthead = s_bttail = 0;
            s_btover = false;
            kiss_reset();
            s_rxmode = rm;
            rx_arm();
            s_air = false;
            if (s_kb) {                  /* APRS -> CABLE */
                kb_stop();
                s_kb = false;
                s_claimed = s_ser && s_ser->claim();
            } else if (s_bt) {           /* BLE -> APRS */
                if (BT_IsAvailable())
                    BT_Init(0);
                s_bt = false;
                s_kb = true;
                (void)kb_start();
            } else {
                if (s_ser && s_claimed)
                    s_ser->release();
                s_claimed = false;
                s_bt = true;
                if (BT_IsAvailable())
                    BT_Init(bt_rx);
            }
            save_mode();
            s_redraw = true;
            break;
        }
        case KEY_5:
            if ((s_bt && BT_IsAvailable() && BT_IsConnected()) || (!s_bt && !s_kb && s_claimed))
                kiss_ready();            /* resync a stalled host by hand */
            break;
        case KEY_0:
            s_rx = 0;
            s_in = 0;
            s_airframes = 0;
            s_drops = 0;
            s_denied = 0;
            s_wfail = 0;
            s_kb_bytes = 0;
            s_kb_eop = s_kb_ewhy = 0;
            s_redraw = true;
            break;
        default:
            break;
    }
    return APPS_STAY;
}

/* The firmware writes its own REG_72 (1200 bit clock) and REG_5D (250-byte window) at every arm: put ours in then and
 * restart the receive FIFO. Never mid-window: once our long window is set this is a no-op until the next arm. */
static void rx_patch(void)
{
    uint16_t r = BK4819_ReadRegister(0x58), r59;
    uint16_t d = BK4819_ReadRegister(0x5D), c = BK4819_ReadRegister(0x72);

    if (!s_os || !(r & 1u))
        return;                          /* not ours, or FSK receive not on */
    if ((d & 0x00E0u) == 0x00E0u && c == 24778u)
        return;
    r59 = (uint16_t)(BK4819_ReadRegister(0x59) & 0x00FFu);
    BK4819_WriteRegister(0x72, 24778u);  /* 2400: two samples a bit */
    BK4819_WriteRegister(0x5D, (uint16_t)(d | 0x00E0u));
    BK4819_WriteRegister(0x59, (uint16_t)(0x4000u | r59));
    BK4819_WriteRegister(0x59, (uint16_t)(0x1000u | r59));
}

/* ---- 2 samples a bit: the chip's bit clock runs free from the sync it found in noise, so at 1200 its samples
 * land anywhere in our bits. At 2400 one of the two sample streams is always near the middle of the bits: both are
 * decoded here (NRZI, flags, bit stuffing, FCS), the first good copy of a frame goes to the host. */
#define DX_MAX   332u                    /* longest frame kept, FCS included */
#define DX_AT    8192u                   /* in the scratch RAM, past the BLE link's buffers */
typedef struct {
    uint8_t  lvl, ones, ok;
    uint16_t nb;                         /* bits collected since the last flag */
    uint8_t  buf[DX_MAX];
} Dx_t;
static Dx_t    *s_dx;                    /* [4] in the scratch RAM, 0 if there is no room */
static uint8_t  s_dxph;                  /* which stream the next sample goes to */
static uint16_t s_dxlast;                /* FCS of the last frame sent, and when */
static uint32_t s_dxms;
static uint32_t s_flagms;                /* last time two flags came back to back: a transmission is on */

/* ---- FX.25 (direwolf's): after the flags a 64-bit tag names the Reed-Solomon code, then n bytes (the bit-stuffed
 * AX.25 frame and flags, then n-k check bytes), each low bit first, NRZI like the rest. The check bytes mend up to
 * (n-k)/2 bad bytes; the mended bytes go through a frame decoder of their own. GF(256), 0x11d, fcr 1, prim 1. */
#define FX_AT    ((DX_AT + 5u * sizeof(Dx_t) + 3u) & ~3u)
#define FX_NT    11u
static const uint32_t FX_TLO[FX_NT] = { 0x8A532F3Eu, 0x00CC8FDEu, 0xF3D9B09Eu, 0x369660EEu, 0xC5835FAEu, 0x4F1CFF4Eu,
                                        0xBC09C00Eu, 0x2DBB1776u, 0xDEAE2836u, 0x543188D6u, 0xA724B796u };
static const uint32_t FX_THI[FX_NT] = { 0xB74DB7DFu, 0x26FF60A6u, 0xC7DC0508u, 0x8F056EB4u, 0x6E260B1Au, 0xFF94DC63u,
                                        0x1EB7B9CDu, 0xDBF869BDu, 0x3ADB0C13u, 0xAB69DB6Au, 0x4A4ABEC4u };
static const uint8_t  FX_N[FX_NT] = { 255, 144, 80, 48, 255, 160, 96, 64, 255, 192, 128 };
static const uint8_t  FX_K[FX_NT] = { 239, 128, 64, 32, 223, 128, 64, 32, 191, 128, 64 };
typedef struct {
    uint32_t lo, hi;                     /* the last 64 bits, the newest at the top of hi */
    uint8_t  cnt, n, k, on;
    uint16_t got;                        /* bits of the block so far */
    uint8_t  blk[256];
} Fx_t;
typedef struct {
    uint8_t alpha[256], index[256];
    uint8_t lambda[65], s[64], b[65], t[65], omega[65], reg[65], root[64], loc[64];
} Rs_t;
static Fx_t    *s_fx;                    /* [4] */
static Rs_t    *s_rs;
static Dx_t    *s_fxdx;                  /* the frame decoder for mended blocks */

static unsigned pop32(uint32_t v)
{
    v = v - ((v >> 1) & 0x55555555u);
    v = (v & 0x33333333u) + ((v >> 2) & 0x33333333u);
    return (((v + (v >> 4)) & 0x0F0F0F0Fu) * 0x01010101u) >> 24;
}

static int rs_mod(int x)
{
    while (x >= 255) {
        x -= 255;
        x = (x >> 8) + (x & 255);
    }
    return x;
}

static void rs_init(Rs_t *r)
{
    unsigned sr = 1;
    r->index[0] = 255;                   /* A0: log of zero */
    for (unsigned i = 0; i < 255u; i++) {
        r->index[sr] = (uint8_t)i;
        r->alpha[i] = (uint8_t)sr;
        sr <<= 1;
        if (sr & 0x100u)
            sr ^= 0x11Du;
    }
    r->alpha[255] = 0;
}

/* Karn's decode_rs on a full 255-byte block with nr check bytes at the end: mends it in place; bytes mended, or -1.
 * Bytes zlo..zhi-1 are padding the sender left as zeros: a "mend" there means the block is beyond repair. */
static int rs_decode(uint8_t *data, unsigned nr, unsigned zlo, unsigned zhi)
{
    Rs_t *R = s_rs;
    const unsigned n = 255u;
    int i, j, r, k, el, deg_lambda, deg_omega, count, syn = 0;
    unsigned q, tmp, num1, num2, den, discr;

    for (i = 0; i < (int)nr; i++)
        R->s[i] = data[0];
    for (j = 1; j < (int)n; j++)
        for (i = 0; i < (int)nr; i++)
            R->s[i] = R->s[i] == 0 ? data[j]
                    : (uint8_t)(data[j] ^ R->alpha[rs_mod(R->index[R->s[i]] + (1 + i))]);
    for (i = 0; i < (int)nr; i++) {
        syn |= R->s[i];
        R->s[i] = R->index[R->s[i]];
    }
    if (!syn)
        return 0;
    memset(&R->lambda[1], 0, nr);
    R->lambda[0] = 1;
    for (i = 0; i <= (int)nr; i++)
        R->b[i] = R->index[R->lambda[i]];
    r = 0;
    el = 0;
    while (++r <= (int)nr) {
        discr = 0;
        for (i = 0; i < r; i++)
            if (R->lambda[i] != 0 && R->s[r - i - 1] != 255)
                discr ^= R->alpha[rs_mod(R->index[R->lambda[i]] + R->s[r - i - 1])];
        discr = R->index[discr];
        if (discr == 255) {
            for (i = (int)nr; i > 0; i--)
                R->b[i] = R->b[i - 1];
            R->b[0] = 255;
        } else {
            R->t[0] = R->lambda[0];
            for (i = 0; i < (int)nr; i++)
                R->t[i + 1] = R->b[i] != 255 ? (uint8_t)(R->lambda[i + 1] ^ R->alpha[rs_mod((int)discr + R->b[i])])
                                             : R->lambda[i + 1];
            if (2 * el <= r - 1) {
                el = r - el;
                for (i = 0; i <= (int)nr; i++)
                    R->b[i] = R->lambda[i] == 0 ? 255
                            : (uint8_t)rs_mod(R->index[R->lambda[i]] - (int)discr + 255);
            } else {
                for (i = (int)nr; i > 0; i--)
                    R->b[i] = R->b[i - 1];
                R->b[0] = 255;
            }
            memcpy(R->lambda, R->t, nr + 1u);
        }
    }
    deg_lambda = 0;
    for (i = 0; i <= (int)nr; i++) {
        R->lambda[i] = R->index[R->lambda[i]];
        if (R->lambda[i] != 255)
            deg_lambda = i;
    }
    memcpy(&R->reg[1], &R->lambda[1], nr);
    count = 0;
    for (i = 1, k = 0; i <= 255; i++, k = rs_mod(k + 1)) {
        q = 1;
        for (j = deg_lambda; j > 0; j--)
            if (R->reg[j] != 255) {
                R->reg[j] = (uint8_t)rs_mod(R->reg[j] + j);
                q ^= R->alpha[R->reg[j]];
            }
        if (q)
            continue;
        R->root[count] = (uint8_t)i;
        R->loc[count] = (uint8_t)k;
        if (++count == deg_lambda)
            break;
    }
    if (deg_lambda != count)
        return -1;
    deg_omega = deg_lambda - 1;
    for (i = 0; i <= deg_omega; i++) {
        tmp = 0;
        for (j = i; j >= 0; j--)
            if (R->s[i - j] != 255 && R->lambda[j] != 255)
                tmp ^= R->alpha[rs_mod(R->s[i - j] + R->lambda[j])];
        R->omega[i] = R->index[tmp];
    }
    for (j = count - 1; j >= 0; j--) {
        num1 = 0;
        for (i = deg_omega; i >= 0; i--)
            if (R->omega[i] != 255)
                num1 ^= R->alpha[rs_mod(R->omega[i] + i * R->root[j])];
        num2 = R->alpha[rs_mod(R->root[j] * 0 + 255)];          /* fcr 1: root^(fcr-1) = 1 */
        den = 0;
        for (i = (deg_lambda < (int)nr - 1 ? deg_lambda : (int)nr - 1) & ~1; i >= 0; i -= 2)
            if (R->lambda[i + 1] != 255)
                den ^= R->alpha[rs_mod(R->lambda[i + 1] + i * R->root[j])];
        if (!den)
            return -1;
        if (R->loc[j] >= zlo && R->loc[j] < zhi)
            return -1;
        if (num1)
            data[R->loc[j]] ^= R->alpha[rs_mod(R->index[num1] + R->index[num2] + 255 - R->index[den])];
    }
    return count;
}

static void dx_bit(Dx_t *x, uint8_t bit);

static void fx_block(Fx_t *f)
{
    /* direwolf's layout: k bytes, then zeros up to 255 - (n - k), then the n - k check bytes */
    const unsigned nr = (unsigned)(f->n - f->k), zhi = 255u - nr;
    for (unsigned i = nr; i-- > 0u; )
        f->blk[zhi + i] = f->blk[f->k + i];
    for (unsigned i = f->k; i < zhi; i++)
        f->blk[i] = 0;
    int fixed = rs_decode(f->blk, nr, f->k, zhi);
    if (fixed > 0)
        s_fxfix = (uint16_t)(s_fxfix + (unsigned)fixed);
    s_fxdx->ok = 0;
    s_fxdx->ones = 0;
    s_fxdx->nb = 0;
    for (unsigned i = 0; i < f->k; i++)
        for (unsigned b = 0; b < 8u; b++)
            dx_bit(s_fxdx, (uint8_t)((f->blk[i] >> b) & 1u));
}

static void fx_bit(Fx_t *f, uint8_t bit)
{
    if (f->on) {
        if (!(f->got & 7u))
            f->blk[f->got >> 3] = 0;
        f->blk[f->got >> 3] |= (uint8_t)(bit << (f->got & 7u));
        if (++f->got >= (uint16_t)f->n * 8u) {
            f->on = 0;
            f->cnt = 0;
            fx_block(f);
        }
        return;
    }
    f->lo = (f->lo >> 1) | (f->hi << 31);
    f->hi = (f->hi >> 1) | ((uint32_t)bit << 31);
    if (f->cnt < 64u) {
        f->cnt++;
        return;
    }
    for (unsigned i = 0; i < FX_NT; i++) {
        unsigned d = pop32(f->lo ^ FX_TLO[i]);
        if (d > 8u)
            continue;
        d += pop32(f->hi ^ FX_THI[i]);
        if (d > 8u)
            continue;
        f->n = FX_N[i];
        f->k = FX_K[i];
        f->got = 0;
        f->on = 1;
        return;
    }
}

static void dx_reset(void)
{
    if (!s_dx) {
        uint32_t len = 0;
        uint8_t *m = SCRATCH_Get(&len);
        if (!m || len < FX_AT + 4u * sizeof(Fx_t) + sizeof(Rs_t))
            return;
        s_dx = (Dx_t *)(m + DX_AT);
        s_fxdx = &s_dx[4];
        s_fx = (Fx_t *)(m + FX_AT);
        s_rs = (Rs_t *)(m + FX_AT + 4u * sizeof(Fx_t));
        rs_init(s_rs);
    }
    for (unsigned k = 0; k < 4u; k++) {
        s_fx[k].on = 0;
        s_fx[k].cnt = 0;
        s_dx[k].ones = 0;
        s_dx[k].ok = 0;
        s_dx[k].nb = 0;
    }
    s_dxph = 0;
}

static void dx_frame(Dx_t *x, unsigned nbytes)
{
    uint16_t f;
    uint32_t now;

    if (nbytes < 18u)
        return;
    f = ax25_fcs(x->buf, nbytes - 2u);
    if (f != (uint16_t)(x->buf[nbytes - 2u] | (x->buf[nbytes - 1u] << 8)))
        return;
    now = SYSTEM_Ms();
    if (f == s_dxlast && now - s_dxms < 3000u)
        return;                          /* the other stream's copy */
    s_dxlast = f;
    s_dxms = now;
    s_rx++;
    kiss_send(x->buf, nbytes - 2u);
    s_redraw = true;
}

static void dx_bit(Dx_t *x, uint8_t bit)
{
    if (bit) {
        if (x->ones < 7u)
            x->ones++;
        if (x->ones >= 7u) {
            x->ok = 0;                   /* 7 ones: not a frame, wait for a flag */
            return;
        }
        if (x->ok) {
            if (x->nb >= DX_MAX * 8u) {
                x->ok = 0;
                return;
            }
            if (!(x->nb & 7u))
                x->buf[x->nb >> 3] = 0;
            x->buf[x->nb >> 3] |= (uint8_t)(1u << (x->nb & 7u));
            x->nb++;
        }
        return;
    }
    if (x->ones == 5u) {                 /* a stuffed 0 */
        x->ones = 0;
        return;
    }
    if (x->ones == 6u) {                 /* a flag: what came before it is a frame, if it fits */
        if (x->ok && x->nb == 7u)
            s_flagms = SYSTEM_Ms();      /* flag right after flag: a preamble or a frame's end */
        if (x->ok && x->nb >= 7u && !((x->nb - 7u) & 7u))
            dx_frame(x, (x->nb - 7u) >> 3);
        x->ok = 1;
        x->nb = 0;
        x->ones = 0;
        return;
    }
    x->ones = 0;
    if (x->ok) {
        if (x->nb >= DX_MAX * 8u) {
            x->ok = 0;
            return;
        }
        if (!(x->nb & 7u))
            x->buf[x->nb >> 3] = 0;
        x->nb++;
    }
}

static void dx_sample(uint8_t lv)
{
    unsigned p = s_dxph;
    Dx_t *x = &s_dx[p];
    uint8_t bit = (uint8_t)(lv == x->lvl);   /* NRZI: no change = 1 */

    if (++s_dxph > s_os)
        s_dxph = 0;
    x->lvl = lv;
    fx_bit(&s_fx[p], bit);
    dx_bit(x, bit);
}

static void dx_word(uint16_t w)
{
    uint8_t b[2] = { (uint8_t)w, (uint8_t)(w >> 8) };   /* low byte first on air, its high bit first */
    for (unsigned i = 0; i < 2u; i++)
        for (int k = 7; k >= 0; k--)
            dx_sample((uint8_t)((b[i] >> k) & 1u));
}

/* A window ends after its 2042 bytes (6.8 s) wherever it is, maybe in a frame; the next one starts at the next sync, and
 * the chip finds none while a strong signal is on. So a window over 5 s old is restarted early in a quiet moment: no
 * squelch for 300 ms and no flag pair in the decoder for 1 s (RADIO_Carrier alone missed our transmissions). */
static uint32_t s_wstart, s_quiet;
static void win_tick(void)
{
    uint32_t now = SYSTEM_Ms();

    if (RADIO_Carrier())
        s_quiet = now;
    if (!s_os || now - s_wstart < 5000u || now - s_quiet < 300u || now - s_flagms < 1000u)
        return;
    s_wstart = now;
    s_quiet = now;
    FSKRX_Start(s_rxmode);               /* rx_patch (REG_5D, REG_72) follows on this tick */
}

/* feed the app's decoder with the words the chip took since the last tick */
static void raw_stream(void)
{
    static uint16_t lw, ls;
    const FskRxStat_t *st = FSKRX_Stat();
    uint16_t w[FSKRX_RAW];
    unsigned n, d, i;

    if (!st)
        return;
    if (st->syncs != ls) {
        ls = st->syncs;
        s_wstart = SYSTEM_Ms();
        dx_reset();                      /* a new window: the samples start over */
    }
    d = (uint16_t)(st->words - lw);
    if (!d)
        return;
    lw = st->words;
    n = FSKRX_Raw(w);
    if (d > n) {                         /* fell behind: what is left is not contiguous */
        dx_reset();
        d = n;
    }
    if (s_os && s_dx)
        for (i = n - d; i < n; i++)
            dx_word(w[i]);
}

static AppsResult_t tick(bool full)
{
    uint8_t rb[READ_MAX];
    unsigned round, k;

    if (!s_open)
        return APPS_STAY;
    {
        uint8_t ls = link_state();
        if (ls != s_link_seen) {
            s_link_seen = ls;
            s_redraw = true;
        }
    }
    if ((full || s_redraw) && !(s_os && SYSTEM_Ms() - s_flagms < 1500u)) {   /* no redraw (~80 ms) mid-transmission */
        draw();
        s_redraw = false;
    }
    if (s_kb) {
        if (!s_kbw)
            (void)kb_start();            /* BLE was busy at the start: try again */
        kb_service();
        if (!kb_link_up()) {
            s_bthead = s_bttail = 0;
            s_btover = false;
            kiss_reset();
            s_air = false;
        } else if (s_btover) {
            s_bthead = s_bttail = 0;
            s_btover = false;
            kiss_reset();
        } else if (s_bthead != s_bttail) {
            uint16_t guard = BT_RING;
            while (s_bthead != s_bttail && guard--) {
                uint8_t b = s_btrx[s_bttail];
                s_bttail = (uint16_t)((s_bttail + 1u) & (BT_RING - 1u));
                kiss_byte(b);
            }
            s_last_rx = gAppsUptimeMs;
        }
    } else if (s_bt) {
        if (BT_IsAvailable())
            BT_Init(bt_rx);              /* core's bg_tick may have lent it to the monitor */
        if (!BT_IsConnected()) {
            s_bthead = s_bttail = 0;
            s_btover = false;
            kiss_reset();
            s_air = false;
            return APPS_STAY;
        }
        if (s_btover) {                  /* lost a byte: resync at the next FEND */
            s_bthead = s_bttail = 0;
            s_btover = false;
            kiss_reset();
        } else if (s_bthead != s_bttail) {
            uint16_t guard = BT_RING;
            while (s_bthead != s_bttail && guard--) {
                uint8_t b = s_btrx[s_bttail];
                s_bttail = (uint16_t)((s_bttail + 1u) & (BT_RING - 1u));
                kiss_byte(b);
            }
            s_last_rx = gAppsUptimeMs;
        }
    } else {
        if (!s_claimed)
            s_claimed = s_ser && s_ser->claim();   /* e.g. after a busy link clears */
        if (!s_claimed)
            return APPS_STAY;

        for (round = 0; round < DRAIN_MAX; round++) {
            uint16_t n = s_ser->read(rb, (uint16_t)sizeof rb), i;
            if (n == 0u)
                break;
            s_last_rx = gAppsUptimeMs;
            for (i = 0; i < n; i++)
                kiss_byte(rb[i]);
        }
    }

    if (s_air)
        csma();

    for (k = 0; k < RX_POLL_MAX; k++) {
        const uint8_t *f;
        unsigned n = FSKRX_Poll(&f);
        if (n == 0u)
            break;
        s_rx++;
        kiss_send(f, n);
        s_redraw = true;
    }
    win_tick();
    rx_patch();
    raw_stream();
    return APPS_STAY;
}

USER_APP_RX("TNC BLE", enter, key, tick, leave,
         "HOST RNS + KISS 224 MTU\n"
         "CABLE 115200 8N1 OR BLE\n"
         "* RX 1200/2200 / 2400\n"
         "4 CABLE/BLE/APRS LINK\n"
         "APRS: PHONE KISS TNC\n"
         "5 SEND READY TO HOST\n"
         "0 RESET COUNTERS\n"
         "BLE: PAIR ONCE WITH\n"
         "BLUETOOTH ON (CODE)\n"
         "EXIT BACK");
