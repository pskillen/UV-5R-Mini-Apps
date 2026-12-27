#include "skip.h"

/* A timer is a ten-bit key and a seconds-remaining count. Keys below NEARBY_CHANNELS
 * refer to memory channels; the rest refer to indices in f[]. VFO frequencies stay
 * at the front, timers at the back. The scan's bitmap and VFO lookup are unchanged.
 */
#define KEY_MASK 1023u
_Static_assert(NEARBY_CHANNELS + SKIP_F <= KEY_MASK + 1u, "timer key must fit");

void NB_SKIP_Clear(ScanSkip_t *s, uint32_t now)
{
	for (unsigned i = 0; i < sizeof s->map; i++)
		s->map[i] = 0;
	s->n = s->timers = 0;
	s->at = now;
}

static unsigned timer_at(const ScanSkip_t *s, unsigned key)
{
	unsigned i = SKIP_F - s->timers;
	while (i < SKIP_F && (s->f[i] & KEY_MASK) != key)
		i++;
	return i;
}

static void remove_timer(ScanSkip_t *s, unsigned i)
{
	s->f[i] = s->f[SKIP_F - s->timers];
	s->timers--;
}

static void remove_frequency(ScanSkip_t *s, unsigned index)
{
	/* Order is immaterial: fill the hole with the last frequency and retarget its
	 * one possible timer. No shifting or scan-time work. */
	s->f[index] = s->f[--s->n];
	unsigned i = timer_at(s, NEARBY_CHANNELS + s->n);
	if (i < SKIP_F)
		s->f[i] -= s->n - index;
}

void NB_SKIP_Tick(ScanSkip_t *s, uint32_t now)
{
	uint32_t elapsed = now - s->at;
	if (elapsed < 1000u)
		return;
	uint32_t seconds = elapsed / 1000u;
	s->at += seconds * 1000u;      /* retain fractional seconds; unsigned clock wrap is harmless */
	for (unsigned i = SKIP_F; i-- > SKIP_F - s->timers;) {
		uint32_t entry = s->f[i];
		if (seconds >= entry >> 10) {
			unsigned key = entry & KEY_MASK;
			remove_timer(s, i);
			if (key < NEARBY_CHANNELS)
				s->map[key >> 3] &= (uint8_t)~(1u << (key & 7u));
			else
				remove_frequency(s, key - NEARBY_CHANNELS);
			i++;                     /* inspect the entry moved here */
		} else
			s->f[i] = entry - (seconds << 10);
	}
}

static bool valid_minutes(unsigned minutes)
{
	return !minutes || minutes == 5 || minutes == 10 || minutes == 15;
}

/* One-second resolution, rounded up: an exclusion never expires before its duration.
 * Caller checks capacity before adding a frequency, so refusal cannot partially add it.
 */
static bool set_timer(ScanSkip_t *s, unsigned key, unsigned minutes)
{
	unsigned i = timer_at(s, key);
	if (!minutes) {
		if (i < SKIP_F)
			remove_timer(s, i);
		return true;
	}
	if (i == SKIP_F) {
		if (s->n + s->timers == SKIP_F)
			return false;
		i = SKIP_F - ++s->timers;
	}
	s->f[i] = (uint32_t)(minutes * 60u + 1u) << 10 | key;
	return true;
}

bool NB_SKIP_Channel(ScanSkip_t *s, unsigned ch, unsigned minutes, uint32_t now)
{
	if (ch >= NEARBY_CHANNELS || !valid_minutes(minutes))
		return false;
	NB_SKIP_Tick(s, now);
	if (!set_timer(s, ch, minutes))
		return false;
	s->map[ch >> 3] |= (uint8_t)(1u << (ch & 7u));
	return true;
}

bool NB_SKIP_Frequency(ScanSkip_t *s, uint32_t freq, unsigned minutes, uint32_t now)
{
	if (!valid_minutes(minutes))
		return false;
	NB_SKIP_Tick(s, now);
	unsigned i = 0;
	while (i < s->n && s->f[i] != freq)
		i++;
	if (i == s->n) {
		if (s->n + s->timers + 1u + (minutes != 0) > SKIP_F)
			return false;
		s->f[s->n++] = freq;
	}
	return set_timer(s, NEARBY_CHANNELS + i, minutes);
}
