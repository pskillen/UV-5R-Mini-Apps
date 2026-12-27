// APRS KISS: KISS over Bluetooth LE, both ways. Heard packets go to the phone, and the phone can transmit.
/*
 *
 * What the app does:
 * Heard AX.25 frames are sent to the phone as KISS over Bluetooth Low Energy.
 * KISS from the phone is transmitted by the radio, after the radio's own transmit checks.
 * The system firmware is not replaced. The app is installed like any other OpenUV app.
 *
 * Using it on the radio:
 * MENU -> APPS -> APRS KISS.
 * Set MODULATION to APRS KISS, otherwise the built-in APRS app takes the modem.
 * 2 tunes 144.800 MHz. 3 tunes 144.390 MHz.
 * UP / DOWN steps through the official APRS frequencies (1.96).
 * * switches receive tones between 1200/1800 and 1200/2400.
 * 0 clears the counters. 5 drops the link and starts advertising again.
 * 8 cycles the BLE advertising address (gBtRaw.addr, OpenUV 1.0.26+):
 * PUBLIC (2, default), STATIC (1, static random) or PRIVATE (0, rotating).
 * EXIT leaves the app running if MODULATION is APRS KISS.
 *
 * The phone:
 * The radio shows up as UV5RKISS. The service is the same BLE KISS that aprs.fi uses.
 * Standard APRSdroid uses Classic Bluetooth SPP or TCP KISS rather than BLE KISS
 * directly (use a local BLE-to-TCP KISS bridge if connecting APRSdroid or ATAK).
 * A connected phone can key the transmitter when the radio's checks allow it.
 */
/* APRS KISS: a UV-5R Mini app that is a KISS TNC over Bluetooth LE.
 *
 * Radio to phone: a frame FSKRX_Poll accepts (FCS already removed) is wrapped as one KISS data
 * frame and notified on the RX characteristic. The phone concatenates notifications.
 * Phone to radio: a KISS data frame written to the TX characteristic is sent with RADIO_SendAfsk
 * after RADIO_TxRefusal and RADIO_StartTx, so the radio's own TX lock still applies. The FCS is
 * added here. The phone supplies the AX.25 header; this app does not insert a call sign.
 *
 * The service is the one aprs.fi documents (hessu/aprs-specs BLE-KISS-API):
 *   00000001-ba2a-46c9-ae49-01b0961f68bb  service
 *   00000002-ba2a-46c9-ae49-01b0961f68bb  TX, phone writes
 *   00000003-ba2a-46c9-ae49-01b0961f68bb  RX, phone subscribes
 * ATT MTU stays 23. The name in the advertising packet is UV5RKISS.
 *
 * KISS commands that stick: data, TX delay, persistence, slot time, full duplex.
 * TX tail is stored and shown. The firmware always ends a frame with 3 flags, and that call is
 * not something an app can change. SetHardware and Return are counted and ignored.
 *
 * A phone that connects can key the transmitter whenever the tuned channel passes the TX lock.
 * Pairing is rejected so aprs.fi can connect without the radio's passkey.
 *
 * Store and forward (1.1): while no client is subscribed, heard frames go into a 2 KB RAM ring
 * (fcache.c), oldest dropped when full, exact duplicates within 30 s dropped. When a client
 * subscribes they are notified oldest first. A client that writes KISS SetHardware "AGE" gets an
 * AGE frame (SetHardware, "AGE" + seconds) before each cached frame, so it can date them; other
 * clients just receive the frames. An AGE client also gets one SetHardware "END" frame once the
 * cache is empty, so a client with a short time budget (a watch background task) can disconnect. The ring lives in Work, on the FM heap, and is lost when the
 * mode ends or the radio is switched off.
 *
 * Telemetry (1.92): a client that writes SetHardware "TEL" gets battery and RSSI frames, at once and every 30 s
 * (kiss.h). Opt-in like AGE, so other clients never see them.
 *
 * Station and distance (1.93): line 5 shows the source callsign of the last heard frame and, when the
 * frame carries a position and the radio's own position is known, the distance ("N0CALL-7 22.1KM").
 * Own position is learned from a position report the connected client (the watch) transmits, and kept
 * in the app's storage together with the RX mode.
 *
 * Clean receive setup (1.93): enter(), also when the app is opened again from the background, sets FM, wide, no tones and no
 * PTT-ID, applies them and restarts the FSK receiver, as OpenUV's built-in APRS app does. The restart also
 * empties the modem's RX FIFO. Line 4 shows FSKRX_Stat(): syncs found, good frames, bad FCS.
 *
 * Distance units (1.94): 9 cycles the units of the distance on line 5: km (M/KM), mi (FT/MI), NM (FT/NM).
 * Line 5 is drawn again from the last heard frame, and the status line says UNITS KM, UNITS MI or UNITS NM.
 * The choice is kept in the app's storage with the RX mode and own position.
 *
 * Help screen (1.95): A/B switches between the status screen and a help screen with the keys. A/B or EXIT
 * returns to the status screen. Only the drawing changes; receiving, KISS and Bluetooth go on. The status
 * screen says "PRESS A/B FOR HELP" on its bottom row.
 *
 * Standalone APRS (1.97): compass bearing on line 5; key 1 sends the last learned position frame as a
 * manual beacon; key 4 opens the last 8 heard stations; key 6 opens the last 4 incoming messages to our
 * callsign with 1-5 quick replies and automatic ACK while no BLE client is subscribed; key 7 cycles the
 * auto-beacon interval (OFF, 10M, 15M, 30M), also skipped while a BLE client is subscribed.
 */
/* Known Limitations / Known Bugs (stock OpenUV 1.0.26 + BLE KISS):
 * 1. RX frame length (OpenUV firmware): FSKRX_Poll / AX25_RxBit hard-limits received frames to
 *    AX25_MIN_FRAME=18..AX25_MAX_FRAME=256 bytes including 2-byte FCS (16..254 bytes KISS payload).
 *    Incoming 15-byte AX.25 S/U control frames without digipeaters (SABM/UA/RR/DISC) and incoming
 *    frames > 254 bytes payload (e.g. long Enhanced Messaging / 256-byte info + path) are dropped by
 *    the firmware modem on RX, even though TX supports 15..330 bytes via RADIO_SendAfsk.
 * 2. TX queue depth: KISS_AIR_SLOTS = 4 frames. Bursts larger than 4 frames while transmitting at
 *    1200 bps drop excess frames (counted in D).
 * 3. BLE ATT MTU = 23: single 27-byte Link Layer ACL packet per PDU (max 20 KISS bytes per write or
 *    notification); clients stream-reassemble across packets. No L2CAP TX fragmentation.
 * 4. No CAT / frequency control over BLE KISS: clients like Radio Messenger cannot auto-switch
 *    between APRS and Enhanced frequencies; tune manually on the radio (keys 2/3 or UP/DOWN).
 * 5. Fixed TX tail: KISS TXTAIL is stored and displayed, but RADIO_SendAfsk always sends 3 post-flags
 *    (~20 ms at 1200 bps) and blocks the main loop for the full transmit duration.
 * 6. Half-duplex 1200 bps Bell 202 AFSK only: KISS Full Duplex skips CSMA but the BK4819 cannot
 *    receive while transmitting; no 9600 bps G3RUH or FX.25 FEC.
 * 7. No BLE pairing / encryption: SMP pairing is rejected so iOS/Android/watch KISS clients connect
 *    without a passkey; any connected client can key PTT when radio TX checks pass.
 */
#include "app/userapp.h"
#include "bt/bt.h"
#include "radio/ax25.h"
#include "radio/fskrx.h"
#include "aprspos.h"
#include "store/name.h"
#include "kiss.h"
#include "gatt_kiss.h"
#include "fcache.h"

#define APP_MODE 1
#define APP_BT 1
#define APP_VERSION "2.00"
#define APP_SYSTEM "1.0.26"
#define APP_NEEDS "BT_Raw"
#define APP_WARN "A connected BLE client can key the transmitter on the current frequency when the radio's own TX checks allow it."

