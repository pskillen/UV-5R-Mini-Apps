/* Open-UV5R-Mini: TEXT (ENABLE_APP_TEXT): text messages on the selected side's frequency, to and from other radios while the app
 * is open. Two kinds of packets, * changes:
 *   5RM  the UV-5R Mini mod by jakegarrett13-afk (radio/txt.h): up to 50 characters, answered by the other radio
 *   K5   the messenger of piotr022's UV_K5_playground: 72 bytes as UV-K5's AirCopy sends them, not answered
 * Each message starts with the radio's name and a colon (3: not). The first after a minute without a packet calls the others' radios: a DTMF code
 * opens TEXT on them (4: not). Keys: 1 write, 2 a ready message, UP/DOWN and MENU read one, 0 clear, EXIT. docs/TEXT.md. 5RM tried between two NRFB radios; K5 not yet.
 * The list is kept in the app's 256 bytes of the external flash (SYS_FEATURE_STORE): as many of the newest as fit, loaded
 * when the app opens and saved when it is left (EXIT, the power switch, sleep, a call). A system without the feature keeps
 * nothing.
 * As a mode (MODULATION: TEXT) it receives 5RM messages on the main screen while the app is closed, and answers them. They
 * wait in the scratch RAM until the app is opened: switching the radio off before that loses them. */
#include "app/userapp.h"
#include "app/scratch.h"
#include "app/textcore.h"
#include "app/keys.h"
#include "driver/bk4819.h"
#include "radio/radio.h"
#include "app/appdata.h"
#include <stddef.h>

#define APP_MODE 1                       /* MODULATION: TEXT (gAppMode) */

/* textcore.c, for the mode */
void TC_Listen(TextCore_t *t);
void TC_Deaf(void);
extern const char *gTcNoReply;

/* The UV-K5's AirCopy: 1200 baud FSK, the sync word the BK4819 starts up with, its own CRC, scrambled. Facts from
 * egzumer's UV-K5 firmware (Apache-2.0). */
static const TcModem_t MODEM_K5 = {
	0x3065, 0x00C1, 0x85CF, 0xAB45, 0x5665, 0x4700, 0x4700, 0x0068, 0x0068, 0x2800, 0x3000, 36, 4, false, 0
};
static const TcProto_t P5RM = { "TEXT 5RM", &TC_MODEM_5RM, TXT_CHARS, false, TXT_Seal, TXT_Open };
static const TcProto_t PK5 = { "TEXT K5", &MODEM_K5, 0, false, 0, 0 };

static TextCore_t T;
static bool       s_k5;

/* ------------------------------------------------------------------ the list in the flash
 * 0: how many, then for each, newest first: state | 0x80 unread, the number, the length, the characters (no 0). A message
 * still on its way is kept as not delivered. Saved only in leave(): the system refuses a save within 5 s of the last one,
 * and saving as the list changes would then lose what came in just before EXIT. */
#define KEEP_KEY  0x314D5854u            /* "TXM1"; another layout gets another key */

static const StorageFeature_t *s_store;  /* 0: nothing is kept */
static uint32_t s_kept;                  /* the hash of what the flash has */
static bool     s_loaded;                /* the app's RAM is cleared when it opens: false then, true after a pause */

static uint32_t pack(uint8_t *b)         /* the bytes, APPDATA_MAX at most; returns how many */
{
	uint32_t at = 1;
	unsigned i, k = 0;

	for (i = 0; i < T.n; i++) {
		const TcMsg_t *m = &T.msg[i];
		uint32_t len = 0;

		while (len < TXT_MAX && m->text[len])
			len++;
		if (at + 3u + len > APPDATA_MAX)
			break;
		b[at++] = (uint8_t)((m->state == TC_SENDING ? TC_FAILED : m->state) | (m->fresh ? 0x80u : 0));
		b[at++] = m->id;
		b[at++] = (uint8_t)len;
		for (uint32_t j = 0; j < len; j++)
			b[at++] = (uint8_t)m->text[j];
		k++;
	}
	b[0] = (uint8_t)k;
	return at;
}

