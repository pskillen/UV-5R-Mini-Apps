/* No device I/O. Link with Open's input.c and serial.c, and use zlib as
 * an independent wire oracle. See ../README.md for the command. */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <zlib.h>
#include "app/userapp.h"
#include "driver/flash.h"
#include "driver/extflash.h"
#include "driver/uart.h"
extern const AppDef_t APP_USER;

static InputFeature_t input = {
	sizeof input, 1, INPUT_Down, INPUT_Edges, INPUT_Claim, INPUT_Release
};
static SerialFeature_t serial = {
	sizeof serial, 1, SERIAL_Claim, SERIAL_Read, SERIAL_Write, SERIAL_Release
};
static uint32_t ms, reads;
static bool busy, fail, missing;
static uint8_t wire[544];
static unsigned count, writes;
static char screen[10][22];
bool gAppsFlashOk = true;

const void *SYS_Feature(uint16_t id, uint16_t rev)
{
	assert(rev == 1);
	if (id == SYS_FEATURE_INPUT)
		return &input;
	assert(id == SYS_FEATURE_SERIAL);
	return missing ? NULL : &serial;
}

bool PROGRAM_Ready(void) { return true; }
bool PROGRAM_Busy(void) { return busy; }
bool UPD_Busy(void) { return false; }
bool REMSET_Busy(void) { return false; }
uint32_t SYSTEM_Ms(void) { return ms; }
uint32_t SYSTEM_Raw(void) { return 0x23456abc; }
void UI_TitleBar(const char *s, const char *right) { (void)s; (void)right; }
void ST7735S_FillRect(uint8_t x, uint8_t y, uint8_t w, uint8_t h, uint16_t c)
{
	(void)x; (void)y; (void)w; (void)h; (void)c;
	memset(screen, 0, sizeof screen);
}
uint8_t UI_PrintPadded(const char *s, uint8_t x, uint8_t y, uint16_t fg, uint16_t bg, uint8_t width)
{
	(void)x; (void)fg; (void)bg;
	unsigned row = (y - 16u) / 11u;
	assert(row < 10 && width == 21 && strlen(s) <= width);
	strcpy(screen[row], s);
	return 0;
}
char *APPS_PutInt(char *b, int v) { return b + sprintf(b, "%d", v); }

void UART_Send(const uint8_t *p, uint32_t n)
{
	assert(++writes == 1 && n <= 112 && n <= sizeof wire - count);
	memcpy(wire + count, p, n);
	count += n;
}

static void chip(bool external, uint32_t addr, uint8_t *p, uint32_t n)
{
	unsigned block = reads % 12288;
	assert(reads < 24576 && n == 256);
	assert(external == (block >= 4096));
	assert(addr == 256 * (block - (external ? 4096 : 0)));
	for (unsigned i = 0; i < n; i++)
		p[i] = (uint8_t)(block * 7 + i);
	reads++;
}

uint32_t FLASH_Read(uint32_t addr, uint8_t *p, uint32_t n)
{
	if (fail)
		return FLASH_ERR_TIMEOUT;
	chip(false, addr, p, n);
	return FLASH_OK;
}
void EXTFLASH_Read(uint32_t addr, uint8_t *p, uint32_t n) { chip(true, addr, p, n); }

#define B INPUT_BIT(INPUT_PTT_B)
static void step(unsigned elapsed, uint32_t ptt)
{
	ms += elapsed;
	INPUT_Tick(ms, KEY_INVALID, ptt, ptt);
	writes = 0;
	assert(APP_USER.tick(false) == APPS_STAY);
}

static void open_app(void)
{
	reads = count = 0;
	INPUT_Open(&APP_USER);
	SERIAL_Open(&APP_USER);
	APP_USER.enter();
	step(10, 0);
	assert(count == 0);
}

static void close_app(void)
{
	assert(APP_USER.key(KEY_ACT_EXIT) == APPS_EXIT);
	APP_USER.leave();
	assert(!SERIAL_Claimed());
	INPUT_Reset(&APP_USER);
	SERIAL_Reset(&APP_USER);
}

