// dPMR (ETSI TS 102 658, FDMA in 6.25 kHz): what the 372 symbols after a frame sync say. The facts are from the ETSI standard and DSD's (ISC)
// reading of it; this is written anew from them.
//   160 ms at a time, half a superframe: 36 symbols of control channel, four voice frames of 36 (AMBE+2, as DMR's), 12 of channel code
//   (the colour), 36 of control channel, four voice frames
//   control channel: mixed with a pseudorandom sequence (x^9 + x^5 + 1), interleaved 12 x 6, six Hamming words (12,8), 41 bits and a
//   CRC-7: which of the superframe's four it is, 12 bits of an address (called, then calling), the kind of traffic
#include "dv.h"
#include "avoice.h"

#ifndef ALONE
#define ALONE 0.85f
#endif
const DvKind_t DV_KIND[DV_KINDS] = {
	{ { 3, 3, -3, -3, -3, -3, 3, -3, 3, -3, -3, 3 }, 12, 0, 372, ALONE },       // a half superframe
	{ { 3, -3, -3, 3, -3, 3, -3, -3, -3, -3, 3, 3 }, 12, DV_NONE, 0, 0.85f },   // the end
};
#define CALL  5u                                 // halves that cannot be read which a call lives through
#define SURE  75                                 // to begin a call with: the control channel no further off than this
#ifndef OFF
#define OFF(x)
#endif
#define NOISY 92u                                // wrong bits (1000 / 2) over which it is no more than noise

typedef struct {
	int8_t   y[372];
	int16_t  tab[256];
	AVoiceLast_t vlast;
	uint8_t  call, colour, have, kind;           // have: which quarters of the addresses below are known
	bool     alive;
	uint16_t part[4];                            // the addresses: called, calling, 12 bits at a time
	uint32_t to, from;
	bool     known[2];
} Dpmr_t;
_Static_assert(sizeof(Dpmr_t) <= MODE_ROOM, "MODE_ROOM too small");
static Dpmr_t *s;

void MODE_Reset(void *room) { s = room; if (s) s->colour = 255; }
bool MODE_Call(void) { return s->call != 0; }
bool MODE_Symbol(unsigned k, int soft) { s->y[k] = (int8_t)soft; return true; }

void MODE_Begin(unsigned kind, float r)
{
	s->alive = r > DV_ALIVE;
	if (kind == 1u)
		s->call = 0;
}

// 48 bits; how far off the code what came was (noise: over 150), -1: the checksum is wrong
static int control(const int8_t *y, uint8_t d[6])
{
	static const uint8_t G[8] = { 0xE, 0x7, 0xA, 0x5, 0xB, 0xC, 0x6, 0x3 };     // what each data bit adds to the four check bits
	int8_t v[72];
	unsigned r = 0x1FF, c = 0;
	int off = 0;

	for (unsigned k = 0; k < 72u; k++) {
		int x = k & 1u ? dv_lo(y[k >> 1]) : dv_hi(y[k >> 1]);
		x = x > 32 ? 32 : x < -32 ? -32 : x;
		v[k % 6u * 12u + k / 6u] = (int8_t)(r & 1u ? -x : x);
		off += x < 0 ? -x : x;
		r = r >> 1 | ((r >> 4 ^ r) & 1u) << 8;
	}
	for (unsigned w = 0; w < 6u; w++) {              // the likeliest of a word's 256
		int best = -30000;
		for (unsigned i = 0; i < 256u; i++) {
			unsigned p = 0;
			int sum = 0;
			for (unsigned k = 0; k < 8u; k++) {
				sum += i >> (7u - k) & 1u ? v[12u * w + k] : -v[12u * w + k];
				if (i >> (7u - k) & 1u)
					p ^= G[k];
			}
			for (unsigned k = 0; k < 4u; k++)
				sum += p >> (3u - k) & 1u ? v[12u * w + 8u + k] : -v[12u * w + 8u + k];
			if (sum > best) {
				best = sum;
				d[w] = (uint8_t)i;
			}
		}
		off -= best;
	}
	for (unsigned k = 0; k < 41u; k++)
		c = (c << 1 & 0x7Fu) ^ ((c >> 6 ^ (unsigned)dv_bit(d, k)) & 1u ? 9u : 0u);
	return c == dv_get(d, 41, 7) ? off / 2 : -1;
}

