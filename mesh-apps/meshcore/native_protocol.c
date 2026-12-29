#include "native_protocol.h"

static const char hexchars[] = "0123456789ABCDEF";
static int unhex(char c)
{
 if (c >= '0' && c <= '9') return c - '0';
 if (c >= 'A' && c <= 'F') return c - 'A' + 10;
 return -1;
}
static void idhex(char *out, const uint8_t *id, unsigned n)
{
 while (n--) { *out++ = hexchars[*id >> 4]; *out++ = hexchars[*id++ & 15]; }
}
static void text(char *out, const uint8_t *in, unsigned n)
{
 unsigned i = 0;
 while (i < n && i < 237 && in[i]) {
  out[i] = in[i] >= 32 && in[i] <= 126 ? (char)in[i] : '?';
  i++;
 }
 if (!i) { const char *empty = "(empty)"; while (*empty) out[i++] = *empty++; }
 out[i] = 0;
}
bool mc_message(const uint8_t *f, unsigned n, char *out)
{
 if (!n) return false;
 unsigned code = f[0], skip = code == 16 || code == 17 ? 4 : 1;
 if (n < skip) return false;
 const uint8_t *p = f + skip; n -= skip;
 if ((code == 7 || code == 16) && n >= 12 && (p[7] == 0 || p[7] == 2)) {
  unsigned off = p[7] == 2 ? 16 : 12;
  if (n < off) return false;
  out[0] = 'D'; idhex(out + 1, p, 6); text(out + 13, p + off, n - off); return true;
 }
 if ((code == 8 || code == 17) && n >= 7 && p[2] == 0) {
  out[0] = 'C'; idhex(out + 1, p, 1); text(out + 3, p + 7, n - 7); return true;
 }
 return false;
}
unsigned mc_outgoing(const char *line, uint32_t stamp, uint8_t *out)
{
 unsigned ids = line[0] == 'D' ? 6 : line[0] == 'C' ? 1 : 0;
 if (!ids) return 0;
 uint8_t id[6];
 for (unsigned i = 0; i < ids; i++) {
  if (!line[1 + i * 2] || !line[2 + i * 2]) return 0;
  int a = unhex(line[1 + i * 2]), b = unhex(line[2 + i * 2]);
  if (a < 0 || b < 0) return 0;
  id[i] = (uint8_t)((a << 4) | b);
 }
 const char *body = line + 1 + ids * 2;
 unsigned len = 0;
 while (body[len]) { if (len == 60 || body[len] < 32 || body[len] > 126) return 0; len++; }
 if (!len) return 0;
 unsigned at = 0;
 out[at++] = ids == 6 ? 2 : 3; out[at++] = 0;
 if (ids == 6) out[at++] = 0; else out[at++] = id[0];
 for (unsigned i = 0; i < 4; i++) out[at++] = (uint8_t)(stamp >> (8 * i));
 if (ids == 6) for (unsigned i = 0; i < 6; i++) out[at++] = id[i];
 for (unsigned i = 0; i < len; i++) out[at++] = (uint8_t)body[i];
 return at;
}