#define RING 1024u
/* After a client subscribes, cached frames wait this long for a SetHardware "AGE" request before they
 * are sent without AGE frames. A client that writes "AGE" before it subscribes gets them at once. */
#define CACHE_HOLD_MS 1500u
/* A client that asked for TEL frames gets one this often (kiss.h). */
#define TEL_EVERY_MS 30000u
#define MODE_KEY 0x41504B31u
#define FREQ_EU 14480000u
#define FREQ_US 14439000u

/* Official 2 m / 70 cm APRS frequencies (1200 baud), in frequency order, with a short region tag (1.96).
 * Sources: Wikipedia "Automatic Packet Reporting System" frequency list, aprs.world country table (July 2026),
 * ARISS current status (ISS APRS on 437.825 MHz). Frequencies are in 10 Hz units, as gVfo.freq. */
typedef struct {
	uint32_t hz;
	char     tag[8];
} AprsFreq_t;

static const AprsFreq_t APRS_FREQS[] = {
	{ 14439000u, "NA/SEA" },   /* North America, Colombia, Chile, Indonesia, Malaysia, Singapore, Thailand */
	{ 14457500u, "NZ" },       /* New Zealand */
	{ 14462000u, "KR" },       /* South Korea */
	{ 14464000u, "CN/TW" },    /* China, Taiwan, Hong Kong (1200 baud); Japan uses it for 9600 baud */
	{ 14466000u, "JP" },       /* Japan, 1200 baud */
	{ 14480000u, "EU/AF" },    /* Europe, Africa, Russia, Middle East */
	{ 14493000u, "AR/UY" },    /* Argentina, Uruguay, Paraguay, Panama */
	{ 14517500u, "AU" },       /* Australia */
	{ 14552500u, "TH" },       /* Thailand, also in use beside 144.390 */
	{ 14557000u, "BR" },       /* Brazil */
	{ 14582500u, "SAT" },      /* APRS satellites, formerly the ISS */
	{ 43782500u, "ISS" },      /* ISS APRS, 70 cm */
};
#define APRS_NFREQ (sizeof APRS_FREQS / sizeof APRS_FREQS[0])

/* Index of the preset the radio is on, or -1. */
static int preset_of(uint32_t hz)
{
	unsigned i;

	for (i = 0; i < APRS_NFREQ; i++)
		if (APRS_FREQS[i].hz == hz)
			return (int)i;
	return -1;
}

enum { RK_ACL = 1, RK_UP = 2, RK_DOWN = 3 };
enum { VIEW_MAIN = 0, VIEW_HELP = 1, VIEW_STA = 2, VIEW_MSG = 3 };
#define BCN_MAX 128u
#define STA_MAX 8u
#define MSG_MAX 4u

typedef struct {
	char     call[10];
	uint32_t ms;
	int32_t  lat, lon;
	uint8_t  has_pos;
} Station;

typedef struct {
	char     from[10];
	char     text[44];
	char     msgno[6];
	uint32_t ms;
	uint8_t  unread;
} InMsg;

typedef struct {
	Kiss     kiss;
	KissGatt gatt;
	uint8_t  adv[31];
	uint8_t  adv_len;
	volatile uint32_t rr, rw;
	uint8_t  ring[RING];
	volatile uint8_t lost;
	volatile uint8_t down_pending;
	volatile uint16_t down_handle;
	volatile uint8_t done;
	uint8_t  sent, slack, up, modem, bt_ok, rxmode, warn;
	uint16_t handle;
	uint8_t  l2[64];
	uint8_t  l2n;
	uint8_t  pend[27];
	uint8_t  pend_n;
	uint16_t pend_cid;
	uint8_t  ob[768];
	uint16_t ob_n;
	uint8_t  enc[KISS_ENCODE_MAX];
	uint8_t  scratch[KISS_AIR_MAX];    /* shared off-stack frame buffer for pump_cache() and try_tx() */
	char     last[22];
	char     why[22];
	uint16_t nrx, ntx, ndeny, nmiss;
	uint32_t csma_next, csma_start, tx_ms;
	char     shown[8][22];
	char     shown_right[8];
	FCache   cache;                    /* heard while no client was subscribed (fcache.h) */
	uint32_t sub_ms;                   /* when the client subscribed */
	uint8_t  sub_seen;
	uint8_t  end_sent;                 /* the END frame went to this AGE client */
	uint16_t nfwd;                     /* cached frames handed to a client */
	uint8_t  addrmode;                 /* gBtRaw.addr: 0 private, 1 static random, 2 public (static-addr branch) */
	uint16_t rssi_last;                /* raw RSSI right after the last frame was heard, 0 none yet (1.92) */
	uint32_t rssi_ms;                  /* when that was */
	uint32_t tel_ms;                   /* when the last TEL frame was queued */
	uint16_t ntel;                     /* TEL frames queued */
	uint8_t  own_known;                /* own position known (1.93) */
	int32_t  own_lat, own_lon;          /* own position, hundredths of a minute */
	uint8_t  own_dirty;                /* own position, RX mode or units not saved yet */
	uint8_t  units;                    /* distance units: 0 km, 1 mi, 2 NM (1.94) */
	uint8_t  last_frame[KISS_PAYLOAD_MAX]; /* last heard frame shown on line 5, to draw it again in other units */
	uint16_t last_len;                 /* its length, 0 none or not shown as station and distance */
	uint8_t  view;                     /* active view: main, help, stations, messages (1.97) */
	uint8_t  view_drawn;               /* which view is currently on screen */
	uint8_t  view_dirty;               /* redraw active sub-view */
	uint32_t view_ms;                  /* last time a sub-view was drawn */
	char     own_call[10];             /* learned from transmitted AX.25 frames (1.97) */
	uint8_t  bcn_frame[BCN_MAX];       /* last transmitted position frame, without FCS */
	uint8_t  bcn_len;                  /* length of bcn_frame, 0 none yet */
	uint8_t  bcn_mode;                 /* auto-beacon: 0 OFF, 1 10M, 2 15M, 3 30M */
	uint32_t bcn_ms;                   /* last auto-beacon timestamp */
	uint32_t ack_ms;                   /* last auto-ACK timestamp */
	Station  sta[STA_MAX];             /* last 8 unique heard stations */
	uint8_t  nsta;
	InMsg    msgs[MSG_MAX];            /* last 4 incoming messages to own callsign */
	uint8_t  nmsg;
	uint8_t  msg_sel;                  /* selected message in VIEW_MSG */
	char     msg_stat[22];             /* last quick-reply status shown in VIEW_MSG */
} Work;

static Work   *s_w;
static uint8_t s_mode;

_Static_assert(sizeof(Work) > 1024, "Work must be larger than the Bluetooth-heap filler");

/* BTRAM is 0x3000..0xC000 (src/firmware.ld). A block there is wiped the next time Bluetooth starts.
 * The block we keep has to land on the FM heap, which outlives that. */
static int in_btram(const void *p)
{
	uintptr_t a = (uintptr_t)p;

	return a >= 0x3000u && a < 0xC000u;
}

static Work *alloc_work(void)
{
	void *pad[40];
	int n = 0, i;
	Work *w;

	for (i = 0; i < 40; i++) {
		void *p = malloc(1024);

		if (!p)
			break;
		if (!in_btram(p)) {
			free(p);
			break;
		}
		pad[n++] = p;
	}
	w = malloc(sizeof *w);
	for (i = 0; i < n; i++)
		free(pad[i]);
	if (w && in_btram(w)) {
		free(w);
		return 0;
	}
	return w;
}

static __attribute__((noinline)) char *ps(char *o, const char *s)
{
	return Put(o, s);
}

static __attribute__((noinline)) char *pi(char *o, int v)
{
	return PutInt(o, v);
}

static __attribute__((noinline)) void clr(const char *l, const char *r)
{
	Clear(l, r);
}

static void set_text(char *dst, unsigned cap, const char *src)
{
	unsigned i = 0;

	if (!src)
		src = "";
	while (src[i] && i + 1u < cap) {
		dst[i] = src[i];
		i++;
	}
	while (i < cap)
		dst[i++] = 0;
}

