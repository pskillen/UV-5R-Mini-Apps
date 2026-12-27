/* RADIO ID: what the radio itself says it is, read only.
 *
 * The stock firmware's "Hardware:V1.7" and its NRF or NRFB name are fixed text inside the stock app, which our firmware
 * replaces, so a radio running Open no longer has them. What stays on the chip is the 32-byte per-radio record at the
 * end of the stock data area (internal flash 0x93FE0 on NRF, 0x94FE0 on NRFB), which Open never erases. This shows
 * both places as stored, so that radios of different board revisions can be compared. The place that is not this radio's
 * kind holds other data (blank, or the SDK's). Nothing here writes anything. */
#include "app/userapp.h"
#include "app/version.h"
#include "driver/flash.h"

#define APP_VERSION "1.0"

#define REC_NRF   0x93FE0u
#define REC_NRFB  0x94FE0u
#define REC_LEN   32u

static uint8_t  s_rec[2][REC_LEN];
static uint32_t s_err[2];
static bool     s_full;

static char *hex(char *o, const uint8_t *b, unsigned n)
{
	static const char H[] = "0123456789ABCDEF";

	for (unsigned i = 0; i < n; i++) {
		*o++ = H[b[i] >> 4];
		*o++ = H[b[i] & 15];
	}
	*o = 0;
	return o;
}

static void enter(void)
{
	s_err[0] = FLASH_Read(REC_NRF, s_rec[0], REC_LEN);
	s_err[1] = FLASH_Read(REC_NRFB, s_rec[1], REC_LEN);
	s_full = true;
}

static void leave(void) { }

static AppsResult_t key(KEY_Code_t k)
{
	return k == KEY_ACT_EXIT ? APPS_EXIT : APPS_STAY;
}

static void block(uint8_t y, const char *name, uint8_t k)
{
	char b[24];

	UI_PrintPadded(name, 1, y, COLOR_TEXT, COLOR_BG, 21);
	for (unsigned i = 0; i < 4u; i++) {
		if (s_err[k] != FLASH_OK)
			b[0] = 0;
		else
			hex(b, s_rec[k] + 8u * i, 8);
		UI_PrintPadded(i == 0u && s_err[k] != FLASH_OK ? "READ ERROR" : b, 1, (uint8_t)(y + 10u + 10u * i), COLOR_DIM,
		               COLOR_BG, 21);
	}
}

static AppsResult_t tick(bool full)
{
	if (full)
		s_full = true;
	if (s_full) {
		s_full = false;
		ST7735S_FillRect(0, 0, LCD_WIDTH, LCD_HEIGHT, COLOR_BG);
		UI_PrintPadded("RADIO ID", 1, 2, COLOR_TEXT, COLOR_BG, 21);
		UI_PrintPadded(VERSION_Build(), 1, 12, COLOR_DIM, COLOR_BG, 21);
		block(24, "NRF   RECORD 93FE0", 0);
		block(72, "NRFB  RECORD 94FE0", 1);
		UI_PrintPadded("EXIT  LEAVE", 1, 120, COLOR_DIM, COLOR_BG, 21);
	}
	return APPS_STAY;
}

USER_APP("RADIO ID", enter, key, tick, leave, "EXIT    LEAVE");
