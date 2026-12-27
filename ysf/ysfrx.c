// YSF (Yaesu System Fusion), C4FM: what a frame's 460 symbols after the sync say. The facts are from Yaesu's published description and from
// DSD-FME's (GPL) notes on it; this is written anew from them, nothing copied.
//   FICH   100 symbols: interleaved 20 x 5, the convolutional code, four Golay words, 32 bits and a CRC-16: the kind of frame (header, call,
//          end), its number, and the kind of voice
//   then 360 symbols, five times 72:
//   V/D 1  36 of data, then a voice frame as DMR has it (AMBE+2)
//   V/D 2  20 of data, then 52: a voice frame of 49 bits, the first 27 sent three times over (this is what the radios call DN)
//   voice  a voice frame of 72 (IMBE, as P25 has it: VW); a call's first one has data in place of the first three
//   head, end: two blocks of data, 36 symbols in turn
//   data   interleaved 20 deep, the convolutional code, a CRC-16; mixed with a pseudorandom sequence: who calls whom, over which repeater
#include "dv.h"
#include "avoice.h"

#ifndef ALONE
#define ALONE 0.8f
#endif
const DvKind_t DV_KIND[DV_KINDS] = {
	{ { -3, 3, 3, 1, 3, -3, 1, 3, -3, 1, -1, 3, 3, -1, 1, -3, 3, 1, -3, 3 }, 20, 0, 460, ALONE }
};
#define CALL   5u                                // frames that cannot be read which a call lives through
#define NOISY  20u                               // wrong voice bits, percent, that are no more than noise

typedef struct {
	int8_t   y[460];                             // the frame's symbols, 16 a level
	union {
		struct { uint8_t sym[360]; uint16_t dec[180]; } v;   // the convolutional code's
		int16_t tab[256];                    // the Golay code's
	};
	uint8_t  out[24], call, fi, dt, fn, ft, cm, bad;     // the last FICH
	bool     alive;
	uint32_t noisy;
	AVoiceLast_t vlast;
	char     name[4][11];                        // to, from, the repeater's way down and up
} Ysf_t;
_Static_assert(sizeof(Ysf_t) <= MODE_ROOM, "MODE_ROOM too small");
static Ysf_t *s;

void MODE_Reset(void *room) { s = room; if (s) s->vlast.pitch = 255; }
bool MODE_Call(void) { return s->call != 0; }
void MODE_Begin(unsigned kind, float r) { (void)kind; s->alive = r > DV_ALIVE; }
bool MODE_Symbol(unsigned k, int soft) { s->y[k] = (int8_t)soft; return true; }

static uint8_t pn(unsigned i)                    // the pseudorandom sequence's bit i, up to 160 (x^9 + x^4 + 1)
{
	static uint8_t have, seq[20];
	if (!have) {
		unsigned r = 0x1C9;
		for (unsigned k = 0; k < 160u; k++) {
			dv_put(seq, k, (int)(r & 1u));
			r = r >> 1 | ((r >> 4 ^ r) & 1u) << 8;
		}
		have = 1;
	}
	return (uint8_t)dv_bit(seq, i);
}

static bool crc16(const uint8_t *b, unsigned n)  // n bits, the CRC last (x^16 + x^12 + x^5 + 1, sent upside down)
{
	uint32_t c = 0;
	for (unsigned i = 0; i < n; i++) {
		c = (c << 1 | (uint32_t)(dv_bit(b, i) ^ (i >= n - 16u))) & 0x1FFFFu;
		if (c & 0x10000u)
			c ^= 0x11021u;
	}
	return (c & 0xFFFFu) == 0;
}

// a coded block: 20 rows of w symbols, read down the columns; at(k): where its symbol k is. The decoded bits to s->out
static void block(unsigned w, unsigned (*at)(unsigned))
{
	for (unsigned i = 0; i < 20u; i++)
		for (unsigned j = 0; j < w; j++) {
			int y = s->y[at(i + j * 20u)];
			s->v.sym[2u * (j + i * w)] = dv_sure(dv_hi(y));
			s->v.sym[2u * (j + i * w) + 1u] = dv_sure(dv_lo(y));
		}
	for (unsigned i = 0; i < sizeof s->out; i++)
		s->out[i] = 0;
	FEC_Viterbi(s->v.sym, 20u * w, s->out, s->v.dec);
}
static unsigned at_fich(unsigned k) { return k; }
static unsigned at_vd1(unsigned k) { return 100u + k / 36u * 72u + k % 36u; }
static unsigned at_vd1b(unsigned k) { return at_vd1(k) + 36u; }
static unsigned at_vd2(unsigned k) { return 100u + k / 20u * 72u + k % 20u; }

