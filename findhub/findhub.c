/* Open-UV5R-Mini: FIND HUB (ENABLE_APP_FINDHUB): MENU -> BLUETOOTH -> FIND HUB. The radio as a tracker in Google's Find
 * Hub network: it sends the network's BLE frame with a key of yours, and Android phones that hear it report where, end to
 * end encrypted for you.
 *
 * Frame (Google's Find Hub Network accessory specification 1.3, table 16): flags 06, then service data for 0xFEAA with
 * type 0x41, the 20-byte identifier and the flags byte (0: no battery level told). Non-connectable, random static address.
 * Type 0x41 and an address that stays the same on purpose: a phone that isn't yours can see that a tracker travels with it
 * and warn its owner. The identifier is made on the PC (the "advertisement key" of GoogleFindMyTools, which registers the
 * tracker with your Google account); the secret it comes from never reaches the radio, so it can't be read out of it, and
 * it doesn't change over time, as a certified tracker's would. Not a Fast Pair device: Google's own app doesn't show it.
 *
 * Sent AIR_MS at a time, once every EVERY_MS, whatever the radio shows (the specification's way for devices that can't
 * afford it all the time: with Bluetooth on, the CPU runs at 160 MHz and can't rest). app.c calls busy() as the background
 * tick and leave() when Bluetooth has to be free (find_tick); the app's own tick does the same while it is open.
 *
 * The key is kept in the external flash, in the settings log's sector after its last slot (0x9FD0-0x9FFF, which the log
 * never uses; settings.c carries it over when it erases the sector, about every 40 saves): 4 bytes whose cleared bits are
 * counted, odd = off, then two places of 22 bytes for a key (0xF1 written last, key, sum); the last good one counts. A bit
 * can only be cleared, so a second new key before that erase isn't kept over power-off (stock's own erase drops it).
 *
 * Keys: 0-9 and, after *, 1-6 for A-F: type the 40 digits; DOWN takes one back, MENU keeps it. MENU on / off. EXIT.
 * Link: "app key HEX", "app on", "app off" while it is open. */
#include "app/userapp.h"
#define APP_BT 1                         /* under BLUETOOTH, the link lent to it */
#include "app/app.h"
#include "app/keys.h"
#include "app/monitor.h"
#include "bt/bt.h"
#include "driver/extflash.h"
#include "driver/st7735s.h"
#include "platform/jl_sdk/bt_le.h"
#include "store/settings.h"
#include "ui/helper.h"
#include "ui/status.h"
#include "ui/theme.h"

#define AT_OFF    SETTINGS_TAIL
#define OFF_LEN   4u
#define AT_KEYS   (SETTINGS_TAIL + OFF_LEN)
#define PLACE     22u
#define PLACES    2u
#define KEY_LEN   20u
#define EVERY_MS  60000u
#define AIR_MS    5000u
#define ADV_MS    250u
#define NDIGITS   40u

/* what the background needs: in the system's RAM (gFindHub), for the shared app RAM is another app's then */
typedef struct {
	uint8_t  adv[29];                    /* the frame; the key is at 8 */
	uint8_t  used;                       /* the first free place for a key */
	uint8_t  loaded, have, off, mine, failed;
	uint32_t at, sent;                   /* the last change (gAppsUptimeMs); times sent */
} Bg_t;
_Static_assert(sizeof(Bg_t) <= FINDHUB_LEN, "gFindHub");
#define P (*(Bg_t *)(void *)gFindHub)

static struct {                          /* only while the app is open */
	char     typed[NDIGITS + 1u];
	uint8_t  n, star, full;
	uint16_t ms;
	const char *say;
} S;

static void copy(void *to, const void *from, unsigned n)
{
	uint8_t *d = to;
	const uint8_t *s = from;

	while (n--)
		*d++ = *s++;
}

static uint8_t sum(const uint8_t *p, unsigned n)
{
	uint8_t s = 0x5A;

	while (n--)
		s = (uint8_t)((s << 1 | s >> 7) ^ *p++);
	return s;
}

