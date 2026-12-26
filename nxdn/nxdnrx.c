#ifdef __clang__                     // the radio: the processor's float unit, not the library
#pragma clang attribute push (__attribute__((target("arch=r3"))), apply_to = function)
#endif
// NXDN48 / NXDN96 receiver. The facts are from MMDVMHost's NXDN code (GPL); this is written anew from them, nothing copied.
// 10 samples a symbol. A short low pass, then the frame sync word (10 symbols, -3 +1 -3 +3 -3 -3 +3 +3 -1 +3) by correlation gives
// the timing, a level's size and the middle; the next 182 symbols are sliced, the frame is unscrambled, then:
//   (on a radio the levels drift and the sample clock is not the sender's: the middle and the level's size follow the decided
//   symbols, the timing follows the crossings between them; in a call the next sync is looked for where it is due, a weaker one
//   is taken there, and a missing one is stepped over with the frame read where it should be)
//   LICH   8 bits, each sent followed by a 1: RF channel type, function, option, direction, parity
//   SACCH  60 bits after it: interleaved 12 x 5, punctured, rate 1/2 K=5 code (1+D3+D4, 1+D+D2+D4), 26 bits + CRC-6
//          (x^6+x^5+x^2+x+1, start 0x3F): 2 bits part number, 6 bits RAN, 18 bits of a message that takes four frames
//   CAC    300 bits after the LICH on a control channel (facts from DSD-FME, GPL): interleaved 12 x 25, two of 14 punctured,
//          the same code, 171 bits + 4 tail: 8 bits SR, a 147-bit message (type in its first byte), CRC-16 (x^16+x^12+x^5+1)
//   voice  four AMBE+2 frames of 72 bits after it, or two when the LICH says a FACCH1 took the place of the others; on trunked traffic
//          channels (RTCH) and conventional or direct ones (RDCH) alike
#include "nxdn.h"
#include "avoice.h"

void *memset(void *to, int v, __SIZE_TYPE__ n);

Nxdn_t gNxdn;
bool   gNxdnInvert;
bool   gNxdn96;

#define RING  2048u                  // samples, 85 ms: the wire brings 32 at a time, voice is made between
#define HIST  128u
#define SPS   (gNxdn96 ? 5u : 10u)

static const int8_t FSW[10] = { -3, 1, -3, 3, -3, -3, 3, 3, -1, 3 };
static const uint8_t SCRAMBLER[48] = {
	0x00, 0x00, 0x00, 0x82, 0xA0, 0x88, 0x8A, 0x00, 0xA2, 0xA8, 0x82, 0x8A, 0x82, 0x02, 0x20, 0x08, 0x8A, 0x20, 0xAA, 0xA2, 0x82, 0x08, 0x22, 0x8A,
	0xAA, 0x08, 0x28, 0x88, 0x28, 0x28, 0x00, 0x0A, 0x02, 0x82, 0x20, 0x28, 0x82, 0x2A, 0xAA, 0x20, 0x22, 0x80, 0xA8, 0x8A, 0x08, 0xA0, 0xAA, 0x02 };

typedef struct {
	volatile int16_t ring[RING];
	volatile uint32_t in;
	uint32_t out, n, b_at, sym_at, nsym;
	float    lp[5], h[HIST];
	float    best, a, m, frac, ba, bm;           // frac: the symbol's time past sym_at, in samples
	bool     on;
	int8_t   last;                       // the level decided before
	uint8_t  call, l0;                   // frames still in a call (the last SACCH good), that LICH
	bool     blind;                      // this frame was begun without its sync: a real one found meanwhile wins
	uint32_t due;                        // in a call: where the next sync's last symbol is due
	uint8_t  fr[48];
	uint8_t  l3[9], mask;
	union {
		uint16_t dec[176];           // viterbi's
		int16_t  tab[256];           // AVOICE_Mend's
	};
	int8_t   soft[192];                  // the frame's symbols, 16 a level, still scrambled
	AVoiceLast_t vlast;                  // of the voice frames before
	uint8_t  sym[352], cac[22];
} Rx_t;

_Static_assert(sizeof(Rx_t) <= NXDN_ROOM, "NXDN_ROOM too small");

static Rx_t *s;