static __attribute__((noinline)) void say(Work *w, const char *s, uint8_t warn)
{
	w->warn = warn;
	set_text(w->why, sizeof w->why, s);
}

static __attribute__((noinline)) char *kv(char *o, char k, int v)
{
	*o++ = ' ';
	*o++ = k;
	return pi(o, v);
}

static __attribute__((noinline)) void upstr(char *s)
{
	while (*s) {
		if (*s >= 'a' && *s <= 'z')
			*s = (char)(*s - 32);
		s++;
	}
}

static const char ADDR_TAG[3][8] = { "PRIVATE", "STATIC", "PUBLIC" };
static const char UNIT_TAG[3][3] = { "KM", "MI", "NM" };

static int ring_put(Work *w, uint8_t kind, const uint8_t *p, unsigned n)
{
	uint32_t rw = w->rw, rr = w->rr;
	unsigned i;

	if (n > 31u || (uint32_t)(rw - rr) + 2u + n > RING) {
		w->lost = 1;
		return 0;
	}
	w->ring[rw++ & (RING - 1u)] = kind;
	w->ring[rw++ & (RING - 1u)] = (uint8_t)n;
	for (i = 0; i < n; i++)
		w->ring[rw++ & (RING - 1u)] = p[i];
	w->rw = rw;
	return 1;
}

/* The stored length, or 0 when the ring is empty. A record that does not fit sets kind to 0. */
static unsigned ring_get(Work *w, uint8_t *kind, uint8_t *buf, unsigned max)
{
	uint32_t rr = w->rr, rw = w->rw;
	unsigned n, i;

	if (rr == rw)
		return 0;
	*kind = w->ring[rr++ & (RING - 1u)];
	n = w->ring[rr++ & (RING - 1u)];
	for (i = 0; i < n; i++) {
		uint8_t b = w->ring[rr++ & (RING - 1u)];

		if (i < max)
			buf[i] = b;
	}
	w->rr = rr;
	if (n > max) {
		w->lost = 1;
		*kind = 0;
		return 1;
	}
	return n;
}

static bool on_acl(const uint8_t *p, uint16_t size)
{
	Work *w = gBtRaw.own;

	if (!w)
		return true;
	if (size < 4u || size > 31u) {
		w->lost = 1;
		return true;
	}
	ring_put(w, RK_ACL, p, size);
	return true;
}

static bool on_evt(const uint8_t *p, uint16_t n)
{
	Work *w = gBtRaw.own;

	if (!w || !n)
		return false;
	if (p[0] == 0x13 && n >= 3u) {
		unsigned i, c = p[2];

		for (i = 0; i < c && 7u + 4u * i <= n; i++) {
			const uint8_t *e = p + 3 + 4 * i;
			uint16_t h = (uint16_t)((e[0] | (e[1] & 0x0Fu) << 8));

			if (w->up && h == w->handle)
				w->done = (uint8_t)(w->done + e[2]);
		}
		return true;
	}
	if (p[0] == 0x05 && n >= 6u) {
		uint8_t b[2];

		b[0] = p[3];
		b[1] = p[4];
		if (!ring_put(w, RK_DOWN, b, 2)) {
			w->down_handle = (uint16_t)((p[3] | (p[4] << 8)) & 0x0FFFu);
			w->down_pending = 1;
		}
		return true;
	}
	if (p[0] == 0x3E && n >= 7u && p[2] == 0x01) {
		uint8_t b[4];

		if (p[3])
			return true;                                 /* the link was not made */
		b[0] = p[3];
		b[1] = p[4];
		b[2] = p[5];
		b[3] = p[6];
		ring_put(w, RK_UP, b, 4);
		return true;
	}
	return false;
}

static const char *link_name(const Work *w)
{
	if (!w->bt_ok)
		return "NO BT";
	if (w->up && w->gatt.cccd)
		return "LIVE";
	if (w->up)
		return "LINK";
	return "ADV";
}

static int room(Work *w)
{
	uint8_t out = (uint8_t)(w->sent - w->done);

	if (w->slack > out)
		w->slack = out;
	if ((uint8_t)(out - w->slack) < 4u)
		return 1;
	if ((uint32_t)(gAppsUptimeMs - w->tx_ms) <= 1000u)
		return 0;
	w->slack++;
	w->tx_ms = gAppsUptimeMs;
	return 1;
}

static int send_l2(Work *w, uint16_t cid, const uint8_t *payload, unsigned n)
{
	uint8_t pkt[31];
	unsigned total = 4u + n;

	if (!w->up || n > 23u || total > 27u || !room(w))
		return 0;
	pkt[0] = (uint8_t)w->handle;
	pkt[1] = (uint8_t)((w->handle >> 8) & 0x0Fu);          /* first packet, not flushable, as the firmware sends */
	pkt[2] = (uint8_t)total;
	pkt[3] = 0;
	pkt[4] = (uint8_t)n;
	pkt[5] = (uint8_t)(n >> 8);
	pkt[6] = (uint8_t)cid;
	pkt[7] = (uint8_t)(cid >> 8);
	if (n)
		memcpy(pkt + 8, payload, n);
	le_hci_send_acl_packet(pkt, (uint16_t)(4u + total));
	w->sent++;
	w->tx_ms = gAppsUptimeMs;
	return 1;
}

static void queue_or_send(Work *w, uint16_t cid, const uint8_t *p, unsigned n)
{
	if (!n || n > sizeof w->pend || w->pend_n)
		return;
	if (send_l2(w, cid, p, n))
		return;
	memcpy(w->pend, p, n);
	w->pend_n = (uint8_t)n;
	w->pend_cid = cid;
}

static int flush_pend(Work *w)
{
	if (!w->pend_n)
		return 1;
	if (!send_l2(w, w->pend_cid, w->pend, w->pend_n))
		return 0;
	w->pend_n = 0;
	return 1;
}

static void on_phone(void *user, const uint8_t *p, unsigned n)
{
	Work *w = user;

	if (w && n)
		kiss_write(&w->kiss, p, n);
}

static void l2_in(Work *w, const uint8_t *f, unsigned n)
{
	uint16_t cid, len;
	uint8_t rsp[23];
	int rn;

	if (n < 4u)
		return;
	len = (uint16_t)(f[0] | f[1] << 8);
	cid = (uint16_t)(f[2] | f[3] << 8);
	if (4u + len > n || len > 60u)
		return;
	f += 4;
	if (cid == 4u) {
		rn = kiss_gatt_att(&w->gatt, f, len, rsp, sizeof rsp, on_phone, w);
		if (rn > 0)
			queue_or_send(w, 4, rsp, (unsigned)rn);
	} else if (cid == 6u) {
		uint8_t fail[2] = { 5, 5 };

		queue_or_send(w, 6, fail, 2);
	} else if (cid == 5u && len >= 1u && !(f[0] & 1u)) {
		uint8_t rej[6] = { 1, len >= 2u ? f[1] : 0, 2, 0, 0, 0 };

		queue_or_send(w, 5, rej, 6);
	}
}

static void acl_in(Work *w, const uint8_t *p, unsigned n)
{
	uint16_t handle = (uint16_t)((p[0] | p[1] << 8) & 0x0FFFu);
	uint16_t flags = (uint16_t)(p[1] & 0x30u);
	uint16_t len = (uint16_t)(p[2] | p[3] << 8);
	const uint8_t *pl = p + 4;

	if (!w->up || handle != w->handle)
		return;
	if (4u + len > n) {
		w->l2n = 0;
		return;
	}
	if (flags == 0x10u) {
		if (!w->l2n || (unsigned)w->l2n + len > sizeof w->l2) {
			w->l2n = 0;
			return;
		}
		memcpy(w->l2 + w->l2n, pl, len);
		w->l2n = (uint8_t)(w->l2n + len);
	} else {
		if (len > sizeof w->l2) {
			w->l2n = 0;
			return;
		}
		memcpy(w->l2, pl, len);
		w->l2n = (uint8_t)len;
	}
	if (w->l2n >= 4u) {
		unsigned want = 4u + (w->l2[0] | (w->l2[1] << 8));

		if (w->l2n >= want) {
			l2_in(w, w->l2, w->l2n);
			w->l2n = 0;
		}
	}
}

