// D-STAR, digital voice (DV): what the bits after a sync say. The facts are from the JARL's published standard, from DSD's (ISC) table of
// the voice bits and from Jonathan Naylor's (G4KLX) note on the slow data; this is written anew from them.
//   start  a run of 1 0 1 0, a sync, 660 bits of head: mixed (x^7 + x^4 + 1), interleaved 24 deep, a convolutional code (K=3); 41 bytes: flags,
//          two repeaters, whom, who, a CRC
//   then   frames of 72 bits of voice (AMBE) and 24 of data; the data of every 21st is a sync
//   data   in pairs of frames, six bytes: what kind and how many, five of the head again, of a text of 20 characters, or of a position
//   end    a mark of 48 bits in a voice frame's place
#include "dv.h"
#include "avoice.h"

#ifndef ALONE
#define ALONE 0.70f
#endif
const DvKind_t DV_KIND[DV_KINDS] = {              // a 1 is the higher tone
	{ { 1, -1, 1, -1, 1, -1, 1, -1, 1, -1, 1, 1, -1, 1, -1, -1, -1, 1, 1, -1, 1, -1, -1, -1 }, 24, 0, 1992, ALONE },
	{ { -1, 1, -1, 1, -1, 1, -1, 1, -1, 1, 1, 1, -1, 1, 1, -1, -1, 1, -1, 1, -1, -1, -1, -1 }, 24, 0, 732, ALONE + 0.05f },
	{ { 1, -1, 1, -1, 1, -1, 1, -1, -1, -1, -1, 1, -1, -1, 1, 1, -1, 1, -1, 1, 1, 1, 1, -1 }, 24, DV_NONE, 0, 0.90f },
};
#define CALL  3u                                 // syncs that cannot be seen which a call lives through (0.4 s each)
#ifndef NOISY
#define NOISY 74u                                // wrong bits (1000 / 2), over some frames, that are no more than noise (that has 72 to 90)
#endif
#define VOICE 56u                                // and that are surely a voice: a call begins with that, or with a head that was read
#ifndef PITCH_COST
#define PITCH_COST 3
#endif

typedef struct {
	int8_t   v[72];                              // a voice frame's bits, 32 a level
	union {
		int8_t  head[660];
		int16_t tab[256];
	};
	uint8_t  path[330];                          // the head's decoder: four states' choices
	uint8_t  kind, call, data[6], block, first, copy, bytes[3][41];   // the six bytes, which of the ten since a sync; the head as it came, thrice
	bool     alive, proven;                      // proven: there is a call, not a chance match
	AVoiceLast_t vlast;
	char     to[9], from[14], via[9], text[21], coming[21];
	uint32_t frames, quiet;                              // voice frames in a row that were no more than noise
} Dstar_t;
_Static_assert(sizeof(Dstar_t) <= MODE_ROOM, "MODE_ROOM too small");
static Dstar_t *s;

void MODE_Reset(void *room) { s = room; if (s) s->vlast.pitch = 255; }
bool MODE_Call(void) { return s->call != 0; }

void MODE_Begin(unsigned kind, float r)
{
	s->kind = (uint8_t)kind;
	s->alive = r > DV_ALIVE;
	s->block = 0;
	s->first = 255;
	if (kind == 2u) {
		s->call = 0;
		return;
	}
	if (kind == 1u || !s->call) {
		s->vlast = (AVoiceLast_t){ 255, 0, 0 };
		s->quiet = 0;
		s->proven = false;
		s->frames = 0;
	}
	if (s->alive && kind == 0u) {
		s->call = CALL;
		gDv.good++;
	} else if (kind == 0u)
		gDv.bad++;
}

static bool crc_ok(const uint8_t *b)                     // 41 bytes, the CRC-16 last, its lower byte first (x^16 + x^12 + x^5 + 1, backwards)
{
	uint32_t c = 0xFFFF;
	for (unsigned i = 0; i < 39u; i++) {
		c ^= b[i];
		for (unsigned k = 0; k < 8u; k++)
			c = c & 1u ? c >> 1 ^ 0x8408u : c >> 1;
	}
	c ^= 0xFFFFu;
	return b[39] == (c & 0xFFu) && b[40] == c >> 8;
}

static unsigned word(char *o, const uint8_t *b, unsigned n)   // n characters, the spaces at the end off
{
	unsigned len = 0;
	for (unsigned i = 0; i < n; i++) {
		o[i] = b[i] > ' ' && b[i] < 0x7Fu ? (char)b[i] : ' ';
		if (o[i] != ' ')
			len = i + 1u;
	}
	o[len] = 0;
	return len;
}

