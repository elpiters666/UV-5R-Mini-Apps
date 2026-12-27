// PAGER: POCSAG (512, 1200, 2400 bits/s) and FLEX (1600, 3200, 6400 bits/s), receive only.
//
// Two ways in. POCSAG comes through the radio chip's own FSK modem (BK4819, FD6818): no wire, nothing to solder. The chip waits for the
// preamble and hands over the bits after it; pager-decoder.hpp finds the sync word and the batches in them. FLEX needs the
// receive-audio wire (PC6, pin 34; the system's sampler, WIRE_Start), and with it POCSAG can come that way too (key 1).
//
// On the radio:  MENU listens on the side's frequency (again: stops)     UP / DOWN tune (stopped: pages)
//                1 both, 2 POCSAG only, 3 FLEX only                     4 / 6 older, newer page
//                7 the chip modem's rate: 512, 1200, 2400, all in turn, kept    # clears the pages
//                EXIT stops, or leaves
// Or set MODULATION to POCSAG or FLEX and the main screen reads the pages on its frequency, saying each one in a line at the
// bottom (APP_ModeSay), as other radios show who talks.
// From the PC (radiomon `!app ...`), to try the chip's set-up on a signal:  f F  listen on F (10 Hz units)   x  stop   s  the counts
//   r 0..3  the rate   v 0..7  REG_58's gain and bits 6-7   k 0/1  the receive filters off / on   o N  N x 10 Hz beside the frequency   d  the bytes as they come
#include "app/userapp.h"
extern "C" {                                             // the chip's header has no C++ guards of its own
#include "driver/bk4819.h"
#include "driver/system.h"
#include "driver/wire.h"
#include "driver/extflash.h"
#include "app/appdata.h"
#include "app/monitor.h"
}
#include "pager-decoder.hpp"

#define APP_VERSION "0.6"
#define APP_MODES "POCSAG,FLEX"                          // MODULATION offers both (system 1.0.16): gAppModeIdx says which
#define APP_NEEDS "SYS_Feature"                          // 1.0.22

extern "C" {
void *malloc(size_t n);
void free(void *p);
}

#define CHIP_FLAGS  (BK4819_INT_FSK_SYNC | BK4819_INT_FSK_FULL | BK4819_INT_FSK_RX_DONE)
static Pager   *s_pager;
static bool     s_on, s_run, s_vmode, s_wire, s_chip, s_no_path;
static uint32_t s_freq, s_next, s_seen, s_vm_ms, s_regs_ms, s_last_ms;
static uint8_t  s_mode;                                  // 0 both, 1 POCSAG, 2 FLEX
static uint8_t  s_row, s_sel;
static uint16_t s_keep2b, s_keep43, s_keep47, s_keep48;

// The chip's FSK modem. What matters (SP9TKN's UV-K5 firmware, whose author receives POCSAG with this chip; 0.5 and before did it
// otherwise and never read a page): the modem is off while its clock is set, or it keeps the old one; its receive gain (REG_58
// bits 8-9) is 3; it waits for the preamble; the packet is as long as it can be.
static const uint16_t CHIP_RATE[3] = { 512, 1200, 2400 };
static const uint16_t CHIP_R72[3] = { 5286, 12389, 24779 };   // baud x 10.32444, as the chip's tone/rate word
static const uint8_t  CHIP_TURN[3] = { 110, 60, 40 };         // ms on each when all are tried: the preamble is 576 bits at least
#define CHIP_ALL 3u
static uint8_t  s_chip_rate = 1, s_rate_kept = 1;         // 1200; CHIP_ALL: in turn
static uint8_t  s_chip_ri, s_chip_var = 3, s_filters = 1;
static int32_t  s_offset;                                 // 10 Hz units
static bool     s_dump;
static uint32_t s_chip_ms, s_chip_words, s_chip_syncs, s_chip_late;
static uint32_t s_poll_ms;                                // the last turn
static bool     s_chip_exact;                             // s_chip_ms is right to a few bits