static void link_down(Work *w, uint16_t handle)
{
	handle = (uint16_t)(handle & 0x0FFFu);
	if (w->up && handle != w->handle)
		return;
	w->up = 0;
	w->gatt.cccd = 0;
	w->pend_n = 0;
	w->l2n = 0;
	gBtRaw.links = 0;
	if (gBtRaw.acl == on_acl)
		BT_Raw(true);
}

static void link_up(Work *w, uint16_t handle, uint8_t role)
{
	static const uint8_t ask[12] = { 0x12, 1, 8, 0, 24, 0, 40, 0, 0, 0, 0x90, 0x01 };

	handle = (uint16_t)(handle & 0x0FFFu);
	if (role != 1u) {
		ll_hci_disconnect(handle, 0x13);
		return;
	}
	if (w->up) {
		/* Replace a stale handle instead of rejecting the new connection. */
		if (w->handle != handle)
			ll_hci_disconnect(w->handle, 0x13);
		w->up = 0;
		w->gatt.cccd = 0;
		w->pend_n = 0;
		w->l2n = 0;
		gBtRaw.links = 0;
	}
	w->handle = handle;
	w->sent = w->done = w->slack = 0;
	w->l2n = 0;
	w->pend_n = 0;
	w->ob_n = 0;
	w->gatt.cccd = 0;
	w->gatt.mtu = KISS_ATT_MTU;
	kiss_parser_reset(&w->kiss);
	w->kiss.age = 0;                       /* each client asks for AGE frames itself */
	w->kiss.tel = 0;                       /* and for TEL frames */
	w->kiss.tel_ask = 0;
	w->sub_seen = 0;
	w->end_sent = 0;
	w->up = 1;
	gBtRaw.links = 1;
	w->tx_ms = gAppsUptimeMs;
	queue_or_send(w, 5, ask, sizeof ask);
}

static void pump_in(Work *w)
{
	if (w->down_pending) {
		uint16_t h = w->down_handle;

		w->down_pending = 0;
		link_down(w, h);
	}
	if (w->lost) {
		w->lost = 0;
		w->l2n = 0;
	}
	if (!flush_pend(w))
		return;
	for (;;) {
		uint8_t kind, buf[31];
		unsigned n;

		if (w->pend_n)
			break;
		n = ring_get(w, &kind, buf, sizeof buf);
		if (!n)
			break;
		if (kind == RK_ACL)
			acl_in(w, buf, n);
		else if (kind == RK_UP)
			link_up(w, (uint16_t)(buf[1] | buf[2] << 8), buf[3]);
		else if (kind == RK_DOWN)
			link_down(w, (uint16_t)(buf[0] | buf[1] << 8));
	}
}

static void pump_out(Work *w)
{
	while (w->up && w->gatt.cccd && w->ob_n && !w->pend_n && room(w)) {
		uint8_t att[23];
		unsigned pn = kiss_gatt_notify(w->ob, w->ob_n, att, sizeof att);
		unsigned took;

		if (pn < 4u || pn - 3u > w->ob_n || !send_l2(w, 4, att, pn))
			break;
		took = pn - 3u;
		{
			unsigned i, left = w->ob_n - took;

			for (i = 0; i < left; i++)
				w->ob[i] = w->ob[took + i];
			w->ob_n = (uint16_t)left;
		}
	}
}

static int tx_frame(Work *w, const uint8_t *frame, unsigned n, const char *ok_msg);

static __attribute__((noinline)) int queue_tx(Work *w, const uint8_t *frame, unsigned n, const char *ok_msg)
{
	if (!kiss_queue(&w->kiss, frame, n)) {
		say(w, "TX QUEUE FULL", 1);
		return 0;
	}
	if (ok_msg)
		say(w, ok_msg, 0);
	return 1;
}

/* 1.98: frames this app builds itself (beacon, auto-ACK, quick reply) join the KISS TX queue, so they
 * wait for a clear channel and use the KISS persistence and slot time like frames from the phone. */
static __attribute__((noinline)) int tx_ui(Work *w, const uint8_t *info, unsigned ilen, const char *ok_msg)
{
	uint8_t txf[128];
	unsigned tlen = ilen ? AX25_BuildUi(txf, sizeof txf, "APZUV5", w->own_call, "WIDE1-1,WIDE2-1", info, ilen) : 0u;

	return tlen ? queue_tx(w, txf, tlen, ok_msg) : 0;
}

static __attribute__((noinline)) void record_station(Work *w, const uint8_t *frame, unsigned len)
{
	char call[10];
	int32_t lat = 0, lon = 0;
	int has_pos;
	unsigned idx;
	Station s;

	if (!aprspos_source(frame, len, call))
		return;
	has_pos = aprspos_position(frame, len, &lat, &lon);
	for (idx = 0; idx < w->nsta; idx++) {
		unsigned k = 0;
		while (w->sta[idx].call[k] == call[k] && call[k])
			k++;
		if (w->sta[idx].call[k] == call[k])
			break;
	}
	if (idx == w->nsta) {
		if (w->nsta < STA_MAX)
			w->nsta++;
		idx = w->nsta - 1u;
		memset(&s, 0, sizeof s);
	} else {
		s = w->sta[idx];
	}
	while (idx > 0u) {
		w->sta[idx] = w->sta[idx - 1u];
		idx--;
	}
	set_text(s.call, sizeof s.call, call);
	s.ms = gAppsUptimeMs;
	if (has_pos) {
		s.lat = lat;
		s.lon = lon;
		s.has_pos = 1;
	}
	w->sta[0] = s;
	if (w->view == VIEW_STA)
		w->view_dirty = 1;
}

static __attribute__((noinline)) void handle_msg(Work *w, const uint8_t *frame, unsigned len)
{
	char from[10], to[10], text[44], msgno[6];
	unsigned i;

	if (!w->own_call[0])
		return;
	if (aprspos_msg_parse(frame, len, from, to, text, sizeof text, msgno, sizeof msgno) != 1)
		return;
	if (!aprspos_call_match(to, w->own_call))
		return;
	upstr(text);
	if (w->nmsg < MSG_MAX)
		w->nmsg++;
	for (i = w->nmsg - 1u; i > 0u; i--)
		w->msgs[i] = w->msgs[i - 1u];
	memset(&w->msgs[0], 0, sizeof w->msgs[0]);
	set_text(w->msgs[0].from, sizeof w->msgs[0].from, from);
	set_text(w->msgs[0].text, sizeof w->msgs[0].text, text);
	set_text(w->msgs[0].msgno, sizeof w->msgs[0].msgno, msgno);
	w->msgs[0].ms = gAppsUptimeMs;
	w->msgs[0].unread = 1;
	{
		char b[22];

		ps(ps(b, "MSG FROM "), from);
		say(w, b, 0);
	}
	if (w->view == VIEW_MSG)
		w->view_dirty = 1;
	/* Auto-ACK only when no BLE client is subscribed, so we do not collide with the watch. */
	if (msgno[0] && !(w->up && w->gatt.cccd) &&
	    (uint32_t)(gAppsUptimeMs - w->ack_ms) >= 3000u) {
		uint8_t info[24];
		unsigned ilen = aprspos_build_ack_info(from, msgno, info, sizeof info);

		if (ilen) {
			w->ack_ms = gAppsUptimeMs;
			tx_ui(w, info, ilen, 0);
		}
	}
}

