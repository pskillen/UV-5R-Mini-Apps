/* Included as APPFILE by the firmware's tests/bitchat_host.c. */
#include "../meshtastic.c"
#include "../protocol.c"
#include "../link.c"

static BT_LeReport_t rep[8];
static int rep_n;

void inside(char what, const char *arg)
{
	(void)arg;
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