static uint32_t ms(void)                                 // the app's clock stands still while it holds the radio: this one runs
{
	static uint32_t last, rest, total;
	uint32_t now = SYSTEM_Raw(), per = SYSTEM_TicksPerSec() / 1000u;

	if (!per)
		return total;
	rest += now - last;
	last = now;
	total += rest / per;
	rest %= per;
	return total;
}

// ---- the rate, kept ----
#define KEEP_KEY 0x31524750u                             // "PGR1"
static const StorageFeature_t *store(void) { return (const StorageFeature_t *)SYS_Feature(SYS_FEATURE_STORE, 1); }

// A system up to 1.0.27 does not open an app's bytes when it starts it as a mode: read where they lie then (as wirevol.h in the voice
// apps): the shelf's sectors (module/shelf.h), this app's head by its name, a record in each of its last two (app/appdata.c)
static uint8_t kept_find(void)
{
	uint32_t d[5], seq = 0;
	uint8_t v = 0xFF, b;
	char is[8];

	for (uint32_t s = 1, n; s < 256u; s += n) {
		uint32_t at = EXTFLASH_APPS_LO + s * 4096u;
		EXTFLASH_Read(at, (uint8_t *)d, 16);
		n = d[3] >> 16 & 255u;
		if (d[0] != 0x31504158u || !n || s + n > 256u) {
			n = 1;
			continue;
		}
		EXTFLASH_Read(at + 24u, (uint8_t *)is, sizeof is);
		if (n < 3u || is[0] != 'P' || is[1] != 'A' || is[2] != 'G' || is[3] != 'E' || is[4] != 'R' || is[5])
			continue;
		for (unsigned k = 1; k < 3u; k++) {
			uint32_t r = at + (n - k) * 4096u;
			EXTFLASH_Read(r, (uint8_t *)d, 20);
			EXTFLASH_Read(r + 20u, &b, 1);
			if (d[0] == 0x31414441u && d[2] == KEEP_KEY && (d[4] & 0xFFFFu) == 1u && b <= CHIP_ALL && (v == 0xFF || (int32_t)(d[1] - seq) > 0))
				v = b, seq = d[1];
		}
		break;
	}
	return v;
}

static void kept_load(void)
{
	const StorageFeature_t *st = store();
	uint8_t v = 0xFF;

	if (!(st && st->load(KEEP_KEY, &v, 1) == 1u) && gAppMode)
		v = kept_find();
	if (v <= CHIP_ALL)
		s_chip_rate = s_rate_kept = v;
}

static void kept_save(void)
{
	const StorageFeature_t *st = store();

	if (st && s_chip_rate != s_rate_kept && st->save(KEEP_KEY, &s_chip_rate, 1) == 1u)
		s_rate_kept = s_chip_rate;
}

// ---- the receiver, held by the app ----
// The chip's own sound is down (its DAC gain 0) and not at zero: 0.4 and 0.5 had REG_48 at 0xB00F, which is no level at all. The speaker's
// amplifier stays off: RADIO_ProbeListen turns it and the chip's output on, with 0 both off again, and the output is put back.
static void regs(void)
{
	uint16_t r = (uint16_t)(s_wire || !s_filters ? s_keep2b | 0x0700u : s_keep2b);   // the wire wants the square waves as they are

	if (BK4819_ReadRegister(0x2B) != r)
		BK4819_WriteRegister(0x2B, r);
	if (BK4819_ReadRegister(0x43) != 0x4048u)
		BK4819_WriteRegister(0x43, 0x4048);              // 12.5 kHz: on the wide filter the modem gets half the signal
	if (BK4819_ReadRegister(0x47) != 0x6140u)
		BK4819_WriteRegister(0x47, 0x6140);              // AF FM at the chip's output
	if (BK4819_ReadRegister(0x48) != 0xB3B0u)
		BK4819_WriteRegister(0x48, 0xB3B0);
}

