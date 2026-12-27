#ifdef __clang__                     // the radio: the processor's float unit, not the library
#pragma clang attribute push (__attribute__((target("arch=r3"))), apply_to = function)
#endif
/*
 * Copyright (C) 2010 mbelib Author
 * GPG Key ID: 0xEA5EFE2C (9E7A 5527 9CDC EBF7 BF1B  D772 4F98 E863 EA5E FE2C)
 *
 * Permission to use, copy, modify, and/or distribute this software for any
 * purpose with or without fee is hereby granted, provided that the above
 * copyright notice and this permission notice appear in all copies.
 *
 * THE SOFTWARE IS PROVIDED "AS IS" AND ISC DISCLAIMS ALL WARRANTIES WITH
 * REGARD TO THIS SOFTWARE INCLUDING ALL IMPLIED WARRANTIES OF MERCHANTABILITY
 * AND FITNESS.  IN NO EVENT SHALL ISC BE LIABLE FOR ANY SPECIAL, DIRECT,
 * INDIRECT, OR CONSEQUENTIAL DAMAGES OR ANY DAMAGES WHATSOEVER RESULTING FROM
 * LOSS OF USE, DATA OR PROFITS, WHETHER IN AN ACTION OF CONTRACT, NEGLIGENCE
 * OR OTHER TORTIOUS ACTION, ARISING OUT OF OR IN CONNECTION WITH THE USE OR
 * PERFORMANCE OF THIS SOFTWARE.
 */

#include "mbe_sys.h"

#include "mbelib.h"
#include "mbelib_const.h"

/**
 * \return A pseudo-random float between [0.0, 1.0].
 * See http://www.azillionmonkeys.com/qed/random.html for further improvements
 */
static float
mbe_rand()
{
  return ((float) rand () / (float) RAND_MAX);
}

/**
 * \return A pseudo-random float between [-pi, +pi].
 */
static float
mbe_rand_phase()
{
  return mbe_rand() * (((float)M_PI) * 2.0F) - ((float)M_PI);
}

void
mbe_printVersion (char *str)
{
  sprintf (str, "%s", MBELIB_VERSION);
}

void
mbe_moveMbeParms (mbe_parms * cur_mp, mbe_parms * prev_mp)
{

  int l;

  prev_mp->w0 = cur_mp->w0;
  prev_mp->L = cur_mp->L;
  prev_mp->K = cur_mp->K;       // necessary?
  prev_mp->Ml[0] = (float) 0;
  prev_mp->gamma = cur_mp->gamma;
  prev_mp->repeat = cur_mp->repeat;
  for (l = 0; l <= 56; l++)
    {
      prev_mp->Ml[l] = cur_mp->Ml[l];
      prev_mp->Vl[l] = cur_mp->Vl[l];
      prev_mp->log2Ml[l] = cur_mp->log2Ml[l];
      prev_mp->PHIl[l] = cur_mp->PHIl[l];
      prev_mp->PSIl[l] = cur_mp->PSIl[l];
    }
}

void
mbe_useLastMbeParms (mbe_parms * cur_mp, mbe_parms * prev_mp)
{

  int l;

  cur_mp->w0 = prev_mp->w0;
  cur_mp->L = prev_mp->L;
  cur_mp->K = prev_mp->K;       // necessary?
  cur_mp->Ml[0] = (float) 0;
  cur_mp->gamma = prev_mp->gamma;
  cur_mp->repeat = prev_mp->repeat;
  for (l = 0; l <= 56; l++)
    {
      cur_mp->Ml[l] = prev_mp->Ml[l];
      cur_mp->Vl[l] = prev_mp->Vl[l];
      cur_mp->log2Ml[l] = prev_mp->log2Ml[l];
      cur_mp->PHIl[l] = prev_mp->PHIl[l];
      cur_mp->PSIl[l] = prev_mp->PSIl[l];
    }
}

