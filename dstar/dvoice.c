// The voice of YSF, D-STAR and DPMR to sound, by mbelib (ISC: MBELIB-COPYRIGHT): a frame's bits, their errors corrected already, into a
// spectrum and that into sound. mode.h says which of the three voice coders a mode has. AMBE and AMBE+2 are DVSI's; mbelib's
// readme notes their patents.
#ifdef __clang__                     // the radio: the processor's float unit, not the library
#pragma clang attribute push (__attribute__((target("arch=r3"))), apply_to = function)
#endif
#include "dv.h"
#include "avoice.h"
#include "mbe_sys.h"
#include "mbelib.h"

typedef struct {
	mbe_parms cur, prev, enh;
	mbe_noise noise;
	mbe_loud  loud;
	float     pitch, peak;               // the voice's pitch and loudest level so far, for clear()
	uint8_t   lost, kind;                      // frames in a row that could not be read
} AVoice_t;
_Static_assert(sizeof(AVoice_t) <= VOICE_ROOM, "VOICE_ROOM too small");

#ifndef VOICE_PARMS
#define VOICE_PARMS mbe_decodeAmbe2450Parms
#endif

static AVoice_t *s_v;

void VOICE_Reset(void *room)
{
	s_v = room;
	mbe_useNoise(s_v ? &s_v->noise : 0);
	if (s_v) {
		mbe_initMbeParms(&s_v->cur, &s_v->prev, &s_v->enh);
		s_v->loud.gain = 1;
		s_v->loud.level = 0;
		s_v->loud.n = 0;
		s_v->lost = s_v->kind = 0;
		s_v->pitch = s_v->peak = 0;
	}
}

#if VOICE_CLEAR
#define HIGH 1.3f                        // how much the highs are lifted (all of it from 2.5 kHz up): of voiced sounds,
#define HISS 2.0f                        // and of noisy ones: s, t, f
#define RISE 1.6f                        // the most a frame's power may be over the loudest before it
#define SHARP 0.7f                       // how much further the vowels' peaks stand out of their valleys
#define SPIKE 0.7f                       // a harmonic over 1.5 kHz this much over those beside it (log2 of amplitude) is brought down
#define QUIET 1.0f                       // the sound far under the speech made quieter still: 1 doubles its distance in dB, from 20 dB down
// Many radios send weak consonants, a pitch from nowhere for two or three frames where a sound dies away, and single frames far too
// loud (heard on real calls). As sent they make a mumble with chirps in it.
static void clear(AVoice_t *a, mbe_parms *p)
{
	float e = 0, g = 1, w = p->w0 * (float)(4000.0 / M_PI);
	int v = 0, few;

	for (int l = 1; l <= p->L; l++) {
		e += p->Ml[l] * p->Ml[l];
		v += p->Vl[l];
	}
	few = 2 * v < p->L;
	if (!few && w < 330.0f)
		a->pitch = a->pitch > 0 ? a->pitch + 0.2f * (w - a->pitch) : w;
	else if (few && v && (w > 280.0f || (a->pitch > 0 && (w > 1.35f * a->pitch || w < 0.74f * a->pitch))))
		for (int l = 1; l <= p->L; l++)
			p->Vl[l] = 0;
	if (e <= 0)
		return;
	if (a->peak > 0 && e > RISE * a->peak) {
		g = sqrtf(RISE * a->peak / e);
		e = RISE * a->peak;
	}
	a->peak = a->peak * 0.993f > e ? a->peak * 0.993f : e;    // 1.5 dB a second: the next caller may be a quieter one
	float lift = (e / a->peak - 0.0001f) * 1100.0f;      // none for what is 40 dB under the speech, all of it from 30 dB on
	lift = lift < 0 ? 0 : lift > 1 ? 1 : lift;
	for (int l = 1; l <= p->L; l++) {
		float f = ((float)l * w - 900.0f) * (1.0f / 1600.0f), h = p->Vl[l] ? HIGH : HISS;
		f = f < 0 ? 0 : f > 1 ? 1 : f;
		p->Ml[l] *= g * (1.0f + (h - 1.0f) * f * lift);
	}
	if (e < 0.01f * a->peak) {
		float q = powf(e / (0.01f * a->peak), 0.5f * QUIET);
		for (int l = 1; l <= p->L; l++)
			p->Ml[l] *= q < 0.03f ? 0.03f : q;
	}
	float t[58], sum = 0, after = 0;                     // the envelope near a harmonic against that of a wide band around it
	int near = (int)(120.0f / w + 0.5f), wide = (int)(650.0f / w + 0.5f);
	for (int l = 1; l <= p->L; l++) {
		float m[2] = { 0, 0 }, k = p->log2Ml[l], x;
		for (int r = 0; r < 2; r++) {
			int c = 0, d = r ? wide : near;
			for (int j = l - d; j <= l + d; j++)
				if (j >= 1 && j <= p->L)
					m[r] += p->log2Ml[j], c++;
			m[r] /= (float)c;
		}
		x = SHARP * (m[0] - m[1]);
		x = x > 1.5f ? 1.5f : x < -2.0f ? -2.0f : x;
		if (l > 1 && l < p->L && (float)l * w > 1500.0f) {
			float b = p->log2Ml[l - 1] > p->log2Ml[l + 1] ? p->log2Ml[l - 1] : p->log2Ml[l + 1];
			if (k > b + SPIKE)
				x -= k - b - SPIKE;
		}
		t[l] = powf(2.0f, x);
	}
	for (int l = 1; l <= p->L; l++) {
		sum += p->Ml[l] * p->Ml[l];
		p->Ml[l] *= t[l];
		after += p->Ml[l] * p->Ml[l];
	}
	if (after > 0)
		for (int l = 1; l <= p->L; l++)
			p->Ml[l] *= sqrtf(sum / after);
}
#else
#define clear(a, p) ((void)0)
#endif