static void listen(uint32_t f)
{
	if (!s_on) {
		RADIO_ProbeBegin();
		s_keep2b = BK4819_ReadRegister(0x2B);
		s_keep43 = BK4819_ReadRegister(0x43);
		s_keep47 = BK4819_ReadRegister(0x47);
		s_keep48 = BK4819_ReadRegister(0x48);
	}
	s_on = true;
	s_freq = f;
	RADIO_ProbeListen((uint32_t)((int32_t)f + s_offset));
	RADIO_ProbeListen(0);
	regs();
}

static void quiet(void)
{
	if (!s_on)
		return;
	BK4819_WriteRegister(0x2B, s_keep2b);
	BK4819_WriteRegister(0x43, s_keep43);
	BK4819_WriteRegister(0x47, s_keep47);
	BK4819_WriteRegister(0x48, s_keep48);
	RADIO_ProbeEnd();
	s_on = false;
}

static void tap(const int16_t *x, uint32_t n)            // in the wire's interrupt
{
	if (s_pager)
		s_pager->feed(x, n);
}

// ---- the chip's own FSK modem: POCSAG without the wire ----
static bool chip_armed(void)
{
	return (BK4819_ReadRegister(0x3F) & CHIP_FLAGS) == CHIP_FLAGS && (BK4819_ReadRegister(0x58) & 1u) &&
	       BK4819_ReadRegister(0x72) == CHIP_R72[s_chip_ri];
}

static void chip_wait(uint32_t word)                     // its FIFO cleared, and looking for these 32 bits
{
	BK4819_WriteRegister(0x5A, (uint16_t)(word >> 16));
	BK4819_WriteRegister(0x5B, (uint16_t)word);
	(void)BK4819_TakeFlags(CHIP_FLAGS);
	BK4819_WriteRegister(0x59, 0x4008);                  // clear the FIFO; a 32-bit sync word
	BK4819_WriteRegister(0x59, 0x1008);                  // receive
	s_chip_ms = ms();
	s_chip_words = 0;
	s_chip_exact = false;
}

static void chip_arm(void)                               // set up from nothing, for a preamble
{
	uint16_t v = s_chip_var;

	if (s_chip_rate != CHIP_ALL)
		s_chip_ri = s_chip_rate;
	BK4819_WriteRegister(0x59, 0);                       // off first: the modem takes its clock from REG_72 only when it is turned on
	BK4819_WriteRegister(0x58, 0);
	BK4819_WriteRegister(0x70, 0x00E0);                  // tone 2 on, its gain 96: the FSK path's clock
	BK4819_WriteRegister(0x72, CHIP_R72[s_chip_ri]);
	// plain FSK, the wider filter for 2400, a preamble of 0xAA, receive gain 3, bits 6-7 as Beken's examples have them
	BK4819_WriteRegister(0x58, (uint16_t)((v & 4u ? 0u : 3u << 8) | (v & 3u) << 6 | 3u << 4 | (s_chip_ri == 2u ? 1u << 1 : 0u) | 1u));
	BK4819_WriteRegister(0x5C, 0x5625);                  // no CRC of the chip's
	BK4819_WriteRegister(0x5E, 64u << 3 | 4u);           // a word from it every four
	BK4819_WriteRegister(0x5D, 0xFFE0);                  // the longest packet; written after REG_58, which clears it
	BK4819_WriteRegister(0x3F, (uint16_t)(BK4819_ReadRegister(0x3F) | CHIP_FLAGS));
	s_chip = true;
	chip_wait(0xAAAAAAAAu);
}

static void chip_off(void)
{
	if (!s_chip)
		return;
	if (s_pager)
		s_pager->chip_over();
	BK4819_WriteRegister(0x59, 0x4000);
	BK4819_WriteRegister(0x58, 0);
	BK4819_WriteRegister(0x70, 0);
	BK4819_WriteRegister(0x3F, (uint16_t)(BK4819_ReadRegister(0x3F) & ~CHIP_FLAGS));
	(void)BK4819_TakeFlags(CHIP_FLAGS);
	s_chip = false;
}

