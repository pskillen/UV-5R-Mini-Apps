/* Included as APPFILE by the firmware's tests/bitchat_host.c. */
static const void *mock_feature(uint16_t id, uint16_t rev);
#define SYS_Feature mock_feature
static unsigned full_clears, mask_writes;
#define Clear(title, right) (full_clears++, (Clear)(title, right))
#define Print(row, text, color) do { if ((row) == 3) mask_writes++; (Print)(row, text, color); } while (0)
#include "../meshtastic.c"
#undef Print
#undef Clear
#include "../protocol.c"
#include "../link.c"
#undef SYS_Feature
static int mock_status = BLE_CENTRAL_IDLE;
static bool mock_enabled, mock_submitted;
static bool mock_pair(uint16_t handle, uint32_t pin)
{
	if (handle != 1) return false;
	if (pin == UINT32_MAX) mock_status = BLE_CENTRAL_BUSY;
	else { mock_submitted = pin == 1234; mock_status = BLE_CENTRAL_BUSY; }
	return true;
}
static int mock_pair_status(uint16_t handle) { return handle == 1 ? mock_status : BLE_CENTRAL_FAILED; }
static const BleCentralFeature_t mock_api = { sizeof mock_api, 1, mock_pair, mock_pair_status };
static const void *mock_feature(uint16_t id, uint16_t rev)
{
	return mock_enabled && id == SYS_FEATURE_BLE_CENTRAL && rev <= 1 ? &mock_api : 0;
}

static BT_LeReport_t rep[8];
static int rep_n;

void inside(char what, const char *arg)
{
	if (what == 'J')
		printf("lcd %u %u\n", full_clears, mask_writes);
	if (what == 'F') {
		mock_enabled = true;
		mock_status = atoi(arg);
		printf("mock %d %d\n", mock_status, mock_submitted);
	}
	if (what == 'R' && rep_n)
		rep[rep_n - 1].rssi = -53; /* the controller harness omits RSSI */
	if (what == 'D') {
		Message *msg;
		unsigned count = history(m->thread, m->scroll, &msg);
		printf("thread %u %u %s\n", m->thread, count, msg ? msg->text : "-");
	}
	if (what == 'V')
		printf("view %d %u %s\n", m->view, m->scroll, m->primary);
	if (what != '?')
		return;
	printf("state %d %u %u %u %u %s\n", m->state, m->mine, m->peers, m->messages,
	       m->pending, m->note ? m->note : "-");
	for (unsigned i = 0; i < m->peers; i++)
		printf("peer %u %s %u\n", m->peer[i].id, m->peer[i].name, m->peer[i].heard);
	for (unsigned i = 0; i < m->messages; i++)
		printf("msg %u %s\n", m->msg[i].from, m->msg[i].text);
}
