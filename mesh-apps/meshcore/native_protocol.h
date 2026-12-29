#pragma once
#include <stdbool.h>
#include <stdint.h>

/* Convert one companion message response into a bridge-format record.
 * The caller supplies a 251-byte buffer. Returns false for unsupported frames. */
bool mc_message(const uint8_t *frame, unsigned len, char *line);
/* Encode a validated channel or direct text record as a companion command.
 * Returns zero on malformed input. stamp is a little-endian Unix timestamp. */
unsigned mc_outgoing(const char *line, uint32_t stamp, uint8_t *frame);