void
mbe_initMbeParms (mbe_parms * cur_mp, mbe_parms * prev_mp, mbe_parms * prev_mp_enhanced)
{

  int l;

  prev_mp->w0 = 0.09378;
  prev_mp->L = 30;
  prev_mp->K = 10;
  prev_mp->gamma = (float) 0;
  for (l = 0; l <= 56; l++)
    {
      prev_mp->Ml[l] = (float) 0;
      prev_mp->Vl[l] = 0;
      prev_mp->log2Ml[l] = (float) 0;   // log2 of 1 == 0
      prev_mp->PHIl[l] = (float) 0;
      prev_mp->PSIl[l] = (float) 0;
    }
  prev_mp->repeat = 0;
  mbe_moveMbeParms (prev_mp, cur_mp);
  mbe_moveMbeParms (prev_mp, prev_mp_enhanced);
}

void
mbe_spectralAmpEnhance (mbe_parms * cur_mp)
{

  float Rm0, Rm1, R2m0, R2m1, Wl[57];
  int l;
  float sum, gamma, M;

  Rm0 = 0;
  Rm1 = 0;
  for (l = 1; l <= cur_mp->L; l++)
    {
      Rm0 = Rm0 + (cur_mp->Ml[l] * cur_mp->Ml[l]);
      Rm1 = Rm1 + ((cur_mp->Ml[l] * cur_mp->Ml[l]) * cosf (cur_mp->w0 * (float) l));
    }

  R2m0 = (Rm0*Rm0);
  R2m1 = (Rm1*Rm1);

  for (l = 1; l <= cur_mp->L; l++)
    {
      if (cur_mp->Ml[l] != 0)
        {
          Wl[l] = sqrtf (cur_mp->Ml[l]) * powf ((((float) 0.96 * M_PI * ((R2m0 + R2m1) - ((float) 2 * Rm0 * Rm1 * cosf (cur_mp->w0 * (float) l)))) / (cur_mp->w0 * Rm0 * (R2m0 - R2m1))), (float) 0.25);

          if ((8 * l) <= cur_mp->L)
            {
            }
          else if (Wl[l] > 1.2)
            {
              cur_mp->Ml[l] = 1.2 * cur_mp->Ml[l];
            }
          else if (Wl[l] < 0.5)
            {
              cur_mp->Ml[l] = 0.5 * cur_mp->Ml[l];
            }
          else
            {
              cur_mp->Ml[l] = Wl[l] * cur_mp->Ml[l];
            }
        }
    }

  // generate scaling factor
  sum = 0;
  for (l = 1; l <= cur_mp->L; l++)
    {
      M = cur_mp->Ml[l];
      if (M < 0)
        {
          M = -M;
        }
      sum += (M*M);
    }
  if (sum == 0)
    {
      gamma = (float) 1.0;
    }
  else
    {
      gamma = sqrtf (Rm0 / sum);
    }

  // apply scaling factor
  for (l = 1; l <= cur_mp->L; l++)
    {
      cur_mp->Ml[l] = gamma * cur_mp->Ml[l];
    }
}

void
mbe_synthesizeSilencef (float *aout_buf)
{

  int n;
  float *aout_buf_p;

  aout_buf_p = aout_buf;
  for (n = 0; n < 160; n++)
    {
      *aout_buf_p = (float) 0;
      aout_buf_p++;
    }
}

void
mbe_synthesizeSilence (short *aout_buf)
{

  int n;
  short *aout_buf_p;

  aout_buf_p = aout_buf;
  for (n = 0; n < 160; n++)
    {
      *aout_buf_p = (short) 0;
      aout_buf_p++;
    }
}

/*
 * The synthesis is rewritten for the radio (Open UV-5R Mini).
 *   voiced     each harmonic is an oscillator turned by one complex multiplication a sample, no cosf. The last frame's fades
 *              out while this one's fades in (Ws); the lowest ones, whose pitch the ear follows, glide from one frame's pitch
 *              and size to the next. The harmonics peak together, as the standard (TIA-102.BABA) has it: a voice's pulse is
 *              sharp. The upper ones are strewn by chance, the more so the more of the frame is noise.
 *   unvoiced   noise: a random spectrum with each band's size, made into 208 samples by one inverse transform, the frames
 *              overlapping by 48. One sine for each band, as it was, whistles and gargles.
 * PSIl is a harmonic's phase without the chance, kept within one turn; all start at 0 (at a quarter turn, as mbelib has it, the
 * pulse is blunt: its peak over its mean 2.9, not 3.4).
 */
