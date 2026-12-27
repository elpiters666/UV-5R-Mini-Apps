// Samples of an FM receiver to symbols, for the modes with 2400 or 4800 symbols a second in two or four levels. A receive filter, then
// the mode's syncs are looked for by correlation: one gives the timing, a level's size and the middle. From there each follows the
// symbols, so that a call is read on over a sync that cannot be seen. The same way as nxdnrx.c.
#ifdef __clang__                     // the radio: the processor's float unit, not the library
#pragma clang attribute push (__attribute__((target("arch=r3"))), apply_to = function)
#endif
#include "dv.h"

void *memset(void *to, int v, __SIZE_TYPE__ n);

Dv_t gDv;
bool gDvInvert;

#define RING  2048u                  // samples, 85 ms
#define HIST  256u                   // filtered samples kept
#define NTAP  (2u * DV_TAPS - 1u)
#ifndef K_MID
#define K_MID 0.011f                 // how fast the middle and the size of a level follow the symbols,
#endif
#ifndef K_SIZE
#define K_SIZE 0.00072f
#endif
#ifndef K_TIME
#define K_TIME 0.02f                 // the timing the crossings between them,
#endif
#ifndef K_SYNC
#define K_SYNC 0.316f                // and the first two a sync
#endif
#define SPS   DV_SPS
#define W     (SPS / 2u)

typedef struct {
	volatile int16_t ring[RING];
	volatile uint32_t in;
	uint32_t out, n, b_at, sym_at, k, due;
	float    lp[2u * NTAP], h[HIST];     // lp: the last NTAP samples, twice over
	uint8_t  li, kind, b_kind, next;
	int8_t   last;
	bool     on, b_up, blind;                  // blind: this frame was begun without a sure sync: one found meanwhile wins
	float    best, sure, a, m, frac, ba, bm;       // sure: how alike the sync was that this frame began with
} Rx_t;
_Static_assert(sizeof(Rx_t) <= DV_ROOM, "DV_ROOM too small");

static Rx_t *s;

void DV_Reset(void *room)
{
	s = 0;
	memset(&gDv, 0, sizeof gDv);
	MODE_Reset(0);
	if (!room)
		return;
	memset(room, 0, DV_ROOM + MODE_ROOM);
	MODE_Reset((uint8_t *)room + DV_ROOM);
	s = room;
	s->next = DV_NONE;
}

void DV_Push(const int16_t *x, uint32_t n)
{
	Rx_t *p = s;

	if (!p)
		return;
	while (n--)
		p->ring[p->in++ & (RING - 1u)] = *x++;
}

static float at(uint32_t k) { return s->h[k & (HIST - 1u)]; }
static float val(uint32_t k, float f) { float v = at(k); return v + f * (at(k + 1u) - v); }

// the sync k ending at sample e: how alike, squared (0 to 1); a level's size; the middle
static float sync_at(unsigned k, uint32_t e, float *a, float *m)
{
	const DvKind_t *d = &DV_KIND[k];
	float sum = 0, sy = 0, ss = 0, w = 0, ww = 0, cov, var, n = (float)d->n;

	for (unsigned i = 0; i < d->n; i++) {
		float v = at(e - (d->n - 1u - i) * SPS), y = (float)d->s[i];
		sum += v;
		ss += v * v;
		sy += v * y;
		w += y;
		ww += y * y;
	}
	cov = sy - sum * w / n;
	var = ss - sum * sum / n;
	ww -= w * w / n;
	*a = cov / ww;
	*m = (sum - *a * w) / n;
	return var <= 0 ? 0 : cov * cov / (var * ww);
}

static void stop(void)
{
	s->on = false;
	s->next = DV_NONE;
	s->best = 0;
}

static void begin(unsigned kind, uint32_t end, float r)      // a frame whose sync ends at sample end
{
	s->on = true;
	s->sure = r;
	s->kind = (uint8_t)kind;
	s->k = 0;
	s->last = DV_KIND[kind].s[DV_KIND[kind].n - 1u];
	s->sym_at = end + SPS;
	s->best = 0;
	MODE_Begin(kind, r);
	if (!DV_KIND[kind].body)
		stop();
}

static void symbol(void)
{
	float sg = gDvInvert ? -1.0f : 1.0f, a = s->a != 0 ? s->a : 1;
	float v = val(s->sym_at, s->frac), x = (v - s->m) / a * sg, e;
	const DvKind_t *d = &DV_KIND[s->kind];
#if DV_TWO
	int lv = x > 0 ? 1 : -1;
#else
	int lv = x > 2 ? 3 : x > 0 ? 1 : x > -2 ? -1 : -3;
#endif

	e = v - (s->m + sg * a * (float)lv);
	s->m += K_MID * e;                                   // the middle and the size follow
	s->a += K_SIZE * e * sg * (float)lv;
	if (s->a < 0.5f * s->ba)                             // never below half what the last sync said
		s->a = 0.5f * s->ba;
	if (lv != s->last) {                                 // a crossing: halfway between the two levels in its middle when on time
		float p = s->frac - (float)SPS * 0.5f, fl = (float)(int)p;
		if (fl > p)
			fl -= 1.0f;
		float vm = val(s->sym_at + (uint32_t)(int32_t)fl, p - fl);
		float te = (vm - (s->m + sg * a * (float)(lv + s->last) * 0.5f)) / (sg * a * (float)(lv - s->last));
		te = te > 0.5f ? 0.5f : te < -0.5f ? -0.5f : te; // over 0: the middle is already near this level: late
		s->frac -= K_TIME * te * (float)SPS;
	}
	s->last = (int8_t)lv;
	x *= DV_TWO ? 32.0f : 16.0f;
	if (!MODE_Symbol(s->k, x > 112.0f ? 112 : x < -112.0f ? -112 : (int)x)) {
		stop();
		return;
	}
	if (++s->k < d->body)
		return;
	s->on = false;
	s->best = 0;
	s->next = MODE_End() ? d->next : DV_NONE;
	if (s->next != DV_NONE)
		s->due = s->sym_at + DV_KIND[s->next].n * SPS;    // its last symbol
}

