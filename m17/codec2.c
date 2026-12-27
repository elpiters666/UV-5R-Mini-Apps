// Codec 2 (David Rowe, VK5DGR), the decoder for 3200 and 1600 bit/s, made smaller and faster for the radio. Changed from codec2.c, quantise.c,
// lsp.c, phase.c, postfilter.c, interp.c and sine.c of https://github.com/drowe67/codec2, December 2026:
//   the spectrum of the voice's filter comes straight from its line spectral pairs, without a Fourier transform; the sound is a sum
//   of its harmonics, without one either; frames that were lost fade out; the loudness of quiet and loud talkers is made alike.
//
//   Copyright (C) 2010 David Rowe
//   All rights reserved.
//   This program is free software; you can redistribute it and/or modify it under the terms of the GNU Lesser General Public License
//   version 2.1, as published by the Free Software Foundation. This program is distributed in the hope that it will be useful, but
//   WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the GNU
//   Lesser General Public License for more details: CODEC2-LICENSE beside this file.
#ifdef __clang__                     // the radio: the processor's float unit, not the library
#pragma clang attribute push (__attribute__((target("arch=r3"))), apply_to = function)
#endif
#include "dv.h"
#include "mbe_sys.h"

#define ORD   10
#define N     80                         // samples a frame of 10 ms
#define NFFT  512
#define PIF   3.14159265f
#define W_MIN (PIF / 80.0f)              // the lowest pitch, 50 Hz
#define W_MAX (PIF / 10.0f)
#ifndef PLAIN
#define PLAIN 0                          // 1: the level as it was sent, to compare with the original
#endif
#define LOUD  3600.0F                      // the loudness the voice is brought to

typedef struct { float w, e, lsp[ORD]; int L; bool v; } Par_t;
typedef struct {
	Par_t    prev;
	float    cosine[NFFT];               // a whole turn
	float    sn[N];                      // the second half of the last frame's sound
	float    pw[NFFT / 2];
	float    phase, noise, fade;
	float    gain, level;
	uint16_t heard;
	uint32_t rnd;
} C2_t;
_Static_assert(sizeof(C2_t) <= VOICE_ROOM, "VOICE_ROOM too small");
static C2_t *s;

void VOICE_Reset(void *room)
{
	s = room;
	if (!s)
		return;
	for (int i = 0; i < NFFT; i++)
		s->cosine[i] = cosf((float)i * (2.0f * PIF / NFFT));
	for (int i = 0; i < N; i++)
		s->sn[i] = 0;
	for (int i = 0; i < ORD; i++)
		s->prev.lsp[i] = (float)i * PIF / (ORD + 1);
	s->prev.w = W_MIN;
	s->prev.L = 80;
	s->prev.e = 1;
	s->prev.v = false;
	s->phase = s->noise = 0;
	s->fade = 1;
	s->gain = 1;
	s->level = 0;
	s->heard = 0;
	s->rnd = 1;
}

static float cosi(int i) { return s->cosine[i & (NFFT - 1)]; }
static float sini(int i) { return s->cosine[(i - NFFT / 4) & (NFFT - 1)]; }

static unsigned rnd(void) { s->rnd = s->rnd * 1103515245u + 12345u; return s->rnd >> 16 & 0x7FFFu; }

static unsigned gray(const uint8_t *b, unsigned *at, unsigned n)
{
	unsigned v = dv_get(b, *at, n);
	*at += n;
	v ^= v >> 4;
	v ^= v >> 2;
	return v ^ v >> 1;
}

static void lsp_to_lpc(const float *c, float *ak)        // c: the cosines of the line spectral pairs
{
	float m[ORD * 2 + 2] = { 0 }, x1 = 1, x2 = 1, y1, y2;

	for (int j = 0; j <= ORD; j++) {
		float *p = m;
		for (int i = 0; i < ORD / 2; i++, p += 4) {
			y1 = x1 - 2.0f * c[2 * i] * p[0] + p[1];
			y2 = x2 - 2.0f * c[2 * i + 1] * p[2] + p[3];
			p[1] = p[0];
			p[3] = p[2];
			p[0] = x1;
			p[2] = x2;
			x1 = y1;
			x2 = y2;
		}
		y1 = x1 + p[0];
		y2 = x2 - p[1];
		ak[j] = (y1 + y2) * 0.5f;
		p[0] = x1;
		p[1] = x2;
		x1 = x2 = 0;
	}
}