typedef struct
{
  float c, s, dc, ds;
} mbe_osc;

static mbe_noise *s_noise;

void
mbe_useNoise (mbe_noise * room)
{
  int n;

  s_noise = room;
  if (room)
    {
      for (n = 0; n < 104; n++)
        {
          room->keep[n] = 0;
        }
    }
}

static inline float
mbe_sinf (float x)
{
  return cosf (x - (float) (M_PI / 2));
}

static inline void
mbe_osc_start (mbe_osc * o, float phase, float step)
{
  o->c = cosf (phase);
  o->s = mbe_sinf (phase);
  o->dc = cosf (step);
  o->ds = mbe_sinf (step);
}

static inline float
mbe_osc_next (mbe_osc * o)
{
  float c = o->c;

  o->c = c * o->dc - o->s * o->ds;
  o->s = o->s * o->dc + c * o->ds;
  return c;
}

/* 128 complex numbers in place, exp(+i): bit reversal, then seven rounds of butterflies */
static void
mbe_ifft128 (float *z)
{
  int i, j, k, half;
  float *a, *b, t, x, y;
  mbe_osc w;

  for (i = 1, j = 0; i < 128; i++)
    {
      for (k = 64; j & k; k >>= 1)
        {
          j ^= k;
        }
      j ^= k;
      if (i < j)
        {
          t = z[2 * i], z[2 * i] = z[2 * j], z[2 * j] = t;
          t = z[2 * i + 1], z[2 * i + 1] = z[2 * j + 1], z[2 * j + 1] = t;
        }
    }
  for (half = 1; half < 128; half <<= 1)
    {
      mbe_osc_start (&w, 0, (float) M_PI / (float) half);
      for (k = 0; k < half; k++)
        {
          for (i = k; i < 128; i += 2 * half)
            {
              a = z + 2 * i;
              b = a + 2 * half;
              x = b[0] * w.c - b[1] * w.s;
              y = b[0] * w.s + b[1] * w.c;
              b[0] = a[0] - x;
              b[1] = a[1] - y;
              a[0] += x;
              a[1] += y;
            }
          mbe_osc_next (&w);
        }
    }
}

/* a frame's noise: samples 56..159 of it, and 0..103 of the next */
static void
mbe_unvoiced (float *out, const mbe_parms * p)
{
  float *z, perbin, size = 0, c, s, ar, ai, br, bi, a, b, v;
  int k, l, m, n, last = -1, any = 0;
  mbe_osc w;

  if (!s_noise)
    {
      return;
    }
  z = s_noise->z;
  perbin = (float) (2 * M_PI / 256) / p->w0;
  z[0] = z[1] = 0;
  for (k = 1; k < 128; k++)
    {
      l = (int) ((float) k * perbin + 0.5F);
      if (l != last)
        {
          /* the power of a band is 11.7 w0 M^2 (TIA-102.BABA's scaling, with this synthesis' voiced part at half its size), spread
             over the 40.7 w0 bins of it; a bin with both parts even from -1 to 1 gives 4/3 */
          size = l >= 1 && l <= p->L && !p->Vl[l] ? p->Ml[l] * 0.464F : 0;
          last = l;
        }
      z[2 * k] = size > 0 ? size * (2.0F * mbe_rand () - 1.0F) : 0;
      z[2 * k + 1] = size > 0 ? size * (2.0F * mbe_rand () - 1.0F) : 0;
      any |= size > 0;
    }
  if (any)
    {
      /* 256 real samples from 128 complex ones: even ones in the real parts, odd ones in the imaginary */
      mbe_osc_start (&w, (float) (2 * M_PI / 256), (float) (2 * M_PI / 256));
      for (k = 1; k <= 64; k++)
        {
          m = 128 - k;
          c = w.c;
          s = w.s;
          mbe_osc_next (&w);
          ar = z[2 * k] + z[2 * m];
          ai = z[2 * k + 1] - z[2 * m + 1];
          br = z[2 * k] - z[2 * m];
          bi = z[2 * k + 1] + z[2 * m + 1];
          a = br * c - bi * s;
          b = br * s + bi * c;
          z[2 * k] = ar - b;
          z[2 * k + 1] = ai + a;
          z[2 * m] = ar + b;
          z[2 * m + 1] = a - ai;
        }
      mbe_ifft128 (z);
    }
  for (n = 0; n < 56; n++)
    {
      out[n] += 0.125F * (float) s_noise->keep[n];
    }
  for (n = 0; n < 48; n++)              /* the crossing, of equal power */
    {
      a = ((float) n + 0.5F) * (float) (1.0 / 48);
      b = 1.0F - a;
      out[56 + n] += (a * z[n] + b * 0.125F * (float) s_noise->keep[56 + n]) / sqrtf (a * a + b * b);
    }
  for (n = 48; n < 104; n++)
    {
      out[56 + n] += z[n];
    }
  for (n = 0; n < 104; n++)
    {
      v = 8.0F * z[104 + n];
      s_noise->keep[n] = (short) (v > 32767.0F ? 32767.0F : v < -32767.0F ? -32767.0F : v);
    }
}

