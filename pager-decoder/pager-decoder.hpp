// POCSAG and FLEX, from the demodulated samples of an FM receiver (24 000 a second, the receive-audio wire).
//
// POCSAG: 512, 1200 or 2400 bits/s, NRZ 2-FSK, a preamble of 1010..., one 32-bit sync word (0x7CD215D8) and batches of 16
// codewords (8 frames of 2). Each codeword: a flag, 20 data bits, 10 bits of BCH(31,21) and even parity; up to 2 wrong bits are
// put right. An address word gives a capcode (18 bits, then the frame) and a function; the message words after it carry 20 bits
// each, as 4-bit figures or 7-bit letters, bit-reversed.
//
// FLEX: 1600 or 3200 symbols/s, 2 or 4 levels, a frame every 1.875 s. Sync 1 and the Frame Information Word come at 1600 bits/s
// 2-level: 64 bits of sync (16 of the rate code, 32 of 0xA6C6AAAA, 16 of its inverse), 16 bits, then the frame information. Sync 2
// is 25 ms at the frame's own rate, then 1760 ms of data: 88 interleaved words a phase, 8 to a block, each word the same
// BCH(31,21) code with the data in its low bits. Word 0 says where the address and vector fields are; each address word has its
// vector word, which names the page type and where the message is.
//
// The rates and levels of FLEX are what the sync's rate code says: 1600 2-level (phase A), 1600 4-level (A, B), 3200 2-level
// (A, C) and 3200 4-level (A, B, C, D: 6400 bits/s). The deinterleaving, the fields and the page types follow the published
// description of the protocol (Motorola's FLEX Protocol Technical Summary, as the open decoders describe it).
#ifndef PAGER_HPP
#define PAGER_HPP

#include <stdint.h>
#include <stdbool.h>

#define PAGER_RING  2048u
#define PAGER_TEXT  85                       // four rows of the screen, and the 0
#define PAGER_KEEP  8

#define PAGER_POCSAG 0
#define PAGER_FLEX   1

#define PAGER_ALPHA 0
#define PAGER_NUM   1
#define PAGER_TONE  2

typedef struct {
	uint32_t cap;                 // capcode, or the address as it came
	uint32_t at;                  // ms since the decoder was reset
	uint16_t rate;                // bits/s
	uint8_t  proto;               // PAGER_POCSAG or PAGER_FLEX
	uint8_t  kind;                // PAGER_ALPHA, PAGER_NUM or PAGER_TONE
	uint8_t  func;                // POCSAG function; 0xFF for FLEX
	uint8_t  len;
	char     text[PAGER_TEXT];
} PagerPage;

// ---- the bit clock ----
// One of these takes the discriminator's output and gives a symbol for each bit. The level is integrated over the symbol, and
// the zero crossings move the symbol's edge a little towards them (a bit clock that follows the signal, not one to lock).
struct PagerDemod {
	float    dc, env, sum;
	int32_t  pos, inc;            // in 1/65536 samples
	uint16_t n;
	int8_t   sign;
	uint8_t  levels;

	void init(uint16_t rate, uint8_t lv)
	{
		dc = env = sum = 0;
		sign = 0;
		n = 0;
		pos = 0;
		set(rate, lv);
	}
	void set(uint16_t rate, uint8_t lv)      // at a symbol's edge only
	{
		inc = (int32_t)(24000.0f * 65536.0f / (float)rate);
		levels = lv;
		pos = 0;
		sum = 0;
		n = 0;
	}
	bool step(int x, uint8_t *out)
	{
		float y = (float)x - dc, a;
		int8_t s;
		float v;

		dc += y * 0.00025f;                  // the wire's rest, a little below 0
		a = y < 0 ? -y : y;
		if (a > env)
			env += (a - env) * 0.2f;
		else
			env -= env * 0.00002f;
		s = y >= 0 ? 1 : -1;
		if (n && s != sign && a > env * 0.15f) {
			float at = (float)pos / 65536.0f, t = (float)inc / 65536.0f;
			float err = at > t * 0.5f ? at - t : at;
			if (err > 1.0f || err < -1.0f)        // a sample's worth is the detector's own delay: no correction
				pos -= (int32_t)((err > 0 ? err - 1.0f : err + 1.0f) * 0.08f * 65536.0f);
		}
		sign = s;
		sum += y;
		n++;
		pos += 65536;
		if (pos < inc)
			return false;
		v = sum / (float)n;
		pos -= inc;
		sum = 0;
		n = 0;
		if (levels == 2)
			*out = v >= 0 ? 0 : 3;
		else {
			float th = env * 0.666f;
			*out = v > th ? 0 : v >= 0 ? 1 : v > -th ? 2 : 3;
		}
		return true;
	}
};

// ---- BCH(31,21) ----
// The codeword here has its 21 information bits at 30..10 and its 10 check bits at 9..0. POCSAG's word is that shifted up
// one (its flag is bit 31 and the parity bit is bit 0); FLEX's is the same code reflected. Two wrong bits are put right.
static inline unsigned pager_popcount(uint32_t v)
{
	unsigned n = 0;

	while (v) {
		v &= v - 1u;
		n++;
	}
	return n;
}