static float fifth(float x)                              // x to the power of 0.2, to a few thousandths: it shapes the sound, no more
{
	union { float f; uint32_t u; } v = { x };
	float y, y2;

	v.u = v.u / 5u + 0x32CC0000u;                        // a first guess, then Newton
	y = v.f;
	y2 = y * y;
	y = 0.8f * y + 0.2f * x / (y2 * y2);
	y2 = y * y;
	return 0.8f * y + 0.2f * x / (y2 * y2);
}

// the voice's filter at NFFT / 2 frequencies, made sharper (the post filter: beta 0.2, gamma 0.5), times the energy
static void spectrum(const float *c, const float *ak, float e)
{
	float g[ORD + 1], r[ORD + 1], before = 1e-4f, after = 1e-4f, k = 1;

	for (int i = 0; i <= ORD; i++, k *= 0.5f)            // the weighting filter, and what it does: a sum of cosines
		g[i] = ak[i] * k;
	for (int d = 0; d <= ORD; d++) {
		r[d] = 0;
		for (int i = d; i <= ORD; i++)
			r[d] += g[i] * g[i - d];
	}
	for (int i = 0; i < NFFT / 2; i++) {
		float x = s->cosine[i], p = 1.0f + x, q = 1.0f - x, w, b1 = 0, b2 = 0;
		for (int j = 0; j < ORD; j += 2) {
			float a = x - c[j], b = x - c[j + 1];
			p *= 4.0f * a * a;
			q *= 4.0f * b * b;
		}
		p = 1.0f / (0.5f * (p + q) + 1e-6f);
		for (int d = ORD; d; d--) {
			float b0 = 2.0f * (x * b1 + r[d]) - b2;
			b2 = b1;
			b1 = b0;
		}
		w = r[0] + x * b1 - b2;
		before += p;
		p *= fifth((w > 1e-9f ? w : 1e-9f) * p);
		after += p;
		s->pw[i] = p;
	}
	e *= before / after;
	for (int i = 0; i < NFFT / 2; i++)
		s->pw[i] *= i < NFFT / 8 ? 1.96f * e : e;
}