static bool fich(void)
{
	uint8_t f[6] = { 0 };

	block(5, at_fich);
	for (unsigned i = 0; i < 4u; i++) {
		unsigned off;
		uint32_t w = FEC_Golay(dv_get(s->out, 24u * i, 24), &off);
		if (off > 3u)
			return false;
		for (unsigned k = 0; k < 12u; k++)
			dv_put(f, 12u * i + k, (int)(w >> (23u - k) & 1u));
	}
	if (!crc16(f, 48))
		return false;
	s->fi = f[0] >> 6;
	s->cm = f[0] >> 2 & 3u;
	s->fn = (uint8_t)dv_get(f, 10, 3);
	s->ft = (uint8_t)dv_get(f, 13, 3);
	s->dt = (uint8_t)dv_get(f, 22, 2);
	return true;
}

static void name(unsigned k, unsigned at, unsigned n)    // n characters of s->out
{
	char t[11];
	unsigned len = 0;
	bool same = true;

	for (unsigned i = 0; i < n; i++) {
		char c = (char)s->out[at + i];
		t[i] = c > ' ' && c < 0x7F ? c : ' ';
		if (t[i] != ' ')
			len = i + 1u;
	}
	t[len] = 0;
	for (unsigned i = 0; i <= len; i++)
		same = same && s->name[k][i] == t[i];
	if (same || !len)
		return;
	for (unsigned i = 0; i <= len; i++)
		s->name[k][i] = t[i];
	if (k == 1u)
		gDv.calls++;
}

static bool data(unsigned w, unsigned (*at)(unsigned))   // a data block: 10 characters (w 5) or 20 (w 9)
{
	unsigned n = w == 5u ? 80u : 160u;

	block(w, at);
	if (!crc16(s->out, n + 16u)) {
		gDv.bad++;
		return false;
	}
	for (unsigned i = 0; i < n; i++)
		dv_put(s->out, i, dv_bit(s->out, i) ^ pn(i));
	return true;
}

static void sheet(unsigned a)                   // the two sheets of names a header has
{
	if (!a && s->cm == 1u) {                         // by the radios' numbers
		name(0, 0, 5);
		name(1, 5, 5);
	} else if (!a) {
		name(0, 0, 10);
		name(1, 10, 10);
	} else {
		name(2, 0, 10);
		name(3, 10, 10);
	}
}

static void wrong(unsigned bad, unsigned of)            // the voice's wrong bits, over some frames
{
	unsigned p = bad * 1000u / of;
	s->noisy = s->noisy ? (s->noisy * 7u + p + 4u) / 8u : p + 1u;
	gDv.wrong = (uint8_t)(s->noisy / 10u);
}

// V/D 2: 104 bits, read across four rows of 26. The first 81 are 27 bits three times each, then 22 once, then a 0.
static void voice2(const int8_t *y)
{
	int v[104], q[49], sd, scale;
	unsigned bad = 0;
	uint8_t b[DV_VB] = { 0 };

	for (unsigned k = 0; k < 104u; k++) {
		int x = y[k >> 1], w = k & 1u ? dv_lo(x) : dv_hi(x);
		unsigned to = (k & 3u) * 26u + (k >> 2);
		w = w > 32 ? 32 : w < -32 ? -32 : w;              // no more sure than an inner level: a click throws a symbol far
		v[to] = pn(to) ? -w : w;
	}
	for (unsigned i = 0; i < 27u; i++) {
		q[i] = v[3u * i] + v[3u * i + 1u] + v[3u * i + 2u];
		for (unsigned j = 0; j < 3u; j++)
			bad += (v[3u * i + j] > 0) != (q[i] > 0);
	}
	for (unsigned i = 27; i < 49u; i++)
		q[i] = v[54u + i];
	wrong(bad, 81);
	if (s->noisy > NOISY * 10u && !s->alive)
		return;
	sd = 40 + (int)(s->noisy / 2u > 100u ? 100u : s->noisy / 2u);
	scale = 256 * 10000 * 10 / (48 * sd * sd);
	// The pitch: the upper four bits came three times, the lower three once. A voice's pitch moves little in 20 ms, so of the eight
	// the one is taken that the signal and the pitch before it speak for together (as amend.c does it).
	int b0 = (q[0] > 0) << 6 | (q[1] > 0) << 5 | (q[2] > 0) << 4 | (q[3] > 0) << 3, best = -30000, pick = 0;
	for (int k = 0; k < 8; k++) {
		int c = (k & 4 ? q[37] : 0) + (k & 2 ? q[38] : 0) + (k & 1 ? q[39] : 0);
		if (b0 == 120)
			c -= (k & 6) == 4 ? 0 : 24;
		else if (s->vlast.pitch < 120u) {
			int d = b0 + k - s->vlast.pitch;
			d = d < 0 ? -d : d;
			c -= 3 * (d > 6 ? 6 : d);
		}
		if (c > best) {
			best = c;
			pick = k;
		}
	}
	q[37] = pick & 4 ? 99 : -99;
	q[38] = pick & 2 ? 99 : -99;
	q[39] = pick & 1 ? 99 : -99;
	s->vlast.pitch = (uint8_t)(b0 + pick);
	for (unsigned i = 0; i < 49u; i++) {
		dv_put(b, i, q[i] > 0);
		if (i >= 24u) {
			int x = q[i] * scale / 256;
			x = x > 7 ? 7 : x < -7 ? -7 : x;
			b[8u + ((i - 24u) >> 1)] |= (uint8_t)((x & 15) << (i & 1u ? 0 : 4));
		}
	}
	gDv.voice++;
	DV_Voice(b);
}

