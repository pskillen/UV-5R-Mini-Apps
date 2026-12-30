/* Test shim for the upstream controller and LCD harness. */
static unsigned full_clears, mask_writes;
#define Clear(title, right) (full_clears++, (Clear)(title, right))
#define Print(row, text, color) do { if ((row) == 3) mask_writes++; (Print)(row, text, color); } while (0)
#include "../meshcore.c"
#undef Print
#undef Clear
#include "../link.c"
#include "../native_protocol.c"
#include "../direct.c"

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

#ifdef DIRECT_TEST
extern int mock_status;
extern unsigned submitted;
#endif
void inside(char what, const char *p)
{
	if (what == 'J')
		printf("lcd %u %u\n", full_clears, mask_writes);
#ifdef DIRECT_TEST
 if (what == 'F') { mock_status = atoi(p); printf("mock %d %u\n", mock_status, submitted); }
 if (what == 'Q') printf("direct %d %d %d %u %u %u %s\n", m->state, m->request, m->command, m->peers, m->messages, m->pending, m->note ? m->note : "-");
 if (what == 'N') printf("scan %u %s\n", m->nodes, m->nodes ? m->device[0].name : "-");
 if (what == 'Y') for (unsigned i = 0; i < m->messages; i++) printf("message %s\n", m->msg[i].text);
 if (what == 'Z') printf("pin %u %u %u\n", m->pin_len, (unsigned)m->pin[0], (unsigned)m->pin[5]);
#endif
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
