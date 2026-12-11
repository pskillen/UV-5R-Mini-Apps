/* RICKROLL: the chorus of "Never Gonna Give You Up" as tones on the selected channel, with RADIO_TxPitch (system
 * 1.0.25). MENU sends or stops it; BUTTON MAP's "RICKROLL PLAY" opens it and sends at once. UP/DOWN the tempo, 4/6 the
 * transpose, 0 puts both back, EXIT leaves. A part stops at about 50 s, before the core's 60 s ceiling on an app's
 * transmission, and the next one follows. While it transmits the radio keeps 4, 6 and 0 for DTMF, so those work
 * while the melody is stopped; * and # are claimed and work all the time. */
#include "app/userapp.h"

#define APP_NEEDS "RADIO_TxPitch"
#define APP_SHORTCUTS "PLAY"

#define BPM_DEFAULT  155u           /* the record's tempo */
#define BPM_MIN      60u
#define BPM_MAX      200u
#define CHUNK_MS     50000u         /* the core ends an app's transmission at 60 s: stop well before it */
#define GAP_MS       90u            /* the gate between two notes, so a note repeated is heard twice */
#define RESUME_MS    1500u          /* the pause between two parts */
#define EIGHTH_MS(bpm) (30000u / (bpm))

typedef struct {
	uint8_t note;                   /* MIDI note, 0 for a rest */
	uint8_t len;                    /* in eighth notes */
	uint8_t under;                  /* the second voice's MIDI note, 0: the melody alone */
} Step_t;

/* One chorus, a line at a time; each line is two bars (16 eighths). The melody is the usual transcription of
 * the chorus in D: A B D B F# F# E. The line names are what the screen shows. */
static const Step_t CHORUS[] = {
	/* NE-ver gon-na give you up */
	{ 69, 1, 0 }, { 71, 1, 0 }, { 74, 1, 0 }, { 71, 1, 0 }, { 78, 2, 74 }, { 78, 1, 74 }, { 76, 3, 73 }, { 0, 6, 0 },
	/* NE-ver gon-na let you down */
	{ 69, 1, 0 }, { 71, 1, 0 }, { 74, 1, 0 }, { 71, 1, 0 }, { 76, 2, 73 }, { 76, 2, 73 }, { 74, 1, 71 }, { 73, 1, 69 }, { 71, 3, 62 }, { 0, 3, 0 },
	/* NE-ver gon-na run a-round and de-sert you */
	{ 69, 1, 0 }, { 71, 1, 0 }, { 74, 1, 0 }, { 71, 1, 0 }, { 74, 1, 0 }, { 76, 1, 0 }, { 73, 1, 0 }, { 69, 1, 0 }, { 69, 1, 0 }, { 76, 1, 73 },
	{ 74, 3, 71 }, { 0, 3, 0 },
	/* NE-ver gon-na make you cry */
	{ 69, 1, 0 }, { 71, 1, 0 }, { 74, 1, 0 }, { 71, 1, 0 }, { 78, 2, 74 }, { 78, 1, 74 }, { 76, 3, 73 }, { 0, 6, 0 },
	/* NE-ver gon-na say good-bye */
	{ 69, 1, 0 }, { 71, 1, 0 }, { 74, 1, 0 }, { 71, 1, 0 }, { 81, 1, 78 }, { 73, 1, 69 }, { 74, 1, 71 }, { 73, 1, 69 }, { 71, 3, 62 }, { 0, 5, 0 },
	/* NE-ver gon-na tell a lie and hurt you */
	{ 69, 1, 0 }, { 71, 1, 0 }, { 74, 1, 0 }, { 71, 1, 0 }, { 74, 1, 0 }, { 76, 1, 0 }, { 73, 1, 0 }, { 69, 1, 0 }, { 76, 1, 73 },
	{ 74, 3, 71 }, { 0, 4, 0 },
};
#define STEPS  ((unsigned)(sizeof CHORUS / sizeof CHORUS[0]))
#define ROUNDS 2u                   /* the chorus twice, as the record has it */
#define TOTAL  (STEPS * ROUNDS)

/* The notes the melody uses, MIDI 24 to 96 in Hz: C2 to C7. Every note of the chorus with a transpose of -12
 * to +12 stays inside it, and 2093 Hz is the highest word that still fits in the chip's 16 bits. */