static void voice1(const int8_t *y)                     // as DMR's
{
	uint8_t b[DV_VB] = { 0 };

	AVOICE_Mend(y, b, s->tab, &s->vlast);
	gDv.wrong = s->vlast.wrong / 2u;
	if (s->vlast.wrong > 92u && !s->alive)
		return;
	gDv.voice++;
	DV_Voice(b);
}

// ---- IMBE: four Golay words of 23 bits, three Hamming words of 15, seven bits plain ----
static uint32_t golay_soft(const int8_t v[23], int16_t tab[256])   // the likeliest of all 4096 (as c4fm.c in P25)
{
	uint32_t row[12], w = 0, pick = 0;
	int best = -30000;

	for (unsigned i = 0; i < 12u; i++) {
		uint32_t r = 1u << (i + 11u);
		for (int k = (int)i + 11; k >= 11; k--)
			if (r >> k & 1u)
				r ^= 0xC75u << (k - 11);
		row[i] = r | 1u << (i + 11u);
	}
	for (unsigned t = 0; t < 4u; t++) {
		int16_t *p = tab + 64u * t;
		p[0] = 0;
		for (unsigned i = 0; i < 6u; i++)
			for (unsigned k = 0; k < 1u << i; k++)
				p[k + (1u << i)] = (int16_t)(p[k] + (6u * t + i < 23u ? v[6u * t + i] : 0));
	}
	for (unsigned n = 1;; n++) {
		int sum = tab[w & 63u] + tab[64u + (w >> 6 & 63u)] + tab[128u + (w >> 12 & 63u)] + tab[192u + (w >> 18)];
		if (sum > best) {
			best = sum;
			pick = w;
		}
		if (n == 4096u)
			break;
		w ^= row[__builtin_ctz(n)];
	}
	return pick;
}

static uint32_t hamming_soft(const int8_t v[15])         // of the changes that make a right word (one bit, or two), the least sure bits'
{
	static const uint8_t H[15] = { 1, 2, 4, 8, 3, 5, 6, 7, 9, 10, 11, 12, 13, 14, 15 };
	uint32_t w = 0, flip = 0;
	unsigned sy = 0;
	int least = 30000;

	for (unsigned i = 0; i < 15u; i++)
		if (v[i] > 0) {
			w |= 1u << i;
			sy ^= H[i];
		}
	for (unsigned i = 0; sy && i < 15u; i++) {
		int a = v[i] < 0 ? -v[i] : v[i];
		if (H[i] == sy && a < least) {
			least = a;
			flip = 1u << i;
		}
		for (unsigned j = 0; j < i; j++) {
			int b = a + (v[j] < 0 ? -v[j] : v[j]);
			if ((H[i] ^ H[j]) == (int)sy && b < least) {
				least = b;
				flip = 1u << i | 1u << j;
			}
		}
	}
	return w ^ flip;
}

