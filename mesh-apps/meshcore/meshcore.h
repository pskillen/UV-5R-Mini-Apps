#pragma once
#include "app/userapp.h"
#include "app/scratch.h"
#include "bt/bt.h"
#include "app/btpair.h"
#include "central.h"

/* Channels are 0..255. Contact slots never move or get reused within a link. */
enum { DIRECT = 256, PEERS = 64, MESSAGES = 24, TYPED = 60, BODY = 237 };
typedef struct {
	char prefix[13], name[10];
	uint32_t heard;
	bool writable;
} Peer;
typedef struct {
	unsigned thread;
	bool own, unread;
	char text[BODY + 1], prefix[13];
} Message;
typedef enum { WAIT, SYNC, CONFIRM, READY, FAILED, CHOOSE, SCAN, CONNECT, PAIR, DISCOVER } State;
typedef struct { uint8_t addr[7]; char name[12]; int8_t rssi; } Node;
enum { NODES = 6, RING = 2048, MTU = 517 };
typedef enum { IDLE, EXCHANGE, SERVICE, CHARS, DESCRIPTORS, SUBSCRIBE, COMMAND } Request;
typedef enum { CHAT, WRITE, LIST, INFO, CHATS } View;
typedef struct {
	State state;
	View view;
	bool direct, active, connected;
	bool pin_prompt, mask_dirty;
	char pin[7]; uint8_t pin_len, selected, nodes, signal;
	Node device[NODES];
	volatile uint16_t head, tail;
	volatile bool ble_overflow;
	volatile uint8_t down_reason;
	uint8_t ring[RING], frame[MTU + 4], tx[100], notify_buf[260];
	uint16_t notify_len; uint32_t notify_at;
	uint16_t received, txlen, txsent, handle, mtu, credits;
	uint16_t begin, end, limit, to, from, cccd;
	Request request;
	uint8_t command, next_command;
	bool command_reply, wake, inbox_late;
	uint32_t command_at, clock, clock_at, inbox_due;

	const char *note;
	bool dirty, pending, start;
	uint8_t peers, scroll, page, cursor, choices;
	uint32_t refresh, activity, sent;
	unsigned thread, targets[PEERS + MESSAGES];
	char pair[22], node[22], mine[13];
	Peer peer[PEERS + MESSAGES];
	TextEntry_t entry;
	char edit[TYPED + 1];
	/* One newline-terminated record in flight. Process it outside BT's receive callback. */
	char rx[260];
	unsigned used;
	bool complete, overflow;
	/* Only this tail survives MENU retry. A scan or exit clears it all. */
	uint8_t node_key[32], messages, next;
	Message msg[MESSAGES];
} Mesh;
_Static_assert(sizeof(Mesh) <= SCRATCH_LEN, "MESHCORE exceeds scratch");
extern Mesh *m;
void receive(const uint8_t *data, uint16_t n);
void work(void);
unsigned history(unsigned thread, unsigned at, Message **out);

void direct_scan(void);
void direct_connect(void);
void direct_stop(void);
void direct_work(void);
void direct_fail(const char *reason);
bool direct_line(const char *line);