static const uint16_t HZ[] = {
	  33,   35,   37,   39,   41,   44,   46,   49,   52,   55,   /* 24 .. 33 */
	  58,   62,   65,   69,   73,   78,   82,   87,   92,   98,   /* 34 .. 43 */
	 104,  110,  117,  123,  131,  139,  147,  156,  165,  175,   /* 44 .. 53 */
	 185,  196,  208,  220,  233,  247,  262,  277,  294,  311,   /* 54 .. 63 */
	 330,  349,  370,  392,  415,  440,  466,  494,  523,  554,   /* 64 .. 73 */
	 587,  622,  659,  698,  740,  784,  831,  880,  932,  988,   /* 74 .. 83 */
	1047, 1109, 1175, 1245, 1319, 1397, 1480, 1568, 1661, 1760,   /* 84 .. 93 */
	1865, 1976, 2093,                                              /* 94 .. 96 */
};
#define HZ_LO 24
#define HZ_HI (HZ_LO + (int)(sizeof HZ / sizeof HZ[0]) - 1)

/* Where each line of the chorus starts, and its name on the screen. */
static const uint8_t LINE_AT[] = { 0, 8, 18, 30, 38, 48 };
static const char *const LINE_NAME[] = {   /* 16 characters at most: "NOW  " and "NEXT " go in front */
	"GIVE YOU UP", "LET YOU DOWN", "RUN AROUND",
	"MAKE YOU CRY", "SAY GOODBYE", "TELL A LIE",
};
#define LINES ((int)(sizeof LINE_AT / sizeof LINE_AT[0]))

static struct {
	bool     active;                /* a part is going out now */
	bool     held;                  /* a note is on the air */
	bool     waiting;               /* between two parts */
	bool     begun;                 /* the step at R.at has started */
	bool     redraw, full;
	uint8_t  drawn_line;            /* the line whose bars are on the screen, 0xFF none */
	bool     drawn_solo;
	unsigned at;                    /* the next step, 0 to TOTAL */
	uint8_t  part;                  /* the parts done */
	int8_t   key;                   /* transpose, semitones */
	uint16_t bpm;
	uint16_t hz, hz2;               /* the pitches on the air now: the melody and the second voice */
	bool     solo;                  /* 5: the melody alone */
	uint32_t next;                  /* the next event (gAppsUptimeMs) */
	uint32_t step_end;              /* when this step is over, counted from the step before it */
	uint32_t tx_start;              /* this part started */
	uint32_t resume;                /* waiting: when to key again */
	const char *why;                /* the last state worth saying */
} R __attribute__((section(".ram2.rickroll")));

static uint16_t tone_hz(int note)
{
	int m = note + R.key;

	if (m < HZ_LO)
		m = HZ_LO;
	if (m > HZ_HI)
		m = HZ_HI;
	return HZ[m - HZ_LO];
}

/* The end of a part: the channel off, which ends the tone too. */
static void stop_part(void)
{
	if (RADIO_State() == RADIO_TX)
		RADIO_EndTx();
}

static void finish(const char *why)
{
	R.held = R.active = R.waiting = false;
	R.hz = 0;
	stop_part();
	R.why = why;
	R.redraw = true;
}

/* One transmission: the channel keyed, then the stock tone path on. The melody starts at R.at, so a part after a
 * split goes on where the one before stopped. */
static bool key_up(void)
{
	APP_OwnSide();
	if (!RADIO_StartTx()) {
		R.why = RADIO_TxRefusal();
		if (!R.why)
			R.why = "TX REFUSED";
		R.active = false;
		R.redraw = true;
		return false;
	}
	(void)RADIO_TxPitch(0, 0);       /* the microphone out before the first note */
	R.held = R.begun = false;
	R.hz = 0;
	R.active = true;
	R.why = 0;
	R.tx_start = R.next = R.step_end = gAppsUptimeMs;
	R.redraw = true;
	return true;
}

/* This part is long enough: the transmitter off now and the rest of the chorus after the pause. */
static void split(uint32_t now)
{
	R.held = false;
	R.hz = 0;
	stop_part();
	R.active = false;
	R.waiting = true;
	R.part++;
	R.resume = now + RESUME_MS;
	R.why = "PART SPLIT";
	R.redraw = true;
}

/* The step at R.at starts: its pitch to the chip, its length to the clock. */
static void step(void)
{
	const Step_t *s;
	uint32_t now = gAppsUptimeMs, len;

	if (R.at >= TOTAL) {
		R.part++;                       /* this transmission is a part that went out */
		finish("DONE");
		return;
	}
	if ((int32_t)(now - R.step_end) > 100)   /* a late tick: the step starts now, not in the past */
		R.step_end = now;
	s = &CHORUS[R.at % STEPS];
	len = (uint32_t)s->len * EIGHTH_MS(R.bpm);
	/* The length of the step counts: a 6-eighth rest at 60 BPM is 3 s of the part's time. */
	if (now - R.tx_start + len > CHUNK_MS + 2000u) {
		split(now);
		return;
	}
	R.begun = true;
	R.step_end += len;                  /* the steps follow each other at their own lengths, so the tempo holds */
	if (s->note) {
		R.hz = tone_hz(s->note);
		R.hz2 = R.solo || !s->under ? 0 : tone_hz(s->under);
		(void)RADIO_TxPitch(R.hz, R.hz2);
		R.held = true;
		R.next = R.step_end - GAP_MS;
		if ((int32_t)(R.next - now) < 10)
			R.next = now + 10;
	} else {
		(void)RADIO_TxPitch(0, 0);
		R.held = false;
		R.next = R.step_end;
	}
	R.redraw = true;
}

