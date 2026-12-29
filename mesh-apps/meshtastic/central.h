/* Open UV-5R Mini. Session pairing for a raw BLE central link.
 * Start with pair(handle, UINT32_MAX). When status returns PIN, call pair
 * again with the six digits shown by the peer. Disconnect to cancel. */
#ifndef BT_CENTRAL_H
#define BT_CENTRAL_H

#include <stdint.h>
#include <stdbool.h>
#if __has_include("module/feature.h")
#include "module/feature.h"
#endif

#ifndef SYS_FEATURE_BLE_CENTRAL
#define SYS_FEATURE_BLE_CENTRAL 48129u
#endif
#define BLE_CENTRAL_FEATURE_REV 1u
#define BLE_CENTRAL_FEATURE_MEMBERS 2u

enum {
	BLE_CENTRAL_IDLE, BLE_CENTRAL_BUSY, BLE_CENTRAL_PIN, BLE_CENTRAL_SECURE,
	BLE_CENTRAL_FAILED, BLE_CENTRAL_UNSUPPORTED
};

typedef struct {
	uint16_t size, rev;
	bool (*pair)(uint16_t handle, uint32_t passkey);
	int (*status)(uint16_t handle);
} BleCentralFeature_t;

static inline const BleCentralFeature_t *BLE_Central(void)
{
#ifdef MODULE_FEATURE_H
	const BleCentralFeature_t *api = (const BleCentralFeature_t *)SYS_Feature(SYS_FEATURE_BLE_CENTRAL, BLE_CENTRAL_FEATURE_REV);
	return api && api->size >= sizeof *api && api->rev >= BLE_CENTRAL_FEATURE_REV ? api : 0;
#else
	return 0;
#endif
}
#endif