static void voice3(const int8_t *y)
{
	uint8_t b[DV_VB] = { 0 };
	int8_t v[23];
	uint32_t p = 0;
	unsigned at = 0, n = 0, bad = 0, first = 0;

	for (unsigned c = 0; c < 8u; c++) {
		unsigned len = c < 4u ? 23u : c < 7u ? 15u : 7u, k = len, keep = c < 4u ? 12u : c < 7u ? 11u : 7u;
		uint32_t w = 0;
		while (k--) {                                    // read down six pairs of columns, twelve wide
			static const uint8_t SECOND[6] = { 7, 6, 9, 8, 11, 10 };
			unsigned g = at / 24u, m = at % 24u, to = 12u * (m >> 1) + (m & 1u ? SECOND[g] : g);
			int x = y[to >> 1], a = to & 1u ? dv_lo(x) : dv_hi(x);
			v[k] = (int8_t)(a > 32 ? 32 : a < -32 ? -32 : a);
			at++;
		}
		if (c && c < 7u)                                 // mixed with bits made from the first word
			for (unsigned j = len; j-- > 0u;) {
				p = (p * 173u + 13849u) & 0xFFFFu;
				if (p >> 15)
					v[j] = (int8_t)-v[j];
			}
		if (c < 4u) {
			w = golay_soft(v, s->tab);
			for (unsigned j = 0; j < 23u; j++)
				bad += (v[j] > 0) != (int)(w >> j & 1u);
			if (!c) {
				p = 16u * (w >> 11);
				first = bad;
			}
		} else if (c < 7u)
			w = hamming_soft(v);
		else
			for (unsigned j = 0; j < len; j++)
				w |= (uint32_t)(v[j] > 0) << j;
		for (unsigned j = 0; j < keep; j++)
			dv_put(b, n++, (int)(w >> (len - 1u - j) & 1u));
	}
	wrong(bad, 92);
	if (s->noisy > 156u && !s->alive)
		return;
	b[11] = s->noisy > 156u || bad - first > 10u ? 9 : 0;     // no more than noise, or the first word misread: the last frame again
	b[21] = 1;
	gDv.voice++;
	DV_Voice(b);
}

bool MODE_End(void)
{
	bool ok = fich();

	if (ok) {
		gDv.good++;
		if (!s->call) {
			s->vlast = (AVoiceLast_t){ 255, 0, 0 };
			s->noisy = 0;
		}
		s->call = CALL;
	} else {
		gDv.bad++;
		if (!s->call)
			return false;
		if (!s->alive)
			s->call--;
		s->fi = 1;                                       // most likely the next one of the same call
		s->fn = (uint8_t)(s->fn >= s->ft ? 0 : s->fn + 1u);
	}
	if (s->fi == 0u || s->fi == 2u) {
		if (data(9, at_vd1))
			sheet(0);
		if (data(9, at_vd1b))
			sheet(1);
		if (s->fi == 2u)
			s->call = 0;
	} else if (s->fi == 1u && s->dt == 0u) {
		if (data(9, at_vd1))
			sheet(s->fn);
		for (unsigned i = 0; i < 5u; i++)
			voice1(s->y + 136u + 72u * i);
	} else if (s->fi == 1u && s->dt == 2u) {
		if (ok && data(5, at_vd2)) {
			if (s->fn == 0u)
				name(0, 0, s->cm == 1u ? 5 : 10);
			if (s->fn == 0u && s->cm == 1u)
				name(1, 5, 5);
			if (s->fn == 1u && s->cm != 1u)
				name(1, 0, 10);
			if (s->fn == 2u || s->fn == 3u)
				name(s->fn, 0, 10);
		}
		for (unsigned i = 0; i < 5u; i++)
			voice2(s->y + 120u + 72u * i);
	} else if (s->fi == 1u && s->dt == 3u) {
		unsigned i = 0;
		if (ok && s->ft == 1u && s->fn == 0u)                // a call's first one
			i = 3;
		for (; i < 5u; i++)
			voice3(s->y + 100u + 72u * i);
	}
	return s->call != 0;
}

static char *put(char *o, const char *t) { while (*t) *o++ = *t++; *o = 0; return o; }

void MODE_Line(unsigned row, char *b)
{
	static const char *const KIND[4] = { "DN (V/D 1)", "DATA", "DN (V/D 2)", "VW" }, *const W[4] = { "TO ", "FROM ", "DOWN ", "UP " };

	if (row == 1u)
		put(put(b, "KIND "), s->call || gDv.good ? KIND[s->dt] : "-");
	else if (row < 6u) {
		static const uint8_t ORDER[4] = { 1, 0, 2, 3 };
		unsigned k = ORDER[row - 2u];
		put(put(b, W[k]), s->name[k]);
	}
}

bool MODE_Who(char *b)
{
	if (!s->name[1][0])
		return false;
	b = put(b, s->name[1]);
	if (s->name[0][0] && s->name[0][0] != '*')
		put(put(b, " > "), s->name[0]);
	return true;
}