static char text[545];
static void format(char type, unsigned seq, unsigned challenge)
{
	int n = sprintf(text, "b1%c014a000c%08x%04x", type, challenge, seq);
	if (type == 'd')
		for (unsigned i = 0; i < 256; i++)
			n += sprintf(text + n, "%02x", (seq % 12288 * 7 + i) & 255);
	sprintf(text + n, "%08lx~", crc32(0, (Bytef *)text, n));
}

static void send_request(char type, unsigned seq)
{
	format(type, seq, 0x23456abc);
	SERIAL_Feed((uint8_t *)text, 32);
	step(10, 0);
}

static void expect(char type, unsigned seq)
{
	format(type, seq, 0x23456abc);
	assert(count == strlen(text) && !memcmp(wire, text, count));
	count = 0;
}

static void waiting(void)
{
	open_app();
	assert(SERIAL_Claimed() && INPUT_Claimed(INPUT_PTT));
	format('h', 0, 0);
	for (unsigned i = 0; i < 32; i++) {
		assert(!count);
		SERIAL_Feed((uint8_t *)text + i, 1);
		step(10, 0);
	}
	expect('w', 0);
	assert(!strcmp(screen[0], "CHECK 000c"));
	for (unsigned i = 0; i < 21; i++)
		step(10, 0);
}

static void approve(void)
{
	waiting();
	for (unsigned i = 0; i < 100; i++)
		step(10, B);
	assert(!strcmp(screen[6], "RELEASE PTT-B") && !count && !reads);
	for (unsigned i = 0; i < 11; i++)
		step(10, 0);
	expect('a', 0);
}

static void refused(void)
{
	assert(!count && !reads && !SERIAL_Claimed());
	assert(!strcmp(screen[1], "STOPPED"));
	close_app();
}

int main(void)
{
	missing = true;
	open_app(); refused();
	missing = false;
	serial.size--;
	open_app(); refused();
	serial.size++;
	input.rev = 0;
	open_app(); refused();
	input.rev = 1;
	busy = true;
	open_app(); refused();
	busy = false;
	gAppsFlashOk = false;
	open_app(); refused();
	gAppsFlashOk = true;

	open_app(); step(60000, 0); refused();
	open_app();
	SERIAL_Feed((const uint8_t *)"b1h", 3);
	step(10, 0); step(1000, 0); refused();
	waiting();
	assert(APP_USER.key(KEY_MENU) == APPS_STAY);
	send_request('g', 0); refused();  /* a keypad event cannot approve */
	waiting(); step(10, B); step(10, 0); refused();
	waiting(); step(10, INPUT_PTT); refused();
	assert(INPUT_Taken(INPUT_PTT));   /* held across closure */
	INPUT_Tick(ms + 10, KEY_INVALID, 0, 0);
	assert(!INPUT_Taken(INPUT_PTT));
	waiting();
	for (unsigned i = 0; i < 600; i++)
		step(100, 0);
	refused();
	approve(); step(5000, 0); refused();
	approve(); send_request('g', 1); refused();
	approve(); send_request('f', 0); refused();
	approve();
	format('g', 0, 0x23456abd);
	SERIAL_Feed((uint8_t *)text, 32);
	step(10, 0); refused();
	approve();
	format('g', 0, 0x23456abc);
	text[23] ^= 1;
	SERIAL_Feed((uint8_t *)text, 32);
	step(10, 0); refused();
	approve();
	fail = true;
	send_request('g', 0); refused();
	fail = false;
	approve(); send_request('g', 0);
	assert(reads == 1 && count == 112);
	SERIAL_LinkTaken(); step(10, 0);
	assert(count == 112 && !strcmp(screen[3], "LINK LOST"));
	close_app();
	approve(); send_request('g', 0);
	send_request('g', 1);
	assert(reads == 1 && count == 112 && !SERIAL_Claimed());
	close_app();

	ms = 0xfffffe00u;               /* wrap during approval */
	approve();
	for (unsigned i = 0; i < 24576; i++) {
		send_request('g', i);
		for (unsigned j = 0; j < 4; j++)
			step(10, 0);
		expect('d', i);
	}
	send_request('f', 0x6000);
	expect('z', 0x6000);
	assert(reads == 24576 && !SERIAL_Claimed());
	close_app();
	puts("PASS: feature, approval, timeout and link faults, two complete physical address sweeps and wire checks");
}
