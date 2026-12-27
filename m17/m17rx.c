// M17: what the 184 symbols after a sync say. The facts are from the M17 specification (2.0); this is written anew from them.
//   every frame 40 ms: a sync of 8 symbols, 368 bits: mixed with a fixed sequence, interleaved, a convolutional code (K=5) with some bits left out
//   call setup  240 bits: whom, who (48 bits each, base 40), the kind, 112 bits more, a CRC
//   stream      a sixth of the same setup, for whoever came later (Golay), then a frame's number (its top bit: the last) and 128 bits: two frames
//               of Codec 2 at 3200 bit/s, or one at 1600 and data
#include "dv.h"

const DvKind_t DV_KIND[DV_KINDS] = {
	{ { 3, -3, 3, -3, 3, -3, 3, -3, 3, 3, 3, 3, -3, -3, 3, -3 }, 16, 1, 184, 0.80f },   // a call's setup, the preamble before it
	{ { -3, -3, -3, -3, 3, 3, -3, 3 }, 8, 1, 184, 0.90f },                              // a stream's frame
	{ { 3, 3, 3, 3, 3, 3, -3, 3, 3, 3, 3, 3, 3, 3, -3, 3 }, 16, DV_NONE, 0, 0.85f },    // the end
	{ { 3, 3, 3, 3, -3, -3, 3, -3 }, 8, 1, 184, 0.93f },                                // a call's setup, the preamble not heard
};
#define CALL 12u                                 // frames that cannot be read which a call lives through (0.5 s)
#define GOOD 170u                                // the way through the code no further off than this (noise: 180 to 300),
#define SURE 110u                                // and to begin a call with

typedef struct {
	int8_t   y[184];
	uint8_t  sym[488];
	uint16_t room[244];
	uint8_t  kind, call, got, last, type;        // got: which sixths of the setup are known
	bool     alive, known, ends;
	uint8_t  part[30], to[6], from[6];
} M17_t;
_Static_assert(sizeof(M17_t) <= MODE_ROOM, "MODE_ROOM too small");
static M17_t *s;

void MODE_Reset(void *room) { s = room; }
bool MODE_Call(void) { return s->call != 0; }
bool MODE_Symbol(unsigned k, int soft) { s->y[k] = (int8_t)soft; return true; }

void MODE_Begin(unsigned kind, float r)
{
	s->kind = (uint8_t)kind;
	s->alive = r > DV_ALIVE;
	if (kind == 2u)
		s->call = 0;
	if (kind == 0u || kind == 3u)
		s->got = 0;
}

// the 368 bits as sure as they are, 0 to 16, in the order they were coded in: into the last ones of sym
static void bits(uint8_t *b)
{
	static const uint8_t MIX[46] = {
		0xD6, 0xB5, 0xE2, 0x30, 0x82, 0xFF, 0x84, 0x62, 0xBA, 0x4E, 0x96, 0x90, 0xD8, 0x98, 0xDD, 0x5D, 0x0C, 0xC8, 0x52, 0x43, 0x91, 0x1D, 0xF8,
		0x6E, 0x68, 0x2F, 0x35, 0xDA, 0x14, 0xEA, 0xCD, 0x76, 0x19, 0x8D, 0xD5, 0x80, 0xD1, 0x33, 0x87, 0x13, 0x57, 0x18, 0x2D, 0x29, 0x78, 0xC3 };

	for (unsigned i = 0; i < 368u; i++) {
		int y = s->y[i >> 1], x = i & 1u ? dv_lo(y) : dv_hi(y);
		b[(45u * i + 92u * i * i) % 368u] = dv_sure(dv_bit(MIX, i) ? -x : x);
	}
}

static bool crc_ok(const uint8_t *b)                     // the setup's 30 bytes: x^16 + 0x5935, from all ones
{
	uint32_t c = 0xFFFF;
	for (unsigned i = 0; i < 30u; i++) {
		c ^= (uint32_t)b[i] << 8;
		for (unsigned k = 0; k < 8u; k++)
			c = (c << 1 ^ (c & 0x8000u ? 0x5935u : 0u)) & 0xFFFFu;
	}
	return c == 0;
}

static bool setup(const uint8_t *b)
{
	bool same = s->known;

	if (!crc_ok(b))
		return false;
	for (unsigned i = 0; i < 6u; i++) {
		same = same && s->from[i] == b[6u + i];
		s->to[i] = b[i];
		s->from[i] = b[6u + i];
	}
	s->type = b[13];
	gDv.sealed = (b[13] >> 3 & 3u) != 0;
	if (!same)
		gDv.calls++;
	s->known = true;
	return true;
}