static bool head(const uint8_t *b)                       // the 41 bytes
{
	char f[14];
	unsigned n;
	bool same = true;

	if (!crc_ok(b))
		return false;
	word(s->via, b + 11, 8);
	word(s->to, b + 19, 8);
	n = word(f, b + 27, 8);
	if (b[35] > ' ') {
		f[n++] = '/';
		n += word(f + n, b + 35, 4);
	}
	f[n] = 0;
	for (unsigned i = 0; i <= n; i++)
		same = same && s->from[i] == f[i];
	for (unsigned i = 0; i <= n; i++)
		s->from[i] = f[i];
	if (!same)
		gDv.calls++;
	s->proven = true;
	return true;
}

static void header(void)
{
	unsigned m[4] = { 0, 9999, 9999, 9999 }, st = 0;
	uint8_t b[42] = { 0 };

	// a state: the last bit, and twice the one before it. The bits were sent 24 apart: 24 columns, twelve of 28 and twelve of 27
	for (unsigned i = 0; i < 330u; i++) {
		int x[2];
		unsigned nm[4];
		for (unsigned k = 0; k < 2u; k++) {
			unsigned j = 2u * i + k, col = j < 336u ? j / 28u : 12u + (j - 336u) / 27u, row = j < 336u ? j % 28u : (j - 336u) % 27u;
			x[k] = s->head[col + 24u * row];
			x[k] = x[k] > 32 ? 32 : x[k] < -32 ? -32 : x[k];
		}
		s->path[i] = 0;
		for (unsigned ns = 0; ns < 4u; ns++) {
			unsigned in = ns & 1u, d1 = ns >> 1, best = 0xFFFFFFFFu;
			for (unsigned d2 = 0; d2 < 2u; d2++) {
				int g1 = (int)(in ^ d1 ^ d2), g2 = (int)(in ^ d2);
				unsigned c = m[d1 | d2 << 1] + (unsigned)(32 - (g1 ? x[0] : -x[0])) + (unsigned)(32 - (g2 ? x[1] : -x[1]));
				if (c < best) {
					best = c;
					s->path[i] = (uint8_t)((s->path[i] & ~(1u << ns)) | d2 << ns);
				}
			}
			nm[ns] = best;
		}
		for (unsigned k = 0; k < 4u; k++)
			m[k] = nm[k];
	}
	for (unsigned i = 330; i-- > 0u;) {
		if (st & 1u)
			b[i >> 3] |= (uint8_t)(1u << (i & 7u));   // the lowest bit first
		st = st >> 1 | (s->path[i] >> st & 1u) << 1;
	}
	if (head(b))
		gDv.good++;
	else
		gDv.bad++;
}

static void slow(void)                                   // six bytes
{
	static const uint8_t MIX[3] = { 0x70, 0x4F, 0x93 };
	unsigned k, n, at;

	for (unsigned i = 0; i < 6u; i++)
		s->data[i] ^= MIX[i % 3u];
	k = s->data[0] >> 4;
	n = s->data[0] & 15u;
	at = s->block++;
	if (k == 5u && s->first == 255u)
		s->first = (uint8_t)at;
	if (s->first != 255u && at - s->first < 9u) {        // the head once more: whoever came later learns who talks
		at -= s->first;
		for (unsigned i = 0; i < 5u && 5u * at + i < 41u; i++)
			s->bytes[s->copy][5u * at + i] = s->data[1u + i];
		if (at == 8u) {
			if (!head(s->bytes[s->copy])) {              // wrong bits: what two of the last three say
				uint8_t m[41], *x = s->bytes[0], *y = s->bytes[1], *z = s->bytes[2];
				for (unsigned i = 0; i < 41u; i++)
					m[i] = (x[i] & y[i]) | (x[i] & z[i]) | (y[i] & z[i]);
				head(m);
			}
			s->copy = (uint8_t)(s->copy == 2u ? 0 : s->copy + 1u);
		}
	} else if (k == 4u && n < 4u) {                      // a part of the text
		word(s->coming + 5u * n, s->data + 1, 5);
		for (unsigned i = 0; i < 5u; i++)
			s->coming[5u * n + i] = s->data[1u + i] > ' ' && s->data[1u + i] < 0x7Fu ? (char)s->data[1u + i] : ' ';
		if (n == 3u) {
			for (unsigned i = 0; i < 20u; i++)
				s->text[i] = s->coming[i] ? s->coming[i] : ' ';
			s->text[20] = 0;
		}
	}
}