static void frame(const Par_t *f, float *out)            // 10 ms
{
	float c[ORD], ak[ORD + 1], re[82], im[82], amp[82], next[N], e = 1e-12f, lim, cr = 1, ci = 0, c1, s1;
	int L = f->L > 80 ? 80 : f->L, step[82], at[82];

	for (int i = 0; i < ORD; i++)
		c[i] = cosf(f->lsp[i]);
	lsp_to_lpc(c, ak);
	spectrum(c, ak, f->e);
	for (int m = 1; m <= L; m++) {                       // each harmonic's share
		int a = (int)(((float)m - 0.5f) * f->w * (NFFT / (2.0f * PIF)) + 0.5f), b = (int)(((float)m + 0.5f) * f->w * (NFFT / (2.0f * PIF)) + 0.5f);
		float p = 0;
		for (int i = a; i < b && i < NFFT / 2; i++)
			p += s->pw[i];
		amp[m] = sqrtf(p);
	}
	if (f->w < PIF * 150.0f / 4000.0f)
		amp[1] *= 0.032f;
	s->phase += f->w * N;
	while (s->phase > PIF)
		s->phase -= 2.0f * PIF;
	c1 = cosf(s->phase);
	s1 = cosf(s->phase - 0.5f * PIF);
	for (int m = 1; m <= L; m++) {                       // the sound the voice cords make, through the filter
		int b = (int)((float)m * f->w * (NFFT / (2.0f * PIF)) + 0.5f);
		float hr = ak[ORD], hi = 0, x = cosi(b), y = sini(b), t, er, ei;
		for (int i = ORD; i--;) {                        // the filter upside down and mirrored: only its phase is of use
			t = hr * x + hi * y + ak[i];
			hi = hi * x - hr * y;
			hr = t;
		}
		hi = -hi;
		t = cr * c1 - ci * s1;
		ci = ci * c1 + cr * s1;
		cr = t;
		if (f->v)
			er = cr, ei = ci;
		else {
			int q = (int)((rnd() * NFFT + 0x4000u) >> 15);
			er = cosi(q);
			ei = sini(q);
		}
		t = sqrtf(hr * hr + hi * hi) + 1e-20f;
		re[m] = (hr * er - hi * ei) / t;
		im[m] = (hi * er + hr * ei) / t;
		e += amp[m] * amp[m];
	}
	e = 3.01029996f * log2f(e / (float)L);               // dB
	if (e < 40.0f && !f->v)
		s->noise += 0.1f * (e - s->noise);
	lim = exp2f((s->noise + 6.0f) * 0.166096405f);
	if (f->v)                                            // what is hardly over the noise is noise
		for (int m = 1; m <= L; m++)
			if (amp[m] < lim) {
				int q = (int)((rnd() * NFFT + 0x4000u) >> 15);
				re[m] = cosi(q);
				im[m] = sini(q);
			}
	for (int m = 1; m <= L; m++) {
		int b = (int)((float)m * f->w * (NFFT / (2.0f * PIF)) + 0.5f);
		step[m] = b > NFFT / 2 - 1 ? NFFT / 2 - 1 : b;
		at[m] = 0;
		re[m] *= 2.0f * amp[m];
		im[m] *= 2.0f * amp[m];
	}
	for (int n = 0; n <= N; n++) {                       // the sound n samples after this frame's middle, and as far before it
		float a = 0, b = 0;
		for (int m = 1; m <= L; m++) {
			a += re[m] * cosi(at[m]);
			b += im[m] * sini(at[m]);
			at[m] += step[m];
		}
		if (n < N)                                       // this one's coming up over the last one's going down
			out[N - 1 - n] = s->sn[N - 1 - n] + (a + b) * (float)(N - 1 - n) * (1.0f / N);
		if (n)
			next[n - 1] = (a - b) * (float)(N + 1 - n) * (1.0f / N);
	}
	for (int n = 0; n < N; n++)
		s->sn[n] = next[n];
}

static void loudness(float *in, int16_t *out)            // 20 ms, 160 samples; the same as mbe_loudness of the other voices
{
	float top = 0, r = 0, g = s->gain, want, step;

	for (int n = 0; n < 2 * N; n++)
		if (in[n] > top)
			top = in[n];
	if (top > 30000.0f)                                  // wrong bits: the more over it, the softer
		for (int n = 0; n < 2 * N; n++)
			in[n] *= 9e8f / (top * top);
#if PLAIN
	for (int n = 0; n < 2 * N; n++)
		out[n] = (int16_t)(in[n] > 32767.0f ? 32767.0f : in[n] < -32767.0f ? -32767.0f : in[n]);
	(void)r, (void)g, (void)want, (void)step;
#else
	for (int n = 0; n < 2 * N; n++)
		r += in[n] * in[n];
	r *= 1.0f / (2 * N);
	if (r > 400.0f && r > 0.01f * s->level) {            // 20 dB below the speech: a pause
		s->heard = (uint16_t)(s->heard + (s->heard < 200u));
		r = s->heard > 8u && r > 10.0f * s->level ? 10.0f * s->level : r;
		s->level += (r - s->level) / (float)s->heard;
	}
	want = s->heard ? LOUD / sqrtf(s->level + 400.0f) : 1.0f;
	want = want > 60.0f ? 60.0f : want;
	s->gain += (s->heard < 10u ? 0.3f : 0.05f) * (want - g);
	step = (s->gain - g) * (1.0f / (2 * N));
	for (int n = 0; n < 2 * N; n++) {
		float v = in[n] * (g += step), m = fabsf(v);
		if (m > 24000.0f) {
			m = 24000.0f + 8000.0f * (m - 24000.0f) / m;
			v = v < 0 ? -m : m;
		}
		out[n] = (int16_t)v;
	}
#endif
}

