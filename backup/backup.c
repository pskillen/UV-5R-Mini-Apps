/* BACKUP. A foreground-only, fixed-order read of both physical chips, twice.
 * See README.md for the wire format, consent and limits of the readers. */
#include "app/userapp.h"
#include "driver/flash.h"
#include "driver/extflash.h"

#define APP_VERSION "1.0"

#define BLOCK      256u
#define INTERNAL   4096u
#define PASS       12288u
#define TOTAL      (2u * PASS)
#define CONTROL    32u
#define FRAME      (CONTROL + 2u * BLOCK)
#define SLICE      112u      /* less than 10 ms on the wire at 115200 8N1 */
#define PTT_B      INPUT_BIT(INPUT_PTT_B)

enum Phase { HELLO, IDLE, ARMED, HOLD, RELEASE, CONFIRM, READ, STOPPED, DONE };
static enum Phase phase;
static const SerialFeature_t *port;
static const InputFeature_t *keys;
static const char *reason;
static bool claimed, redraw;
static uint32_t opened, since, partial, contact, last_tick, nonce, challenge;
static unsigned seq, used, sent;
static uint8_t request[CONTROL + 1], reply[FRAME], raw[BLOCK];

static void change(enum Phase p)
{
	phase = p;
	redraw = true;
}

static void stop(const char *why)
{
	if (claimed)
		port->release();
	claimed = false;
	reason = why;
	change(why ? STOPPED : DONE);
	/* Keep both contacts claimed, even here. On leave the core's INPUT_Reset
	 * releases them and mutes any still held until their physical release. */
}

static void enter(void)
{
	opened = since = last_tick = SYSTEM_Ms();
	nonce = challenge = seq = used = sent = 0;
	claimed = false;
	APP_HoldSaves(true);
	keys = SYS_Feature(SYS_FEATURE_INPUT, INPUT_FEATURE_REV);
	port = SYS_Feature(SYS_FEATURE_SERIAL, SERIAL_FEATURE_REV);
	if (!keys || keys->size < sizeof(*keys) || keys->rev != INPUT_FEATURE_REV ||
	    !keys->down || !keys->edges || !keys->claim || !keys->release || !keys->claim(INPUT_PTT))
		stop("INPUT UNAVAILABLE");
	else if (!gAppsFlashOk || !port || port->size < sizeof(*port) || port->rev != SERIAL_FEATURE_REV ||
	         !port->claim || !port->read || !port->write || !port->release || !port->claim())
		stop("LINK UNAVAILABLE");
	else {
		claimed = true;
		change(HELLO);
	}
}

static void leave(void)
{
	if (claimed)
		stop("CANCELLED");
	APP_HoldSaves(false);
}

static AppsResult_t key(KEY_Code_t k)
{
	return k == KEY_ACT_EXIT ? APPS_EXIT : APPS_STAY;
}

static void hex(uint8_t *out, uint32_t n, unsigned width)
{
	while (width) {
		out[--width] = "0123456789abcdef"[n & 15u];
		n >>= 4;
	}
}

static uint32_t crc(const uint8_t *data, unsigned n)
{
	uint32_t v = 0xffffffffu;
	while (n--) {
		v ^= *data++;
		for (unsigned bit = 0; bit < 8; bit++)
			v = (v >> 1) ^ ((v & 1u) ? 0xedb88320u : 0u);
	}
	return ~v;
}

/* Host and radio use the same canonical spelling. Neither direction ever
 * contains a monitor command introducer, line ending or CHIRP opcode. */
static void frame(char type)
{
	unsigned n = 23;
	reply[0] = 'b';
	reply[1] = '1';
	reply[2] = type;
	hex(reply + 3, nonce, 8);
	hex(reply + 11, challenge, 8);
	hex(reply + 19, seq, 4);
	if (type == 'd') {
		for (unsigned i = 0; i < BLOCK; i++, n += 2)
			hex(reply + n, raw[i], 2);
	}
	hex(reply + n, crc(reply, n), 8);
	reply[n + 8] = '~';
}

static bool valid(void)
{
	if (phase == HELLO) {
		for (unsigned i = 3; i < 11; i++) {
			uint8_t c = request[i];
			if (c >= '0' && c <= '9')
				nonce = nonce * 16u + (c - '0');
			else if (c >= 'a' && c <= 'f')
				nonce = nonce * 16u + (c - 'a' + 10u);
			else
				return false;
		}
		if (!nonce)
			return false;
	}
	frame(phase == HELLO ? 'h' : seq == TOTAL ? 'f' : 'g');
	for (unsigned i = 0; i < CONTROL; i++)
		if (reply[i] != request[i])
			return false;
	return true;
}

static bool control(char type)
{
	frame(type);
	if (port->write(reply, CONTROL) != CONTROL) {
		stop("LINK LOST");
		return false;
	}
	since = SYSTEM_Ms();
	return true;
}

static void send_slice(void)
{
	unsigned n = FRAME - sent;
	if (n > SLICE)
		n = SLICE;
	if (port->write(reply + sent, n) != n) {
		stop("LINK LOST");
		return;
	}
	sent += n;
	if (sent == FRAME) {
		sent = 0;
		seq++;
		since = SYSTEM_Ms();
		if (!(seq % 128u))
			redraw = true;
	}
}