void NXDN_Reset(void *room)
{
	s = 0;
	memset(&gNxdn, 0, sizeof gNxdn);
	if (room)
		memset(room, 0, sizeof(Rx_t));
	s = room;
}

void NXDN_Push(const int16_t *x, uint32_t n)
{
	Rx_t *p = s;

	if (!p)
		return;
	while (n--)
		p->ring[p->in++ & (RING - 1u)] = *x++;
}

static float at(uint32_t k) { return s->h[k & (HIST - 1u)]; }
static int  bit(const uint8_t *b, unsigned i) { return b[i >> 3] >> (7u - (i & 7u)) & 1; }
static void put(uint8_t *b, unsigned i, int v) { if (v) b[i >> 3] |= (uint8_t)(0x80u >> (i & 7u)); else b[i >> 3] &= (uint8_t)~(0x80u >> (i & 7u)); }

// the sync ending at sample e: how alike, squared (0..1); a level's size; the middle
static float sync_at(uint32_t e, float *a, float *m)
{
	(void)0;
	float sum = 0, sy = 0, ss = 0, cov, var;
	// the word's mean is 0.0 (sum 0: -3+1-3+3-3-3+3+3-1+3 = 0); sum of squares 74
	for (unsigned i = 0; i < 10u; i++) {
		float v = at(e - (9u - i) * SPS);
		sum += v;
		ss += v * v;
		sy += v * (float)FSW[i];
	}
	cov = sy;
	var = ss - sum * sum / 10.0f;
	*a = cov / 74.0f;
	*m = sum / 10.0f;
	if (var <= 0)
		return 0;
	return cov * cov / (var * 74.0f);
}

static int crc6_ok(const uint8_t *d)            // 26 bits, then 6 of CRC
{
	unsigned c = 0x3Fu, r = 0;

	for (unsigned i = 0; i < 26u; i++) {
		unsigned top = c >> 5 & 1u;
		c = (c << 1) & 0x3Fu;
		if ((unsigned)bit(d, i) ^ top)
			c ^= 0x27u;
	}
	for (unsigned i = 0; i < 6u; i++)
		r = r << 1 | (unsigned)bit(d, 26u + i);
	return c == r;
}

// Viterbi, K=5, 16 states (the last four bits in, newest highest), soft symbols 0 / 1 (punctured) / 2
static void viterbi(const uint8_t *sym, unsigned steps, uint8_t *out)
{
	uint16_t m[16], nm[16], *dec = s->dec;

	for (unsigned i = 0; i < 16u; i++)
		m[i] = i ? 1000u : 0u;
	for (unsigned k = 0; k < steps; k++) {
		uint16_t d = 0;
		for (unsigned ns = 0; ns < 16u; ns++) {
			unsigned in = ns >> 3, best = 0xFFFFu, pick = 0;
			for (unsigned b = 0; b < 2u; b++) {
				unsigned ps = ((ns & 7u) << 1) | b;         // d1 d2 d3 d4 of the state before
				unsigned d1 = ps >> 3 & 1u, d2 = ps >> 2 & 1u, d3 = ps >> 1 & 1u, d4 = ps & 1u;
				unsigned g1 = in ^ d3 ^ d4, g2 = in ^ d1 ^ d2 ^ d4;
				unsigned c = m[ps] + (unsigned)(sym[2u * k] > 2u * g1 ? sym[2u * k] - 2u * g1 : 2u * g1 - sym[2u * k])
				           + (unsigned)(sym[2u * k + 1u] > 2u * g2 ? sym[2u * k + 1u] - 2u * g2 : 2u * g2 - sym[2u * k + 1u]);
				if (c < best) { best = c; pick = b; }
			}
			nm[ns] = (uint16_t)(best > 60000u ? 60000u : best);
			d |= (uint16_t)(pick << ns);
		}
		dec[k] = d;
		for (unsigned i = 0; i < 16u; i++)
			m[i] = nm[i];
	}
	unsigned st = 0;                                    // the tail brings it back to 0
	for (unsigned k = steps; k-- > 0;) {
		put(out, k, (int)(st >> 3));
		st = ((st & 7u) << 1) | (dec[k] >> st & 1u);
	}
}