static void heard(Work *w, const uint8_t *frame, unsigned len)
{
	char text[80];
	unsigned n;

	w->nrx++;
	/* The carrier is normally still there right after the frame: its level is the frame's signal strength. */
	w->rssi_last = RADIO_Rssi();
	if (!w->rssi_last)
		w->rssi_last = 1;
	w->rssi_ms = gAppsUptimeMs;
	/* Line 5: source callsign and distance. A frame without a valid source keeps the old TNC2 text. */
	record_station(w, frame, len);
	handle_msg(w, frame, len);
	w->last_len = 0;
	if (aprspos_line(frame, len, w->own_known, w->own_lat, w->own_lon, w->units, text)) {
		if (len <= sizeof w->last_frame) {
			memcpy(w->last_frame, frame, len);
			w->last_len = (uint16_t)len;
		}
		set_text(w->last, sizeof w->last, text);
	} else {
		set_text(w->last, sizeof w->last, "AX.25 FRAME");
	}
	if (s_mode)
		APP_ModeSay(w->last, COLOR_RX);
	/* Nobody subscribed, or older frames are still waiting: keep it, so the order stays as heard. */
	if (!w->up || !w->gatt.cccd || w->cache.count) {
		fcache_put(&w->cache, frame, len, gAppsUptimeMs);
		return;
	}
	n = kiss_encode(frame, len, w->enc, sizeof w->enc);
	if (!n || (unsigned)w->ob_n + n > sizeof w->ob) {
		w->nmiss++;
		return;
	}
	memcpy(w->ob + w->ob_n, w->enc, n);
	w->ob_n = (uint16_t)(w->ob_n + n);
}

/* Hand cached frames to a subscribed client, oldest first, as far as the outgoing buffer has room.
 * A client that asked for AGE frames gets one before each cached frame (kiss.h). */
static void pump_cache(Work *w)
{
	uint8_t age[KISS_AGE_LEN * 2u + 3u];

	if (!w->up || !w->gatt.cccd) {
		w->sub_seen = 0;
		return;
	}
	if (!w->sub_seen) {
		w->sub_seen = 1;
		w->sub_ms = gAppsUptimeMs;
	}
	if (!w->cache.count) {
		/* An AGE client is told once per subscription that the cache is empty, so it can disconnect. */
		if (w->kiss.age && !w->end_sent) {
			unsigned an = kiss_encode_end(age, sizeof age);

			if (an && (unsigned)w->ob_n + an <= sizeof w->ob) {
				memcpy(w->ob + w->ob_n, age, an);
				w->ob_n = (uint16_t)(w->ob_n + an);
				w->end_sent = 1;
			}
		}
		return;
	}
	if (!w->kiss.age && (uint32_t)(gAppsUptimeMs - w->sub_ms) < CACHE_HOLD_MS)
		return;
	while (w->cache.count) {
		uint32_t t = 0;
		unsigned n = fcache_peek(&w->cache, w->scratch, KISS_PAYLOAD_MAX, &t), an = 0, en;

		if (!n)
			continue;                  /* too long: fcache_peek dropped it */
		en = kiss_encode(w->scratch, n, w->enc, sizeof w->enc);
		if (!en) {
			fcache_pop(&w->cache);
			continue;
		}
		if (w->kiss.age)
			an = kiss_encode_age((uint32_t)(gAppsUptimeMs - t) / 1000u, age, sizeof age);
		if ((unsigned)w->ob_n + an + en > sizeof w->ob)
			break;                     /* the rest goes as notifications drain the buffer */
		memcpy(w->ob + w->ob_n, age, an);
		w->ob_n = (uint16_t)(w->ob_n + an);
		memcpy(w->ob + w->ob_n, w->enc, en);
		w->ob_n = (uint16_t)(w->ob_n + en);
		fcache_pop(&w->cache);
		w->nfwd++;
	}
}

/* Battery and RSSI for a client that asked for TEL frames: at once after the request, then every TEL_EVERY_MS. */
static void pump_tel(Work *w)
{
	uint8_t t[KISS_TEL_LEN * 2u + 3u];
	uint32_t last_s = 65535u;
	unsigned n;

	if (!w->up || !w->gatt.cccd || !w->kiss.tel)
		return;
	if (!w->kiss.tel_ask && (uint32_t)(gAppsUptimeMs - w->tel_ms) < TEL_EVERY_MS)
		return;
	if (w->rssi_last)
		last_s = (uint32_t)(gAppsUptimeMs - w->rssi_ms) / 1000u;
	n = kiss_encode_tel(BATTERY_Millivolts(), BATTERY_Percent(), RADIO_Rssi(), w->rssi_last, last_s, t, sizeof t);
	if (!n || (unsigned)w->ob_n + n > sizeof w->ob)
		return;                            /* the buffer is full: try again on the next pass */
	memcpy(w->ob + w->ob_n, t, n);
	w->ob_n = (uint16_t)(w->ob_n + n);
	w->tel_ms = gAppsUptimeMs;
	w->kiss.tel_ask = 0;
	w->ntel++;
}

static void poll_rx(Work *w)
{
	int i;

	if (!w->modem)
		return;
	for (i = 0; i < 2; i++) {
		const uint8_t *f = 0;
		unsigned n = FSKRX_Poll(&f);

		if (!n || !f)
			break;
		heard(w, f, n);
	}
}

/* Own callsign and position frame: learned from a report sent by the client through KISS. */
static void learn_own(Work *w, const uint8_t *frame, unsigned len)
{
	char call[10];
	int32_t lat, lon;

	if (!len)
		return;
	if (aprspos_source(frame, len, call))
		set_text(w->own_call, sizeof w->own_call, call);
	if (!aprspos_position(frame, len, &lat, &lon))
		return;
	w->own_lat = lat;
	w->own_lon = lon;
	w->own_known = 1;
	if (len <= BCN_MAX) {
		memcpy(w->bcn_frame, frame, len);
		w->bcn_len = (uint8_t)len;
	}
	w->own_dirty = 1;
}

/* Transmit one AX.25 frame (FCS already appended) through the radio's own TX checks. */
static int tx_frame(Work *w, const uint8_t *frame, unsigned n, const char *ok_msg)
{
	const char *why;
	unsigned pre;
	uint16_t tone;
	uint8_t pid;
	int ok;

	APP_OwnSide();
	why = RADIO_TxRefusal();
	if (why) {
		w->ndeny++;
		say(w, why, 1);
		return 0;
	}
	pre = kiss_preamble_flags(w->kiss.txdelay_ms);
	tone = gVfo.tx_tone;
	pid = gVfo.ptt_id;
	if (w->modem) {
		FSKRX_Stop();
		w->modem = 0;
	}
	gVfo.tx_tone = 0;
	gVfo.ptt_id = 0;
	ok = RADIO_StartTx();
	if (ok) {
		ok = RADIO_SendAfsk(frame, n, pre);
		RADIO_EndTx();
	}
	gVfo.tx_tone = tone;
	gVfo.ptt_id = pid;
	FSKRX_Start(w->rxmode & 1u);
	w->modem = 1;
	if (ok) {
		w->ntx++;
		w->warn = 0;
		if (ok_msg)
			set_text(w->why, sizeof w->why, ok_msg);
	} else {
		w->ndeny++;
		why = RADIO_TxRefusal();
		say(w, why ? why : "TX REFUSED", 1);
	}
	return ok;
}

static void send_beacon(Work *w, const char *ok_msg)
{
	uint8_t frame[BCN_MAX + 2u];
	uint16_t fcs;

	if (!w->bcn_len) {
		say(w, "NO POS YET", 1);
		return;
	}
	memcpy(frame, w->bcn_frame, w->bcn_len);
	fcs = kiss_fcs(frame, w->bcn_len);
	frame[w->bcn_len] = (uint8_t)fcs;
	frame[w->bcn_len + 1u] = (uint8_t)(fcs >> 8);
	queue_tx(w, frame, (unsigned)w->bcn_len + 2u, ok_msg);
}

static const uint8_t BCN_MIN[4] = { 0u, 10u, 15u, 30u };

/* Auto-beacon while enabled and no BLE client is subscribed (avoids colliding with the watch). */
static void try_beacon(Work *w)
{
	if (!w->bcn_mode || !w->bcn_len || (w->up && w->gatt.cccd))
		return;
	if ((uint32_t)(gAppsUptimeMs - w->bcn_ms) < (uint32_t)BCN_MIN[w->bcn_mode & 3u] * 60000u)
		return;
	w->bcn_ms = gAppsUptimeMs;
	send_beacon(w, "AUTO BEACON");
}

