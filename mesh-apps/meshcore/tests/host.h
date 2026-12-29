/* Test shim for the upstream controller and LCD harness. */
#include "../meshcore.c"
#include "../link.c"

static BT_ReceiveHandler_t rx;
static bool connected = true;
void BT_Init(BT_ReceiveHandler_t handler) { rx = handler; }
bool BT_IsConnected(void) { return connected; }
int BT_Send(const uint8_t *buf, uint16_t len)
{
	printf("tx ");
	for (unsigned i = 0; i < len; i++)
		printf("%02x", buf[i]);
	printf("\n");
	return connected ? 0 : -1;
}
void BTPAIR_Enter(void) {}
void BTPAIR_Leave(void) {}
bool BTPAIR_Key(KEY_Code_t k) { return k == KEY_5; }
bool BTPAIR_Tick(char *line, bool *big)
{
	*big = false;
	Put(line, "PAIRED");
	return false;
}

void inside(char what, const char *p)
{
	if (what == 'L') {
		uint8_t chunk[20];
		unsigned n = 0, v;
		for (; n < sizeof chunk && sscanf(p, "%2x", &v) == 1; p += 2)
			chunk[n++] = v;
		rx(chunk, n);
	} else if (what == 'X')
		connected = false;
	else if (what == '?') {
		Message *msg;
		unsigned count = history(m->thread, m->scroll, &msg);
		printf("%u %u %u %u %s|%s\n", m->state, m->thread, m->peers, count,
		       msg ? msg->text : "-", m->note ? m->note : "-");
	}
}