static bool sacch(void)                               // true: its checksum is right
{
	static const uint8_t PUNCT[12] = { 5, 11, 17, 23, 29, 35, 41, 47, 53, 59, 65, 71 };
	uint8_t sym[72], d[5] = { 0 };
	unsigned n = 0, pi = 0;

	for (unsigned i = 0; i < 60u; i++) {
		unsigned src = 36u + (i % 12u) * 5u + i / 12u;
		if (pi < 12u && n == PUNCT[pi]) {
			sym[n++] = 1;
			pi++;
		}
		sym[n++] = (uint8_t)(bit(s->fr, src) ? 2 : 0);
	}
	while (n < 72u)
		sym[n++] = 1;
	viterbi(sym, 36, d);
	if (!crc6_ok(d)) {
		gNxdn.sacch_bad++;
		return false;
	}
	gNxdn.sacch_ok++;
	unsigned sr = (unsigned)(d[0] >> 6), off = (3u - sr) * 18u;
	gNxdn.ran = d[0] & 0x3Fu;
	if (sr == 3u)
		s->mask = 0;
	for (unsigned i = 0; i < 18u; i++)
		put(s->l3, off + i, bit(d, 8u + i));
	s->mask |= (uint8_t)(1u << (3u - sr));
	if (s->mask == 0x0Fu) {
		gNxdn.msg = s->l3[0] & 0x3Fu;
		if (gNxdn.msg == 0x01u) {                        // a voice call: source and destination
			gNxdn.src = (uint16_t)(s->l3[3] << 8 | s->l3[4]);
			gNxdn.dst = (uint16_t)(s->l3[5] << 8 | s->l3[6]);
			gNxdn.cipher = (uint8_t)(s->l3[7] >> 6);
			gNxdn.calls++;
		}
		s->mask = 0;
	}
	return true;
}

static int crc16cac_ok(const uint8_t *d)          // 171 bits, the CRC last; DSD-FME's form (start 0xC3EE, then ^0xFFFF is 0)
{
	uint32_t c = 0xC3EEu;

	for (unsigned i = 0; i < 171u; i++) {
		c = ((c << 1) | (unsigned)bit(d, i)) & 0x1FFFFu;
		if (c & 0x10000u)
			c = (c & 0xFFFFu) ^ 0x1021u;
	}
	return ((c ^ 0xFFFFu) & 0xFFFFu) == 0;
}

static unsigned field(const uint8_t *m, unsigned at, unsigned n)
{
	unsigned v = 0;
	while (n--)
		v = v << 1 | (unsigned)bit(m, at++);
	return v;
}

static void cac(void)
{
	uint8_t *sym = s->sym, *d = s->cac, msg[19];
	unsigned n = 0;

	for (unsigned i = 0; i < 300u; i++) {
		if (n % 14u == 3u || n % 14u == 11u)
			sym[n++] = 1;
		sym[n++] = (uint8_t)(bit(s->fr, 36u + (i % 12u) * 25u + i / 12u) ? 2 : 0);
	}
	memset(d, 0, 22);
	viterbi(sym, 175, d);
	if (!crc16cac_ok(d)) {
		gNxdn.cac_bad++;
		return;
	}
	gNxdn.cac_ok++;
	memset(msg, 0, sizeof msg);
	for (unsigned i = 0; i < 147u; i++)
		put(msg, i, bit(d, 8u + i));
	unsigned t = msg[0] & 0x3Fu;
	gNxdn.cmsg = (uint8_t)t;
	if (t == 0x04u || t == 0x05u || t == 0x0Eu || t == 0x0Du) {   // VCALL / DCALL grants (and their copies)
		gNxdn.g_type = (uint8_t)t;
		gNxdn.g_src = (uint16_t)field(msg, 24, 16);
		gNxdn.g_dst = (uint16_t)field(msg, 40, 16);
		gNxdn.g_ch = (uint16_t)field(msg, 62, 10);
		gNxdn.grants++;
	} else if (t == 0x18u || t == 0x1Au) {                         // SITE_INFO, CCH_INFO
		gNxdn.loc = field(msg, 8, 24);
		gNxdn.cc1 = (uint16_t)field(msg, t == 0x18u ? 124u : 38u, 10);
	}
	NXDN_Cac(msg);
}