static uint32_t hash(const uint8_t *b, uint32_t n)
{
	uint32_t h = 2166136261u;

	while (n--)
		h = (h ^ *b++) * 16777619u;
	return h;
}

static void load(void)
{
	const StorageFeature_t *st = (const StorageFeature_t *)SYS_Feature(SYS_FEATURE_STORE, APPDATA_FEATURE_REV);
	const uint16_t need = (uint16_t)(offsetof(StorageFeature_t, save) + sizeof(st->save));
	uint8_t b[APPDATA_MAX];
	uint32_t n, at = 1;

	s_store = st && st->size >= need ? st : 0;
	if (s_loaded)                        /* back after a pause: the list in RAM is the newest */
		return;
	s_loaded = true;
	T.n = 0;
	n = s_store ? s_store->load(KEEP_KEY, b, sizeof b) : 0;
	for (unsigned i = 0; n && i < b[0] && i < TC_MSGS && at + 3u <= n; i++) {
		TcMsg_t *m = &T.msg[T.n];
		uint8_t state = b[at] & 0x7Fu, len = b[at + 2];

		if (state > TC_FAILED || len > TXT_MAX || at + 3u + len > n)
			break;
		m->state = state == TC_SENDING ? TC_FAILED : state;
		m->fresh = (b[at] & 0x80u) != 0;
		m->id = b[at + 1];
		for (unsigned j = 0; j < len; j++)
			m->text[j] = (char)b[at + 3u + j];
		m->text[len] = 0;
		at += 3u + len;
		T.n++;
	}
	n = pack(b);
	s_kept = hash(b, n);
}

/* false: the flash refused it and has an older list */
static bool keep(void)
{
	uint8_t b[APPDATA_MAX];
	uint32_t n, h;

	if (!s_store)
		return true;
	n = pack(b);
	h = hash(b, n);
	if (h != s_kept && s_store->save(KEEP_KEY, b, n))
		s_kept = h;
	return h == s_kept;
}

/* ------------------------------------------------------------------ the messages the mode took
 * A mode may not write the flash, and this app's RAM is cleared when it opens. So they wait at the end of the scratch RAM, which
 * outlives both, until the app has them in its own list and that is saved. Another app that uses that RAM, or the power switch,
 * loses them: the hash says so. */
#define BOX_MAGIC 0x31424D54u            /* "TMB1" */
typedef struct {
	uint32_t magic, hash;
	uint32_t n;
	TcMsg_t  msg[TC_MSGS];               /* newest first */
} Box_t;
static Box_t *s_box;

static uint32_t box_hash(void) { return hash((const uint8_t *)&s_box->n, sizeof *s_box - offsetof(Box_t, n)); }

static void box_seal(void)
{
	s_box->magic = BOX_MAGIC;
	s_box->hash = box_hash();
}

static void box_find(void)
{
	uint32_t len;
	uint8_t *p = SCRATCH_Get(&len);      /* a background app ends here, and starts again when no app is open */

	s_box = (Box_t *)(void *)(p + ((len - sizeof *s_box) & ~3u));
	if (s_box->magic != BOX_MAGIC || s_box->hash != box_hash() || s_box->n > TC_MSGS)
		memset(s_box, 0, sizeof *s_box);
}

static void box_put(const TcMsg_t *m)
{
	for (unsigned i = TC_MSGS - 1u; i; i--)
		s_box->msg[i] = s_box->msg[i - 1u];
	s_box->msg[0] = *m;
	if (s_box->n < TC_MSGS)
		s_box->n++;
	box_seal();
}

/* on top of the list, which is from the flash */
static void box_take(void)
{
	unsigned k = s_box->n;

	if (!k)
		return;
	for (unsigned i = TC_MSGS; i-- > k; )
		T.msg[i] = T.msg[i - k];
	for (unsigned i = 0; i < k; i++)
		T.msg[i] = s_box->msg[i];
	T.n = (uint8_t)(T.n + k < TC_MSGS ? T.n + k : TC_MSGS);
}

