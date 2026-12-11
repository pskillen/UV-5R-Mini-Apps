/* Open-UV5R-Mini: TEXT (ENABLE_APP_TEXT): text messages on the selected side's frequency, to and from other radios while the app
 * is open. Two kinds of packets, * changes:
 *   5RM  the UV-5R Mini mod by jakegarrett13-afk (radio/txt.h): up to 50 characters, answered by the other radio
 *   K5   the messenger of piotr022's UV_K5_playground: 72 bytes as UV-K5's AirCopy sends them, not answered
 * Each message starts with the radio's name and a colon (3: not). The first after a minute without a packet calls the others' radios: a DTMF code
 * opens TEXT on them (4: not). Keys: 1 write, 2 a ready message, UP/DOWN and MENU read one, 0 clear, EXIT. docs/TEXT.md. Not tried on a radio yet.
 * The list is kept in the app's 256 bytes of the external flash (SYS_FEATURE_STORE): as many of the newest as fit, loaded
 * when the app opens and saved when it is left (EXIT, the power switch, sleep, a call). A system without the feature keeps
 * nothing. */
#include "app/userapp.h"
#include "app/textcore.h"
#include "app/keys.h"
#include "radio/radio.h"
#include "app/appdata.h"
#include <stddef.h>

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

static void keep(void)
{
	uint8_t b[APPDATA_MAX];
	uint32_t n, h;

	if (!s_store)
		return;
	n = pack(b);
	h = hash(b, n);
	if (h != s_kept && s_store->save(KEEP_KEY, b, n))
		s_kept = h;
}

static void enter(void)
{
	T.proto = s_k5 ? &PK5 : &P5RM;
	TC_Enter(&T);
}

static void open(void)
{
	load();
	enter();
}

static void leave(void)
{
	TC_Leave(&T);
	keep();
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
	"1      WRITE\n2      READY MESSAGES\n3 NAME IN FRONT, OR NOT\n4 OPEN THEIR TEXT, NOT\nUP/DN  PICK   MENU READ\n*      5RM / UV-K5\n0      CLEAR THE LIST\nEXIT   STOP / LEAVE\n"
	"WRITING: * DELETES\n F 123/ABC  MENU SENDS\n= DELIVERED ! IT WASNT", 0);