static bool chip_read(void)                              // four words, the low byte of each first; false: no more to come
{
	uint8_t b[8];
	bool go = true;

	for (unsigned i = 0; i < 8u; i += 2u) {
		uint16_t w = BK4819_ReadRegister(0x5F);
		b[i] = (uint8_t)w;
		b[i + 1u] = (uint8_t)(w >> 8);
	}
	s_chip_words += 4u;
	if (s_dump) {
		static const char H[] = "0123456789ABCDEF";
		char t[24], *o = Put(t, "@b ");
		for (unsigned i = 0; i < 8u; i++) {
			*o++ = H[b[i] >> 4];
			*o++ = H[b[i] & 15u];
		}
		*o = 0;
		MON_Line(t);
	}
	for (unsigned i = 0; i < 8u && go; i++)
		go = s_pager->chip_byte(b[i]);
	return go;
}

static void chip_count(uint32_t words)                   // so many words have come by now
{
	uint32_t rate = CHIP_RATE[s_chip_ri];

	s_chip_ms = ms() - words * 16000u / rate;
}

static void chip_poll(void)
{
	uint32_t now, bits, due, turn;
	uint16_t f;
	uint8_t st;

	if (!s_chip || !s_pager)
		return;
	if (!chip_armed()) {                                 // RADIO_Apply or a tone wrote them
		s_pager->chip_over();
		chip_arm();
		return;
	}
	f = BK4819_TakeFlags(CHIP_FLAGS);
	now = ms();
	turn = (now - s_poll_ms) * CHIP_RATE[s_chip_ri] / 1000u;
	s_poll_ms = now;
	st = s_pager->chip.state;
	if ((f & BK4819_INT_FSK_SYNC) && (st == 0u || st == 3u)) {
		s_chip_syncs++;
		s_chip_ms = now;
		s_chip_words = 0;
		s_chip_exact = false;
		if (st)
			s_pager->chip_resume();
		else
			s_pager->chip_start(s_chip_ri);
		st = s_pager->chip.state;
	}
	bits = (now - s_chip_ms) * CHIP_RATE[s_chip_ri] / 1000u;
	if (st == 0u) {
		if (s_chip_rate == CHIP_ALL && now - s_chip_ms >= CHIP_TURN[s_chip_ri]) {
			s_chip_ri = (uint8_t)((s_chip_ri + 1u) % 3u);
			chip_arm();
		}
		return;
	}
	if (st == 3u) {                                      // the next batch's sync word is a batch away at most
		if (bits > 700u) {
			s_pager->chip_over();
			chip_arm();
		}
		return;
	}
	// The flag comes when four words are there; a slow turn leaves more in the FIFO, which holds eight. So each flag sets our count of
	// the bits since the preamble (four words more than we read have come), and the clock says when there are four again.
	if ((f & BK4819_INT_FSK_FULL) && bits < 16u * (s_chip_words + 4u)) {
		chip_count(s_chip_words + 4u);
		bits = 16u * (s_chip_words + 4u);
	}
	due = bits > 6u ? (bits - 6u) / 16u : 0;             // our clock is good to a millisecond or two; an empty FIFO must not be read
	for (bool flag = f & BK4819_INT_FSK_FULL; flag || due >= s_chip_words + 4u + (due >> 8); flag = false) {
		if (!flag)
			s_chip_late++;
		if (!chip_read()) {
			chip_arm();
			return;
		}
	}
	// The main loop is so slow that the FIFO nearly fills in a turn: the count must be right from the start, so the flag is waited for,
	// once a transmission (27 ms at 2400, 54 at 1200).
	if (!s_chip_exact && turn > 40u && !(f & BK4819_INT_FSK_RX_DONE)) {
		uint32_t most = 64000u / CHIP_RATE[s_chip_ri] + 1u;
		bool came = false;
		while (!came && ms() - now <= most)
			came = BK4819_TakeFlags(BK4819_INT_FSK_FULL) != 0;
		chip_count(s_chip_words + (came ? 4u : 8u));     // none: there were four or more all the time
		s_chip_exact = true;
	}
	if (f & BK4819_INT_FSK_RX_DONE) {                    // its packet is full: on with the next batch
		s_pager->chip_break();
		if (s_pager->chip.state == 3u)
			chip_wait(s_pager->chip_word());
		else
			chip_arm();
	}
}

