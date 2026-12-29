#pragma once
#include "app/userapp.h"
#include "app/scratch.h"
#include "bt/bt.h"
#include "app/btpair.h"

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
	char text[BODY + 1];
} Message;
typedef enum { WAIT, SYNC, CONFIRM, READY, FAILED } State;
typedef enum { CHAT, WRITE, LIST, INFO, CHATS } View;
typedef struct {
	State state;
	View view;
	const char *note;
	bool dirty, pending, start;
	uint8_t peers, messages, scroll, next, page, cursor, choices;
	uint32_t refresh, activity, sent;
	unsigned thread, targets[PEERS + MESSAGES];
	char pair[22], node[22], mine[13];
	Peer peer[PEERS + MESSAGES];
	Message msg[MESSAGES];
	TextEntry_t entry;
	char edit[TYPED + 1];
	/* One newline-terminated record in flight. Process it outside BT's receive callback. */
	char rx[260];
	unsigned used;
	bool complete, overflow;
} Mesh;
_Static_assert(sizeof(Mesh) <= SCRATCH_LEN, "MESHCORE exceeds scratch");
extern Mesh *m;
void receive(const uint8_t *data, uint16_t n);
void work(void);
unsigned history(unsigned thread, unsigned at, Message **out);