static void heard(const uint8_t *d)
{
	unsigned fn = dv_get(d, 0, 2);
	uint32_t a;

	if (!fn)                                         // a superframe begins
		s->have = 0;
	s->part[fn] = (uint16_t)dv_get(d, 2, 12);
	s->have |= (uint8_t)(1u << fn);
	s->kind = (uint8_t)dv_get(d, 14, 3);
	gDv.sealed = dv_get(d, 17, 2) == 3u;             // the maker's own format: the voice is scrambled
	if (fn == 1u && (s->have & 3u) == 3u) {
		s->to = (uint32_t)s->part[0] << 12 | s->part[1];
		s->known[0] = true;
	}
	if (fn == 3u && (s->have & 12u) == 12u) {
		a = (uint32_t)s->part[2] << 12 | s->part[3];
		if (!s->known[1] || a != s->from)
			gDv.calls++;
		s->from = a;
		s->known[1] = true;
	}
}

static void colour(const int8_t *y)                      // 12 outer symbols: one of 64 words
{
	int best = 0, next = 0, pick = 0;

	for (unsigned i = 0; i < 64u; i++) {
		static const uint16_t ADD[6] = { 0x070, 0x091, 0x123, 0x236, 0x41C, 0x838 };
		unsigned w = 0x135;
		int sum = 0;
		for (unsigned k = 0; k < 6u; k++)
			if (i >> k & 1u)
				w ^= ADD[k];
		for (unsigned k = 0; k < 12u; k++)
			sum += w >> (11u - k) & 1u ? -y[k] : y[k];
		if (sum > best) {
			next = best;
			best = sum;
			pick = (int)i;
		} else if (sum > next)
			next = sum;
	}
	if (best - next > 90)                            // clearly the one
		s->colour = (uint8_t)pick;
}

bool MODE_End(void)
{
	bool good = false;

	for (unsigned h = 0; h < 2u; h++) {
		uint8_t d[6];
		int off = control(s->y + (h ? 192u : 0u), d);
		OFF(off)
		if (off >= 0 && (s->call || off < SURE)) {
			good = true;
			gDv.good++;
			if (!s->call)
				s->vlast = (AVoiceLast_t){ 255, 0, 0 };
			heard(d);
		} else
			gDv.bad++;
	}
	if (good)
		s->call = CALL;
	else if (s->call && !s->alive)
		s->call--;
	if (!s->call)
		return false;
	colour(s->y + 180);
	if (s->kind != 0u && s->kind != 1u && s->kind != 5u)     // data
		return true;
	for (unsigned v = 0; v < 8u; v++) {
		uint8_t b[DV_VB] = { 0 };
		AVOICE_Mend(s->y + 36u + 36u * v + (v > 3u ? 48u : 0u), b, s->tab, &s->vlast);
		gDv.wrong = s->vlast.wrong / 2u;
		if (s->vlast.wrong > NOISY && !s->alive)         // no more than noise
			continue;
		gDv.voice++;
		DV_Voice(b);
	}
	return true;
}

static char *put(char *o, const char *t) { while (*t) *o++ = *t++; *o = 0; return o; }

static char *number(char *o, uint32_t a)                 // seven digits, a 10 is a *; the standard's own weights
{
	static const uint32_t OF[7] = { 1464100u, 146410u, 14641u, 1331u, 121u, 11u, 1u };
	for (unsigned i = 0; i < 7u; i++) {
		unsigned d = (unsigned)(a / OF[i]);
		*o++ = "0123456789*?"[d > 11u ? 11u : d];
		a %= OF[i];
	}
	*o = 0;
	return o;
}

void MODE_Line(unsigned row, char *b)
{
	static const char *const KIND[8] = { "VOICE", "VOICE", "DATA 1", "DATA 2", "DATA 3", "VOICE+DATA", "?", "?" };

	switch (row) {
	case 1: put(put(b, "KIND "), gDv.good ? KIND[s->kind] : "-"); break;
	case 2: b = put(b, "FROM "); if (s->known[1]) number(b, s->from); break;
	case 3: b = put(b, "TO "); if (s->known[0]) number(b, s->to); break;
	case 4: b = put(b, "CODE "); if (s->colour < 64u) { *b++ = (char)('0' + s->colour / 10u); *b++ = (char)('0' + s->colour % 10u); *b = 0; } break;
	case 5: if (gDv.sealed) put(b, "SCRAMBLED"); break;
	}
}

bool MODE_Who(char *b)
{
	if (!s->known[1])
		return false;
	b = number(b, s->from);
	if (gDv.sealed)
		put(b, " SCRAMBLED");
	else if (s->known[0])
		number(put(b, " > "), s->to);
	return true;
}