static void age(void)                                    // the chip's modem makes no samples: keep the pages' clock going
{
	uint32_t now = ms(), d = now - s_last_ms;

	s_last_ms = now;
	if (!s_wire && s_pager && d)
		s_pager->advance(d * 24u);
}

// ---- listening ----
static void stop(void)
{
	if (!s_run)
		return;
	chip_off();
	if (s_wire) {
		WIRE_Stop();
		s_wire = false;
	}
	quiet();
	s_run = false;
}

static void start(uint32_t f)
{
	stop();
	if (!s_pager)
		return;
	s_pager->init();
	s_wire = s_mode == 1u ? false : WIRE_Start(tap);    // POCSAG alone uses the chip's modem alone
	listen(f);
	if (s_mode == 2u && !s_wire) {                       // FLEX has no path without the wire
		quiet();
		s_no_path = true;
		s_row = 0;
		s_next = 0;
		return;
	}
	s_no_path = false;
	if (s_mode != 2u)
		chip_arm();
	s_seen = 0;
	s_next = 0;
	s_last_ms = ms();
	s_regs_ms = ms();
	s_row = 0;
	s_run = true;
}

// ---- as a mode of the main screen (MODULATION: POCSAG or FLEX) ----
// The system enters the app with gAppMode set and leaves it at once; the app goes on in the background: the wire's samples and the
// chip's modem through the decoder, each page said in a line on the main screen. Ended (tick(false)) when another app opens or the
// side, its mode or frequency changes; the radio's own settings back with RADIO_Apply.
static void vm_end(void)
{
	if (!s_vmode)
		return;
	chip_off();
	WIRE_Stop();
	quiet();
	free(s_pager);
	s_pager = 0;
	RADIO_Apply();
	s_vmode = false;
	s_wire = false;
}

static bool want(uint8_t proto)                          // the mode's protocol (1: POCSAG, 2: FLEX)
{
	return s_mode == 0u || (s_mode == 1u && proto == PAGER_POCSAG) || (s_mode == 2u && proto == PAGER_FLEX);
}

static const char *kind_name(uint8_t kind)
{
	return kind == PAGER_NUM ? "NUM" : kind == PAGER_TONE ? "TONE" : "ALPHA";
}

static void vm_say(const PagerPage *pg)                  // 21 characters at most
{
	char b[24], *o = b;
	unsigned i = 0;

	o = Put(o, pg->proto == PAGER_FLEX ? "FLX " : "POC ");
	o = PutInt(o, (int)pg->cap);
	if (pg->text[0]) {
		*o++ = ' ';
		while (i < 8u && pg->text[i] && o < b + 21)
			*o++ = pg->text[i++];
	}
	*o = 0;
	APP_ModeSay(b, pg->text[0] ? COLOR_INFO : COLOR_WARN);
}

static void vm_tick(bool run)
{
	if (!run) {
		vm_end();
		return;
	}
	if (!s_pager)
		return;
	age();
	if (s_wire)
		s_pager->poll(s_mode != 2u, s_mode != 1u, 256u);
	chip_poll();
	if (s_pager->seq != s_seen) {
		const PagerPage *pg = &s_pager->page[0];
		s_seen = s_pager->seq;
		if (want(pg->proto))
			vm_say(pg);
	}
	if (ms() - s_vm_ms >= 250u) {
		s_vm_ms = ms();
		regs();
	}
}