void
mbe_synthesizeSpeechf (float *aout_buf, mbe_parms * cur_mp, mbe_parms * prev_mp, int uvquality)
{
  int l, n, maxl, uv = 0;
  float cw0 = cur_mp->w0, pw0 = prev_mp->w0, phase, turn, a, da, c;
  mbe_osc o1, o2;

  const int N = 160;

  (void) uvquality;
  for (n = 0; n < N; n++)
    {
      aout_buf[n] = 0;
    }

  // eq 128 and 129
  maxl = cur_mp->L > prev_mp->L ? cur_mp->L : prev_mp->L;
  for (l = prev_mp->L + 1; l <= maxl; l++)
    {
      prev_mp->Ml[l] = 0;
      prev_mp->Vl[l] = 1;
    }
  for (l = cur_mp->L + 1; l <= maxl; l++)
    {
      cur_mp->Ml[l] = 0;
      cur_mp->Vl[l] = 1;
    }

  // eq 139 to 141
  for (l = 1; l <= cur_mp->L; l++)
    {
      uv += !cur_mp->Vl[l];
    }
  for (l = 1; l <= 56; l++)
    {
      cur_mp->PSIl[l] = prev_mp->PSIl[l] + ((pw0 + cw0) * ((float) (l * N) / (float) 2));
      cur_mp->PSIl[l] -= (float) (2 * M_PI) * (float) (int) (cur_mp->PSIl[l] * (float) (1 / (2 * M_PI)));
      phase = l <= cur_mp->L / 4 ? 0 : mbe_rand_phase () * (float) uv / (float) cur_mp->L;
      cur_mp->PHIl[l] = cur_mp->PSIl[l] + phase;
    }

  for (l = 1; l <= maxl; l++)
    {
      int cv = cur_mp->Vl[l] && cur_mp->Ml[l] > 0, pv = prev_mp->Vl[l] && prev_mp->Ml[l] > 0;

      if (cv && pv && l < 8 && fabsf (cw0 - pw0) < 0.1F * cw0)
        {
          // eq 134 to 138: one oscillator whose step grows from the last pitch to this one, ending at this frame's phase
          phase = cur_mp->PHIl[l] - prev_mp->PHIl[l] - (pw0 + cw0) * ((float) (l * N) / 2.0F);
          turn = phase * (float) (1 / (2 * M_PI));
          phase -= (float) (2 * M_PI) * (float) (int) (turn >= 0 ? turn + 0.5F : turn - 0.5F);
          mbe_osc_start (&o1, prev_mp->PHIl[l], pw0 * (float) l + phase / (float) N + (cw0 - pw0) * (float) l / (float) (2 * N));
          mbe_osc_start (&o2, 0, (cw0 - pw0) * (float) l / (float) N);
          a = prev_mp->Ml[l];
          da = (cur_mp->Ml[l] - a) / (float) N;
          for (n = 0; n < N; n++)
            {
              aout_buf[n] += a * mbe_osc_next (&o1);
              a += da;
              c = o1.dc;
              o1.dc = c * o2.dc - o1.ds * o2.ds;
              o1.ds = o1.ds * o2.dc + c * o2.ds;
            }
          continue;
        }
      if (pv)                           // eq 131, 133
        {
          mbe_osc_start (&o1, prev_mp->PHIl[l], pw0 * (float) l);
          for (n = 0; n < N - 55; n++)
            {
              aout_buf[n] += Ws[n + N] * prev_mp->Ml[l] * mbe_osc_next (&o1);
            }
        }
      if (cv)                           // eq 132, 133
        {
          mbe_osc_start (&o2, cur_mp->PHIl[l] - cw0 * (float) (l * (N - 55)), cw0 * (float) l);
          for (n = 55; n < N; n++)
            {
              aout_buf[n] += Ws[n] * cur_mp->Ml[l] * mbe_osc_next (&o2);
            }
        }
    }
  mbe_unvoiced (aout_buf, cur_mp);
}