static void frame(void)
{
	uint8_t l = 0;
	unsigned ones = 0, diff;

	for (unsigned i = 0; i < 48u; i++)
		s->fr[i] ^= SCRAMBLER[i];
	for (unsigned i = 0; i < 8u; i++) {
		l = (uint8_t)(l << 1 | bit(s->fr, 20u + 2u * i));
		ones += (unsigned)bit(s->fr, 21u + 2u * i);    // each LICH bit is followed by a 1
	}
	gNxdn.last_lich = l;
	diff = (unsigned)__builtin_popcount((unsigned)(l ^ s->l0));
	if (((l >> 7 ^ l >> 6 ^ l >> 5 ^ l >> 4) & 1u) != (l & 1u) || ones < 5u) {
		if (!s->call || diff > 2u || ones < 4u) {       // in a call, near the last one: that one again
			gNxdn.lich_bad++;
			if (s->call)
				s->call--;
			return;
		}
		l = s->l0;
	}
	gNxdn.lich_ok++;
	s->l0 = l;
	switch (l >> 6) {
	case 0: s->call = 0; gNxdn.rcch++; cac(); return;                // control channel (the base sends the long CAC)
	case 1: case 3: gNxdn.rtch++; break;
	default: gNxdn.rdch++; break;
	}
	// Only a frame whose SACCH is right makes a call or keeps it going: noise after the end of a call often passes as a LICH near
	// the last one, and played on as voice. In a call up to three frames are stepped over, or taken with a bad SACCH.
	if (!s->call)
		s->vlast = (AVoiceLast_t){ 255, 0, 0 };
	if (sacch())
		s->call = 4;
	else if (s->call)
		s->call--;
	if (!s->call || (l >> 4 & 1u))                      // (UDCH and idle frames have no voice)
		return;
	unsigned opt = l >> 2 & 3u;                         // four voice frames; 1: a FACCH1 in place of the first two, 2: of the last two
	for (unsigned v = opt == 1u ? 2u : 0u; opt && v < (opt == 2u ? 2u : 4u); v++) {
		uint8_t b[AVOICE_BITS];
		int8_t y[36];
		for (unsigned i = 0; i < 36u; i++) {             // the scrambler turns a symbol over by its first bit
			unsigned k = 48u + v * 36u + i;
			y[i] = (int8_t)(bit(SCRAMBLER, 2u * k) ? -s->soft[k] : s->soft[k]);
		}
		AVOICE_Mend(y, b, s->tab, &s->vlast);
		NXDN_Voice(b);
		gNxdn.voice++;
	}
}

static float val(uint32_t k, float f) { float v = at(k); return v + f * (at(k + 1u) - v); }

static void symbol(void)
{
	float sg = gNxdnInvert ? -1.0f : 1.0f, a = s->a != 0 ? s->a : 1;
	float v = val(s->sym_at, s->frac), x = (v - s->m) / a * sg;
	unsigned d = x > 2 ? 1u : x > 0 ? 0u : x > -2 ? 2u : 3u;   // +3 01, +1 00, -1 10, -3 11
	int lv = d == 1u ? 3 : d == 0u ? 1 : d == 2u ? -1 : -3;
	float e = v - (s->m + sg * a * (float)lv);
	unsigned k = s->nsym;

	s->m += 0.03f * e;                                   // the middle and the size follow
	s->a += 0.004f * e * sg * (float)lv;
	if (s->a < 0.5f * s->ba)                             // never below half what the last sync said
		s->a = 0.5f * s->ba;
	if (lv != s->last) {                                   // a crossing: halfway between the two levels in its middle when on time
		float p = s->frac - (float)SPS * 0.5f, fl = (float)(int)p;
		if (fl > p)
			fl -= 1.0f;
		float vm = val(s->sym_at + (uint32_t)(int32_t)fl, p - fl);
		float te = (vm - (s->m + sg * a * (float)(lv + s->last) * 0.5f)) / (sg * a * (float)(lv - s->last));
		te = te > 0.5f ? 0.5f : te < -0.5f ? -0.5f : te;  // over 0: the middle is already near this level: late
		s->frac -= 0.08f * te * (float)SPS;
	}
	s->last = (int8_t)lv;
	put(s->fr, 2u * k, (int)(d >> 1));
	put(s->fr, 2u * k + 1u, (int)(d & 1u));
	s->soft[k] = (int8_t)(x > 7.0f ? 112 : x < -7.0f ? -112 : (int)(x * 16.0f));
	if (++s->nsym == 192u) {
		s->on = false;
		s->due = s->sym_at + 10u * SPS;                 // the next sync's last symbol
		s->best = 0;
		frame();
	}
}