static void vm_start(void)
{
	s_pager = (Pager *)malloc(sizeof(Pager));
	if (!s_pager)
		return;
	s_pager->init();
	s_mode = gAppModeIdx ? 2u : 1u;
	s_seen = 0;
	s_chip_syncs = 0;
	s_last_ms = ms();
	s_regs_ms = ms();
	s_wire = s_mode == 1u ? false : WIRE_Start(tap);
	listen(APP_Vfo()->freq);
	if (s_mode == 1u)
		chip_arm();
	if (!s_wire && s_mode == 2u) {                       // FLEX has no path without the wire
		chip_off();
		free(s_pager);
		s_pager = 0;
		APP_ModeSay("FLEX NEEDS THE WIRE", COLOR_WARN);
		RADIO_Apply();
		return;
	}
	s_vmode = true;
	s_vm_ms = ms();
}

// ---- the screen ----
static char *fq(char *o, uint32_t f)                     // 454.93750 -> "454.93750"
{
	uint32_t r = f % 100000u, d = 10000u;

	o = PutInt(o, (int)(f / 100000u));
	*o++ = '.';
	for (; d; d /= 10u)
		*o++ = (char)('0' + r / d % 10u);
	*o = 0;
	return o;
}

static void draw_row(void)
{
	char b[40];
	uint16_t color = COLOR_TEXT;
	const PagerPage *pg = 0;
	unsigned np = s_pager ? s_pager->pages() : 0;
	uint32_t age_s = 0;

	if (s_pager && np) {
		if (s_sel >= np)
			s_sel = (uint8_t)(np - 1u);
		pg = &s_pager->page[s_sel];
		{
			uint32_t now = s_pager->samples / 24u;
			age_s = now > pg->at ? (now - pg->at) / 1000u : 0;
		}
	}
	b[0] = 0;
	switch (s_row) {
	case 0: {
		char *o = fq(b, s_run ? s_freq : APP_Vfo()->freq);
		o = Put(o, s_run ? " RX" : " ST");
		if (s_mode == 1u)
			Put(o, " POC");
		else if (s_mode == 2u)
			Put(o, " FLX");
		color = s_run ? COLOR_RX : COLOR_DIM;
		break;
	}
	case 1:
		if (pg) {
			PutInt(Put(b, "CAP "), (int)pg->cap);
			color = COLOR_TEXT;
		} else if (s_no_path && s_mode == 2u) {
			Put(b, "FLEX NEEDS THE WIRE");
			color = COLOR_WARN;
		} else {
			Put(b, s_run ? "WAITING FOR PAGES" : "MENU: LISTEN");
			color = s_run ? COLOR_DIM : COLOR_INFO;
		}
		break;
	case 2:
		if (pg) {
			char *o = Put(b, pg->proto == PAGER_FLEX ? "FLEX " : "POCSAG ");
			o = PutInt(o, pg->rate);
			o = Put(o, " ");
			if (pg->func != 0xFF) {
				o = Put(o, "F");
				o = PutInt(o, pg->func);
				o = Put(o, " ");
			}
			Put(o, kind_name(pg->kind));
			color = pg->kind == PAGER_TONE ? COLOR_WARN : COLOR_INFO;
		} else {
			char *o = PutInt(Put(b, "SYNC "), s_pager ? (int)s_pager->syncs : 0);
			PutInt(Put(o, "  BAD "), s_pager ? (int)s_pager->bad : 0);
			color = COLOR_DIM;
		}
		break;
	case 3: case 4: case 5: case 6:
		if (pg) {
			unsigned at = (unsigned)(s_row - 3u) * 21u, i = 0;
			for (unsigned n = 0; pg->text[n] && i < 21u; n++)
				if (n >= at)
					b[i++] = pg->text[n];
			b[i] = 0;
			color = COLOR_TEXT;
		}
		break;
	case 7:
		if (pg) {
			char *o = PutInt(Put(b, "PAGE "), s_sel + 1);
			o = PutInt(Put(o, " OF "), (int)np);
			if (age_s < 3600u) {
				o = Put(o, "  ");
				o = PutInt(o, (int)age_s);
				Put(o, "S");
			}
			color = COLOR_DIM;
		}
		break;
	case 8: {                                            // the modem: its rate, preambles found, sync words found in them
		char *o = Put(b, "7:");
		o = s_chip_rate == CHIP_ALL ? Put(o, "ALL") : PutInt(o, CHIP_RATE[s_chip_rate]);
		if (s_chip && s_pager)
			PutInt(Put(PutInt(Put(o, " PRE "), (int)s_chip_syncs), " SYN "), (int)s_pager->chip.locks);
		color = COLOR_DIM;
		break;
	}
	default:
		Put(b, s_run ? "MENU STOP  # CLEAR" : "MENU RX  UP DN TUNE");
		color = COLOR_DIM;
		break;
	}
	b[21] = 0;
	Print(s_row, b, color);
	s_row++;
}