static void try_tx(Work *w)
{
	unsigned n;

	if (!kiss_pending(&w->kiss)) {
		w->csma_start = 0;
		return;
	}
	if (!w->csma_start) {
		w->csma_start = gAppsUptimeMs ? gAppsUptimeMs : 1u;
		w->csma_next = w->csma_start;
	}
	APP_OwnSide();
	if (!kiss_csma(&w->kiss, RADIO_Carrier() ? 1 : 0, gAppsUptimeMs, w->csma_start, &w->csma_next, Random(256)))
		return;
	n = kiss_take(&w->kiss, w->scratch, sizeof w->scratch);
	w->csma_start = 0;
	if (!n)
		return;
	learn_own(w, w->scratch, n >= 2u ? n - 2u : 0u);   /* the watch's own position report, FCS left off */
	pump_in(w);
	tx_frame(w, w->scratch, n, "SENT");
	pump_in(w);
}

static void work(Work *w)
{
	pump_in(w);
	poll_rx(w);
	try_tx(w);
	try_beacon(w);
	pump_cache(w);
	pump_tel(w);
	if (flush_pend(w))
		pump_out(w);
}

static void disarm(Work *w)
{
	gBtRaw.acl = 0;
	gBtRaw.evt = 0;
	gBtRaw.adv = 0;
	gBtRaw.adv_len = 0;
	gBtRaw.ver = 0;
	gBtRaw.links = 0;
	gBtRaw.own = 0;
	w->down_pending = 0;
	if (w->up) {
		ll_hci_disconnect(w->handle, 0x13);
		w->up = 0;
		w->gatt.cccd = 0;
	}
	BT_Raw(false);
	w->bt_ok = 0;
	if (w->modem) {
		FSKRX_Stop();
		w->modem = 0;
	}
}

static int arm(Work *w)
{
	gBtRaw.adv = w->adv;
	gBtRaw.adv_len = w->adv_len;
	gBtRaw.addr = w->addrmode;
	gBtRaw.ver = 1;
	gBtRaw.acl = on_acl;
	gBtRaw.evt = on_evt;
	gBtRaw.own = w;
	gBtRaw.links = w->up ? 1u : 0u;
	if (!(BT_Caps() & BT_CAP_LE_DATA)) {
		w->bt_ok = 0;
		say(w, "NO BLE", 1);
		return 0;
	}
	w->bt_ok = BT_Raw(true) ? 1u : 0u;
	if (!w->bt_ok)
		say(w, "BT FAILED", 1);
	return w->bt_ok;
}

static void ensure(Work *w)
{
	if (gBtRaw.acl != on_acl || gBtRaw.own != w)
		arm(w);
	if (!w->modem) {
		FSKRX_Start(w->rxmode & 1u);
		w->modem = 1;
	}
}

static const StorageFeature_t *store(void)
{
	const StorageFeature_t *s = (const StorageFeature_t *)SYS_Feature(SYS_FEATURE_STORE, APPDATA_FEATURE_REV);

	if (!s || s->size < sizeof *s || !s->load || !s->save)
		return 0;
	return s;
}

/* Stored record under MODE_KEY, one record per app (APPDATA_MAX = 256):
 *   1 byte      RX mode (as before 1.93)
 *   10 bytes    RX mode, own_known, own lat/lon (1.93, little endian)
 *   11 bytes    the same plus distance units, 0 km, 1 mi, 2 NM (1.94)
 *   13+len      the same plus bcn_mode, bcn_len and saved position frame without FCS (1.97)
 * Shorter records from older versions load cleanly with defaults for newer fields. */
static void put32(uint8_t *p, int32_t v)
{
	memcpy(p, &v, 4);
}

static int32_t get32(const uint8_t *p)
{
	int32_t v;

	memcpy(&v, p, 4);
	return v;
}

static void load_mode(Work *w)
{
	const StorageFeature_t *s = store();
	uint8_t m[13u + BCN_MAX];
	uint32_t n;

	if (!s)
		return;
	n = s->load(MODE_KEY, m, sizeof m);
	if ((n == 1u || n >= 10u) && m[0] < 2u)
		w->rxmode = m[0];
	if (n >= 10u && m[1] == 1u) {
		w->own_lat = get32(m + 2);
		w->own_lon = get32(m + 6);
		if (w->own_lat >= -90 * 6000 && w->own_lat <= 90 * 6000 && w->own_lon >= -180 * 6000 && w->own_lon <= 180 * 6000)
			w->own_known = 1;
	}
	if (n >= 11u && m[10] < 3u)
		w->units = m[10];
	if (n >= 13u) {
		if (m[11] < 4u)
			w->bcn_mode = m[11];
		if (m[12] <= BCN_MAX && n >= 13u + (uint32_t)m[12]) {
			w->bcn_len = m[12];
			if (w->bcn_len) {
				memcpy(w->bcn_frame, m + 13, w->bcn_len);
				aprspos_source(w->bcn_frame, w->bcn_len, w->own_call);
			}
		}
	}
}

/* Returns 1 when saved. A save can be refused by the 5 s gap between saves; then it is tried later. */
static int save_mode(Work *w)
{
	const StorageFeature_t *s = store();
	uint8_t m[13u + BCN_MAX];
	uint32_t len = 13u + (uint32_t)w->bcn_len;

	if (!s)
		return 1;
	m[0] = w->rxmode;
	m[1] = w->own_known;
	put32(m + 2, w->own_lat);
	put32(m + 6, w->own_lon);
	m[10] = w->units;
	m[11] = w->bcn_mode;
	m[12] = w->bcn_len;
	if (w->bcn_len)
		memcpy(m + 13, w->bcn_frame, w->bcn_len);
	return s->save(MODE_KEY, m, len) == len;
}

/* Save a changed own position, RX mode or units once the storage allows it. Only in the foreground:
 * the storage refuses writes from a background tick. */
static void save_later(Work *w)
{
	if (w->own_dirty && save_mode(w))
		w->own_dirty = 0;
}

static void line_put(char dst[22], const char *src)
{
	int i = 0;

	while (src[i] && i < 21) {
		dst[i] = src[i];
		i++;
	}
	while (i < 22)
		dst[i++] = 0;
}

static int same_bytes(const void *a, const void *b, unsigned n)
{
	const uint8_t *x = a, *y = b;

	while (n--)
		if (*x++ != *y++)
			return 0;
	return 1;
}

static int same_screen(const Work *w, char lines[8][22], const char *right)
{
	char tag[8];

	set_text(tag, sizeof tag, right);
	return same_bytes(w->shown_right, tag, sizeof tag) &&
	       same_bytes(w->shown, lines, sizeof w->shown);
}

static __attribute__((noinline)) char *put_age(char *o, uint32_t ms)
{
	uint32_t s = (uint32_t)(gAppsUptimeMs - ms) / 1000u;
	char u = 'S';

	if (s >= 3600u) {
		s /= 3600u;
		u = 'H';
	} else if (s >= 60u) {
		s /= 60u;
		u = 'M';
	}
	o = pi(o, (int)s);
	*o++ = u;
	*o = 0;
	return o;
}

static unsigned unread_count(const Work *w)
{
	unsigned i, c = 0;

	for (i = 0; i < w->nmsg; i++)
		if (w->msgs[i].unread)
			c++;
	return c;
}

static __attribute__((noinline)) void pr(int r, const char *t, uint16_t c)
{
	Print(r, t, c);
}

static const char BCN_TAG[4][4] = { "OFF", "10M", "15M", "30M" };

/* The help screen (1.97): all active keys, fitting rows 0-8, back hint on row 9. */
static __attribute__((noinline)) void draw_help(Work *w)
{
	static const char rows[] =
		"UP/DN APRS FREQ\0"
		"1 BCN  2 EU  3 NA\0"
		"4 STATIONS  5 ADV\0"
		"6 MSGS+REPLY\0"
		"7 AUTO BEACON\0"
		"8 BT ADDR  9 UNITS\0"
		"* RX 1200/1800-2400\0"
		"0 CLEAR COUNTERS\0"
		"EXIT LEAVE, APP ON\0";
	const char *p = rows;
	unsigned r;

	clr("APRS KISS HELP", link_name(w));
	for (r = 0; r < 9u; r++) {
		pr((int)r, p, COLOR_TEXT);
		while (*p++)
			;
	}
	pr(9, "EXIT OR A/B: BACK", COLOR_DIM);
}

