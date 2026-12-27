/* Open-UV5R-Mini: AUDIO LINK. What the radio hears goes to the phone over the Bluetooth link, where the Remote page plays
 * it (its Listen button does the same as MENU here). The system does the work (app/audiolink.h): analog sound from the
 * receive-audio wire while the main screen has the squelch open, and only the decoded voice while a digital mode
 * (MODULATION RX-P25, NXDN48, ...) runs. This app only switches it on and off and shows the state. Receive only. */
#include "app/userapp.h"
#define APP_BT 1                         /* under BLUETOOTH */
#define APP_NEEDS "AUDIO_On"
#include "app/app.h"
#include "bt/bt.h"
#include "ui/screen_apps.h"

static struct {
	UiInfo_t p;
	uint16_t ms;
} S __attribute__((section(".ram2.audiolink")));

static void fill(void)
{
	S.p.value[0] = AUDIO_On() ? "ON" : "OFF";
	S.p.value[1] = !BT_IsAvailable() ? "BLUETOOTH OFF" : BT_IsConnected() ? "PHONE LINKED" : "NO PHONE";
}

static void enter(void)
{
	for (int r = 0; r < UI_INFO_ROWS; r++)
		S.p.label[r] = S.p.value[r] = 0;
	S.p.title = "AUDIO LINK";
	S.p.label[0] = "SENDING";
	S.p.label[1] = "LINK";
	S.p.label[3] = "ANALOG";  S.p.value[3] = "MAIN SCREEN";
	S.p.label[4] = "DIGITAL"; S.p.value[4] = "VOICE ONLY";
	S.p.label[6] = "PLAYS ON"; S.p.value[6] = "REMOTE PAGE";
	S.p.hint = "MENU: ON/OFF";
	S.ms = 0;
	fill();
}

static void leave(void) {}              /* it keeps sending after EXIT: that is the point */

static AppsResult_t key(KEY_Code_t k)
{
	if (k == KEY_EXIT)
		return APPS_EXIT;
	if (k == KEY_MENU) {
		if (AUDIO_On())
			AUDIO_Stop();
		else
			AUDIO_Start();
		fill();
		UI_InfoDraw(&S.p, true);
	}
	return APPS_STAY;
}

static AppsResult_t tick(bool full)
{
	if ((S.ms = (uint16_t)(S.ms + APP_TICK_MS)) >= 1000u) {
		S.ms = 0;
		fill();
		UI_InfoDraw(&S.p, full);
	} else if (full)
		UI_InfoDraw(&S.p, true);
	return APPS_STAY;
}

USER_APP_FULL("AUDIO LINK", enter, key, tick, leave, false, false, "MENU  ON/OFF\nEXIT  KEEPS SENDING", 0);