/* # is the radio's F key and never reaches key(), and while transmitting * and # are DTMF: so both are claimed
 * (app/input.h) and read here. */
static const InputFeature_t *s_input __attribute__((section(".ram2.rickroll")));

static void tempo(int by)
{
	int v = (int)R.bpm + by;

	R.bpm = (uint16_t)(v < (int)BPM_MIN ? (int)BPM_MIN : v > (int)BPM_MAX ? (int)BPM_MAX : v);
	R.redraw = true;
}

static void enter(void)
{
	s_input = (const InputFeature_t *)SYS_Feature(SYS_FEATURE_INPUT, INPUT_FEATURE_REV);
	if (s_input && !s_input->claim(INPUT_BIT(KEY_STAR) | INPUT_BIT(KEY_HASH)))
		s_input = 0;
	R.active = R.held = R.waiting = false;
	R.at = 0;
	R.part = 0;
	R.key = 0;
	R.bpm = BPM_DEFAULT;
	R.why = 0;
	R.redraw = R.full = true;
	if (APP_Shortcut() == 1) {      /* BUTTON MAP's PLAY: keyed on the first tick */
		R.waiting = true;
		R.resume = gAppsUptimeMs;
	}
}

static void leave(void)
{
	if (R.active || R.waiting || RADIO_State() == RADIO_TX)
		finish("STOPPED");
}

static AppsResult_t key(KEY_Code_t k)
{
	if (k == KEY_ACT_EXIT) {
		if (R.active || R.waiting || RADIO_State() == RADIO_TX)
			finish("STOPPED");
		return APPS_EXIT;
	}
	if (k == KEY_ACT_MENU) {
		if (R.active || R.waiting)
			finish("STOPPED");
		else {
			R.at = 0;
			R.part = 0;
			R.why = 0;
			(void)key_up();
		}
	} else if (k == KEY_ACT_UP || k == KEY_ACT_DOWN) {
		int v = (int)R.bpm + (k == KEY_ACT_UP ? 1 : -1);
		if (v < (int)BPM_MIN)
			v = (int)BPM_MIN;
		if (v > (int)BPM_MAX)
			v = (int)BPM_MAX;
		R.bpm = (uint16_t)v;
	} else if (k == KEY_STAR) {      /* without the claim only: F then DOWN */
		tempo(10);
	} else if (k == KEY_HASH) {
		tempo(-10);
	} else if (k == KEY_4 || k == KEY_6) {
		int v = (int)R.key + (k == KEY_6 ? 1 : -1);
		R.key = (int8_t)(v < -12 ? -12 : v > 12 ? 12 : v);
	} else if (k == KEY_5) {
		R.solo = !R.solo;
	} else if (k == KEY_0) {
		R.bpm = BPM_DEFAULT;
		R.key = 0;
	}
	R.redraw = true;
	return APPS_STAY;
}

/* The screen: the tempo large with key and harmony beside it, the line being played as bars (left to right in
 * time, up for higher; the second voice thin and grey), its name, and how far the song is. The keys are in the
 * help page (the flashlight key held). */
#define ROLL_X    8
#define ROLL_Y    46
#define ROLL_H    44
#define EIGHTH_W  7
#define NOTE_TOP  81                /* the highest note drawn; two pixels a semitone downwards */

/* text in the middle of a row, what was beside it covered */
static void centred(const char *text, int y, uint16_t color)
{
	char b[22];
	int len = 0, pad, i = 0;

	while (text[len] && len < 21)
		len++;
	pad = (21 - len) / 2;
	while (i < pad)
		b[i++] = ' ';
	for (int k = 0; k < len; k++)
		b[i++] = text[k];
	while (i < 21)
		b[i++] = ' ';
	b[21] = 0;
	UI_PrintPadded(b, 1, (uint8_t)y, color, COLOR_BG, 21);
}