void VOICE_Frame(const uint8_t *bits, int16_t *out)
{
	char d[88];
	float p1[25];
	float x[160];
	AVoice_t *a = s_v;
	int bad;

	if (!a)
		return;
#if VOICE_IMBE
	if (a->kind != bits[21]) {                           // the two coders' numbers do not mean the same
		mbe_initMbeParms(&a->cur, &a->prev, &a->enh);
		a->kind = bits[21];
		a->lost = 0;
	}
	if (bits[21]) {
		int e = 0, e2 = bits[11];
		char es[256];
		for (unsigned i = 0; i < 88u; i++)
			d[i] = (char)dv_bit(bits, i);
		mbe_processImbe4400Dataf(x, &e, &e2, es, d, &a->cur, &a->prev, &a->enh, 1);
		mbe_loudness(&a->loud, x, out);
		return;
	}
#endif
#if VOICE_AMBE
	for (unsigned i = 0; i < 49u; i++)
		d[i] = (char)dv_bit(bits, i);
	for (unsigned i = 0; i < 25u; i++) {                // how likely each unprotected bit is a 1
		static const float P[8] = { 0.5f, 0.646f, 0.769f, 0.858f, 0.917f, 0.953f, 0.973f, 1.0f };
		unsigned q = bits[8u + (i >> 1)] >> (i & 1u ? 0 : 4) & 15u;
		p1[i] = q < 8u ? P[q] : 1.0f - P[16u - q];
	}
	bad = bits[7] & 1u ? 2 : VOICE_PARMS(d, p1, &a->cur, &a->prev);
	if (bad == 3 || (bad && a->lost >= 5u)) {            // a tone, or nothing read for 0.1 s: silence
		mbe_initMbeParms(&a->cur, &a->prev, &a->enh);
		for (unsigned i = 0; i < 160u; i++)
			out[i] = 0;
		a->lost = bad == 3 ? 0 : a->lost;
		return;
	}
	if (bad) {                                          // the last one again, each time softer
		mbe_useLastMbeParms(&a->cur, &a->enh);
		a->lost++;
		for (int l = 1; l <= a->cur.L; l++)
			a->cur.Ml[l] *= 0.75f;
	} else {
		a->lost = 0;
		mbe_moveMbeParms(&a->cur, &a->prev);
		mbe_spectralAmpEnhance(&a->cur);
		clear(a, &a->cur);
	}
	mbe_synthesizeSpeechf(x, &a->cur, &a->enh, 1);
	mbe_moveMbeParms(&a->cur, &a->enh);
	mbe_loudness(&a->loud, x, out);
#endif
}
#ifdef __clang__
#pragma clang attribute pop
#endif
