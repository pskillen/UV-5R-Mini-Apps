/* APRS station, position, bearing and messages from AX.25 frames (1.93-1.97).
 *
 * The firmware's own APRS_Describe / APRS_Distance are not exported to apps, so the app
 * parses frames itself. Positions are kept as signed hundredths of a minute
 * (1/6000 degree): north and east positive. Integer arithmetic only.
 */
#ifndef APRSPOS_H
#define APRSPOS_H

#include <stdint.h>

/* Source callsign and SSID of an AX.25 frame as text ("N0CALL-7", "N0CALL"), capitals.
 * Returns the length, or 0 when the address field is not valid. out holds at least 10 bytes. */
unsigned aprspos_source(const uint8_t *frame, unsigned len, char *out);

/* Position report in the frame: uncompressed (! = / @), compressed, or Mic-E.
 * lat/lon in hundredths of a minute. Returns 1 when a position was found, else 0. */
int aprspos_position(const uint8_t *frame, unsigned len, int32_t *lat, int32_t *lon);

/* Distance between two positions in metres: equirectangular, cosine from a table, integer sqrt. */
uint32_t aprspos_distance_m(int32_t lat1, int32_t lon1, int32_t lat2, int32_t lon2);

/* 8-point compass bearing from (lat1,lon1) to (lat2,lon2): 0=N, 1=NE, 2=E, 3=SE, 4=S, 5=SW, 6=W, 7=NW. */
unsigned aprspos_bearing(int32_t lat1, int32_t lon1, int32_t lat2, int32_t lon2);

/* Short compass label for a bearing 0..7 ("N", "NE", ..., "NW"). */
const char *aprspos_bearing_str(unsigned dir);

/* Distance units (1.94): 0 metric, 1 imperial (statute miles), 2 nautical. */
#define APRSPOS_KM 0
#define APRSPOS_MI 1
#define APRSPOS_NM 2

/* units 0: "450M" under 1 km, "22.1KM" from 1 km.
 * units 1: "450FT" under 528 ft (0.1 mi), "13.7MI" with 1 decimal from 528 ft.
 * units 2: feet under 0.1 NM (185.2 m, about 608 ft), "11.9NM" with 1 decimal from 0.1 NM (1 NM = 1852 m).
 * Any other value is treated as metric. out holds at least 12 bytes. Returns the length. */
unsigned aprspos_format_distance(uint32_t m, int units, char *out);

/* Line 5: the source callsign, followed by distance and compass bearing when the frame has a position
 * and own_known is set ("N0CALL-7 22.1KM NE"). out holds at least 22 bytes. Returns the length, 0 if no source. */
unsigned aprspos_dist_bearing(int32_t lat1, int32_t lon1, int32_t lat2, int32_t lon2, int units, char *out);

unsigned aprspos_line(const uint8_t *frame, unsigned len, int own_known, int32_t own_lat, int32_t own_lon,
		      int units, char *out);

/* Parse an APRS message frame (":ADDRESSEE:text{msgno").
 * Returns 1 for a user message, 2 for an ack/rej frame, 0 if not a valid message.
 * from and to hold at least 10 bytes; msgno holds at least 6 bytes (empty if none). */
int aprspos_msg_parse(const uint8_t *frame, unsigned len, char *from, char *to,
		      char *text, unsigned text_cap, char *msgno, unsigned msgno_cap);

/* 1 if addressee matches own_call: exact match, or base callsign match when addressee has no SSID. */
int aprspos_call_match(const char *addressee, const char *own_call);

/* Build APRS message info payload ":ADDRESSEE:text" (9-char space-padded addressee). Returns length or 0. */
unsigned aprspos_build_msg_info(const char *to, const char *text, uint8_t *out, unsigned max);

/* Build APRS ack info payload ":ADDRESSEE:ack<msgno>". Returns length or 0. */
unsigned aprspos_build_ack_info(const char *to, const char *msgno, uint8_t *out, unsigned max);

/* Build an AX.25 UI frame with FCS (for host tests; the radio app uses firmware AX25_BuildUi). */
unsigned aprspos_build_ui(uint8_t *out, unsigned max, const char *dst, const char *src, const char *path,
			  const uint8_t *info, unsigned info_len);

#endif
