#pragma once
#include "app/userapp.h"
#include "app/scratch.h"
#include "bt/bt.h"
#include "central.h"

enum { NODES = 6, PEERS = 32, MESSAGES = 12, TYPED = 60, BODY = 237, RING = 2048, MTU = 517 };
typedef struct {
	uint8_t addr[7];                   /* address type, then controller byte order */
	char name[12];
	int8_t rssi;
} Node;
typedef struct {
	uint32_t id, heard;                /* UTC seconds from the node, zero if unknown */
	char name[10];
} Peer;
typedef struct {
	uint32_t from, id, thread; /* 0 for channel 0, full peer ID for a DM */
	bool own, unread;
	char text[BODY + 1];
} Message;
typedef enum { SCAN, CONNECT, DISCOVER, SYNC, READY, FAILED, MODE, PAIR } State;
typedef enum { CHAT, WRITE, LIST, INFO, CHATS } View;
typedef enum { IDLE, EXCHANGE, SERVICE, CHARS, DESCRIPTORS, SUBSCRIBE, CONFIG, READ, BLOB, SEND } Request;
typedef struct {
	State state;
	View view;
	const char *note;
	bool dirty, active, connected, pending, drain, pin_mode;
	bool pin_prompt, mask_dirty;
	char pin[7];
	uint8_t pin_len;
	uint8_t selected, nodes, peers, messages, scroll, next, signal, page;
	uint32_t mine, nonce, packet_id, refresh, activity, progress, poll;
	uint32_t thread, targets[PEERS]; /* freeze menu order while new packets arrive */
	uint8_t cursor, choices;
	Node node[NODES];
	Peer peer[PEERS];
	Message msg[MESSAGES];
	TextEntry_t entry;
	char edit[TYPED + 1];
	char primary[13]; /* optional display name, never used for routing */

	/* Only the controller callbacks write to the ring. One ATT request at a time. */
	volatile uint16_t head, tail;
	volatile bool overflow;
	uint8_t ring[RING];
	uint8_t frame[MTU + 4], value[512], tx[100];
	uint16_t received, used, txlen, sent, handle, mtu, credits;
	Request request;
	uint16_t start, end, to, from, num, limit, cccd;
} Mesh;
_Static_assert(sizeof(Mesh) <= SCRATCH_LEN, "MESHTASTIC exceeds the app scratch area");
extern Mesh *m;

void scan(void);
void connect_node(void);
void work(void);
void stop_link(void);
void fail(const char *reason);
unsigned history(uint32_t thread, unsigned at, Message **out);
void record_sent(void);
void read_radio(const uint8_t *buf, unsigned n);
unsigned write_text(uint8_t *out);
const char *peer_name(uint32_t id, char fallback[10]);