/* Calls differ by 40 dB. The size of the speech (its mean power, frames far below it left out) is followed over some seconds, both
   ways alike, and brought to one level: a gain that answers to single words takes the shape out of the speech, and it is hard to
   understand then. Peaks are bent, not cut. */
#define WANT 3600.0F
#define SLOW 200                        /* frames, 4 s */
void
mbe_loudness (mbe_loud * s, const float *in, short *out)
{
  int n;
  float v, m, r = 0, g = s->gain, want, step;

  for (n = 0; n < 160; n++)
    {
      r += in[n] * in[n];
    }
  r *= (float) (1.0 / 160);
  if (r > 400.0F && r > 0.01F * s->level)        /* 20 dB below the speech: a pause */
    {
      s->n += s->n < SLOW;
      r = s->n > 8 && r > 10.0F * s->level ? 10.0F * s->level : r;      /* one wrong frame does not turn it down */
      s->level += (r - s->level) / (float) s->n;
    }
  want = s->n ? WANT / sqrtf (s->level + 400.0F) : 6.0F;
  want = want > 60.0F ? 60.0F : want;
  s->gain += (s->n < 10 ? 0.3F : 0.05F) * (want - g);
  step = (s->gain - g) * (float) (1.0 / 160);
  for (n = 0; n < 160; n++)
    {
      g += step;
      v = in[n] * g;
      m = fabsf (v);
      if (m > 24000.0F)
        {
          m = 24000.0F + 8000.0F * (m - 24000.0F) / m;
          v = v < 0 ? -m : m;
        }
      out[n] = (short) v;
    }
}

void
mbe_synthesizeSpeech (short *aout_buf, mbe_parms * cur_mp, mbe_parms * prev_mp, int uvquality)
{
  float float_buf[160];

  mbe_synthesizeSpeechf (float_buf, cur_mp, prev_mp, uvquality);
  mbe_floattoshort (float_buf, aout_buf);
}

void
mbe_floattoshort (float *float_buf, short *aout_buf)
{

  short *aout_buf_p;
  float *float_buf_p;
  int i, again;
  float audio;

  again = 7;
  aout_buf_p = aout_buf;
  float_buf_p = float_buf;
  for (i = 0; i < 160; i++)
    {
      audio = again * *float_buf_p;
      if (audio > 32760)
        {
#ifdef MBE_DEBUG
          printf ("audio clip: %f\n", audio);
#endif
          audio = 32760;
        }
      else if (audio < -32760)
        {
#ifdef MBE_DEBUG
          printf ("audio clip: %f\n", audio);
#endif
          audio = -32760;
        }
      *aout_buf_p = (short) (audio);
      aout_buf_p++;
      float_buf_p++;
    }
}

#ifdef __clang__
#pragma clang attribute pop
#endif