static inline uint32_t pager_rev31(uint32_t v)
{
	uint32_t r = 0;

	for (unsigned i = 0; i < 31u; i++)
		r |= ((v >> i) & 1u) << (30u - i);
	return r;
}

static inline uint32_t pager_rev32(uint32_t v)
{
	uint32_t r = 0;

	for (unsigned i = 0; i < 32u; i++)
		r |= ((v >> i) & 1u) << (31u - i);
	return r;
}

static inline uint32_t pager_bch_syn(uint32_t cw)
{
	uint32_t r = cw;

	for (int i = 30; i >= 10; i--)
		if (r >> i & 1u)
			r ^= 0x769u << (i - 10);
	return r & 0x3FFu;
}

static inline bool pager_bch_fix(uint32_t *cw)
{
	uint32_t syn = pager_bch_syn(*cw), r = 1;
	uint16_t s[31];

	if (!syn)
		return true;
	for (unsigned i = 0; i < 31u; i++) {         // what each single wrong bit leaves
		s[i] = (uint16_t)r;
		r <<= 1;
		if (r & 0x400u)
			r ^= 0x769u;
	}
	for (unsigned i = 0; i < 31u; i++)
		if (s[i] == syn) {
			*cw ^= 1u << i;
			return true;
		}
	for (unsigned i = 0; i < 31u; i++)
		for (unsigned j = i + 1u; j < 31u; j++)
			if ((uint32_t)(s[i] ^ s[j]) == syn) {
				*cw ^= (1u << i) | (1u << j);
				return true;
			}
	return false;
}

// POCSAG's word: flag, 20 data bits, 10 check bits, parity
static inline bool pager_fix_pocsag(uint32_t *w)
{
	uint32_t cw = *w >> 1, o;

	if (!pager_bch_fix(&cw))
		return false;
	o = (cw << 1) | (*w & 1u);
	if (pager_popcount(o) & 1u) {            // the parity bit is the one wrong
		o ^= 1u;
		if (pager_popcount(o) & 1u)
			return false;
	}
	*w = o;
	return true;
}

// FLEX's word: 21 data bits low, 10 check bits, parity at 31
static inline bool pager_fix_flex(uint32_t *w)
{
	uint32_t v = *w & 0x7FFFFFFFu, cw = pager_rev31(v);

	if (!pager_bch_fix(&cw))
		return false;
	v = pager_rev31(cw);
	if (pager_popcount(v) & 1u)
		v |= 0x80000000u;
	*w = v;
	return true;
}

// ---- the text ----
static inline void pager_trim(char *t, unsigned *len)
{
	while (*len && (t[*len - 1u] == ' ' || t[*len - 1u] == 0))
		t[--*len] = 0;
	t[*len] = 0;
}

static inline unsigned pager_score(const char *t)
{
	unsigned n = 0;

	for (; *t; t++)
		if ((*t >= 'A' && *t <= 'Z') || (*t >= '0' && *t <= '9') || *t == ' ')
			n++;
	return n;
}

// A function-0 page is figures by the protocol, but some senders put letters there: the 7-bit reading then has words
static inline bool pager_looks_alpha(const char *t)
{
	unsigned letters = 0, spaces = 0, n = 0;

	for (; *t; t++, n++) {
		if (*t >= 'A' && *t <= 'Z')
			letters++;
		else if (*t == ' ')
			spaces++;
	}
	return n >= 6u && letters >= 4u && spaces >= 1u && letters * 2u >= n;
}

// POCSAG's letters: 7 bits a letter, the bits of the letter the other way round, appended over the words
static inline void pager_alpha(const uint8_t *bits, unsigned n, char *t, unsigned cap)
{
	unsigned o = 0;

	for (unsigned i = 0; i + 7u <= n && o + 1u < cap; i += 7u) {
		unsigned c = 0, lost = 0;
		for (unsigned b = 0; b < 7u; b++) {
			lost |= bits[i + b] >> 1;             // from a word that could not be put right (poc_word)
			c |= (bits[i + b] & 1u) << b;         // the letter's bits came the other way round
		}
		if (lost)
			c = '?';
		if (c < 32u || c == 127u)
			c = ' ';
		if (c >= 'a' && c <= 'z')
			c -= 32;
		t[o++] = (char)c;
	}
	t[o] = 0;
	pager_trim(t, &o);
}

// POCSAG's figures: 4 bits each, the first bit the highest
static inline void pager_numeric(const uint8_t *bits, unsigned n, char *t, unsigned cap)
{
	static const char MAP[16] = { '0', '8', '4', ' ', '2', '.', '6', ']', '1', '9', '5', '-', '3', 'U', '7', '[' };
	unsigned o = 0;

	for (unsigned i = 0; i + 4u <= n && o + 1u < cap; i += 4u) {
		unsigned v = (unsigned)bits[i] << 3 | (unsigned)bits[i + 1u] << 2 | (unsigned)bits[i + 2u] << 1 | bits[i + 3u];
		t[o++] = (bits[i] | bits[i + 1u] | bits[i + 2u] | bits[i + 3u]) & 2u ? '?' : MAP[v & 15u];
	}
	t[o] = 0;
	pager_trim(t, &o);
}