static AppsResult_t tick(bool full)
{
	if (full) {
		Clear("PAGER", "RX ONLY");
		s_row = 0;
	}
	if (s_run && s_pager && !s_vmode) {
		age();
		if (s_wire)
			s_pager->poll(s_mode != 2u, s_mode != 1u, 256u);
		chip_poll();
		if (ms() - s_regs_ms >= 250u) {
			s_regs_ms = ms();
			regs();
		}
		if (s_pager->seq != s_seen) {
			const PagerPage *pg = &s_pager->page[0];
			s_seen = s_pager->seq;
			s_sel = 0;
			if (want(pg->proto))
				RADIO_Beep(1500, 30);
		}
	}
	if (s_row >= 10u) {
		if (ms() - s_next < 400u)
			return APPS_STAY;
		s_next = ms();
		s_row = 0;
	}
	draw_row();
	return APPS_STAY;
}

static AppsResult_t key(KEY_Code_t k)
{
	if (k == KEY_ACT_EXIT) {
		if (s_run)
			stop();
		else
			return APPS_EXIT;
		return APPS_STAY;
	}
	if (k == KEY_ACT_MENU) {
		if (s_run)
			stop();
		else
			start(APP_Vfo()->freq);
		s_sel = 0;
	} else if (k == KEY_ACT_UP || k == KEY_ACT_DOWN) {
		if (s_run) {
			int d = k == KEY_ACT_UP ? 1 : -1;
			stop();
			APP_Step(d);
			start(APP_Vfo()->freq);
		} else if (s_pager) {
			unsigned np = s_pager->pages();
			if (k == KEY_ACT_UP && s_sel)
				s_sel--;
			else if (k == KEY_ACT_DOWN && s_sel + 1u < np)
				s_sel++;
		}
	} else if (k == KEY_4 || k == KEY_6) {
		if (s_pager) {
			unsigned np = s_pager->pages();
			if (k == KEY_4 && s_sel + 1u < np)
				s_sel++;
			else if (k == KEY_6 && s_sel)
				s_sel--;
		}
	} else if (k == KEY_1 || k == KEY_2 || k == KEY_3) {
		uint8_t m = k == KEY_1 ? 0u : k == KEY_2 ? 1u : 2u;
		if (m != s_mode) {
			s_mode = m;
			s_no_path = false;
			if (s_run)
				start(s_freq);
		}
	} else if (k == KEY_7) {
		s_chip_rate = (uint8_t)((s_chip_rate + 1u) % 4u);
		if (s_chip) {
			s_pager->chip_over();
			chip_arm();
		}
	} else if (k == KEY_HASH) {
		if (s_pager) {
			s_pager->clear();
			s_seen = 0;
			s_sel = 0;
		}
	}
	s_row = 0;
	return APPS_STAY;
}

