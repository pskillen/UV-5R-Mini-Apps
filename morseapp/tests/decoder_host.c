/* Run the app's decoder with the firmware's Morse timing code and a simulated RSSI register.
 * Signal values are half-dB counts. The app normally runs every 2 ms. */
#include <assert.h>
#include <stdio.h>
#include "app/userapp.h"
#include <string.h>
#include "decoder.h"

static uint32_t now;
static uint16_t level;
static char lines[LCD_HEIGHT][22];
static uint16_t colours[LCD_HEIGHT];

uint16_t RADIO_Rssi(void) { return level; }

char *APPS_PutInt(char *p, int value)
{
	char digits[12];
	snprintf(digits, sizeof digits, "%d", value);
	return Put(p, digits);
}

uint8_t UI_PrintPadded(const char *text, uint8_t x, uint8_t y, uint16_t fg, uint16_t bg, uint8_t width)
{
	(void)bg;
	assert(y < LCD_HEIGHT && x + 6u * width <= LCD_WIDTH && width <= 21 && strlen(text) <= width);
	memcpy(lines[y], text, strlen(text) + 1);
	colours[y] = fg;
	return 0;
}

static void rx(uint16_t strength, unsigned ms)
{
	level = strength;
	for (unsigned i = 0; i < ms; i += 2)
		COPY_Tick(now += 2, 0, false, 0);
}

static void listen(void)
{
	COPY_Clear();
	rx(78, 400);
}

/* 15 WPM. Interrupt one letter gap and the first dash of Q, keeping the edges fixed. */
static void cq(uint16_t strength, bool interrupt)
{
	const char *marks = "-.-.--.-";
	for (unsigned i = 0; i < 8; i++) {
		if (interrupt && i == 4) {
			rx(strength, 70);
			now += 58;
			rx(strength, 112);
		} else {
			rx(strength, marks[i] == '-' ? 240 : 80);
		}
		if (interrupt && i == 3) {
			rx(78, 100);
			now += 38;
			rx(78, 102);
		} else {
			rx(78, i == 3 ? 240 : i == 7 ? 560 : 80);
		}
	}
}

int main(void)
{
	const CwCopy_t *copy = &cw_scratch.copy;
	now = UINT32_MAX - 1000;
	listen();
	cq(100, true);
	assert(!strcmp(copy->text[0], "CQ"));
	COPY_Draw(true, true, false, 0, 15, false, false, true);
	assert(!strcmp(lines[82], "MAX 60ms L2 R0"));
	COPY_Draw(true, true, false, 0, 15, false, false, false);
	assert(!strcmp(lines[52], "CQ"));

	listen();
	for (unsigned i = 0; i < 20; i++) {
		rx(100, 20);
		rx(78, 200);
	}
	assert(!copy->col && !copy->morse.hn);
	rx(83, 80);
	rx(78, 90);
	assert(copy->rx.pending && !copy->col);
	now += 210;
	rx(78, 400);
	assert(!copy->rx.pending && !copy->col && copy->resets == 1);

	listen();
	cq(83, false);
	cq(83, false);
	assert(!strcmp(copy->text[0], "CQ CQ"));
	COPY_Pause();
	COPY_TxMark(now, 80, true);
	COPY_TxAbort();
	COPY_TxGap(now += 560);
	assert(copy->row == 0 && !strcmp(copy->text[0], "CQ CQ"));

	/* A completed dit followed by a dash is A. Keep it separate from received text. */
	COPY_TxMark(now += 80, 80, false);
	COPY_TxMark(now += 320, 80, true);
	COPY_TxGap(now += 160);
	COPY_Draw(true, false, false, 0, 15, false, false, false);
	assert(!strcmp(lines[52], "CQ CQ") && colours[52] == COLOR_INFO);
	assert(!strcmp(lines[62], "A") && colours[62] == COLOR_WARN);
	puts("MORSE decoder passed: short and long delays, timer wrap, noise, weak CQ, abort and TX/RX rows");
	return 0;
}