static const float TAP[DV_TAPS] = DV_TAP;

static void sample(int16_t in)
{
	const float *x;
	float f;

	s->lp[s->li] = s->lp[s->li + NTAP] = (float)in;
	s->li = (uint8_t)(s->li + 1u == NTAP ? 0u : s->li + 1u);
	x = s->lp + s->li + DV_TAPS - 1u;                    // the middle one
	f = x[0] * TAP[0];
	for (int i = 1; i < (int)DV_TAPS; i++)
		f += (x[-i] + x[i]) * TAP[i];
	s->h[s->n & (HIST - 1u)] = f;
	s->n++;
	if (s->n < HIST)
		return;
	if (s->on) {
		while (s->on && s->sym_at + 1u < s->n) {
			symbol();
			s->sym_at += SPS;
			while (s->frac >= 1.0f)
				s->frac -= 1.0f, s->sym_at++;
			while (s->frac < 0.0f)
				s->frac += 1.0f, s->sym_at--;
		}
		if (s->on && MODE_Call() && !s->blind)
			return;
	}
	uint32_t now = s->n - 1u;
	int32_t off = (int32_t)(now - s->due);
	bool near = s->next != DV_NONE && !s->on && off >= -(int32_t)W && off <= (int32_t)W;

	for (unsigned k = 0; k < DV_KINDS; k++) {
		float a, m, r = sync_at(k, now, &a, &m), need = near && k == s->next ? DV_DUE : DV_KIND[k].alone;
		bool up = a < 0;                                 // the levels upside down
		if (up)
			a = -a;
		if (r <= need || a == 0 || (s->on && r < s->sure))   // a frame being read gives way only to a surer sync
			continue;
		if (s->best > 0) {                               // of two at one place the longer says more, though a little less alike
			int more = DV_KIND[k].n - DV_KIND[s->b_kind].n;
			if (r + (more > 0 ? 0.08f : more < 0 ? -0.08f : 0) <= s->best)
				continue;
		}
		if (up != gDvInvert && (!DV_AUTO || r <= 0.5f + 0.5f * DV_KIND[k].alone))   // another thing, or (DV_AUTO, a sure one) the receiver's own way
			continue;
		if ((near || s->on) && s->a > 0 && a < 0.5f * s->a)  // the inner levels look like a sync of the outer ones
			continue;
		s->best = r;
		s->b_at = now;
		s->b_kind = (uint8_t)k;
		s->b_up = up;
		s->ba = a;
		s->bm = m;
	}
	if (s->best > 0 && (near ? off == (int32_t)W : now - s->b_at >= W)) {   // past the peak (where one is due: the window's end)
		unsigned k = s->b_kind;
		gDv.syncs++;
		gDvInvert = s->b_up;
		if (near || (s->next != DV_NONE && !s->on)) {
			bool weak = s->best <= DV_KIND[k].alone;
			float da = s->a - s->ba, dm = s->m - s->bm, far = 0.4f * s->ba;
			if (!weak && (da > far || da < -far || dm > far || dm < -far)) {
				s->a = s->ba;                            // a gap in the signal took them away: this sync's own
				s->m = s->bm;
			} else {                                     // the levels followed so far are better than a few symbols'
				s->a += K_SYNC * (s->ba - s->a);
				s->m += K_SYNC * (s->bm - s->m);
			}
			begin(k, near ? s->due : s->b_at, s->best);  // and so is the timing
			s->blind = weak;
		} else {
			s->a = s->ba;
			s->m = s->bm;
			s->frac = 0;
			begin(k, s->b_at, s->best);
			s->blind = false;
		}
		gDv.dev = s->a;
		gDv.mid = s->m;
		s->best = 0;
	} else if (s->next != DV_NONE && !s->on && off == (int32_t)W) {   // none where it was due: read the frame there all the same
		begin(s->next, s->due, 0);
		s->blind = true;
	}
}

void DV_Poll(void)
{
	if (!s)
		return;
	uint32_t to = s->in;                            // what is there now, not what comes meanwhile: a processor too slow for it
	while (s->out != to) {                          // must still come back
		// A main loop held up for longer than the ring: what was overwritten is read as it is now, a few ms of nonsense, and the
		// place in the call is kept. Only far behind it starts afresh.
		uint32_t behind = s->in - s->out;
		if (behind > RING)
			gDv.lost++;
		if (behind > 3u * RING) {
			gDv.lost += behind - RING / 2u;
			to = s->in;
			s->out = to - RING / 2u;
			stop();
		}
		sample(s->ring[s->out++ & (RING - 1u)]);
	}
}

#ifdef __clang__
#pragma clang attribute pop
#endif
