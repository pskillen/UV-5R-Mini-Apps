/* MENU -> APPS -> MORSE. The on-radio CW keyer, receiver and tuning controls. */
#include "cw.h"

#define APP_RF "TX"                   /* the app image must declare guarded RF */

static const char *s_why;
static const LightFeature_t *s_light;

static void enter(void)
{
	const InputFeature_t *input = SYS_Feature(SYS_FEATURE_INPUT, INPUT_FEATURE_REV);
	const RfFeature_t *rf = SYS_Feature(SYS_FEATURE_RF, RF_FEATURE_REV);

	s_why = 0;
	s_light = SYS_Feature(SYS_FEATURE_LIGHT, LIGHT_FEATURE_REV);
	if (s_light && s_light->size < offsetof(LightFeature_t, backlight) + sizeof(s_light->backlight))
		s_light = 0;
	if (!input || input->size < offsetof(InputFeature_t, release) + sizeof(input->release) ||
	    !rf || rf->size < offsetof(RfFeature_t, why) + sizeof(rf->why)) {
		s_why = "CW NEEDS NEW SYSTEM";
		return;
	}
	if (!CW_Open(input, rf))
		s_why = "CW RADIO BUSY";
}

static AppsResult_t key(KEY_Code_t k)
{
	if (CW_Key(k))
		return CW_Active() ? APPS_STAY : APPS_EXIT;
	return k == KEY_ACT_EXIT ? APPS_EXIT : APPS_STAY;
}

static AppsResult_t tick(bool full)
{
	if (CW_Active()) {
		/* The core's idle timer runs in LOCAL and on the waterfall.
		 * Reassert PB7 only in the foreground. LIGHT_Reset restores the
		 * core's timer state when the app leaves. Never edit BACKLIGHT. */
		if (s_light && s_light->backlight)
			s_light->backlight(true);
		CW_Tick(full);
	} else if (full) {
		Clear("CW RADIO", "");
		Print(0, s_why, COLOR_WARN);
	}
	return APPS_STAY;
}

USER_APP_FULL("MORSE", enter, key, tick, CW_Close, false, false,
	"1 QSK 2 LOCAL 3 RX\n5 ALL KEYS  EXIT BACK", CW_Busy);