static bool command(const char *s)
{
	char b[160], *o;
	int32_t v = 0;
	bool neg = false, has = false;
	char c = *s++;

	while (*s == ' ')
		s++;
	if (*s == '-')
		neg = true, s++;
	for (; *s >= '0' && *s <= '9'; s++)
		v = v * 10 + (*s - '0'), has = true;
	if (neg)
		v = -v;
	switch (c) {
	case 'f':
		if (v < 1800000 || v > 130000000 || !s_pager)
			return false;
		start((uint32_t)v);
		break;
	case 'x':
		stop();
		break;
	case 'r': case 'v': case 'k': case 'o':
		if (!has || (c == 'r' && (v < 0 || v > 3)) || (c == 'v' && (v < 0 || v > 7)) || v < -2000 || v > 2000)
			return false;
		if (c == 'r')
			s_chip_rate = (uint8_t)v;
		else if (c == 'v')
			s_chip_var = (uint8_t)v;
		else if (c == 'k')
			s_filters = v != 0;
		else
			s_offset = v;
		if (s_run)
			start(s_freq);
		break;
	case 'd':
		s_dump = !s_dump;
		break;
	case 's':
		break;
	default:
		return false;
	}
	o = PutInt(Put(b, "@p run "), s_run);
	o = PutInt(Put(o, " rate "), s_chip_rate);
	o = PutInt(Put(o, " pre "), (int)s_chip_syncs);
	o = PutInt(Put(o, " late "), (int)s_chip_late);
	if (s_pager) {
		const PagerChip &p = s_pager->chip;
		o = PutInt(Put(o, " syn "), (int)p.locks);
		o = PutInt(Put(o, " good "), (int)p.good);
		o = PutInt(Put(o, " bad "), (int)p.wrong);
		o = PutInt(Put(o, " slips "), (int)p.slips);
		o = PutInt(Put(o, " e01 "), (int)p.e01);
		o = PutInt(Put(o, " e10 "), (int)p.e10);
		PutInt(Put(o, " pages "), (int)s_pager->pages());
	}
	MON_Line(b);
	return true;
}

static void enter(void)
{
	s_pager = 0;
	s_on = s_run = s_vmode = s_wire = s_chip = s_no_path = false;
	s_mode = 1;                                          // POCSAG by the chip: 1 and 3 turn the wire's decoder on
	s_sel = 0;
	s_seen = 0;
	s_row = 0;
	s_next = 0;
	s_vm_ms = 0;
	s_regs_ms = 0;
	s_last_ms = ms();
	s_chip_syncs = s_chip_late = 0;
	s_chip_ri = 0;
	s_chip_rate = s_rate_kept = 1;
	s_chip_var = 3;
	s_filters = 1;
	s_offset = 0;
	s_dump = false;
	kept_load();
	if (gAppMode) {                                      // as the main screen's mode
		vm_start();
		return;
	}
	APP_HoldSaves(true);
	APP_OwnSide();
	s_pager = (Pager *)malloc(sizeof(Pager));
	if (s_pager)
		s_pager->init();
	gMonApp = command;
}

static void leave(void)
{
	if (s_vmode) {
		if (!APP_Background(vm_tick))
			vm_end();
		return;
	}
	gMonApp = 0;
	stop();
	kept_save();
	free(s_pager);
	s_pager = 0;
	APP_HoldSaves(false);
}

USER_APP_RX("PAGER", enter, key, tick, leave,
            "POCSAG AND FLEX\nMENU  LISTEN/STOP\nUP/DN  TUNE/PAGE\n4 6  PAGE\n1  BOTH BY WIRE\n2  POCSAG\n3  FLEX\n7  RATE\n#  CLEAR\nEXIT  STOP/LEAVE\nFLEX NEEDS THE WIRE");