static __attribute__((noinline)) void draw_stations(Work *w)
{
	unsigned r;

	clr("STATIONS", link_name(w));
	if (!w->nsta) {
		pr(3, "NO STATIONS YET", COLOR_DIM);
	} else {
		for (r = 0; r < w->nsta; r++) {
			const Station *st = &w->sta[r];
			char b[40], line[22];
			char *o = ps(b, st->call);

			if (w->own_known && st->has_pos) {
				*o++ = ' ';
				o += aprspos_dist_bearing(w->own_lat, w->own_lon, st->lat, st->lon, w->units, o);
			}
			*o++ = ' ';
			put_age(o, st->ms);
			line_put(line, b);
			pr((int)r, line, r == 0u ? COLOR_RX : COLOR_TEXT);
		}
	}
	pr(9, "EXIT OR A/B: BACK", COLOR_DIM);
}

static __attribute__((noinline)) void draw_messages(Work *w)
{
	clr("MESSAGES", link_name(w));
	if (!w->nmsg) {
		pr(3, "NO MESSAGES YET", COLOR_DIM);
	} else {
		InMsg *m;
		char b[40], line[22];
		char *o;
		unsigned r;

		if (w->msg_sel >= w->nmsg)
			w->msg_sel = 0;
		m = &w->msgs[w->msg_sel];
		m->unread = 0;
		o = pi(b, (int)w->msg_sel + 1);
		*o++ = '/';
		o = pi(o, (int)w->nmsg);
		*o++ = ' ';
		o = ps(o, m->from);
		*o++ = ' ';
		put_age(o, m->ms);
		line_put(line, b);
		pr(0, line, COLOR_RX);
		/* Message text wrapped across rows 1 and 2 (up to 42 characters). */
		line_put(line, m->text);
		pr(1, line, COLOR_TEXT);
		for (r = 0; r < 21u && m->text[r]; r++)
			;
		if (r == 21u && m->text[21]) {
			line_put(line, m->text + 21u);
			pr(2, line, COLOR_TEXT);
		}
		pr(4, "1:OK  2:QSL  3:73", COLOR_TEXT);
		pr(5, "4:ON MY WAY  5:WAIT", COLOR_TEXT);
		if (w->msg_stat[0])
			pr(7, w->msg_stat, w->warn ? COLOR_WARN : COLOR_RX);
		if (w->nmsg > 1u)
			pr(8, "UP/DN: SELECT MSG", COLOR_DIM);
	}
	pr(9, "EXIT OR A/B: BACK", COLOR_DIM);
}

static void draw(Work *w, int force)
{
	char b[40], lines[8][22];
	char *o;
	const char *right = link_name(w);
	int r;

	if (w->view != VIEW_MAIN) {
		int aged = (w->view == VIEW_STA || w->view == VIEW_MSG) &&
			   (uint32_t)(gAppsUptimeMs - w->view_ms) >= 5000u;

		if (force || w->view_drawn != w->view || w->view_dirty || aged) {
			if (w->view == VIEW_HELP)
				draw_help(w);
			else if (w->view == VIEW_STA)
				draw_stations(w);
			else
				draw_messages(w);
			w->view_drawn = w->view;
			w->view_dirty = 0;
			w->view_ms = gAppsUptimeMs;
		}
		return;
	}
	if (w->view_drawn != VIEW_MAIN) {  /* back from a sub-view: draw the status screen anew */
		w->view_drawn = VIEW_MAIN;
		force = 1;
	}
	memset(lines, 0, sizeof lines);
	o = APPS_FormatMhz(b, gVfo.freq);
	o = ps(o, gVfo.narrow ? " N" : " W");
	{
		int p = preset_of(gVfo.freq);

		if (p >= 0) {
			*o++ = ' ';
			ps(o, APRS_FREQS[p].tag);
		}
	}
	line_put(lines[0], b);
	o = ps(ps(b, "RX "), w->rxmode ? "1200/2400" : "1200/1800");
	if (w->bcn_mode)
		ps(ps(o, " BCN "), BCN_TAG[w->bcn_mode & 3u]);
	line_put(lines[1], b);
	o = ps(b, "TD");
	o = pi(o, w->kiss.txdelay_ms);
	o = kv(o, 'P', w->kiss.persist);
	o = ps(o, " SL");
	o = pi(o, w->kiss.slot_ms);
	if (w->kiss.fullduplex)
		o = ps(o, " FD");
	if (w->kiss.txtail_ms) {
		o = ps(o, " TL");
		pi(o, w->kiss.txtail_ms);
	}
	line_put(lines[2], b);
	b[0] = 'R';
	o = pi(b + 1, w->nrx);
	o = kv(o, 'T', w->ntx);
	o = kv(o, 'Y', w->ndeny);
	kv(o, 'C', w->cache.count);
	line_put(lines[3], b);
	b[0] = 'D';
	o = pi(b + 1, w->kiss.drops);
	o = kv(o, 'M', w->nmiss);
	o = kv(o, 'I', w->kiss.ignored);
	{
		/* Modem diagnostics (1.93): syncs found, good frames, frames with a bad FCS. */
		const FskRxStat_t *st = FSKRX_Stat();

		o = kv(o, 'S', st ? st->syncs : 0);
		o = kv(o, 'G', st ? st->frames : 0);
		kv(o, 'B', st ? st->bad : 0);
	}
	line_put(lines[4], b);
	line_put(lines[5], w->last[0] ? w->last : "NO STATION YET");
	{
		unsigned u = unread_count(w);

		if (u && (!w->why[0] || (w->why[0] == 'R' && w->why[1] == 'E' && w->why[2] == 'A'))) {
			o = ps(b, "MSG ");
			o = pi(o, (int)u);
			ps(o, " (6 TO READ)");
			line_put(lines[6], b);
		} else {
			line_put(lines[6], w->why[0] ? w->why : "READY");
		}
	}
	ps(ps(b, "8 ADDR "), ADDR_TAG[w->addrmode % 3u]); line_put(lines[7], b);
	if (!force && same_screen(w, lines, right))
		return;
	clr("APRS KISS", right);
	for (r = 0; r < 8; r++) {
		uint16_t color = COLOR_TEXT;

		if (r == 5)
			color = COLOR_RX;
		else if (r == 6 && w->warn)
			color = COLOR_WARN;
		else if (r == 7)
			color = COLOR_DIM;
		pr(r, lines[r], color);
	}
	pr(9, "PRESS A/B FOR HELP", COLOR_DIM);
	memcpy(w->shown, lines, sizeof w->shown);
	set_text(w->shown_right, sizeof w->shown_right, right);
}

static __attribute__((noinline)) void rx_setup(Work *w)
{
	gVfo.mod = MOD_FM;
	gVfo.narrow = false;
	gVfo.rx_tone = 0;
	gVfo.tx_tone = 0;
	gVfo.ptt_id = 0;
	RADIO_Apply();
	if (w->modem)
		FSKRX_Stop();
	FSKRX_Start(w->rxmode & 1u);
	w->modem = 1;
}

static void tune(Work *w, uint32_t hz)
{
	if (!APP_TuneFreq(hz)) {
		say(w, "OUT OF RANGE", 1);
		return;
	}
	gVfo.rx_only = false;
	gVfo.wfm = false;
	gVfo.tx_freq = 0;
	rx_setup(w);
	w->warn = 0;
	{
		char b[22];
		int p = preset_of(hz);
		char *q = APPS_FormatMhz(b, hz);

		if (p >= 0) {
			*q++ = ' ';
			ps(q, APRS_FREQS[p].tag);
		}
		set_text(w->why, sizeof w->why, b);
	}
}