// ---- one POCSAG rate ----
struct PagerPocsag {
	PagerDemod d;
	uint32_t   sh;
	uint32_t   inv;              // the batch came the other way round (sync seen inverted)
	uint16_t   nbit;
	uint8_t    batch, widx;
	bool       active;
	uint32_t   cap;
	uint32_t   last;             // samples at the last word
	uint8_t    func, rate;
	uint8_t    lost;             // message words not read since the last good one
	uint8_t    bits[7 * (PAGER_TEXT - 1)];   // the message's bits, one to a byte, as they came; 2: in a word that was lost
	uint16_t   nbits;
};

// ---- the radio chip's own FSK modem (no wire) ----
// The chip finds a preamble and hands over the bits from there on, in bytes; which way round (bits in a byte, polarity) is not known.
// The sync word is looked for in all four ways, then the batches are read as they come. The chip's clock may gain or lose a bit
// now and then, so a batch's words may slip by up to two. (The chip's set-up, and that it must find the preamble and not the sync
// word: SP9TKN's UV-K5 firmware, which receives POCSAG with this chip. Facts only, no code of it.)
#define PCHIP_SLIP 2
struct PagerChip {
	uint8_t  state;              // 0 idle, 1 looking for the sync word, 2 in the batches, 3 the chip looks for the next batch
	uint8_t  ri, lsb, inv;
	uint8_t  wait;               // bits since the preamble ended
	uint8_t  first, miss;        // the first batch of a transmission; a sync word was not read
	uint8_t  nbytes;             // the first four of them
	uint16_t nb;
	uint32_t srm, srl;
	uint8_t  bb[72];             // a batch and its next sync word, first bit first
	uint32_t locks, good, wrong, slips, e01, e10;   // e01: the chip gave 0 for a 1
};

// ---- FLEX ----
struct PagerFlex {
	PagerDemod d;
	uint64_t   sb;
	uint32_t   fiw;
	uint32_t   words[4][88];
	uint32_t   count, dcnt;
	uint16_t   baud;             // symbols a second
	uint8_t    levels, state, pol, nfiw, toggle, cycle, frame;
	uint8_t    fiw_ok;
};

struct Pager {
	PagerPage page[PAGER_KEEP];
	uint32_t  seq, npage;
	uint32_t  syncs, bad, dropped, samples;

	volatile int16_t  ring[PAGER_RING];
	volatile uint32_t in;
	uint32_t out;

	PagerPocsag poc[3];
	PagerFlex   flex;
	PagerChip   chip;

	// ---- what the app reads ----
	unsigned pages(void) { return npage < PAGER_KEEP ? (unsigned)npage : PAGER_KEEP; }

	void init(void)
	{
		samples = 0;
		syncs = bad = 0;
		chip.locks = chip.good = chip.wrong = chip.slips = chip.e01 = chip.e10 = 0;
		reset();
		clear();
	}

	void clear(void)
	{
		for (unsigned i = 0; i < PAGER_KEEP; i++)
			page[i].len = page[i].text[0] = 0;
		npage = 0;
		seq = 0;
	}

	void reset(void)                    // another frequency: the decoders too
	{
		flex.d.init(1600, 2);
		flex.state = 0;
		flex.sb = 0;
		flex.dcnt = 0;
		for (unsigned i = 0; i < 3u; i++) {
			poc[i].d.init(i == 0u ? 512u : i == 1u ? 1200u : 2400u, 2);
			poc[i].batch = poc[i].active = false;
			poc[i].nbit = poc[i].nbits = 0;
			poc[i].sh = 0;
			poc[i].inv = 0;
			poc[i].lost = 0;
		}
		chip.state = 0;
		in = out = 0;
		dropped = 0;
		flex.pol = flex.state = flex.nfiw = flex.toggle = 0;
		flex.fiw = flex.dcnt = flex.count = 0;
		flex.sb = 0;
		flex.baud = 1600;
		flex.levels = 2;
		for (unsigned p = 0; p < 4u; p++)
			for (unsigned i = 0; i < 88u; i++)
				flex.words[p][i] = 0;
	}

	// the wire's interrupt
	void feed(const int16_t *x, unsigned n)
	{
		while (n--)
			ring[in++ & (PAGER_RING - 1u)] = *x++;
	}