// where a voice frame's bits go: the word (of four: 24 bits of Golay code, 23, 11 and 14 plain) times 32, and the bit in it
static const uint8_t TO[72] = {
	0x0A, 0x16, 0x6B, 0x49, 0x2A, 0x36, 0x0B, 0x17, 0x28, 0x34, 0x09, 0x15, 0x6A, 0x48, 0x29, 0x35, 0x68, 0x46,
	0x27, 0x33, 0x08, 0x14, 0x69, 0x47, 0x06, 0x12, 0x67, 0x45, 0x26, 0x32, 0x07, 0x13, 0x24, 0x30, 0x05, 0x11,
	0x66, 0x44, 0x25, 0x31, 0x64, 0x42, 0x23, 0x2F, 0x04, 0x10, 0x65, 0x43, 0x02, 0x0E, 0x63, 0x41, 0x22, 0x2E,
	0x03, 0x0F, 0x20, 0x2C, 0x01, 0x0D, 0x62, 0x40, 0x21, 0x2D, 0x60, 0x6C, 0x4A, 0x2B, 0x00, 0x0C, 0x61, 0x6D };

// The likeliest word of the Golay code (23,12) with its parity bit below it, if parity; as amend.c in DMR. prior: the first word, whose upper six
// bits are the pitch's and the next four the loudness'
static uint32_t golay_soft(const int8_t v[24], bool parity, bool prior)
{
	static const uint8_t PITCH[4] = { 0, 21, 32, 41 }, LOUD[6] = { 0, 12, 20, 25, 31, 37 };
	uint32_t row[12], w = 0, pick = 0;
	int best = -30000;

	for (unsigned i = 0; i < 12u; i++) {
		uint32_t r = 1u << (i + 11u);
		for (int k = (int)i + 11; k >= 11; k--)
			if (r >> k & 1u)
				r ^= 0xC75u << (k - 11);
		r |= 1u << (i + 11u);
		row[i] = r << 1 | (parity ? (uint32_t)(__builtin_popcount(r) & 1) : 0u);
	}
	for (unsigned t = 0; t < 4u; t++) {
		int16_t *p = s->tab + 64u * t;
		p[0] = 0;
		for (unsigned i = 0; i < 6u; i++)
			for (unsigned k = 0; k < 1u << i; k++)
				p[k + (1u << i)] = (int16_t)(p[k] + v[6u * t + i]);
	}
	if (prior && s->vlast.pitch < 126u) {                // what speech does from one frame to the next, as likely as it is
		int sd = 40 + s->vlast.wrong, k = 8 * sd * sd;
		for (int i = 0; i < 64; i++) {
			int d = (i >> 1) - (s->vlast.pitch >> 2), l = (i >> 2) - s->vlast.loud;
			d = d < 0 ? -d : d;
			l = l < 0 ? -l : l;
			s->tab[192 + i] = (int16_t)(s->tab[192 + i] - PITCH[d > 3 ? 3 : d] * k / 100000);
			s->tab[128 + i] = (int16_t)(s->tab[128 + i] - LOUD[l > 5 ? 5 : l] * k / 100000);
		}
	}
	for (unsigned n = 1;; n++) {
		int sum = s->tab[w & 63u] + s->tab[64u + (w >> 6 & 63u)] + s->tab[128u + (w >> 12 & 63u)] + s->tab[192u + (w >> 18)];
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

static bool voice(void)                                  // false: no more than noise
{
	int8_t f[4][24] = { { 0 } };
	uint8_t b[DV_VB] = { 0 };
	uint32_t w[2], r;
	int ones = 0, sd, scale;

	for (unsigned i = 0; i < 72u; i++) {
		int x = s->v[i];
		f[TO[i] >> 5][TO[i] & 31u] = (int8_t)(x > 32 ? 32 : x < -32 ? -32 : x);
	}
	w[0] = golay_soft(f[0], true, true);
	r = 16u * (w[0] >> 12);                              // the second word was mixed with bits made from the first one's
	for (unsigned j = 23; j-- > 0u;) {
		r = (r * 173u + 13849u) & 0xFFFFu;
		if (r >> 15)
			f[1][j] = (int8_t)-f[1][j];
	}
	for (unsigned j = 23; j; j--)
		f[1][j] = f[1][j - 1u];
	f[1][0] = 0;
	w[1] = golay_soft(f[1], false, false) >> 1;
	for (unsigned j = 0; j < 24u; j++)
		ones += (f[0][j] > 0) != (int)(w[0] >> j & 1u);
	for (unsigned j = 1; j < 24u; j++)
		ones += (f[1][j] > 0) != (int)(w[1] >> (j - 1u) & 1u);
	ones = ones * 500 / 47;
	ones = ones > 100 ? 100 : ones;
	s->vlast.wrong = (uint8_t)(s->vlast.pitch == 255u && !s->vlast.wrong ? ones : (s->vlast.wrong * 7 + ones + 4) / 8);
	gDv.wrong = s->vlast.wrong / 2u;
	sd = 40 + s->vlast.wrong;
	scale = 256 * 10000 * 10 / (48 * sd * sd);
	{                                                    // the pitch's lowest bit has no protection: one step is all it is worth
		unsigned p = w[0] >> 18 << 1;
		int x = f[3][0];
		if (s->vlast.pitch < 126u) {
			int d0 = (int)p - s->vlast.pitch, d1 = d0 + 1;
			x += PITCH_COST * ((d0 < 0 ? -d0 : d0) - (d1 < 0 ? -d1 : d1));
		}
		s->vlast.pitch = (uint8_t)(p | (x > 0));
		f[3][0] = x > 0 ? 32 : -32;
	}
	s->vlast.loud = (uint8_t)(w[0] >> 14 & 15u);
	for (unsigned i = 0; i < 49u; i++) {
		int x = i < 24u ? 0 : i < 35u ? f[2][34u - i] : f[3][48u - i];
		dv_put(b, i, i < 12u ? (int)(w[0] >> (23u - i) & 1u) : i < 24u ? (int)(w[1] >> (34u - i) & 1u) : x > 0);
		if (i < 24u)
			continue;
		x = x * scale / 256;
		x = x > 7 ? 7 : x < -7 ? -7 : x;
		b[8u + ((i - 24u) >> 1)] |= (uint8_t)((x & 15) << (i & 1u ? 0 : 4));
	}
	s->proven = s->proven || (++s->frames > 3u && s->vlast.wrong < VOICE);
	if (s->vlast.wrong > NOISY || !s->proven)
		return false;
	gDv.voice++;
	DV_Voice(b);
	return true;
}

static bool over(void)                                   // the end's mark, in a voice frame's place: 16 times 1 0, then these
{
	static const uint16_t MARK = 0x135E;
	int sum = 0, all = 0;

	for (unsigned i = 0; i < 48u; i++) {
		int one = i < 32u ? !(i & 1u) : MARK >> (47u - i) & 1;
		sum += one ? s->v[i] : -s->v[i];
		all += s->v[i] < 0 ? -s->v[i] : s->v[i];
	}
	return sum * 10 > all * 8;
}

bool MODE_Symbol(unsigned k, int soft)
{
	unsigned at;

	if (s->kind == 1u) {
		if (k < 660u) {
			static uint8_t mix;                      // the sequence x^7 + x^4 + 1, from all ones
			if (!k)
				mix = 0x7F;
			unsigned o = (mix >> 6 ^ mix >> 3) & 1u;
			mix = (uint8_t)((mix << 1 | o) & 0x7Fu);
			s->head[k] = (int8_t)(o ? -soft : soft);
			if (k == 659u)
				header();
			return true;
		}
		k -= 660u;
	}
	at = k % 96u;
	if (at < 72u) {
		s->v[at] = (int8_t)soft;
		if (at != 71u)
			return true;
		if (over()) {
			s->call = 0;
			return false;
		}
		if (voice())
			s->quiet = 0;
		else if (++s->quiet > 15u) {                     // 0.3 s: the signal is gone, though no end was seen
			s->call = 0;
			return false;
		}
		return true;
	}
	at += k / 96u % 2u * 24u - 72u;                          // the data, two frames of it
	if (at % 8u == 0u)
		s->data[at / 8u] = 0;
	if (soft > 0)
		s->data[at / 8u] |= (uint8_t)(1u << at % 8u);
	if (at == 47u)
		slow();
	return true;
}

bool MODE_End(void)
{
	if (s->kind == 1u)
		return s->call = CALL, true;
	if (!s->alive && s->call)
		s->call--;
	return s->call != 0;
}

static char *put(char *o, const char *t) { while (*t) *o++ = *t++; *o = 0; return o; }

void MODE_Line(unsigned row, char *b)
{
	switch (row) {
	case 1: put(put(b, "FROM "), s->from); break;
	case 2: put(put(b, "TO "), s->to); break;
	case 3: put(put(b, "VIA "), s->via); break;
	case 4: put(b, s->text); break;
	}
}

bool MODE_Who(char *b)
{
	if (!s->from[0])
		return false;
	put(put(put(b, s->from), " > "), s->to);
	return true;
}
