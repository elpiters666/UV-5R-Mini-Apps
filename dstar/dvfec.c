// The codes these modes share: the convolutional code of YSF and M17 (the one of NXDN), read by how sure each bit is, and the Golay code.
#include "dv.h"

unsigned FEC_Viterbi(const uint8_t *sym, unsigned steps, uint8_t *out, uint16_t *room)
{
	uint16_t m[16], nm[16];

	for (unsigned i = 0; i < 16u; i++)                  // a state: the last four bits, the newest highest
		m[i] = i ? 1000u : 0u;
	for (unsigned k = 0; k < steps; k++) {
		uint16_t d = 0;
		for (unsigned ns = 0; ns < 16u; ns++) {
			unsigned in = ns >> 3, best = 0xFFFFu, pick = 0;
			for (unsigned b = 0; b < 2u; b++) {
				unsigned ps = ((ns & 7u) << 1) | b, d1 = ps >> 3 & 1u, d2 = ps >> 2 & 1u, d3 = ps >> 1 & 1u, d4 = ps & 1u;
				unsigned g1 = in ^ d3 ^ d4, g2 = in ^ d1 ^ d2 ^ d4;
				unsigned c = m[ps] + (g1 ? 16u - sym[2u * k] : sym[2u * k]) + (g2 ? 16u - sym[2u * k + 1u] : sym[2u * k + 1u]);
				if (c < best) {
					best = c;
					pick = b;
				}
			}
			nm[ns] = (uint16_t)best;
			d |= (uint16_t)(pick << ns);
		}
		room[k] = d;
		for (unsigned i = 0; i < 16u; i++)
			m[i] = nm[i];
	}
	unsigned st = 0;                                    // the four zeros at the end bring it back to 0
	for (unsigned k = steps; k-- > 0u;) {
		dv_put(out, k, (int)(st >> 3));
		st = ((st & 7u) << 1) | (room[k] >> st & 1u);
	}
	return m[0];
}

static uint32_t golay_word(uint32_t d)                  // 12 bits, their 11 check bits (0xC75), the parity
{
	uint32_t r = d << 11;

	for (int k = 22; k >= 11; k--)
		if (r >> k & 1u)
			r ^= 0xC75u << (k - 11);
	r |= d << 11;
	return r << 1 | (uint32_t)(__builtin_popcount(r) & 1);
}

uint32_t FEC_Golay(uint32_t w, unsigned *off)
{
	uint32_t row[12], c = 0, pick = 0;
	unsigned best = 99;

	for (unsigned i = 0; i < 12u; i++)
		row[i] = golay_word(1u << i);
	for (unsigned n = 1;; n++) {                        // all 4096, one data bit changed at a time
		unsigned d = (unsigned)__builtin_popcount(c ^ w);
		if (d < best) {
			best = d;
			pick = c;
		}
		if (n == 4096u || best <= 3u)
			break;
		c ^= row[__builtin_ctz(n)];
	}
	*off = best;
	return pick;
}