	void add_page(uint32_t cap, uint8_t proto, uint8_t kind, uint16_t rate, uint8_t func, const char *text)
	{
		unsigned len = 0;

		if (npage && page[0].cap == cap && page[0].kind == kind && page[0].proto == proto) {
			bool same = true;
			for (unsigned i = 0; i < PAGER_TEXT && (page[0].text[i] || text[i]); i++)
				if (page[0].text[i] != text[i])
					same = false;
			if (same && samples - page[0].at * 24u < 48000u)
				return;                  // the same page again
		}
		for (unsigned i = PAGER_KEEP - 1u; i; i--)
			page[i] = page[i - 1u];
		page[0].cap = cap;
		page[0].at = samples / 24u;
		page[0].proto = proto;
		page[0].kind = kind;
		page[0].func = func;
		page[0].rate = rate;
		while (text[len] && len + 1u < PAGER_TEXT) {
			page[0].text[len] = text[len];
			len++;
		}
		page[0].text[len] = 0;
		page[0].len = (uint8_t)len;
		seq++;
		if (npage < PAGER_KEEP)
			npage++;
	}

	// ---- POCSAG ----
	static bool poc_sync(uint32_t s, uint32_t *inv)  // either polarity, up to 3 bits wrong
	{
		if (pager_popcount(s ^ 0x7CD215D8u) <= 3u) {
			*inv = 0;
			return true;
		}
		if (pager_popcount(s ^ ~0x7CD215D8u) <= 3u) {
			*inv = 0xFFFFFFFFu;
			return true;
		}
		return false;
	}

	void poc_bit(PagerPocsag &r, unsigned ri, uint8_t sym)
	{
		uint8_t bit = sym < 2u ? 1u : 0u;
		uint32_t w, inv;

		r.sh = (r.sh << 1) | bit;
		if (r.nbit < 32u)
			r.nbit++;
		if (!r.batch) {
			if (r.nbit == 32u && poc_sync(r.sh, &inv)) {
				syncs++;
				r.batch = 1;
				r.widx = 0;
				r.nbit = 0;
				r.inv = inv;
				r.last = samples;
			}
			return;
		}
		if (r.nbit < 32u)
			return;
		r.nbit = 0;
		if (r.widx == 16u) {                 // the sync word before the next batch
			if (poc_sync(r.sh, &inv)) {
				r.widx = 0;
				r.inv = inv;
				r.last = samples;
				return;
			}
			r.batch = 0;                     // out of step: look for a sync word again
			if (poc_sync(r.sh, &inv)) {
				r.batch = 1;
				r.widx = 0;
				r.inv = inv;
				syncs++;
			}
			return;
		}
		w = r.sh ^ r.inv;
		if (pager_fix_pocsag(&w))
			poc_word(r, ri, w);
		else
			poc_lost(r);
		r.widx++;
		r.last = samples;
	}

	void poc_lost(PagerPocsag &r)                // its letters are said as ?, so that the ones after it stay in step
	{
		bad++;
		if (r.active && r.lost < 255u)
			r.lost++;
	}

	static void poc_push(PagerPocsag &r, uint8_t v)
	{
		if (r.nbits < sizeof r.bits)
			r.bits[r.nbits++] = v;
	}

	void poc_word(PagerPocsag &r, unsigned ri, uint32_t w)
	{
		uint32_t data = (w >> 11) & 0xFFFFFu;

		if (w == 0x7A89C197u) {              // idle
			poc_end(r);
			return;
		}
		if (w & 0x80000000u) {               // a message word
			if (!r.active)
				return;
			for (; r.lost; r.lost--)
				for (unsigned k = 0; k < 20u; k++)
					poc_push(r, 2);
			for (int k = 19; k >= 0; k--)
				poc_push(r, (uint8_t)((data >> k) & 1u));
			return;
		}
		poc_end(r);
		r.cap = ((data >> 2) << 3) | (r.widx >> 1);
		r.func = (uint8_t)(data & 3u);
		r.rate = (uint8_t)ri;
		r.active = true;
		r.nbits = 0;
		r.lost = 0;
	}

	// ---- the chip's modem ----
	void chip_start(unsigned ri)                 // it found a preamble
	{
		PagerChip &c = chip;

		c.state = 1;
		c.ri = (uint8_t)ri;
		c.srm = c.srl = 0;
		c.wait = 0;
		c.nbytes = c.nb = 0;
		c.first = 1;
		c.miss = 0;
	}

	void chip_resume(void)                       // it found the sync word of the next batch (its packets are 256 bytes)
	{
		chip.state = 2;
		chip.nb = 0;
	}

	// the sync word as the chip will hand it over in this transmission
	uint32_t chip_word(void)
	{
		uint32_t w = 0x7CD215D8u;

		if (chip.lsb) {                          // the bits of each byte the other way round
			w = pager_rev32(w);
			w = w << 24 | (w << 8 & 0xFF0000u) | (w >> 8 & 0xFF00u) | w >> 24;
		}
		return chip.inv ? ~w : w;
	}

	// a byte from the chip; false: the transmission is over, or it was none
	bool chip_byte(uint8_t by)
	{
		PagerChip &c = chip;

		for (unsigned i = 0; i < 8u && (c.state == 1u || c.state == 2u); i++) {
			unsigned m = by >> (7u - i) & 1u, l = by >> i & 1u;
			if (c.state == 1u)
				chip_look(m, l);
			else
				chip_bit((c.lsb ? l : m) ^ c.inv);
		}
		if (c.nbytes < 4u)
			c.nbytes++;
		return c.state != 0u;
	}