static void lich(const uint8_t *b)                       // 96 bits: four Golay words, 40 bits of the setup and which sixth it is
{
	uint32_t d[4];
	unsigned off, n;

	for (unsigned w = 0; w < 4u; w++) {
		uint32_t v = 0;
		for (unsigned k = 0; k < 24u; k++)
			v = v << 1 | (b[24u * w + k] > 8u);
		d[w] = FEC_Golay(v, &off) >> 12;
		if (off > 3u)
			return;
	}
	n = d[3] >> 5 & 7u;
	if (n > 5u)
		return;
	uint8_t *p = s->part + 5u * n;
	p[0] = (uint8_t)(d[0] >> 4);
	p[1] = (uint8_t)(d[0] << 4 | d[1] >> 8);
	p[2] = (uint8_t)d[1];
	p[3] = (uint8_t)(d[2] >> 4);
	p[4] = (uint8_t)(d[2] << 4 | d[3] >> 8);
	if (n == 0u && s->got == 0x3Fu)
		s->got = 0;
	s->got |= (uint8_t)(1u << n);
	if (s->got == 0x3Fu && !setup(s->part))
		s->got = (uint8_t)(1u << n);                     // of two calls: begin again
}

bool MODE_End(void)
{
	uint8_t *b = s->sym + 120, out[32];
	unsigned off, least = 0;
	bool turned = false;

	bits(b);
	if (s->kind != 1u) {                                 // the setup: of every 61 bits 46 were sent
		for (unsigned i = 0, k = 0; i < 488u; i++)
			s->sym[i] = i % 61u && i % 61u % 4u == 2u ? 8 : b[k++];
		FEC_Viterbi(s->sym, 244, out, s->room);
		if (setup(out)) {
			gDv.good++;
			s->call = CALL;
			s->got = 0;
			return out[13] & 1u;                         // no stream: a packet, not read
		}
		if (s->kind == 0u || s->call) {
			gDv.bad++;
			return s->alive;                             // the stream's frames say it again
		}
		for (unsigned i = 0; i < 184u; i++)              // the short sync upside down is a stream's: is it one?
			s->y[i] = (int8_t)-s->y[i];
		bits(b);
		turned = true;
	}
	for (unsigned i = 0, k = 96; i < 296u; i++) {        // of every 12 bits 11
		s->sym[i] = i % 12u == 11u ? 8 : b[k++];
		least += s->sym[i] < 8u ? s->sym[i] : 16u - s->sym[i];
	}
	off = FEC_Viterbi(s->sym, 148, out, s->room) - least;   // only what the code had to turn round counts
	if (off > (s->call ? GOOD : SURE)) {
		gDv.bad++;
		if (turned)
			return false;
		if (s->call)
			s->call--;
	} else {
		gDv.good++;
		if (!s->call) {                                  // come in the middle: nothing is known of it yet
			s->known = gDv.sealed = false;
			s->got = 0;
		}
		s->call = CALL;
		if (turned)
			gDvInvert = !gDvInvert;
	}
	if (!s->call)
		return false;
	bits(b);
	lich(b);
	gDv.wrong = (uint8_t)((gDv.wrong * 7u + (off > 230u ? 50u : off * 50u / 230u) + 4u) / 8u);
	if (s->known && !gDv.sealed && s->type & 4u)         // not known (yet), encrypted, or no voice in it: no sound
	for (unsigned h = 0; h < 2u; h++) {
		uint8_t v[DV_VB];
		bool half = s->type & 2u;          // voice and data: 1600 bit/s, the 40 ms made in two halves
		for (unsigned i = 0; i < 8u; i++)
			v[i] = out[2u + i + (half ? 0u : 8u * h)];
		v[8] = (uint8_t)(half ? 1u + h : 0u);
		v[9] = off <= GOOD;
		if (v[9])
			gDv.voice++;
		DV_Voice(v);
	}
	if (off <= SURE / 2u && out[0] & 0x80u) {            // the last one
		s->call = 0;
		return false;
	}
	return true;
}

static char *put(char *o, const char *t) { while (*t) *o++ = *t++; *o = 0; return o; }

static char *name(char *o, const uint8_t *b)
{
	uint64_t v = 0;

	for (unsigned i = 0; i < 6u; i++)
		v = v << 8 | b[i];
	if (v == 0xFFFFFFFFFFFFull)
		return put(o, "@ALL");
	if (v >= 262144000000000ull) {                       // 40^9: a # and eight characters
		*o++ = '#';
		v -= 262144000000000ull;
	}
	for (unsigned i = 0; v && i < 9u; i++, v /= 40u)     // the first character lowest
		*o++ = " ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-/."[v % 40u];
	*o = 0;
	return o;
}

void MODE_Line(unsigned row, char *b)
{
	static const char *const KIND[4] = { "?", "DATA", "VOICE 3200", "VOICE 1600" };

	switch (row) {
	case 1: put(put(b, "KIND "), s->known ? KIND[s->type >> 1 & 3u] : "-"); break;
	case 2: b = put(b, "FROM "); if (s->known) name(b, s->from); break;
	case 3: b = put(b, "TO "); if (s->known) name(b, s->to); break;
	case 5: if (gDv.sealed) put(b, "ENCRYPTED"); break;
	}
}

bool MODE_Who(char *b)
{
	if (!s->known)
		return false;
	b = name(b, s->from);
	if (gDv.sealed)
		put(b, " ENCRYPTED");
	else
		name(put(b, " > "), s->to);
	return true;
}