static void draw_roll(int line, unsigned step)
{
	unsigned end = line + 1 < LINES ? LINE_AT[line + 1] : STEPS;
	int x = ROLL_X;

	if (line != R.drawn_line || R.solo != R.drawn_solo) {
		ST7735S_FillRect(0, ROLL_Y, LCD_WIDTH, ROLL_H, COLOR_BG);
		R.drawn_line = (uint8_t)line;
		R.drawn_solo = R.solo;
	}
	for (unsigned i = LINE_AT[line]; i < end; i++) {
		const Step_t *s = &CHORUS[i];
		int w = s->len * EIGHTH_W - 1;
		bool now = R.active && R.begun && i == step, past = R.active && i < step;

		if (s->note) {
			ST7735S_FillRect((uint8_t)x, (uint8_t)(ROLL_Y + (NOTE_TOP - s->note) * 2), (uint8_t)w, 4,
			                 now ? COLOR_TEXT : past ? COLOR_TX : COLOR_ACCENT);
			if (s->under && !R.solo)
				ST7735S_FillRect((uint8_t)x, (uint8_t)(ROLL_Y + (NOTE_TOP - s->under) * 2 + 1), (uint8_t)w, 2,
				                 now ? COLOR_INFO : COLOR_DIM);
		}
		x += s->len * EIGHTH_W;
	}
}

static void draw(void)
{
	char b[16], *o;
	unsigned at = R.at < TOTAL ? R.at : TOTAL - 1u;
	unsigned step = at % STEPS;     /* both rounds have the same lines */
	int line = 0, done;

	if (!R.redraw && !R.full)
		return;
	if (R.full) {
		Clear("RICKROLL", "");
		R.full = false;
		R.drawn_line = 0xFF;
	}
	R.redraw = false;
	for (int i = 0; i < LINES; i++)
		if (step >= LINE_AT[i])
			line = i;

	o = PutInt(b, R.bpm);
	Put(o, R.bpm < 100 ? " " : "");
	UI_PrintString(b, ROLL_X, 18, COLOR_TEXT, COLOR_BG, 3);
	UI_PrintPadded("BPM", 66, 30, COLOR_DIM, COLOR_BG, 3);
	o = Put(b, "KEY ");
	*o++ = (char)(R.key < 0 ? '-' : '+');
	o = PutInt(o, R.key < 0 ? -(int)R.key : (int)R.key);
	Put(o, " ");
	UI_PrintPadded(b, 88, 18, R.key ? COLOR_WARN : COLOR_DIM, COLOR_BG, 6);
	UI_PrintPadded(R.solo ? "SOLO" : "DUET", 88, 30, R.solo ? COLOR_DIM : COLOR_INFO, COLOR_BG, 4);

	draw_roll(line, step);
	centred(LINE_NAME[line], 96, R.active ? COLOR_TEXT : COLOR_DIM);
	centred(R.active ? "ON AIR" : R.waiting ? "NEXT PART SOON" : R.why ? R.why : "READY", 108,
	        R.active ? COLOR_TX : R.waiting ? COLOR_INFO : R.why ? COLOR_WARN : COLOR_RX);
	done = R.active || R.waiting ? (int)(R.at < TOTAL ? R.at : TOTAL) * 112 / (int)TOTAL : 0;
	ST7735S_FillRect(ROLL_X, 121, 112, 4, COLOR_FAINT);
	if (done)
		ST7735S_FillRect(ROLL_X, 121, (uint8_t)done, 4, COLOR_TX);
}

static AppsResult_t tick(bool full)
{
	if (full)
		R.full = true;
	if (s_input) {
		InputEdge_t e[4];
		uint8_t n = s_input->edges(e, 4);

		for (uint8_t i = 0; i < n; i++)
			if (e[i].down && (e[i].contact == KEY_STAR || e[i].contact == KEY_HASH))
				tempo(e[i].contact == KEY_STAR ? 10 : -10);
	}
	if (R.active) {
		if (RADIO_State() != RADIO_TX) {     /* the core ended it: the ceiling, TX TIMEOUT, the link */
			R.held = false;
			R.active = false;
			R.waiting = true;
			R.part++;
			R.resume = gAppsUptimeMs + RESUME_MS;
			R.why = "TX ENDED";
			stop_part();
			R.redraw = true;
		} else {
			/* every tick: a DTMF key takes the tone generators, and this takes them back */
			(void)RADIO_TxPitch(R.held ? R.hz : 0, R.held ? R.hz2 : 0);
			if ((int32_t)(gAppsUptimeMs - R.next) >= 0) {
				if (R.held) {                /* the note's gate closes, the step goes on to its end */
					(void)RADIO_TxPitch(0, 0);
					R.held = false;
					R.next = R.step_end;
					R.redraw = true;
				} else {
					if (R.begun)         /* the step before this one is over */
						R.at++;
					R.begun = false;
					step();
				}
			}
		}
	} else if (R.waiting && (int32_t)(gAppsUptimeMs - R.resume) >= 0) {
		R.waiting = false;
		(void)key_up();
	}
	draw();
	return APPS_STAY;
}

USER_APP("RICKROLL", enter, key, tick, leave,
	"MENU  SEND / STOP\nUP/DN TEMPO BY 1\n* #   TEMPO BY 10\n4 6   TRANSPOSE\n5     HARMONY\n0     TEMPO, KEY BACK\n4 5 6 0: WHEN STOPPED\nEXIT  LEAVE");