	void chip_look(unsigned m, unsigned l)
	{
		PagerChip &c = chip;

		c.srm = c.srm << 1 | m;
		c.srl = c.srl << 1 | l;
		for (unsigned v = 0; v < 2u; v++) {
			unsigned d = pager_popcount((v ? c.srl : c.srm) ^ 0x7CD215D8u);
			if (d <= 3u || d >= 29u) {
				c.lsb = (uint8_t)v;
				c.inv = d >= 29u;
				c.state = 2;
				c.nb = 0;
				c.locks++;
				syncs++;
				return;
			}
		}
		// 1010... goes on, a wrong bit here and there; when it is over, the sync word has to come at once
		if (pager_popcount((c.srm ^ c.srm >> 1) & 0x7FFFFFFFu) >= 22u || c.nbytes < 4u)
			c.wait = 0;
		else if (++c.wait > 44u)
			c.state = 0;
	}

	uint32_t chip_at(int at)                     // 32 bits of the batch from bit at on
	{
		uint32_t w = 0;

		for (int i = at; i < at + 32; i++)
			w = w << 1 | (i >= 0 && i < (int)chip.nb ? chip.bb[i >> 3] >> (7 - (i & 7)) & 1u : 0u);
		return w;
	}

	static int chip_fix(uint32_t *w)             // how many bits were wrong; 3: more than can be put right
	{
		uint32_t was = *w;

		if (!pager_fix_pocsag(w) || pager_popcount(was ^ *w) > 2u) {
			*w = was;
			return 3;
		}
		return (int)pager_popcount(was ^ *w);
	}

	void chip_bit(unsigned b)
	{
		PagerChip &c = chip;

		if (b)
			c.bb[c.nb >> 3] |= (uint8_t)(0x80u >> (c.nb & 7u));
		else
			c.bb[c.nb >> 3] &= (uint8_t)~(0x80u >> (c.nb & 7u));
		if (++c.nb < 512u + 32u + 2u * PCHIP_SLIP)
			return;
		int off = chip_batch(16);
		if (off == -99) {                        // noise
			chip_over();
			return;
		}
		// the sync word before the next batch, where the last words were or up to two bits beside it
		static const int8_t TRY[5] = { 0, 1, -1, 2, -2 };
		int next = -1;
		for (unsigned limit = 1; limit <= 3u && next < 0; limit += 2u)
			for (unsigned k = 0; k < 5u && next < 0; k++)
				if (pager_popcount(chip_at(512 + off + TRY[k]) ^ 0x7CD215D8u) <= limit)
					next = 512 + off + TRY[k];
		if (next >= 0) {
			c.miss = 0;
		} else if (!c.miss) {                    // not read: one batch more, which must be a good one (a fade over the sync word)
			c.miss = 1;
			next = 512 + off;
		} else {
			chip_over();
			return;
		}
		next += 32;
		uint16_t rest = (uint16_t)((int)c.nb > next ? (int)c.nb - next : 0);
		uint32_t w = chip_at(next);
		c.nb = rest;
		for (unsigned i = 0; i < 4u; i++)
			c.bb[i] = (uint8_t)(w >> (24u - 8u * i));
	}

