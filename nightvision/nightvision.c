#include "app/userapp.h"

#define APP_VERSION "1.5"

#define NV_BLACK        0x0000u
#define NV_TEXT_CRISP   0x07E0u
#define NV_FRAME_GREEN  0x0580u
#define NV_STANDBY      0x4208u
#define HOLD_MS         5000u

static const InputFeature_t *s_input;
static const LightFeature_t *s_light;
static bool s_can_toggle;
static bool s_active;
static bool s_holding;
static bool s_locked;
static bool s_redraw;
static uint32_t s_hold_started;
static uint32_t s_progress_at;

static void set_screen_light(bool active)
{
	if (s_light && s_light->size >= sizeof(*s_light)) {
		s_light->flashlight(false);
		if (s_light->level)
			s_light->level(LIGHT_SCREEN, active ? 100u : 15u);
	}
}

static void text(const char *value, uint8_t x, uint8_t y, uint16_t color, uint8_t size)
{
	UI_PrintString(value, x, y, color, NV_BLACK, size);
}

static void line(uint8_t x, uint8_t y, uint8_t width, uint8_t height, uint16_t color)
{
	ST7735S_FillRect(x, y, width, height, color);
}

static void outline(uint8_t x, uint8_t y, uint8_t width, uint8_t height, uint16_t color)
{
	line(x, y, width, 1, color);
	line(x, (uint8_t)(y + height - 1u), width, 1, color);
	line(x, y, 1, height, color);
	line((uint8_t)(x + width - 1u), y, 1, height, color);
}

static void draw_progress(void)
{
	uint32_t elapsed = s_holding ? gAppsUptimeMs - s_hold_started : 0u;
	uint8_t width = elapsed >= HOLD_MS ? 100u : (uint8_t)(elapsed * 100u / HOLD_MS);

	line(14, 82, 100, 3, NV_BLACK);
	if (width)
		line(14, 82, width, 3, NV_TEXT_CRISP);
}

static void draw(void)
{
	uint16_t fg = s_active ? NV_TEXT_CRISP : NV_STANDBY;
	uint16_t frame = s_active ? NV_FRAME_GREEN : NV_STANDBY;

	line(0, 0, 128, 128, NV_BLACK);
	outline(2, 2, 124, 124, fg);
	outline(4, 4, 120, 120, frame);

	text("NIGHT VISION", 25, 14, fg, 1);
	line(10, 30, 108, 1, frame);
	outline(11, 41, 106, 38, fg);
	outline(13, 43, 102, 34, frame);
	text(s_active ? "ACTIVE" : "STANDBY", 22, 52, fg, 2);
	draw_progress();
	line(10, 88, 108, 1, frame);

	if (s_can_toggle) {
		text("HOLD MENU 5S: TOGGLE", 3, 96, fg, 1);
	} else {
		text("HOLD NOT AVAILABLE", 10, 96, fg, 1);
	}
	text(s_active ? "BACKLIGHT: 100% MAX" : "BACKLIGHT: 15% LOW", 6, 106, fg, 1);
	text("EXIT: QUIT", 39, 117, fg, 1);
}

static void enter(void)
{
	s_input = (const InputFeature_t *)SYS_Feature(SYS_FEATURE_INPUT, INPUT_FEATURE_REV);
	s_light = (const LightFeature_t *)SYS_Feature(SYS_FEATURE_LIGHT, LIGHT_FEATURE_REV);
	s_can_toggle = s_input && s_input->size >= sizeof(*s_input) &&
		s_input->claim(INPUT_KEYS & ~INPUT_BIT(KEY_EXIT));
	if (!s_can_toggle)
		s_input = 0;

	s_active = true;
	set_screen_light(s_active);
	s_holding = false;
	s_locked = false;
	s_hold_started = 0;
	s_progress_at = 0;
	s_redraw = true;
}

static void leave(void)
{
	if (s_can_toggle)
		s_input->release(INPUT_KEYS & ~INPUT_BIT(KEY_EXIT));
	set_screen_light(true);
}

static AppsResult_t key(KEY_Code_t k)
{
	return k == KEY_ACT_EXIT ? APPS_EXIT : APPS_STAY;
}

static AppsResult_t tick(bool full)
{
	if (s_can_toggle) {
		bool menu_down = (s_input->down() & INPUT_BIT(KEY_MENU)) != 0;

		if (!menu_down) {
			if (s_holding || s_locked)
				s_redraw = true;
			s_holding = false;
			s_locked = false;
		} else if (!s_locked) {
			if (!s_holding) {
				s_holding = true;
				s_hold_started = gAppsUptimeMs;
				s_redraw = true;
			}
			if ((uint32_t)(gAppsUptimeMs - s_hold_started) >= HOLD_MS) {
				s_active = !s_active;
				set_screen_light(s_active);
				s_holding = false;
				s_locked = true;
				s_redraw = true;
			}
		}
	}

	if (full || s_redraw) {
		draw();
		s_redraw = false;
		s_progress_at = gAppsUptimeMs;
	} else if (s_holding && (uint32_t)(gAppsUptimeMs - s_progress_at) >= 100u) {
		draw_progress();
		s_progress_at = gAppsUptimeMs;
	}
	return APPS_STAY;
}

USER_APP("NIGHT VISION", enter, key, tick, leave,
	"HOLD MENU 5S  TOGGLE\n"
	"EXIT  QUIT\n"
	"FULL 100% BACKLIGHT + CRISP GREEN");