static void between(Par_t *m, const Par_t *a, const Par_t *b)   // the frame halfway
{
	if (m->v && !a->v && !b->v)
		m->v = false;
	m->w = !m->v ? W_MIN : a->v && b->v ? 0.5f * (a->w + b->w) : b->v ? b->w : a->w;
	m->L = (int)(PIF / m->w * 0.999999f);
	m->e = sqrtf(a->e * b->e);
	for (int i = 0; i < ORD; i++)
		m->lsp[i] = 0.5f * (a->lsp[i] + b->lsp[i]);
}

// b: 8 bytes; b[8] 0: 20 ms at 3200 bit/s; 1, 2: the first and the second half of 40 ms at 1600; b[9] 0: they were lost
void VOICE_Frame(const uint8_t *b, int16_t *out)
{
	static const uint8_t BITS[ORD] = { 4, 4, 4, 4, 4, 4, 4, 3, 3, 2 }, FROM[ORD] = { 9, 13, 20, 28, 38, 44, 60, 92, 100, 116 };   // 25 Hz
	static const uint8_t STEP[ORD] = { 1, 1, 2, 4, 4, 4, 4, 4, 4, 8 };
	const float HZ = PIF / 4000.0f;
	Par_t f[2];
	unsigned at = b[8] == 2u ? 14 : 0;
	float x[2 * N], t;

	if (!s)
		return;
	if (!b[9]) {                                         // lost: the last one again, each time softer
		s->fade *= 0.6f;
		f[0] = f[1] = s->prev;
		f[0].e *= s->fade;
		f[1].e *= s->fade * 0.8f;
		frame(&f[0], x);
		frame(&f[1], x + N);
		loudness(x, out);
		return;
	}
	s->fade = 1;
	f[0].v = dv_bit(b, at++);
	f[1].v = dv_bit(b, at++);
	f[1].w = W_MIN + (W_MAX - W_MIN) / 128.0f * (float)gray(b, &at, 7);
	f[1].L = (int)(PIF / f[1].w * 0.999999f);
	f[1].e = exp2f((-10.0f + (50.0f / 32.0f) * (float)gray(b, &at, 5)) * 0.332192809f);
	if (!b[8]) {
		t = 0;
		for (int i = 0; i < ORD; i++) {
			unsigned q = gray(b, &at, 5);
			t += i > 2 && i < 6 && q > 7u ? 200.0f + 50.0f * (float)(q - 7u) : 25.0f * (float)(q + 1u);
			f[1].lsp[i] = t * HZ;
		}
	} else {
		float *l = f[1].lsp;
		at = 28;
		for (int i = 0; i < ORD; i++)
			l[i] = 25.0f * (float)(FROM[i] + STEP[i] * gray(b, &at, BITS[i])) * HZ;
		for (int i = 1; i < ORD; i++)                    // in order, and not too near each other
			if (l[i] < l[i - 1]) {
				t = l[i - 1];
				l[i - 1] = l[i] - 0.1f;
				l[i] = t + 0.1f;
				i = 1;
			}
		for (int i = 1; i < ORD; i++) {
			t = l[i - 1] + (i < 4 ? 50.0f : 100.0f) * HZ;
			if (l[i] < t)
				l[i] = t;
		}
		if (b[8] == 1u)
			for (int i = 0; i < ORD; i++)
				l[i] = 0.5f * (l[i] + s->prev.lsp[i]);
	}
	between(&f[0], &s->prev, &f[1]);
	frame(&f[0], x);
	frame(&f[1], x + N);
	s->prev = f[1];
	loudness(x, out);
}
#ifdef __clang__
#pragma clang attribute pop
#endif