static void load(void)
{
	uint8_t b[PLACE], i, k;

	P.loaded = 1;
	P.have = P.off = P.used = 0;
	if (!gAppsFlashOk)
		return;
	EXTFLASH_Read(AT_OFF, b, OFF_LEN);
	for (i = 0; i < OFF_LEN; i++)
		for (k = 0; k < 8u; k++)
			P.off ^= (uint8_t)(~b[i] >> k & 1u);
	for (i = 0; i < PLACES; i++) {
		EXTFLASH_Read(AT_KEYS + i * PLACE, b, PLACE);
		for (k = 0; k < PLACE && b[k] == 0xFFu; k++)
			;
		if (k == PLACE)
			continue;
		P.used = (uint8_t)(i + 1u);      /* started, good or not */
		if (b[0] == 0xF1u && b[1u + KEY_LEN] == sum(b + 1, KEY_LEN)) {
			copy(P.adv + 8, b + 1, KEY_LEN);
			P.have = 1;
		}
	}
}

static void stop(void)
{
	if (P.mine)
		BT_LeAdvStop();
	P.mine = 0;
	P.at = gAppsUptimeMs;
}

static bool off_set(bool off)
{
	uint8_t b[OFF_LEN], i;

	if (P.off == off)
		return true;
	P.off = off;
	stop();
	P.at = gAppsUptimeMs - EVERY_MS;     /* on: at once */
	EXTFLASH_Read(AT_OFF, b, OFF_LEN);
	for (i = 0; i < OFF_LEN; i++)
		if (b[i]) {
			b[i] &= (uint8_t)(b[i] - 1u);    /* one more bit cleared */
			return EXTFLASH_Program(AT_OFF + i, &b[i], 1) == 0;
		}
	return false;                        /* 32 changes since the erase: it holds until power-off */
}

static int hex(char c)
{
	return c >= '0' && c <= '9' ? c - '0' : c >= 'A' && c <= 'F' ? c - 'A' + 10 : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
}

static bool key_set(const char *t)
{
	uint8_t b[PLACE], i;

	for (i = 0; i < KEY_LEN; i++) {
		int h = hex(t[2u * i]), l = h < 0 ? -1 : hex(t[2u * i + 1u]);
		if (l < 0)
			return false;
		b[1u + i] = (uint8_t)(h << 4 | l);
	}
	if (t[NDIGITS] && t[NDIGITS] != ' ')
		return false;
	b[0] = 0xF1;
	b[1u + KEY_LEN] = sum(b + 1, KEY_LEN);
	stop();
	copy(P.adv + 8, b + 1, KEY_LEN);
	P.have = 1;
	P.at = gAppsUptimeMs - EVERY_MS;
	S.say = "KEY SAVED";
	if (P.used >= PLACES || EXTFLASH_Program(AT_KEYS + P.used * PLACE + 1u, b + 1, PLACE - 1u)
	    || EXTFLASH_Program(AT_KEYS + P.used * PLACE, b, 1))
		S.say = "NOT SAVED: TILL OFF";
	else
		P.used++;
	off_set(false);
	return true;
}

/* the background tick (app.c find_tick), and this app's own */
static bool bg(void)
{
	static const uint8_t HEAD[8] = { 0x02, 0x01, 0x06, 0x19, 0x16, 0xAA, 0xFE, 0x41 };
	uint32_t t;

	if (!P.loaded) {
		load();
		P.at = gAppsUptimeMs - EVERY_MS + 10000u;   /* the first 10 s after power-on */
	}
	if (!P.have || P.off) {
		if (P.mine)
			stop();
		return false;
	}
	t = gAppsUptimeMs - P.at;
	if (P.mine) {
		if (t >= AIR_MS)
			stop();
	} else if (t >= EVERY_MS && !gBtLe.step) {   /* Bluetooth is nobody else's now */
		copy(P.adv, HEAD, sizeof HEAD);
		P.adv[28] = 0;
		P.mine = BT_LeAdvStart(P.adv, sizeof P.adv, ADV_MS);
		P.failed = !P.mine;
		P.sent += P.mine;
		P.at = gAppsUptimeMs;
	}
	return false;
}

static bool mon(const char *a)
{
	if (a[0] == 'k' && a[1] == 'e' && a[2] == 'y' && a[3] == ' ')
		return key_set(a + 4);
	if (a[0] == 'o' && a[1] == 'n' && !a[2])
		return P.have && (off_set(false), true);
	if (a[0] == 'o' && a[1] == 'f' && a[2] == 'f')
		return off_set(true), true;
	return false;
}

static void row(uint8_t r, const char *t, uint16_t fg) { UI_PrintPadded(t, 2, (uint8_t)(17u + 11u * r), fg, COLOR_BG, 21); }