	// The first n words of the batch. How far they had slipped at the end, or -99: this is noise, nothing taken from it.
	int chip_batch(unsigned n)
	{
		PagerChip &c = chip;
		PagerPocsag &r = poc[c.ri];
		enum { W = 2 * PCHIP_SLIP + 1 };
		static const uint8_t COST[4] = { 0, 1, 3, 5 };
		uint32_t w[16];
		uint8_t  e[16], from[16][W];
		int8_t   at[16];
		unsigned sum[W], slips = 0, best = 0;

		// A quarter of all wrong places passes for a word with two wrong bits, so no word is judged alone: the way through the batch
		// that costs least, where a bit gained or lost costs as much as a bad word.
		for (unsigned k = 0; k < W; k++)
			sum[k] = k == PCHIP_SLIP ? 0u : 4u;
		for (unsigned i = 0; i < n; i++) {
			unsigned now[W];
			for (unsigned k = 0; k < W; k++) {
				uint32_t v = chip_at((int)(32u * i + k) - PCHIP_SLIP);
				unsigned f = k;
				for (unsigned m = 0; m < W; m++)
					if (sum[m] + (m == k ? 0u : 4u) < sum[f] + (f == k ? 0u : 4u))
						f = m;
				from[i][k] = (uint8_t)f;
				now[k] = sum[f] + (f == k ? 0u : 4u) + COST[chip_fix(&v)];
			}
			for (unsigned k = 0; k < W; k++)
				sum[k] = now[k];
		}
		if (n == 16u && c.nb >= 512u + 32u + 2u * PCHIP_SLIP)   // the next sync word, if there is one, says the same
			for (unsigned k = 0; k < W; k++) {
				unsigned d = pager_popcount(chip_at((int)(512u + k) - PCHIP_SLIP) ^ 0x7CD215D8u);
				sum[k] += d > 5u ? 5u : d;
			}
		best = PCHIP_SLIP;
		for (unsigned k = 0; k < W; k++)
			if (sum[k] < sum[best])
				best = k;
		unsigned cost = 0, k = best;
		for (unsigned i = n; i--; k = from[i][k]) {
			at[i] = (int8_t)((int)k - PCHIP_SLIP);
			slips += from[i][k] != k;
			w[i] = chip_at((int)(32u * i) + at[i]);
			e[i] = (uint8_t)chip_fix(&w[i]);
			cost += COST[e[i]];
		}
		if ((c.first || c.miss) && cost > n * (n < 8u ? 2u : 3u))
			return -99;
		unsigned most = cost > n * 2u ? 2u : 3u; // mostly noise (a fade): only the words nearly right count
		c.first = 0;
		c.slips += slips;
		r.batch = 0;
		for (unsigned i = 0; i < n; i++) {
			r.widx = (uint8_t)i;
			if (e[i] < most) {
				uint32_t d = e[i] ? w[i] ^ chip_at((int)(32u * i) + at[i]) : 0u;
				if (!slips)                      // which way the wrong bits went, as the chip gave them: its threshold is off
					for (unsigned k = 0; d && k < 32u; k++)
						if (d >> k & 1u)
							((w[i] >> k & 1u) ^ c.inv ? c.e01 : c.e10)++;
				c.good++;
				if (e[i] == 2u && pager_popcount(chip_at((int)(32u * i) + at[i]) ^ 0x7A89C197u) <= 5u)
					w[i] = 0x7A89C197u;                  // more likely an idle word with a few bits wrong
				poc_word(r, c.ri, w[i]);
			} else {
				c.wrong++;
				poc_lost(r);
			}
		}
		r.last = samples;
		return (int)best - PCHIP_SLIP;
	}

	void chip_break(void)                        // the chip's packet is over, the transmission is not: the rest of this batch is lost
	{
		PagerChip &c = chip;
		unsigned n = c.nb / 32u > 16u ? 16u : c.nb / 32u;

		if (c.state != 2u)
			return;
		if (n && c.nb < 512u + 32u && chip_batch(n) == -99) {
			c.state = 0;
			return;
		}
		if (c.nb < 512u)
			for (; n < 16u; n++)
				poc_lost(poc[c.ri]);
		c.state = 3;
		c.nb = 0;
	}

	void chip_over(void)                         // the transmission is over: what there is of the last batch, then the page
	{
		PagerChip &c = chip;

		if (c.state == 2u && c.nb >= 32u && c.nb < 512u + 32u)
			(void)chip_batch(c.nb / 32u > 16u ? 16u : c.nb / 32u);
		if (c.state >= 2u)
			poc_end(poc[c.ri]);
		c.state = 0;
	}

	void poc_end(PagerPocsag &r)
	{
		char a[PAGER_TEXT], n[PAGER_TEXT];
		static const uint16_t RATE[3] = { 512, 1200, 2400 };
		unsigned len;

		if (!r.active)
			return;
		r.active = false;
		len = r.nbits;
		if (!len) {
			add_page(r.cap, PAGER_POCSAG, PAGER_TONE, RATE[r.rate], r.func, "");
			return;
		}
		pager_alpha(r.bits, len, a, sizeof a);
		pager_numeric(r.bits, len, n, sizeof n);
		if (r.func == 0u && !pager_looks_alpha(a))  // 0 is figures, but some senders put letters there
			add_page(r.cap, PAGER_POCSAG, PAGER_NUM, RATE[r.rate], r.func, n);
		else
			add_page(r.cap, PAGER_POCSAG, PAGER_ALPHA, RATE[r.rate], r.func, a);
	}

	// ---- FLEX ----
	static uint16_t flex_sync(uint64_t b)
	{
		uint32_t marker = (uint32_t)((b >> 16) & 0xFFFFFFFFu);
		uint16_t hi = (uint16_t)(b >> 48);
		uint16_t lo = (uint16_t)~b;

		if (pager_popcount(marker ^ 0xA6C6AAAAu) < 4u && pager_popcount((uint32_t)(lo ^ hi)) < 4u)
			return hi;
		return 0;
	}

	static bool flex_mode(uint16_t code, uint16_t *baud, uint8_t *levels)
	{
		static const struct { uint16_t code, baud; uint8_t levels; } M[5] = {
			{ 0x870C, 1600, 2 }, { 0xB068, 1600, 4 }, { 0x7B18, 3200, 2 }, { 0xDEA0, 3200, 4 }, { 0x4C7C, 3200, 4 }
		};

		for (unsigned i = 0; i < 5u; i++)
			if (pager_popcount((uint32_t)(code ^ M[i].code)) < 4u) {
				*baud = M[i].baud;
				*levels = M[i].levels;
				return true;
			}
		*baud = 1600;
		*levels = 2;
		return false;
	}

