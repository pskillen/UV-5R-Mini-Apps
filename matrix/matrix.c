// MATRIX DSP: falling green characters.
#include "app/userapp.h"

#define SCREEN_W 128
#define SCREEN_H 128
#define CHAR_W 6
#define CHAR_H 8
#define COLS (SCREEN_W / CHAR_W)
#define ROWS (SCREEN_H / CHAR_H)

#define C_HEAD   0xFFFF
#define C_BRIGHT 0x07E0
#define C_MED    0x03E0
#define C_DARK   0x0180
#define C_BG     0x0000
#define C_BAR_BG 0x0100

typedef struct {
	int8_t y;
	uint8_t speed, tick, length;
} MatrixDrop;

static MatrixDrop s_drops[COLS];
static bool s_show_status_bar = true;
static uint8_t s_speed_div = 1;
static uint32_t s_rng_seed = 851027;

static uint32_t random_value(void)
{
	s_rng_seed = s_rng_seed * 1664525u + 1013904223u;
	return s_rng_seed;
}

static char random_char(void)
{
	static const char chars[] = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ@#$%&*+-=<>?";
	return chars[random_value() % (sizeof chars - 1u)];
}

static void draw_char(uint8_t x, uint8_t y, char ch, uint16_t color, uint16_t bg)
{
	char text[2] = { ch, '\0' };
	UI_PrintString(text, x, y, color, bg, 1);
}

static void reset_drops(void)
{
	for (uint8_t i = 0; i < COLS; i++) {
		s_drops[i].y = -(int8_t)(random_value() % ROWS);
		s_drops[i].speed = (uint8_t)(1u + random_value() % 2u);
		s_drops[i].tick = 0;
		s_drops[i].length = (uint8_t)(5u + random_value() % 7u);
	}
}

static void enter(void)
{
	ST7735S_FillRect(0, 0, SCREEN_W, SCREEN_H, C_BG);
	reset_drops();
}

static void leave(void)
{
	ST7735S_FillRect(0, 0, SCREEN_W, SCREEN_H, C_BG);
}

static AppsResult_t key(KEY_Code_t key)
{
	if (key == KEY_ACT_EXIT)
		return APPS_EXIT;
	if (key == KEY_ACT_MENU) {
		s_show_status_bar = !s_show_status_bar;
		ST7735S_FillRect(0, 0, SCREEN_W, SCREEN_H, C_BG);
	} else if (key == KEY_ACT_UP) {
		if (s_speed_div > 1)
			s_speed_div--;
	} else if (key == KEY_ACT_DOWN) {
		if (s_speed_div < 4)
			s_speed_div++;
	}
	return APPS_STAY;
}

static AppsResult_t tick(bool full)
{
	static uint8_t frame_div;
	uint8_t start_row = s_show_status_bar ? 2 : 0;

	if (full)
		ST7735S_FillRect(0, 0, SCREEN_W, SCREEN_H, C_BG);
	if (++frame_div < s_speed_div)
		return APPS_STAY;
	frame_div = 0;

	for (uint8_t col = 0; col < COLS; col++) {
		MatrixDrop *drop = &s_drops[col];
		if (++drop->tick < drop->speed)
			continue;
		drop->tick = 0;

		int8_t head_y = drop->y;
		uint8_t x = (uint8_t)(col * CHAR_W);
		int8_t mid_y = (int8_t)(head_y - drop->length / 2);
		int8_t end_y = (int8_t)(head_y - drop->length + 1);
		int8_t clear_y = (int8_t)(head_y - drop->length);

		if (head_y >= start_row && head_y < ROWS)
			draw_char(x, (uint8_t)(head_y * CHAR_H), random_char(), C_HEAD, C_BG);
		if (head_y - 1 >= start_row && head_y - 1 < ROWS)
			draw_char(x, (uint8_t)((head_y - 1) * CHAR_H), random_char(), C_BRIGHT, C_BG);
		if (mid_y >= start_row && mid_y < ROWS)
			draw_char(x, (uint8_t)(mid_y * CHAR_H), random_char(), C_MED, C_BG);
		if (end_y >= start_row && end_y < ROWS)
			draw_char(x, (uint8_t)(end_y * CHAR_H), random_char(), C_DARK, C_BG);
		if (clear_y >= start_row && clear_y < ROWS)
			draw_char(x, (uint8_t)(clear_y * CHAR_H), ' ', C_BG, C_BG);

		drop->y++;
		if (clear_y >= ROWS) {
			drop->y = (int8_t)((int8_t)start_row - (int8_t)(random_value() % 6u));
			drop->speed = (uint8_t)(1u + random_value() % 2u);
			drop->length = (uint8_t)(5u + random_value() % 7u);
		}
	}

	if (s_show_status_bar) {
		ST7735S_FillRect(0, 0, SCREEN_W, 14, C_BAR_BG);
		UI_PrintString("MATRIX STANDBY", 2, 3, C_BRIGHT, C_BAR_BG, 1);
		UI_PrintString("osca85", 96, 3, C_HEAD, C_BAR_BG, 1);
	}
	return APPS_STAY;
}

USER_APP("MATRIX DSP", enter, key, tick, leave,
	"MENU  BAR/FULL SCREEN\nUP  FASTER\nDOWN  SLOWER\nEXIT  LEAVE");