static void draw(bool full)
{
	char b[24], *o;
	static const char H[] = "0123456789ABCDEF";
	bool typing = S.n || S.star;
	uint8_t i, r;

	if (full) {
		ST7735S_FillRect(0, 0, LCD_WIDTH, LCD_HEIGHT, COLOR_BG);
		UI_TitleBar("FIND HUB", "");
	}
	UI_TitleRight(!P.have ? "NO KEY" : P.off ? "OFF" : P.mine ? "SENDING" : "ON", P.mine ? COLOR_RX : P.have && !P.off ? COLOR_WARN : COLOR_DIM);
	for (r = 0; r < 2u; r++) {           /* the key as typed, or the start of the one kept */
		for (i = 0; i < 20u; i++) {
			unsigned k = r * 20u + i;
			if (typing)
				b[i] = k < S.n ? S.typed[k] : '_';
			else
				b[i] = !P.have ? '-' : k >= 8u ? '.' : H[P.adv[8u + k / 2u] >> (k & 1u ? 0 : 4) & 15u];
		}
		b[20] = 0;
		row((uint8_t)(1u + r), b, typing ? COLOR_ACCENT : COLOR_TEXT);
	}
	o = b;
	if (typing) {
		o = APPS_PutInt(o, S.n);
		copy(o, " OF 40", 7);
	} else if (P.have && !P.off && !P.mine) {
		uint32_t t = gAppsUptimeMs - P.at;
		copy(b, "NEXT IN ", 8);
		o = APPS_PutInt(b + 8, t < EVERY_MS ? (int)((EVERY_MS - t) / 1000u) : 0);
		copy(o, " S", 3);
	} else
		*o = 0;
	row(4, b, COLOR_TEXT);
	copy(b, "SENT ", 5);
	APPS_PutInt(b + 5, (int)P.sent);
	row(5, b, COLOR_DIM);
	row(6, S.star ? "1-6 = A-F" : P.failed ? "NO BLUETOOTH" : S.say ? S.say : "", COLOR_WARN);
	row(8, typing ? "DOWN BACK  MENU KEEP" : P.have ? "MENU ON/OFF" : "TYPE THE KEY OR SEND", COLOR_DIM);
	row(9, typing ? "* THEN 1-6 = A-F" : P.have ? "" : "IT FROM THE WEB PAGE", COLOR_DIM);
}

static void enter(void)
{
	if (!P.loaded)
		load();
	S.n = S.star = 0;
	S.say = 0;
	S.full = 1;
	gMonApp = mon;
}

static void leave(void)                  /* also app.c's: Bluetooth has to be free */
{
	if (gMonApp == mon)
		gMonApp = 0;
	if (P.mine)
		stop();
}

static AppsResult_t key(KEY_Code_t k)
{
	int d = KEY_Digit(k);

	S.say = 0;
	if (S.star && d >= 1 && d <= 6)
		d += 9;
	else if (S.star && d >= 0)
		d = -2;                          /* after *: only 1-6 */
	if (d >= 0 && S.n < NDIGITS)
		S.typed[S.n++] = "0123456789ABCDEF"[d];
	if (k == KEY_STAR)
		S.star = !S.star;
	else
		S.star = 0;
	if (k == KEY_DOWN && S.n)
		S.n--;
	if (k == KEY_EXIT) {
		if (!S.n)
			return APPS_EXIT;
		S.n = 0;
	}
	if (k == KEY_MENU) {
		if (S.n == NDIGITS) {
			S.typed[NDIGITS] = 0;
			key_set(S.typed);
			S.n = 0;
		} else if (S.n)
			S.say = "40 DIGITS";
		else if (P.have)
			off_set(!P.off);
	}
	S.full |= 2u;
	return APPS_STAY;
}

static AppsResult_t tick(bool full)
{
	bg();
	S.ms = (uint16_t)(S.ms + APP_TICK_MS);
	if (full || S.full || S.ms >= 500u) {
		S.ms = 0;
		draw(full || (S.full & 1u));
		S.full = 0;
	}
	return APPS_STAY;
}

USER_APP_FULL("FIND HUB", enter, key, tick, leave, false, false,
                               "0-9  THE KEY\n* 1-6  A TO F\n40 DIGITS\nDOWN  BACK\nMENU  KEEP/OFF\nEXIT  BACK", bg);