	void flex_fiw(void)
	{
		uint32_t w = flex.fiw, s;

		if (!pager_fix_flex(&w))
			return;
		w &= 0x1FFFFFu;
		s = (w & 0xFu) + ((w >> 4) & 0xFu) + ((w >> 8) & 0xFu) + ((w >> 12) & 0xFu) + ((w >> 16) & 0xFu) + ((w >> 20) & 1u);
		if ((s & 0xFu) != 0xFu)
			return;                      // the frame information word's own checksum
		flex.cycle = (uint8_t)((w >> 4) & 0xFu);
		flex.frame = (uint8_t)((w >> 8) & 0x7Fu);
		flex.state = 2;
		flex.count = 0;
		flex.d.set(flex.baud, flex.levels);
	}

	void flex_data(uint8_t sym)
	{
		uint8_t a = sym > 1u ? 0u : 1u;
		uint8_t b = (sym == 1u || sym == 2u) ? 1u : 0u;
		uint32_t idx = ((flex.dcnt >> 5) & 0xFFF8u) | (flex.dcnt & 7u);

		if (flex.baud == 1600u)
			flex.toggle = 0;
		if (idx < 88u) {
			if (!flex.toggle) {
				flex.words[0][idx] = (flex.words[0][idx] >> 1) | ((uint32_t)a << 31);
				flex.words[1][idx] = (flex.words[1][idx] >> 1) | ((uint32_t)b << 31);
				flex.toggle = 1;
			} else {
				flex.words[2][idx] = (flex.words[2][idx] >> 1) | ((uint32_t)a << 31);
				flex.words[3][idx] = (flex.words[3][idx] >> 1) | ((uint32_t)b << 31);
				flex.toggle = 0;
			}
		}
		if (flex.baud == 1600u || !flex.toggle)
			flex.dcnt++;
	}

	void flex_sym(uint8_t sym)
	{
		uint8_t s = flex.pol ? (uint8_t)(3u - sym) : sym;
		uint16_t code;

		switch (flex.state) {
		case 0:
			flex.sb = (flex.sb << 1) | (sym < 2u ? 1u : 0u);
			code = flex_sync(flex.sb);
			flex.pol = 0;
			if (!code) {
				code = flex_sync(~flex.sb);
				flex.pol = code ? 1 : 0;
			}
			if (code) {
				uint16_t baud;
				uint8_t levels;
				if (!flex_mode(code, &baud, &levels)) {
					flex.pol = 0;
					return;
				}
				flex.baud = baud;
				flex.levels = levels;
				syncs++;
				flex.state = 1;
				flex.nfiw = 0;
				flex.fiw = 0;
			}
			break;
		case 1:
			if (flex.nfiw >= 16u)
				flex.fiw |= (uint32_t)(s < 2u ? 1u : 0u) << (flex.nfiw - 16u);
			flex.nfiw++;
			if (flex.nfiw == 48u) {
				flex.state = 0;
				flex_fiw();
				if (flex.state != 2u)
					flex.pol = 0;
			}
			break;
		case 2:
			if (++flex.count >= (uint32_t)flex.baud * 25u / 1000u) {
				for (unsigned p = 0; p < 4u; p++)
					for (unsigned i = 0; i < 88u; i++)
						flex.words[p][i] = 0;
				flex.dcnt = 0;
				flex.toggle = 0;
				flex.count = 0;
				flex.state = 3;
			}
			break;
		default:
			flex_data(s);
			if (++flex.count >= (uint32_t)flex.baud * 1760u / 1000u) {
				flex_frame();
				flex.state = 0;
				flex.d.set(1600, 2);
			}
			break;
		}
	}

	void flex_frame(void)
	{
		if (flex.baud == 1600u)
			flex_phase(flex.words[0]);
		else {
			flex_phase(flex.words[0]);
			if (flex.levels == 4u)
				flex_phase(flex.words[1]);
			flex_phase(flex.words[2]);
			if (flex.levels == 4u)
				flex_phase(flex.words[3]);
		}
	}