/* UP / DOWN: the next preset above / below the current frequency, wrapping around. A frequency that is
 * not a preset steps to the nearest preset in that direction. */
static void step_preset(Work *w, int up)
{
	uint32_t f = gVfo.freq;
	unsigned i, n = APRS_NFREQ;

	if (up) {
		for (i = 0; i < n && APRS_FREQS[i].hz <= f; i++)
			;
		tune(w, APRS_FREQS[i < n ? i : 0].hz);
	} else {
		for (i = n; i > 0 && APRS_FREQS[i - 1].hz >= f; i--)
			;
		tune(w, APRS_FREQS[i > 0 ? i - 1 : n - 1].hz);
	}
}

/* FM, wide, no tones, no PTT-ID, as OpenUV's built-in APRS app sets them when it opens, then the FSK
 * receiver is started again. Starting it programs the modem anew and empties its RX FIFO, so a narrow
 * channel, a CTCSS/DCS tone or a half-read packet cannot keep it from receiving. */


static void behind(bool run)
{
	if (!s_w)
		return;
	if (!run) {
		disarm(s_w);
		return;
	}
	ensure(s_w);
	work(s_w);
}

static void enter(void)
{
	s_mode = gAppMode ? 1u : 0u;
	if (!s_w) {
		Work *w = alloc_work();

		if (!w)
			return;
		memset(w, 0, sizeof *w);
		kiss_init(&w->kiss);
		kiss_gatt_init(&w->gatt, gRadioName);
		w->adv_len = (uint8_t)kiss_adv(w->adv);
		w->addrmode = 2;
		set_text(w->why, sizeof w->why, "READY");
		load_mode(w);
		w->bcn_ms = gAppsUptimeMs;
		s_w = w;
		arm(w);
	}
	if (s_w)
		rx_setup(s_w);
}

static __attribute__((noinline)) void send_quick_reply(Work *w, unsigned idx)
{
	static const char QREPLY[5][10] = { "OK", "QSL", "73", "ON MY WAY", "WAIT" };
	uint8_t info[32];
	unsigned ilen;
	char okm[22];

	if (!w->nmsg || idx >= 5u)
		return;
	if (!w->own_call[0]) {
		w->warn = 1;
		set_text(w->msg_stat, sizeof w->msg_stat, "NO CALLSIGN YET");
		w->view_dirty = 1;
		return;
	}
	ilen = aprspos_build_msg_info(w->msgs[w->msg_sel].from, QREPLY[idx], info, sizeof info);
	if (!ilen)
		return;
	ps(ps(okm, "SENT "), QREPLY[idx]);
	tx_ui(w, info, ilen, okm);
	set_text(w->msg_stat, sizeof w->msg_stat, w->why);
	w->view_dirty = 1;
}

static __attribute__((noinline)) void drop_link(Work *w)
{
	if (w->up) {
		uint16_t h = w->handle;

		w->up = 0;
		w->gatt.cccd = 0;
		gBtRaw.links = 0;
		ll_hci_disconnect(h, 0x13);
	}
}

static AppsResult_t key(KEY_Code_t k)
{
	if (s_w && s_w->view != VIEW_MAIN && !KEY_IS_LONG(k)) {
		if (k == KEY_EXIT || k == KEY_AB ||
		    (s_w->view == VIEW_STA && k == KEY_4) ||
		    (s_w->view == VIEW_MSG && k == KEY_6)) {
			s_w->view = VIEW_MAIN;     /* EXIT closes the sub-view, not the app */
			return APPS_STAY;
		}
		if (s_w->view == VIEW_MSG && s_w->nmsg) {
			if (k == KEY_UP || k == KEY_DOWN) {
				s_w->msg_sel = (uint8_t)((s_w->msg_sel + (k == KEY_UP ? s_w->nmsg - 1u : 1u)) % s_w->nmsg);
				s_w->msg_stat[0] = 0;
				s_w->view_dirty = 1;
			} else {
				static const uint8_t QKEY[5] = { KEY_1, KEY_2, KEY_3, KEY_4, KEY_5 };
				unsigned qi;

				for (qi = 0; qi < 5u; qi++)
					if (k == QKEY[qi])
						send_quick_reply(s_w, qi);
			}
		}
		return APPS_STAY;
	}
	if (k == KEY_EXIT)
		return APPS_EXIT;
	if (!s_w || KEY_IS_LONG(k))
		return APPS_STAY;
	switch (k) {
	case KEY_AB:
		s_w->view = VIEW_HELP;
		break;
	case KEY_1:
		send_beacon(s_w, "BEACON QUEUED");
		break;
	case KEY_2:
		tune(s_w, FREQ_EU);
		break;
	case KEY_3:
		tune(s_w, FREQ_US);
		break;
	case KEY_4:
		s_w->view = VIEW_STA;
		s_w->view_dirty = 1;
		break;
	case KEY_5:
		drop_link(s_w);
		if (arm(s_w))
			say(s_w, "ADVERTISE", 0);
		break;
	case KEY_6:
		s_w->view = VIEW_MSG;
		s_w->msg_sel = 0;
		s_w->msg_stat[0] = 0;
		s_w->view_dirty = 1;
		break;
	case KEY_7: {
		char b[16];

		s_w->bcn_mode = (uint8_t)((s_w->bcn_mode + 1u) % 4u);
		s_w->bcn_ms = gAppsUptimeMs;
		s_w->own_dirty = 1;
		ps(ps(b, "BEACON "), BCN_TAG[s_w->bcn_mode]);
		say(s_w, b, 0);
		break;
	}
	case KEY_8: {
		char b[16];

		s_w->addrmode = (uint8_t)((s_w->addrmode + 2u) % 3u);
		drop_link(s_w);
		BT_Raw(false);
		if (arm(s_w)) {
			ps(ps(b, "ADDR "), ADDR_TAG[s_w->addrmode % 3u]);
			say(s_w, b, 0);
		}
		break;
	}
	case KEY_9: {
		char text[22], b[16];

		s_w->units = (uint8_t)((s_w->units + 1u) % 3u);
		s_w->own_dirty = 1;
		if (s_w->last_len && aprspos_line(s_w->last_frame, s_w->last_len, s_w->own_known, s_w->own_lat,
						  s_w->own_lon, s_w->units, text))
			set_text(s_w->last, sizeof s_w->last, text);
		ps(ps(b, "UNITS "), UNIT_TAG[s_w->units % 3u]);
		say(s_w, b, 0);
		break;
	}
	case KEY_0:
		s_w->nrx = s_w->ntx = s_w->ndeny = s_w->nmiss = 0;
		s_w->kiss.drops = s_w->kiss.ignored = 0;
		say(s_w, "CLEARED", 0);
		break;
	case KEY_STAR:
		s_w->rxmode ^= 1u;
		s_w->own_dirty = 1;
		if (s_w->modem) {
			FSKRX_Stop();
			FSKRX_Start(s_w->rxmode & 1u);
		}
		say(s_w, s_w->rxmode ? "1200/2400" : "1200/1800", 0);
		break;
	case KEY_UP:
		step_preset(s_w, 1);
		break;
	case KEY_DOWN:
		step_preset(s_w, 0);
		break;
	default:
		break;
	}
	return APPS_STAY;
}

static AppsResult_t tick(bool full)
{
	if (!s_w) {
		if (full) {
			clr("APRS KISS", "");
			pr(3, "NO MEMORY", COLOR_WARN);
		}
		return APPS_STAY;
	}
	ensure(s_w);
	work(s_w);
	save_later(s_w);
	draw(s_w, full);
	return APPS_STAY;
}

static void leave(void)
{
	if (!s_w || !APP_Background(behind)) {
		if (s_w)
			disarm(s_w);
	}
}

USER_APP_RX("APRS KISS", enter, key, tick, leave,
	"UP/DN APRS FREQ\n1 BCN  2 EU  3 NA\n4 STATIONS  5 ADV\n6 MSGS+REPLY\n7 AUTO BEACON\n8 ADDR  9 UNITS\n* RX  0 CLEAR\nA/B HELP  EXIT ON");