static void respond(void)
{
	used = 0;
	if (!valid()) {
		stop("BAD REQUEST");
		return;
	}
	if (phase == HELLO) {
		challenge = SYSTEM_Raw();
		if (!challenge)
			challenge = 1;
		if (control('w')) {
			contact = since;
			change(IDLE);
		}
	} else if (seq == TOTAL) {
		if (control('z'))
			stop(NULL);
	} else {
		/* Only the local counter determines the chip and address. Different
		 * prefill makes a repeated no-op read visible to the receiver. */
		unsigned block = seq % PASS;
		memset(raw, seq < PASS ? 0x55 : 0xaa, sizeof raw);
		if (block < INTERNAL) {
			if (FLASH_Read(block * BLOCK, raw, BLOCK) != FLASH_OK) {
				stop("READ FAILED");
				return;
			}
		} else {
			EXTFLASH_Read((block - INTERNAL) * BLOCK, raw, BLOCK);
		}
		frame('d');
		send_slice();
	}
}

/* Monitor-injected keypad events share the key handler and input levels.
 * Only the two PTT contacts are sampled separately in the supported core.
 * Require quiet, a fresh deliberate B press, and a stable release. */
static void consent(uint32_t now, uint32_t down)
{
	uint32_t held = now - contact;
	if (down & ~PTT_B) {
		stop("OTHER KEY");
	} else if (phase == IDLE) {
		if (down)
			stop("PTT ALREADY DOWN");
		else if (held >= 200u)
			change(ARMED);
	} else if (phase == ARMED) {
		if (down) {
			contact = now;
			change(HOLD);
		}
	} else if (phase == HOLD) {
		if (!down)
			stop("HOLD TOO SHORT");
		else if (held >= 800u)
			change(RELEASE);
	} else if (phase == RELEASE) {
		if (!down) {
			contact = now;
			change(CONFIRM);
		}
	} else if (down) {
		stop("PTT PRESSED");
	} else if (held >= 100u && control('a')) {
		change(READ);
	}
}

static void service(uint32_t now)
{
	bool approving = phase >= IDLE && phase <= CONFIRM;
	uint32_t down = keys->down();
	if (!gAppsFlashOk) {
		stop("FLASH UNAVAILABLE");
		return;
	}
	if (now - opened >= 5400000u || now - since >= (phase == READ ? 5000u : 60000u) ||
	    (used && now - partial >= 1000u) || (approving && now - last_tick > 150u)) {
		stop("TIMED OUT");
		return;
	}
	last_tick = now;
	unsigned n = port->read(request + used, sizeof request - used);
	if (used + n > CONTROL || (n && (approving || sent))) {
		stop("UNEXPECTED INPUT");
	} else if (approving) {
		consent(now, down);
	} else if (down & INPUT_PTT) {
		stop("PTT PRESSED");
	} else if (sent) {
		send_slice();
	} else if (n) {
		if (!used)
			partial = now;
		used += n;
		if (used == CONTROL)
			respond();
	}
}

static void draw(void)
{
	char line[22];
	Clear("BACKUP", "");
	if (phase == HELLO) {
		Print(1, "PRIVATE FLASH COPY", COLOR_WARN);
		Print(3, "START RECEIVER", COLOR_TEXT);
		Print(5, "KEEP PTT RELEASED", COLOR_INFO);
	} else if (phase < READ) {
		Put(line, "CHECK ");
		hex((uint8_t *)line + 6, nonce, 4);
		line[10] = 0;
		Print(0, line, COLOR_ACCENT);
		Print(2, "SEND PRIVATE DATA?", COLOR_WARN);
		Print(3, "BOTH CHIPS TWICE", COLOR_TEXT);
		Print(5, "IF CODES MATCH", COLOR_INFO);
		Print(6, phase == IDLE ? "WAIT" : phase == ARMED ? "HOLD PTT-B 1 SEC" :
		         phase == HOLD ? "KEEP HOLDING" : "RELEASE PTT-B", COLOR_ACCENT);
	} else if (phase == READ) {
		Print(1, seq < PASS ? "PASS 1 OF 2" : "PASS 2 OF 2", COLOR_INFO);
		Print(3, seq == TOTAL ? "AWAITING RECEIVER" :
		         seq % PASS < INTERNAL ? "INTERNAL FLASH" : "EXTERNAL FLASH", COLOR_TEXT);
		Put(PutInt(line, (int)(100u * seq / TOTAL)), "% SENT");
		Print(5, line, COLOR_ACCENT);
	} else {
		Print(1, phase == DONE ? "TRANSFER ENDED" : "STOPPED", COLOR_WARN);
		Print(3, reason ? reason : "CHECK RECEIVER", COLOR_TEXT);
		Print(5, "KEEP PTT RELEASED", COLOR_INFO);
	}
	Print(8, claimed ? "EXIT  CANCEL" : "EXIT  CLOSE", COLOR_DIM);
}

static AppsResult_t tick(bool full)
{
	if (claimed)
		service(SYSTEM_Ms());
	if (redraw || full) {
		redraw = false;
		draw();
	}
	return APPS_STAY;
}

USER_APP_RX("BACKUP", enter, key, tick, leave,
            "TWO PRIVATE COPIES\n"
            "CHECK THE CODE\n"
            "FOLLOW THE PROMPT\n"
            "EXIT  CANCEL");