	void flex_phase(uint32_t *ph)
	{
		uint32_t biw;
		unsigned vo, ao, rate = (unsigned)flex.baud * (flex.levels == 4u ? 2u : 1u);

		for (unsigned i = 0; i < 88u; i++) {
			uint32_t w = ph[i];
			if (!pager_fix_flex(&w)) {
				ph[i] = 0xFFFFFFFFu;
				bad++;
				continue;
			}
			ph[i] = w & 0x1FFFFFu;
		}
		biw = ph[0];
		if (biw == 0 || biw == 0x1FFFFFu || biw == 0xFFFFFFFFu)
			return;                      // nothing in this phase
		vo = (biw >> 10) & 0x3Fu;
		ao = ((biw >> 8) & 3u) + 1u;
		if (vo < ao || vo + (vo - ao) >= 88u)
			return;
		for (unsigned i = ao; i < vo; i++) {
			uint32_t aw = ph[i], viw, cap;
			unsigned j, mw1, len, mw2;
			uint8_t type;

			if (aw == 0 || aw == 0x1FFFFFu || aw == 0xFFFFFFFFu)
				continue;
			j = vo + i - ao;
			viw = ph[j];
			if (viw == 0xFFFFFFFFu)
				continue;
			type = (uint8_t)((viw >> 4) & 7u);
			mw1 = (viw >> 7) & 0x7Fu;
			len = (viw >> 14) & 0x7Fu;
			cap = aw > 0x8000u ? aw - 0x8000u : aw;
			if (type == 2u) {
				add_page(cap, PAGER_FLEX, PAGER_TONE, (uint16_t)rate, 0xFF, "");
				continue;
			}
			if (!len || mw1 >= 88u)
				continue;
			mw2 = mw1 + len - 1u;
			if (mw2 >= 88u)
				continue;
			if (type == 5u || type == 6u)
				flex_alpha(ph, mw1, mw2, cap, (uint16_t)rate);
			else if (type == 3u || type == 4u || type == 7u)
				flex_num(ph, mw1, mw2, cap, (uint16_t)rate);
		}
	}

	void flex_alpha(uint32_t *ph, unsigned mw1, unsigned mw2, uint32_t cap, uint16_t rate)
	{
		char t[PAGER_TEXT];
		unsigned o = 0, i;
		uint32_t w0 = ph[mw1];
		uint8_t frag = (uint8_t)((w0 >> 11) & 3u), cont = (uint8_t)((w0 >> 10) & 1u);
		bool skip = !(frag == 3u && !cont), done = false;

		for (i = mw1; i <= mw2 && !done; i++) {
			uint32_t w = ph[i];
			if (w == 0xFFFFFFFFu)
				return;                  // a word the code could not put right
			for (unsigned k = 0; k < 3u; k++) {
				uint8_t c;
				if (i == mw1 && !k && skip)
					continue;
				c = (uint8_t)((w >> (7u * k)) & 0x7Fu);
				if (c == 3u) {
					done = true;
					break;
				}
				if (c < 32u)
					c = ' ';
				if (c >= 'a' && c <= 'z')
					c -= 32;
				if (o + 1u < sizeof t)
					t[o++] = (char)c;
			}
		}
		t[o] = 0;
		pager_trim(t, &o);
		if (o)
			add_page(cap, PAGER_FLEX, PAGER_ALPHA, rate, 0xFF, t);
	}

	void flex_num(uint32_t *ph, unsigned mw1, unsigned mw2, uint32_t cap, uint16_t rate)
	{
		static const char MAP[16] = { '0', '1', '2', '3', '4', '5', '6', '7', '8', '9', ' ', 'U', ' ', '-', ']', '[' };
		char t[PAGER_TEXT];
		unsigned o = 0, skip = 2u, nb = 0, val = 0;

		for (unsigned i = mw1; i <= mw2 && o + 1u < sizeof t; i++) {
			uint32_t w = ph[i];
			if (w == 0xFFFFFFFFu)
				return;
			for (unsigned k = 0; k < 21u && o + 1u < sizeof t; k++) {
				if (skip) {
					skip--;
					continue;
				}
				val |= ((w >> k) & 1u) << nb;
				if (++nb == 4u) {
					t[o++] = MAP[val & 15u];
					nb = val = 0;
				}
			}
		}
		t[o] = 0;
		while (o > 1u && t[o - 1u] == '0')   // the rest of the words is padding
			t[--o] = 0;
		pager_trim(t, &o);
		if (o)
			add_page(cap, PAGER_FLEX, PAGER_NUM, rate, 0xFF, t);
	}

	// ---- the main loop ----
	void advance(uint32_t n)                     // a clock for the chip's modem: no wire's samples then
	{
		samples += n;
		expire();
	}

	void expire(void)
	{
		for (unsigned i = 0; i < 3u; i++)
			if (poc[i].active && !(chip.state && chip.ri == i) && samples - poc[i].last > 48000u)
				poc_end(poc[i]);
	}

	void poll(bool poc_on = true, bool flex_on = true, uint32_t max = 512u)
	{
		uint8_t sym;
		uint32_t n = in - out;

		if (n > PAGER_RING) {
			dropped += n - PAGER_RING;
			out = in - PAGER_RING;
			n = PAGER_RING;
		}
		if (max && n > max) {
			dropped += n - max;
			out = in - max;
			n = max;
		}
		for (uint32_t k = 0; k < n; k++) {
			int16_t v = ring[out++ & (PAGER_RING - 1u)];
			samples++;
			if (poc_on)
				for (unsigned i = 0; i < 3u; i++)
					if (poc[i].d.step(v, &sym))
						poc_bit(poc[i], i, sym);
			if (flex_on && flex.d.step(v, &sym))
				flex_sym(sym);
		}
		expire();
	}
};

#endif