/* ------------------------------------------------------------------ the mode */
static bool s_mode;
static uint16_t s_text_ms;               /* the message's own time on the bottom line, before why there was no reply */

static void mode_end(void)
{
	if (s_mode)
		TC_Deaf();
	s_mode = false;
}

static void mode_tick(bool run)
{
	if (!run) {
		mode_end();
		return;
	}
	/* The radio asleep (MENU: SLEEP) has the receiver off for 3 s of every 3.2 (app.c duty_tick). A signal that opens the
	 * squelch wakes it, but with a receive tone set the packets, which carry none, don't: the message was lost. So the
	 * receiver goes on again here, and TC_Tick sets the modem. The screen stays off until a message comes. */
	if (!BK4819_ReadRegister(BK4819_REG_30))
		RADIO_Apply();
	TC_Tick(&T);                         /* beeps, wakes the screen and shows the envelope for a message */
	s_text_ms = s_text_ms > APP_TICK_MS ? (uint16_t)(s_text_ms - APP_TICK_MS) : 0;
	if (T.n) {
		for (unsigned i = T.n; i--; )
			box_put(&T.msg[i]);
		APP_ModeSay(T.msg[0].text, COLOR_WARN);
		T.n = 0;
		s_text_ms = 3000;
	} else if (gTcNoReply && !s_text_ms) {
		APP_ModeSay(gTcNoReply, COLOR_TX);
		gTcNoReply = 0;
	}
}

static void enter(void)
{
	T.proto = s_k5 ? &PK5 : &P5RM;
	TC_Enter(&T);
}

static void open(void)
{
	bool first = !s_loaded;

	box_find();
	if (gAppMode) {                      /* as the main screen's mode: leave() follows at once */
		T.proto = &P5RM;
		TC_Listen(&T);
		s_mode = true;
		return;
	}
	load();
	if (first)
		box_take();
	enter();
}

static void leave(void)
{
	if (s_mode) {
		if (!APP_Background(mode_tick))
			mode_end();
		return;
	}
	TC_Leave(&T);
	if (keep() && s_box->n) {            /* the flash has them now */
		s_box->n = 0;
		box_seal();
	}
	s_store = 0;
}

static AppsResult_t key(KEY_Code_t k)
{
	if (k == KEY_STAR && T.view == 0) {
		if (!TC_Idle(&T)) {
			TC_Say(&T, "STILL SENDING");
			return APPS_STAY;
		}
		TC_Leave(&T);
		s_k5 = !s_k5;
		enter();
		return APPS_STAY;
	}
	if (k == KEY_3 && T.view == 0) {
		T.plain = !T.plain;
		TC_Say(&T, T.plain ? "SENT WITHOUT NAME" : "SENT WITH THE NAME");
		return APPS_STAY;
	}
	if (k == KEY_4 && T.view == 0) {
		T.quiet = !T.quiet;
		TC_Say(&T, T.quiet ? "CALLS NOBODY" : "OPENS THEIR TEXT");
		return APPS_STAY;
	}
	return TC_Key(&T, k);
}

static AppsResult_t tick(bool full)
{
	TC_Tick(&T);
	TC_Draw(&T, full);
	return APPS_STAY;
}

USER_APP_FULL("TEXT", open, key, tick, leave, false, true,
	"1  WRITE\n2  READY MESSAGES\n3  NAME ON/OFF\n4  OPEN ON/OFF\nUP/DN  PICK\nMENU  READ\n*  5RM/UV-K5\n0  CLEAR THE LIST\nEXIT  STOP/LEAVE\n"
	"WRITING\n*  DELETE\nF  123/ABC\nMENU  SEND\nTHE = IS DELIVERED\n! WAS NOT DELIVERED\nMODULATION: TEXT\nRECEIVES WHEN CLOSED", 0);