static void begin(uint32_t end)                          // a frame whose sync ends at sample end
{
	s->on = true;
	memset(s->fr, 0, sizeof s->fr);
	for (unsigned i = 0; i < 10u; i++) {                 // the sync's own symbols
		unsigned d = FSW[i] == 3 ? 1u : FSW[i] == 1 ? 0u : FSW[i] == -1 ? 2u : 3u;
		put(s->fr, 2u * i, (int)(d >> 1));
		put(s->fr, 2u * i + 1u, (int)(d & 1u));
	}
	s->nsym = 10;
	s->last = 3;
	s->sym_at = end + SPS;
	s->best = 0;
	s->blind = false;
}

static void sample(int16_t in)
{
	float f;

	for (unsigned i = 4; i; i--)
		s->lp[i] = s->lp[i - 1u];
	s->lp[0] = (float)in;
	f = gNxdn96 ? (s->lp[0] + s->lp[1] + s->lp[2]) * (1.0f / 3.0f) : (s->lp[0] + s->lp[1] + s->lp[2] + s->lp[3] + s->lp[4]) * 0.2f;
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
		if (s->on && !s->blind)
			return;
	}
	uint32_t now = s->n - 1u, w = SPS / 2u;
	int32_t off = (int32_t)(now - s->due);
	bool near = s->call && !s->on && off >= -(int32_t)w && off <= (int32_t)w;
	float a, m, r = sync_at(now, &a, &m);
	if (gNxdnInvert)
		a = -a;
	if ((r > 0.87f || (near && r > 0.3f)) && a > 0 && r > s->best) {   // upside down is another thing: a wrong match
		s->best = r;
		s->b_at = now;
		s->ba = a;
		s->bm = m;
	}
	if (s->best > 0 && now - s->b_at >= SPS / 2u - 1u && !(near && off < (int32_t)w)) {   // past the peak (in a call: the window's end)
		gNxdn.syncs++;
		if (s->call && (int32_t)(s->b_at - s->due) >= -(int32_t)w && (int32_t)(s->b_at - s->due) <= (int32_t)w) {
			bool weak = s->best <= 0.87f;
			float da = s->a - s->ba, dm = s->m - s->bm, far = 0.4f * s->ba;
			if (!weak && (da > far || da < -far || dm > far || dm < -far)) {
				s->a = s->ba;                        // a gap in the signal took them away: this sync's own
				s->m = s->bm;
			} else {                                 // the levels followed so far are better than ten symbols'
				s->a = 0.7f * s->a + 0.3f * s->ba;
				s->m = 0.7f * s->m + 0.3f * s->bm;
			}
			begin(s->due);                           // and so is the timing
			s->blind = weak;                         // a weak one: a strong one found meanwhile wins
		} else {
			s->a = s->ba;
			s->m = s->bm;
			s->frac = 0;
			begin(s->b_at);
		}
		gNxdn.dev = s->a;
		gNxdn.mid = s->m;
		s->best = 0;
	} else if (s->call && !s->on && off == (int32_t)w) {   // in a call and no sync where it was due: read the frame there all the same
		begin(s->due);
		s->blind = true;
	}
}

void NXDN_Poll(void)
{
	if (!s)
		return;
	uint32_t to = s->in;                            // what is there now, not what comes meanwhile: a processor too slow for it
	while (s->out != to) {                          // must still come back (DMR's hung until the watchdog restarted the radio)
		if (s->in - s->out > RING) {
			gNxdn.lost += s->in - s->out - RING / 2u;
			to = s->in;
			s->out = to - RING / 2u;
			s->on = false;
		}
		sample(s->ring[s->out++ & (RING - 1u)]);
	}
}

#ifdef __clang__
#pragma clang attribute pop
#endif
