// SOFT TNC by OK1CDJ, https://github.com/ok1cdj/UV-5R-Mini-TNC (licence and credits: LICENSE.md)
// SOFT TNC: APRS (Bell 202, 1200 bit/s) decoded in software and handed to a PC as a KISS TNC on the K1 cable (115200 8N1, port 0).
// The received audio is read on the output of the processor's DAC (0.6, nothing to solder) or through the receive-audio wire
// (docs/RX-WIRE.md of the firmware).
//
// The radio listens with the squelch held open on one of three frequencies: SQ3A Edition's APRS setting (144.800 MHz on other systems), the VFO's,
// or one typed in (for tests off the APRS channel). The choice is kept (the app's 256 bytes). The
// 24 kHz samples (the wire's come through the IO feature) fill a ring here and go through two demodulators, one on the audio as it comes
// and one after a pre-emphasis (radio/afsk.c's AFSK_Sample twice). A frame either
// finds is listed and sent once.
//
// Bluetooth (0.7, V/M turns it on and off, kept): the same KISS frames to a phone, softtnc_ble.c. The phone may transmit too
// (0.8), but only after 0 was pressed on the radio, since each opening of the app anew: anybody near can connect. Its commands are those
// of the cable. SetHardware: D starts the diagnostics, d ends them, I and a number asks for a connection interval in ms (I500, or
// I240 3: and three events the radio may skip while it has nothing to send), for measuring what a link costs the audio.
//
// Transmit (0.4, as TNC BLE 0.6 does it): a KISS data frame from the PC on port 0 gets its FCS and goes on the air as
// Bell 202 AFSK, keyed on the BK4819's one-tone generator with its monitor off (RADIO_SendAfsk turns the monitor on,
// and on NRFB that write took the modulation off the air in TNC BLE's tests). Only when the source is VFO: the radio
// transmits on the VFO's frequency, so it must be the one listened to. Before keying: 40 ms of quiet on the cable (the
// core's serial guard), no packet on the channel (DCD: three flags back to back in either demodulator, held to the end
// of that frame and 500 ms after),
// then p-persistence. TXDELAY, P and SLOTTIME come from the host as KISS commands. Four frames can wait (0.8), each
// keyed by itself; one more is dropped. RADIO_TxRefusal (band, TX lock) has the last word.
//
// Keys: UP/DOWN step through APRS, VFO and TYPED (TYPED once one was typed). Six digits type a frequency in kHz (145500 is
// 145.500 MHz), 130-520 MHz; EXIT while typing drops it. # (claimed, so the system's shortcuts leave it alone) sends the audio to the cable in place of KISS (8 kHz,
// IMA ADPCM in blocks; tools/wire_rec.py makes a WAV) and back. A/B switches between the DAC's output and the wire, and is kept. MENU switches the BK4819's receive filters (300 Hz high-pass, 3 kHz
// low-pass, de-emphasis: REG_2B bits 10, 9, 8) between as they were (STD) and off (FLAT). * empties the list. EXIT leaves;
// everything is put back.
//
// Built against the system's sources (../mkapp.py makes one text of the files for the App builder): radio/ax25.c and radio/afsk.c are
// compiled into the app (the system does not export their receivers); the three AX.25 functions it does export are renamed here, so the
// app's copies don't meet the system's names and the app calls its own.
//
// Transmitting is after TNC BLE 0.6 by KD8IAY (github.com/MegaTheLEGEND/UV-5R-Mini-Apps), the DAC's output after Bandit by cvhviz.
#include <stddef.h>
#include "app/userapp.h"
#include "board.h"
#include "bsp/ac695n.h"
#include "bt/bt.h"
#include "driver/bk4819.h"
#include "driver/wire.h"
#include "platform/jl_sdk/bt_le.h"
#include "platform/jl_sdk/fmrx.h"
#include "softtnc_ble.h"
extern uint8_t gMonBt;               // BLUETOOTH in the radio's menu, not 0: on (app/monitor.h has it for the system only)

#define AX25_BuildUi  tnc_ax25_build_ui
#define AX25_ParseCall tnc_ax25_parse_call
#define AX25_ToText   tnc_ax25_to_text
#include "radio/ax25.h"
#undef AX25_MIN_FRAME
#define AX25_MIN_FRAME 17u           // two addresses, control, FCS: SABM, UA, RR and DISC have no more (the system's 18 is for UI frames)
#include "radio/ax25.c"
static unsigned tw_rxbit(Ax25Rx_t *r, bool level);
#define AX25_RxBit tw_rxbit          // the demodulators' own receivers keep their levels too, for the repair
#include "radio/afsk.c"
#undef AX25_RxBit

// AFSK_Sample from radio/afsk.c, keeping the two energies it already computed for its own level decision: the slices
// below decide on the same two energies, so they need not compute them again.
static unsigned tw_afsk_sample(Afsk_t *d, int16_t x, int32_t *mark, int32_t *space)
{
	int32_t v, e0, e2;
	uint32_t was;
	bool level;
	unsigned got = 0;

	d->dc += ((int32_t)x * 256 - d->dc) >> 7;
	v = (int32_t)x - (d->dc >> 8);
	if (v > 32767) v = 32767;
	if (v < -32768) v = -32768;
	for (int t = 0; t < 2; t++) {
		uint8_t a = (uint8_t)(d->ph[t] >> 24);
		int32_t pi = v * s_sin[(uint8_t)(a + 64u)] >> 15, pq = v * s_sin[a] >> 15;
		int k = t * 2;
		d->sum[k] += pi - d->ring[k][d->pos];
		d->ring[k][d->pos] = pi;
		d->sum[k + 1] += pq - d->ring[k + 1][d->pos];
		d->ring[k + 1][d->pos] = pq;
		d->ph[t] += d->inc[t];
	}
	if (++d->pos >= d->n)
		d->pos = 0;

	e0 = energy(d, 0);
	e2 = energy(d, 2);
	*mark = e0;
	*space = e2;
	level = e0 > e2;
	if (level != d->level) {             /* a change belongs half way between two samples of the bit clock */
		int32_t p = (int32_t)d->pll;
		d->pll = (uint32_t)(p - p / 4);
		d->level = level;
	}
	was = d->pll;
	d->pll += d->pll_inc;
	if (was < 0x80000000u && d->pll >= 0x80000000u)   /* the middle of a bit */
		got = tw_rxbit(&d->ax, d->level);
	return got;
}

#define APP_VERSION "0.93"
#define APP_BT 1                     // under BLUETOOTH in the menu; the system leaves its own link alone while the app is open (enter)
#define APP_NEEDS "BT_Raw"           // the rest of what the site shows is in manifest.json

#define APRS_FREQ 14480000u           // 10 Hz units
#define LISTEN_OK(f) ((f) >= 13000000u && (f) <= 52000000u)
#define RING   4096u                 // 170 ms of the wire's samples
#define EMPTY  (-32768)              // a ring slot already read: the wire gives (reading - 512) * 16, never this
#define LINES  6u                    // frames on the screen
#define FEND   0xC0u
#define FESC   0xDBu
#define TFEND  0xDCu
#define TFESC  0xDDu
#define KEEP_KEY 0x54573032u         // "TW02": the layout of Keep_t
#define K_DATA     0x00u             // KISS commands (low nibble; the high one is the port)
#define K_TXDELAY  0x01u             // 10 ms units
#define K_P        0x02u             // 0-255, 255: whenever the channel is free
#define K_SLOT     0x03u             // 10 ms units
#define K_HARD     0x06u             // SetHardware, "whatever the TNC wants": the byte D starts the diagnostics, d ends them
#define PRE_MIN    8u                // flags before a frame: at least 53 ms, at most 1 s
#define PRE_MAX    150u
#define DEMOD_RATE (WIRE_RATE / 2u)  // the demodulators get the wire's samples in pairs, averaged: half the work, 10 a bit
#define DCD_RUN    (DEMOD_RATE / 50u) // 24 bits of flags (20 ms): three flags back to back; on noise twice a minute
#define STALL_MS   100u              // no samples for this long: the wire's sampling stopped (seen on 2.2.9b), start it again
#define WIN_DRAINS 25u               // drains in a window of the missing-sample count: about a quarter second
#define WIN_CLEAN  3u                // a window with this many missing at most counts as clean (the measure's own error)
#define DIAG_MS    500u              // a line of diagnostics to the PC this often, once it asked (diag)
#define DIAG_BT_MS 2000u             // and this often while a phone wants them: a line is four or five packets
#define STAT_MS    2000u             // the counters on the bottom row are drawn again this often: a row costs time
#define HIST_BITS  2464u             // line levels kept of one frame: 256 bytes and their stuffing
#define FIX_MIN    (18u * 8u + 9u)   // the fewest worth a repair: 18 bytes, the closing flag, the level before
#define FIX_STEP   512u              // places tried in one drain, so that a repair never holds the loop
#define FIX_WAIT   20u               // ms: another receiver may still end the same packet well
#define FIX_NEAR   50u               // ms: frames that end this close are the same packet
#define FIX_AHEAD  16u               // places the search looks ahead, a power of two; a change is over within 9
#define HOLD_MAX   10000u            // ms a packet waits at most for a free channel on its way to the phone: 1.5 KB come in that time, 4 KB fit
#define QUEUE      4u                // frames waiting to be transmitted
#define DCD_HOLD   500u              // ms the channel counts as busy after them, or after the frame they started

enum { SRC_APRS, SRC_VFO, SRC_TYPED, SRC_N };
static const char *const SRC_NAME[SRC_N] = { "APRS", "VFO", "TYPED" };

typedef struct {                     // what the app keeps between openings
	uint8_t  src, flat;              // flat: bit 0 FLAT, 1 no repair, 2 the wire in place of the DAC, 3 Bluetooth on
	uint32_t typed;                  // 10 Hz units, 0: none yet
} Keep_t;

typedef struct {                     // one more decision on a demodulator's two tones: its own bit clock and receiver
	Ax25Rx_t ax;
	uint32_t pll;
	bool     level;
} Slice_t;

typedef struct {                     // the levels a receiver took since the last flag, for the repair of a frame with a bad FCS
	uint32_t lv[HIST_BITS / 32u];
	uint16_t m;                      // levels kept; the first is the last bit of the flag before the frame
	bool     on, held;               // being kept; a bad frame that waits for the repair (nothing new is kept meanwhile)
	uint32_t ms;                     // SYSTEM_Ms when it was held
} Hist_t;

typedef struct {                     // the repair under way (fix_run)
	Hist_t  *h;
	uint16_t i, q, end;              // the next place to try; how far ahead is known; the last bit before the closing flag
	uint16_t bad1, bad2;             // the first and the last place with six 1s: the change must mend all between
	uint16_t f, r;                   // the check up to i; the check wanted at q for the rest to come out right
	uint16_t n, nq, all;             // data bits up to i, up to q, in the frame
	uint8_t  ones, onesq;
	uint16_t ar[FIX_AHEAD], an[FIX_AHEAD];   // r, nq and onesq at the last places known
	uint8_t  ao[FIX_AHEAD];
} Fix_t;

typedef struct {                     // two demodulators, one frame out (AFSK_DualSample in src/radio/afsk.c)
	Afsk_t   d[2];                   // 0: as it comes, 1: pre-emphasised
	Slice_t  s[2][2];                // each one's tones compared again: [0] the 1200 Hz energy halved, [1] doubled
	int16_t  prev;
	uint8_t  last[AX25_MAX_FRAME];
	uint16_t last_n;
	uint32_t age, window;
	uint16_t run[2];                 // samples each demodulator has been between flags with no byte: flags back to back
	bool     lat[2];                 // a run reached DCD_RUN and the receiver is still in that frame
	bool     dcd;                    // a demodulator was latched since the drain looked
	int32_t  acc;                    // the first of a pair of wire samples
	bool     odd;                    // acc holds one
	Hist_t   h[6];                   // of d[0], d[1], s[0][0], s[0][1], s[1][0], s[1][1]
	Fix_t    fix;
} Dual_t;

typedef struct {                     // KISS from one side, byte by byte
	bool     in, got, esc, bad;
	uint8_t  port, c;
	uint16_t n;
	uint8_t  b[AX25_MAX_FRAME];      // room for the FCS is left
} Kin_t;

typedef struct {
	uint16_t n;
	uint8_t  phone;
	uint8_t  b[AX25_MAX_FRAME];      // FCS appended
} Out_t;

typedef struct {
	Dual_t   dual;
	int16_t  ring[RING];
	char     line[LINES][22];        // the newest first
	char     shown[10][22];          // what each screen row has now: only a row that changes is drawn again
	uint16_t shown_c[10];
	uint8_t  kiss[2 * AX25_MAX_FRAME + 3];
	Kin_t    from[2];                // what comes from the PC and from the phone
	Out_t    q[QUEUE];               // to be transmitted, the oldest first
	uint8_t  fixed[AX25_MAX_FRAME];  // a repaired frame
} Mem_t;

static Mem_t *s_m;
static const IoFeature_t *s_io;
static const SerialFeature_t *s_se;
static const StorageFeature_t *s_st;
static const InputFeature_t *s_in;   // # claimed through it: on 2.2.9 the system takes # for its shortcuts otherwise
static uint32_t s_freq;              // 10 Hz units, what it listens on
static Keep_t   s_keep;
static bool     s_remote;            // the remote control was connected over Bluetooth when the app was opened
static bool     s_dirty;             // s_keep changed and not saved yet (a save is refused within 5 s of the last)
static char     s_entry[7];          // digits typed so far
static uint8_t  s_entry_n;
static const char *s_note;           // a short message on the status row, or 0
static uint32_t s_frames, s_kiss, s_rd;
static uint16_t s_keep2b;
static bool     s_diag;              // the PC asked for the diagnostics
static bool     s_bdiag;             // the phone did
static uint32_t s_diag_ms;           // SYSTEM_Ms of the last line
static uint32_t s_dg_gap, s_dg_own, s_dg_ovr, s_dg_rst;   // the longest gap and tick since it (0.1 ms); all overruns and restarts
static bool     s_fix;               // packets with one wrong bit are repaired
static uint32_t s_fixed;             // so many were, since the app was opened
static bool     s_flat, s_claimed, s_stream, s_listen, s_redraw;
static bool     s_bt;                // Bluetooth on
static uint32_t s_bkiss;             // frames given to the phone's link
static bool     s_btx;               // the phone may transmit: 0 was pressed
static bool     s_wire;              // the input: the wire on PC6, else the DAC's output
static int16_t  s_lo, s_hi;          // the wire's lowest and highest in the current quarter second
static uint16_t s_pp, s_count;       // its last swing (converter steps), samples counted towards the next
static const char *s_why;            // why it can't run, or 0
static uint16_t s_pk;                // the largest swing since opening or *: the level of a packet
static uint32_t s_ovr, s_gap, s_t;   // drains that found a full ring, the longest time between drains (ms), the last one
static uint32_t s_seen, s_rst;       // SYSTEM_Ms of the last drain that got samples; times the wire was started again
static int32_t  s_def;               // samples the clock says should have come, less those that did
static int32_t  s_def_min;           // the least of s_def in this window: what is on its way is not missing
static uint8_t  s_def_n;             // drains in this window
static uint32_t s_def_frac, s_miss;  // the clock's remainder; samples missing: the most a window's least reached
static int32_t  s_def_was;           // the last window's least
static bool     s_def_ok;            // s_def_was is from the window just before this one
static uint32_t s_jump;              // the most samples that went missing from one window to the next
static uint32_t s_win, s_clean;      // windows compared, those of them with nothing missing
static uint32_t s_open, s_rst_s;     // SYSTEM_Ms when the wire started; seconds from then to the last restart
static uint32_t s_since, s_stat;     // SYSTEM_Ms when the counters were cleared, when they were last drawn
static uint8_t  s_resync;            // after a transmission or an overrun: 2 empty the ring, 1 find where the wire writes (not overruns)
// transmit: the KISS parser, the frame waiting, the host's parameters, the channel's state
static uint8_t  s_qn;                // frames waiting in s_m->q
static uint32_t s_late;              // the most a bit was keyed late since the last line of diagnostics (0.01 ms)
static uint16_t s_txdelay, s_slot;   // ms
static uint8_t  s_persist;
static uint32_t s_free_ms;           // when the channel was last free
static uint32_t s_lastin, s_next, s_dcd_ms, s_rnd;   // SYSTEM_Ms of the last cable byte, the next CSMA look, the last DCD
static uint32_t s_txn, s_den;        // frames sent, frames refused or dropped
// #: the audio to the cable instead of KISS, no decoding meanwhile. 8 kHz, IMA ADPCM (4 bits a sample), in
// blocks of ABLK samples: 0x57 0xAA, a sequence number, the predictor (int16, little end first) and step index the block
// starts from, then ABLK / 2 bytes, low nibble first. About 4300 bytes a second of the cable's 11 520: the cable's write
// waits until its bytes are out, and 8000 raw bytes a second left too little time (a quarter of the audio was lost).
// tools/wire_rec.py decodes it; a missing block (a gap in the sequence) becomes silence, so the timing stays.
#define ABLK   128u
#define AHDR   6u
#define ABYTES (AHDR + ABLK / 2u)
static bool     s_rec;
static uint32_t s_rec_n, s_lost;     // bytes of audio sent, blocks the cable did not take
static int32_t  s_acc;               // three wire samples summed: one 8 kHz sample
static uint8_t  s_acc_n, s_idx, s_seq;
static int16_t  s_pred;
static uint16_t s_out_n, s_bn;       // bytes of whole blocks waiting in s_m->kiss; samples in the block being made

static const int16_t STEP[89] = {
	7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45, 50, 55, 60, 66, 73, 80, 88, 97, 107, 118,
	130, 143, 157, 173, 190, 209, 230, 253, 279, 307, 337, 371, 408, 449, 494, 544, 598, 658, 724, 796, 876, 963, 1060,
	1166, 1282, 1411, 1552, 1707, 1878, 2066, 2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428, 4871, 5358, 5894, 6484,
	7132, 7845, 8630, 9493, 10442, 11487, 12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767,
};
static const int8_t MOVE[8] = { -1, -1, -1, -1, 2, 4, 6, 8 };

static void rec_reset(void)
{
	s_rec_n = s_lost = 0;
	s_acc = 0;
	s_acc_n = s_idx = s_seq = 0;
	s_pred = 0;
	s_out_n = s_bn = 0;
}

static void rec_flush(void)          // the whole blocks to the cable; the block being made moves to the front
{
	uint16_t part = s_bn ? (uint16_t)(AHDR + (s_bn + 1u) / 2u) : 0u;

	if (!s_out_n)
		return;
	if (s_se->write(s_m->kiss, s_out_n) == s_out_n)
		s_rec_n += s_out_n;
	else
		s_lost += s_out_n / ABYTES;
	if (part)
		memcpy(s_m->kiss, s_m->kiss + s_out_n, part);   // never overlaps: s_out_n is at least one block
	s_out_n = 0;
}

static void rec_sample(int32_t x)    // one 8 kHz sample (three wire samples summed: within +-24 576)
{
	uint8_t *b = s_m->kiss + s_out_n;
	int32_t d = x - s_pred, step = STEP[s_idx], delta = step >> 3, p;
	uint8_t nib = 0;

	if (!s_bn) {
		b[0] = 0x57;
		b[1] = 0xAA;
		b[2] = s_seq++;
		b[3] = (uint8_t)s_pred;
		b[4] = (uint8_t)((uint16_t)s_pred >> 8);
		b[5] = s_idx;
	}
	if (d < 0) {
		nib = 8;
		d = -d;
	}
	for (uint8_t bit = 4; bit; bit >>= 1, step >>= 1)
		if (d >= step) {
			nib |= bit;
			d -= step;
			delta += step;
		}
	p = s_pred + ((nib & 8) ? -delta : delta);
	s_pred = (int16_t)(p < -32768 ? -32768 : p > 32767 ? 32767 : p);
	p = s_idx + MOVE[nib & 7];
	s_idx = (uint8_t)(p < 0 ? 0 : p > 88 ? 88 : p);
	if (s_bn & 1u)
		b[AHDR + s_bn / 2u] |= (uint8_t)(nib << 4);
	else
		b[AHDR + s_bn / 2u] = nib;
	if (++s_bn == ABLK) {
		s_bn = 0;
		s_out_n += ABYTES;
		if (s_out_n + ABYTES > sizeof s_m->kiss)
			rec_flush();
	}
}

static void tw_dual_init(Dual_t *d, uint32_t fs)
{
	AFSK_Init(&d->d[0], fs);
	AFSK_Init(&d->d[1], fs);
	for (unsigned i = 0; i < 4u; i++) {
		Slice_t *s = &d->s[i / 2u][i & 1u];
		AX25_RxInit(&s->ax);
		s->pll = 0;
		s->level = false;
	}
	d->prev = 0;
	d->last_n = 0;
	d->age = 0;
	d->window = fs / 20u;
	d->run[0] = d->run[1] = 0;
	d->lat[0] = d->lat[1] = false;
	d->dcd = false;
	d->odd = false;
	for (unsigned i = 0; i < 6u; i++)
		d->h[i].on = d->h[i].held = false;
	d->fix.h = 0;
}

// After a flag the receiver is "in" with no byte; a byte or seven 1s end that within 8 bits. Only flags back to back
// (a preamble, a frame's end) keep it for 24 bits. From there the channel is busy until the receiver leaves the frame
// (seven 1s: the sender stopped, or noise after it).
static void tw_dcd(Dual_t *d, unsigned i)
{
	const Ax25Rx_t *r = &d->d[i].ax;

	if (!r->in) {
		d->run[i] = 0;
		d->lat[i] = false;
		return;
	}
	if (r->n)
		d->run[i] = 0;
	else if (d->run[i] < DCD_RUN && ++d->run[i] == DCD_RUN)
		d->lat[i] = true;
	if (d->lat[i])
		d->dcd = true;
}

static unsigned tw_take(Dual_t *d, const uint8_t *buf, unsigned n)
{
	bool same = n == d->last_n && d->age < d->window;

	for (unsigned i = 0; same && i < n; i++)
		same = buf[i] == d->last[i];
	if (same)
		return 0;
	memcpy(d->last, buf, n);
	d->last_n = (uint16_t)n;
	d->age = 0;
	return n;
}

// The wire's audio doesn't give both tones the same strength, and one wrong bit loses the packet: AFSK_Sample decides with
// the tones as they are, this with the 1200 Hz one 3 dB down and 3 dB up. On the IC-705 recording of 2026-12-24 that is
// 4 packets of 5 in place of 1. The energies are there already; a decision costs only its clock and its receiver.
static unsigned tw_slices(Dual_t *d, unsigned i, unsigned got, int32_t mark, int32_t space)
{
	for (unsigned k = 0; k < 2u; k++) {
		Slice_t *s = &d->s[i][k];
		bool level = k ? mark > space / 2 : mark / 2 > space;
		uint32_t was;
		unsigned n;

		if (level != s->level) {     // the bit clock as AFSK_Sample keeps it
			int32_t p = (int32_t)s->pll;
			s->pll = (uint32_t)(p - p / 4);
			s->level = level;
		}
		was = s->pll;
		s->pll += d->d[i].pll_inc;
		if (was < 0x80000000u && s->pll >= 0x80000000u) {
			n = tw_rxbit(&s->ax, level);
			if (n && !got)
				got = tw_take(d, s->ax.buf, n);
		}
	}
	return got;
}

static unsigned tw_dual_sample(Dual_t *d, int16_t x)
{
	int32_t y = ((int32_t)x * 32768 - (int32_t)d->prev * 29491) >> 16;   // (x - 0.9 x[-1]) / 2
	int32_t mark[2], space[2];
	unsigned n, got = 0;

	d->prev = x;
	if (d->age < d->window)
		d->age++;
	n = tw_afsk_sample(&d->d[0], x, &mark[0], &space[0]);
	if (n)
		got = tw_take(d, d->d[0].ax.buf, n);
	n = tw_afsk_sample(&d->d[1], (int16_t)y, &mark[1], &space[1]);
	if (n && !got)
		got = tw_take(d, d->d[1].ax.buf, n);
	got = tw_slices(d, 0, got, mark[0], space[0]);
	got = tw_slices(d, 1, got, mark[1], space[1]);
	tw_dcd(d, 0);
	tw_dcd(d, 1);
	return got;
}

static unsigned tw_dual_feed(Dual_t *d, int16_t x)   // one wire sample; every second one, the pair to the demodulators
{
	if (!d->odd) {
		d->acc = x;
		d->odd = true;
		return 0;
	}
	d->odd = false;
	return tw_dual_sample(d, (int16_t)((d->acc + x) / 2));
}

// ---- The repair. Samples missing on the wire, or noise, leave many packets with a single wrong line level, or one bit short.
// After a bad FCS every place in the frame is tried with its level changed, and with one bit more. The check is linear, so a
// place costs a few bits' work: the check from the start up to it (f), the check wanted behind it (r), and the bits between.
static uint16_t crc_bit(uint16_t c, unsigned b)
{
	return (uint16_t)(((c ^ b) & 1u) ? c >> 1 ^ 0x8408u : c >> 1);
}

static bool hist_at(const Hist_t *h, unsigned i) { return h->lv[i / 32u] >> (i & 31u) & 1u; }
static bool hist_bit(const Hist_t *h, unsigned i) { return hist_at(h, i) == hist_at(h, i - 1u); }   // NRZI, i from 1

static void hist_put(Hist_t *h, bool level)
{
	uint32_t b = 1u << (h->m & 31u);

	if (h->m >= HIST_BITS) {
		h->on = false;
		return;
	}
	if (level)
		h->lv[h->m / 32u] |= b;
	else
		h->lv[h->m / 32u] &= ~b;
	h->m++;
}

// One bit more: the count of 1s, the data bits and the check go on. False: six 1s, no frame has them (taken as data all the same).
static bool hdlc(unsigned bit, uint8_t *ones, uint16_t *n, uint16_t *crc)
{
	if (!bit && *ones == 5u) {       // stuffed
		*ones = 0;
		return true;
	}
	*ones = bit ? (uint8_t)(*ones + 1u) : 0;
	*crc = crc_bit(*crc, bit);
	(*n)++;
	return *ones < 6u;
}

static bool call_byte(uint8_t b)     // of an address: a letter, a digit or a space, its lowest bit 0
{
	uint8_t c = b >> 1;
	return !(b & 1u) && ((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == ' ');
}

// The frame with the change made: kind 0 none, 1 the level at `at` the other way, 2 a 1 put in after bit `at`. Up to max bytes.
static unsigned fix_bytes(const Hist_t *h, unsigned end, unsigned kind, unsigned at, uint8_t *out, unsigned max)
{
	uint8_t ones = 0, by = 0;
	uint16_t n = 0, crc = 0, was;

	for (unsigned i = 1; i <= end; i++)
		for (unsigned more = 0; more < (kind == 2u && i == at ? 2u : 1u); more++) {
			unsigned b = more ? 1u : hist_bit(h, i) ^ (kind == 1u && (i == at || i == at + 1u));
			was = n;
			if (!hdlc(b, &ones, &n, &crc))
				return 0;
			if (n == was)
				continue;
			by = (uint8_t)(by >> 1 | b << 7);
			if (n & 7u)
				continue;
			out[n / 8u - 1u] = by;
			if (n / 8u == max)
				return i == end || max < AX25_MAX_FRAME ? max : 0;
		}
	return n & 7u ? 0 : n / 8u;
}

// Only a frame that looks like one: calls, UI, no layer 3, and text without control or 8-bit characters. A frame with more
// wrong than was mended passes the 16-bit check now and then, and this stops about half of those.
static bool fix_sane(const uint8_t *f, unsigned n)
{
	unsigned a = 0;

	do {
		if (a + 9u > n || a > 63u)
			return false;
		for (unsigned k = 0; k < 6u; k++)
			if (!call_byte(f[a + k]))
				return false;
		a += 7u;
	} while (!(f[a - 1u] & 1u));
	if (a < 14u || f[a] != 0x03u || f[a + 1u] != 0xF0u)
		return false;
	for (a += 2u; a < n; a++)
		if (f[a] > 0x7Eu || (f[a] < 0x1Cu && f[a] != '\r' && f[a] != '\n'))
			return false;
	return true;
}

static void fix_drop(Dual_t *d, uint32_t ms)   // the packet that ended about then is in: no repair of its other copies
{
	for (unsigned i = 0; i < 6u; i++)
		if (d->h[i].held && ms - d->h[i].ms + FIX_NEAR <= 2u * FIX_NEAR) {
			d->h[i].held = false;
			if (d->fix.h == &d->h[i])
				d->fix.h = 0;
		}
}

static unsigned tw_rxbit(Ax25Rx_t *r, bool level)   // AX25_RxBit, and the levels kept
{
	Dual_t *d = &s_m->dual;
	Hist_t *h = r == &d->d[0].ax ? &d->h[0] : r == &d->d[1].ax ? &d->h[1] : r == &d->s[0][0].ax ? &d->h[2]
	            : r == &d->s[0][1].ax ? &d->h[3] : r == &d->s[1][0].ax ? &d->h[4] : &d->h[5];
	unsigned n = AX25_RxBit(r, level);

	if (!s_fix)
		return n;
	if (n)
		fix_drop(d, SYSTEM_Ms());
	if (h->held)
		return n;
	if (h->on)
		hist_put(h, level);
	if (r->sr != 0x7Eu)
		return n;
	if (h->on && !n && h->m >= FIX_MIN && !(d->last_n && d->age < d->window)) {
		uint8_t b[3];                // noise looks like this once in 300 times
		if (fix_bytes(h, h->m - 9u, 0, 0, b, 3u) == 3u && call_byte(b[0]) && call_byte(b[1]) && call_byte(b[2])) {
			h->held = true;
			h->on = false;
			h->ms = SYSTEM_Ms();
			return n;
		}
	}
	h->m = 0;                        // a new frame may start after this flag
	h->on = true;
	hist_put(h, level);
	return n;
}

static void fix_start(Fix_t *x, Hist_t *h)
{
	uint16_t crc = 0xFFFFu, n = 0, c;
	uint8_t ones = 0;

	x->h = h;
	x->end = (uint16_t)(h->m - 9u);
	x->bad1 = 0xFFFFu;
	x->bad2 = 0;
	for (unsigned i = 1; i <= x->end; i++)
		if (!hdlc(hist_bit(h, i), &ones, &n, &crc)) {
			if (x->bad1 == 0xFFFFu)
				x->bad1 = (uint16_t)i;
			x->bad2 = (uint16_t)i;
			ones = 0;
		}
	c = crc ^ 0xF0B8u;               // 0xF0B8 is what a good frame with its FCS leaves; back to the start, n steps
	for (unsigned i = 0; i < n; i++)
		c = c & 0x8000u ? (uint16_t)((uint16_t)(c ^ 0x8408u) << 1 | 1u) : (uint16_t)(c << 1);
	x->all = n;
	x->f = 0xFFFFu;
	x->r = c ^ 0xFFFFu;
	x->n = x->nq = 0;
	x->ones = x->onesq = 0;
	x->i = 1;
	x->q = 0;
}

static void fix_ahead(Fix_t *x)      // r at the places up to FIX_AHEAD - 1 after i - 1
{
	while (x->q < x->end && x->q + 1u < x->i + FIX_AHEAD - 1u) {
		x->q++;
		if (!hdlc(hist_bit(x->h, x->q), &x->onesq, &x->nq, &x->r))
			x->onesq = 0;
		x->ar[x->q % FIX_AHEAD] = x->r;
		x->an[x->q % FIX_AHEAD] = x->nq;
		x->ao[x->q % FIX_AHEAD] = x->onesq;
	}
}

static bool fix_try(const Fix_t *x, unsigned kind)   // the change at x->i: do the check and the whole bytes come out?
{
	uint16_t crc = x->f, n = x->n;
	uint8_t ones = x->ones;

	for (unsigned p = x->i; p <= x->end && p < x->i + FIX_AHEAD - 2u; p++) {
		unsigned k = p % FIX_AHEAD;
		if (!hdlc(hist_bit(x->h, p) ^ (kind == 1u && p <= x->i + 1u), &ones, &n, &crc))
			return false;
		if (kind == 2u && p == x->i && !hdlc(1u, &ones, &n, &crc))
			return false;
		if (kind == 1u && p == x->i && p < x->end)
			continue;
		if (p == x->end || (ones == x->ao[k] && p >= x->bad2))   // from here on as it was received
			return crc == x->ar[k] && !((n + x->all - x->an[k]) & 7u);
	}
	return false;
}

static unsigned fix_run(Dual_t *d, uint8_t *out)   // a part of the work; the length of a repaired frame, its FCS left off, or 0
{
	Fix_t *x = &d->fix;
	uint32_t now = SYSTEM_Ms();

	if (!x->h) {
		for (unsigned i = 0; i < 6u && !x->h; i++)
			if (d->h[i].held && now - d->h[i].ms >= FIX_WAIT)
				fix_start(x, &d->h[i]);
		return 0;                    // the start is this drain's part
	}
	for (unsigned c = 0; c < FIX_STEP; c++) {
		if (x->i > x->end || x->i > x->bad1) {   // tried all, or behind six 1s that no later change mends
			x->h->held = false;
			x->h = 0;
			return 0;
		}
		fix_ahead(x);
		for (unsigned kind = 1; kind <= 2u; kind++) {
			unsigned n;
			if (kind == 2u && hist_bit(x->h, x->i))
				continue;            // a 1 more gives the same anywhere in a row of 1s: tried once, after the 0
			if (!fix_try(x, kind))
				continue;
			n = fix_bytes(x->h, x->end, kind, x->i, out, AX25_MAX_FRAME);
			if (n >= 18u && AX25_Fcs(out, n - 2u) == (uint16_t)(out[n - 2u] | out[n - 1u] << 8) && fix_sane(out, n - 2u)) {
				uint32_t ms = x->h->ms;
				fix_drop(d, ms);
				return n - 2u;
			}
		}
		if (!hdlc(hist_bit(x->h, x->i), &x->ones, &x->n, &x->f))
			x->ones = 0;
		x->i++;
	}
	return 0;
}

static void filters(bool flat)       // REG_2B bits 10, 9, 8: receive high-pass, low-pass, de-emphasis off
{
	s_flat = flat;
	BK4819_WriteRegister(0x2B, flat ? (uint16_t)(s_keep2b | 0x0700u) : s_keep2b);
}

static uint32_t src_freq(uint8_t src)
{
	uint32_t f;

	if (src == SRC_VFO)
		return gVfo.freq;
	if (src == SRC_TYPED)
		return s_keep.typed;
#if __has_include("radio/aprsfreq.h")   // SQ3A Edition has a setting for it
	f = APP_AprsFrequency();
	return LISTEN_OK(f) ? f : APRS_FREQ;
#else
	(void)f;
	return APRS_FREQ;
#endif
}

/* listen on the chosen source's frequency: the receiver retuned, the filters as chosen, the demodulators from the start */
static void tune(void)
{
	s_note = 0;
	s_freq = src_freq(s_keep.src);
	if (!s_listen)
		return;
	RADIO_ProbeListen(s_freq);
	filters(s_flat);
	tw_dual_init(&s_m->dual, DEMOD_RATE);
	s_redraw = true;
}

static void save(void)
{
	s_keep.flat = (uint8_t)(s_flat | (s_fix ? 0 : 2u) | (s_wire ? 4u : 0) | (s_bt ? 8u : 0));   // so what 0.4 kept means with the repair, on the DAC
	s_dirty = s_st && s_st->save(KEEP_KEY, &s_keep, sizeof s_keep) != sizeof s_keep;
}

/* one typed digit; the sixth makes a frequency in kHz */
static void digit(int d)
{
	uint32_t khz = 0;

	s_entry[s_entry_n++] = (char)('0' + d);
	s_entry[s_entry_n] = 0;
	s_note = 0;
	s_redraw = true;
	if (s_entry_n < 6u)
		return;
	for (unsigned i = 0; i < 6u; i++)
		khz = khz * 10u + (uint32_t)(s_entry[i] - '0');
	s_entry_n = 0;
	s_entry[0] = 0;
	if (!LISTEN_OK(khz * 100u)) {
		s_note = "130-520 MHZ ONLY";
		return;
	}
	s_keep.typed = khz * 100u;
	s_keep.src = SRC_TYPED;
	tune();
	save();
}

static void step_src(int dir)
{
	uint8_t n = s_keep.typed ? SRC_N : SRC_TYPED;   // TYPED only once there is one

	s_keep.src = (uint8_t)((s_keep.src + n + (unsigned)dir) % n);
	tune();
	save();
}

enum { TO_CABLE = 1, TO_PHONE = 2 };

static unsigned kiss_put(uint8_t cmd, const uint8_t *f, unsigned n, unsigned to)   // one frame on port 0; dropped whole where it can't
{                                                                                  // be taken. Returns where it was
	uint8_t *b = s_m->kiss;
	unsigned o = 0, done = 0;

	b[o++] = FEND;
	b[o++] = cmd;
	for (unsigned i = 0; i < n; i++) {
		if (f[i] == FEND) {
			b[o++] = FESC;
			b[o++] = TFEND;
		} else if (f[i] == FESC) {
			b[o++] = FESC;
			b[o++] = TFESC;
		} else
			b[o++] = f[i];
	}
	b[o++] = FEND;
	if ((to & TO_CABLE) && s_se && s_se->write(b, (uint16_t)o) == o)
		done |= TO_CABLE;
	if ((to & TO_PHONE) && BLE_Put(b, o))
		done |= TO_PHONE;
	return done;
}

static void kiss_send(const uint8_t *f, unsigned n)
{
	unsigned done = kiss_put(K_DATA, f, n, TO_CABLE | TO_PHONE);

	if (done & TO_CABLE)
		s_kiss++;
	if (done & TO_PHONE)
		s_bkiss++;
}

static void heard(const uint8_t *f, unsigned n, bool fixed)
{
	char text[96];

	s_frames++;
	kiss_send(f, n);
	if (!AX25_ToText(f, n, text, sizeof text))
		return;
	for (unsigned i = LINES - 1u; i; i--)
		memcpy(s_m->line[i], s_m->line[i - 1u], sizeof s_m->line[0]);
	s_m->line[0][0] = '+';           // repaired: a wrong character is possible
	memcpy(s_m->line[0] + fixed, text, 21u - fixed);
	s_m->line[0][21] = 0;
	s_redraw = true;
}

/* ------------------------------------------------------------------ transmit */
static bool busy(uint32_t now) { return now - s_dcd_ms < DCD_HOLD; }

// 0.91: while a station is on, its packets wait. Sent at once, they disturbed the next one of the same transmission: of long frames right after
// another 1 of 6 was heard, of others 12 of 13. The phone could not answer into a busy channel anyway.
static bool phone_waits(uint32_t now)
{
	if (!busy(now))
		s_free_ms = now;
	return now - s_free_ms < HOLD_MAX && now != s_free_ms;
}

static void refuse(const char *why)
{
	s_den++;
	s_note = why;
	s_redraw = true;
}

// Why a frame can't go out now, or 0. The channel is checked on the frequency listened to, so the radio must transmit
// there: the VFO with no shift and no sub-audio tone (that would be mixed into the AFSK). DCD needs the demodulators
// running: not while REC, not without the wire.
static const char *tx_why(void)
{
	if (s_keep.src != SRC_VFO)
		return "TX: SOURCE VFO ONLY";
	if (!s_stream)
		return "TX: NO WIRE, NO DCD";
	if (s_rec)
		return "TX: NOT WHILE REC";
	if (gVfo.tx_freq && gVfo.tx_freq != gVfo.freq)
		return "TX: VFO HAS A SHIFT";
	if (gVfo.tx_tone)
		return "TX: VFO HAS A TONE";
	return RADIO_TxRefusal();
}

static unsigned number(const char **p)
{
	unsigned v = 0;

	while (**p >= '0' && **p <= '9' && v < 10000u)
		v = v * 10u + (unsigned)(*(*p)++ - '0');
	return v;
}

static void link_ask(const char *p)  // "240 3": ms, and events that may be skipped. What came of it is in the diagnostics
{
	unsigned ms = number(&p);

	if (*p == ' ')
		p++;
	(void)BLE_Ask(ms, number(&p));
}

static void queue_drop(unsigned i)   // one of the waiting frames
{
	s_qn--;
	for (; i < s_qn; i++)
		s_m->q[i] = s_m->q[i + 1u];
}

static void queue_phone_drop(void)   // the phone's go when it may not, or is gone
{
	for (unsigned i = s_qn; i--; )
		if (s_m->q[i].phone) {
			queue_drop(i);
			s_den++;
			s_redraw = true;
		}
}

static void kiss_frame_end(Kin_t *k, bool phone)   // a whole KISS frame
{
	if (!k->got || k->port)          // empty, or another port: not ours
		return;
	if (k->c != K_DATA) {            // a parameter: one byte, but for I
		uint8_t v = k->b[0];
		k->b[k->n < 12u ? k->n : 11u] = 0;
		if (k->c == K_HARD && k->n && v == 'I')
			link_ask((const char *)k->b + 1);
		else if (k->n == 1u) {
			if (k->c == K_TXDELAY)
				s_txdelay = (uint16_t)(v * 10u);
			else if (k->c == K_P)
				s_persist = v;
			else if (k->c == K_SLOT)
				s_slot = (uint16_t)(v * 10u);
			else if (k->c == K_HARD && (v == 'D' || v == 'd')) {
				*(phone ? &s_bdiag : &s_diag) = v == 'D';
				s_diag_ms = SYSTEM_Ms();
				s_dg_gap = s_dg_own = s_late = 0;
			}
		}
		return;
	}
	if (phone && !s_btx)
		refuse("BT TX: PRESS 0");
	else if (s_qn == QUEUE)
		refuse("TX: QUEUE FULL");
	else if (k->bad || k->n < AX25_MIN_FRAME - 2u)
		refuse("TX: BAD FRAME");
	else if (tx_why())
		refuse(tx_why());
	else {
		Out_t *q = &s_m->q[s_qn];
		uint16_t f = AX25_Fcs(k->b, k->n);
		memcpy(q->b, k->b, k->n);
		q->b[k->n] = (uint8_t)f;
		q->b[k->n + 1u] = (uint8_t)(f >> 8);
		q->n = (uint16_t)(k->n + 2u);
		q->phone = phone;
		if (!s_qn++)
			s_next = SYSTEM_Ms();
	}
}

static void kiss_byte(Kin_t *k, uint8_t b, bool phone)
{
	if (b == FEND) {
		if (k->in)
			kiss_frame_end(k, phone);
		k->in = true;
		k->got = k->esc = k->bad = false;
		k->n = 0;
		return;
	}
	if (!k->in)
		return;
	if (!k->got) {                   // the command: port in the high nibble, command in the low
		k->got = true;
		k->port = (uint8_t)(b >> 4);
		k->c = (uint8_t)(b & 0x0Fu);
		return;
	}
	if (b == FESC) {
		k->esc = true;
		return;
	}
	if (k->esc) {
		b = b == TFEND ? FEND : b == TFESC ? FESC : b;
		k->esc = false;
	}
	if (k->n < AX25_MAX_FRAME - 2u)
		k->b[k->n++] = b;
	else
		k->bad = true;
}

static void kiss_in(void)            // what the PC sent since the last tick
{
	uint8_t b[64];
	uint16_t n;

	if (!s_se || !s_m)
		return;
	for (unsigned r = 0; r < 8u && (n = s_se->read(b, sizeof b)) != 0; r++) {
		s_lastin = SYSTEM_Ms();
		for (uint16_t i = 0; i < n; i++)
			kiss_byte(&s_m->from[0], b[i], false);
	}
}

/* ------------------------------------------------------------------ the phone */
static const char BT_ON[] = "BT ON: UV5R TNC";

static void bt_in(void)
{
	uint8_t b[32];
	unsigned n;

	if (!BLE_Listening()) {
		s_bdiag = false;
		queue_phone_drop();
	} else if (s_note == BT_ON) {    // the count of its packets takes the row
		s_note = 0;
		s_redraw = true;
	}
	if (BLE_Broken())                // bytes were lost: what is under way must not go on the air, up to the next FEND
		s_m->from[1].in = false;
	while ((n = BLE_Get(b, sizeof b)) != 0)
		for (unsigned i = 0; i < n; i++)
			kiss_byte(&s_m->from[1], b[i], true);
}

static void bt_set(bool on)
{
	memset(&s_m->from[1], 0, sizeof s_m->from[1]);
	queue_phone_drop();
	s_bdiag = s_btx = false;
	if (!on)
		BLE_Stop();
	s_bt = on && BLE_Start();
	s_note = s_bt ? BT_ON : on ? "NO BLUETOOTH" : "BT OFF";
}

static uint16_t tone_word(uint16_t hz) { return (uint16_t)(((uint32_t)hz * 1032444u + 50000u) / 100000u); }

// The frame as Bell 202, 1200 bits a second timed on the raw clock. The one-tone generator with its monitor off:
// RADIO_TxTone(17, false) sets it up (1000 Hz), then each bit writes the tone's word (REG_71) and no second tone (REG_72).
static bool send_afsk(const uint8_t *frame, unsigned len, unsigned pre)
{
	Ax25Tx_t t;
	const uint16_t mark = tone_word(1200), space = tone_word(2200);
	uint32_t t0, tps = SYSTEM_TicksPerSec(), k = 0, late;
	int lv;

	if (!RADIO_TxTone(17, false))
		return false;
	AX25_TxStart(&t, frame, len, pre, 3u);
	t0 = SYSTEM_Raw();
	while ((lv = AX25_TxNext(&t)) >= 0) {
		BK4819_WriteRegister(0x71, lv ? mark : space);
		BK4819_WriteRegister(0x72, 0);
		k++;
		while ((late = SYSTEM_Raw() - t0) < k * (tps / 8u) / 150u)   // k / 1200 s
			;
		late = (late - k * (tps / 8u) / 150u) * 1000u / (tps / 100u);
		if (late > s_late)           // Bluetooth's connection events hold this loop up too
			s_late = late;
		if (!(k & 63u))
			SYSTEM_WatchdogClear();
	}
	RADIO_TxToneOff();
	return true;
}

static void air_send(void)           // the oldest one waiting
{
	unsigned pre = ((uint32_t)s_txdelay * 3u + 19u) / 20u;   // a flag is 6.67 ms
	const char *why = tx_why();
	bool ok;

	if (why) {
		queue_drop(0);
		refuse(why);
		return;
	}
	if (pre < PRE_MIN)
		pre = PRE_MIN;
	if (pre > PRE_MAX)
		pre = PRE_MAX;
	BK4819_WriteRegister(0x2B, s_keep2b);   // the radio's own filters while it transmits
	ok = RADIO_StartTx();
	if (ok) {
		ok = send_afsk(s_m->q[0].b, s_m->q[0].n, pre);
		RADIO_EndTx();
	}
	queue_drop(0);
	s_next = SYSTEM_Ms() + s_slot;   // the next one: a slot to listen first
	RADIO_ProbeBegin();              // RADIO_StartTx ended the probe; listen again
	RADIO_ProbeListen(s_freq);
	filters(s_flat);
	tw_dual_init(&s_m->dual, DEMOD_RATE);
	s_resync = 2;
	s_seen = SYSTEM_Ms();            // the wire gets its time again
	if (ok) {
		s_txn++;
		s_note = 0;
		s_redraw = true;
	} else
		refuse("TX: REFUSED");
}

static void csma(void)
{
	uint32_t now = SYSTEM_Ms();

	if (!s_qn || (int32_t)(now - s_next) < 0)
		return;
	if (tx_why()) {                  // changed while it waited (REC, the source, the VFO)
		queue_drop(0);
		refuse(tx_why());
		return;
	}
	if (now - s_lastin < 40u) {      // the core's serial guard wants 40 ms of quiet on the cable before a transmission
		s_next = now + 20u;
		return;
	}
	if (busy(now)) {
		s_next = now + s_slot;
		return;
	}
	s_rnd = s_rnd * 1103515245u + 12345u;
	if (s_persist == 255u || (uint8_t)(s_rnd >> 24) < s_persist)
		air_send();
	else
		s_next = now + s_slot;
}

/* ------------------------------------------------------------------ the input without the wire */
// The radio chip's audio and the right output of the processor's DAC meet before the volume knob. With that output let go of,
// the converter reads the sound there, from inside (its channel 15). Found by cvhviz in Bandit (docs/RE-NOTES.md there); this
// is the way of the SSTV app (OK1CDJ, sstv_dac.h), tried on two NRFB radios. No pin is driven or pulled. Key beeps are not heard meanwhile.
#ifndef DAC_HOST                         // tests/app_host.c has words of its own
#define DAC_ADC   REG32(0x001E3100u)     // the converter, as driver/wire.c
#define DAC_MUX   REG32(0x001E19ECu)     // bits 24-30: the DAC outputs' switches to channel 15, 0x73 all off
#define DAC_CON1  REG32(0x001E19C4u)     // the DAC's analog side
#define DAC_PLL   REG32(0x001E0044u)     // bit 18, and the next two's bits 6 and 19, P33 4 bit 0: the channel's other sources
#define DAC_WLA4  REG32(0x001E1910u)
#define DAC_WLA25 REG32(0x001E1964u)
#define DAC_CLOCK REG32(0x001E0604u)     // Timer 2's count, 16 bits, SYSTEM_TicksPerSec of them a second (driver/system.c)
#define DAC_P33()    P33_Read(4)
#define DAC_P33_SET(v) P33_Write(4, (v))
#endif
#define DAC_RIGHT (1u << 25 | 1u << 21)  // the right output's two enables, both on while the DAC is open
#define DAC_LET   (1u << 21)             // the one turned off: the audio then rests at 414 of 1023 (NRFB)
#define DAC_WORD  0x0F4Au                // channel 15, 4 us a conversion
static uint32_t s_dac_w;                 // where the next sample goes
static int16_t  s_dac_last;
#define KEPT      (s_wire ? 0 : (int32_t)WIRE_BLOCK)   // the block the DAC input keeps back is not missing
#define GAP_MIN   3u                     // samples a block may be late without any missing
#define FLAT_MAX  48u                    // 2 ms: samples in a row the same, a line as far as this
#define GAP_MAX   240u                   // 10 ms: more is a stop, left to wire_restart and the overrun
static uint16_t s_dac_t;                 // DAC_CLOCK at the last block
static uint32_t s_dac_frac, s_dac_khz;   // the clock's remainder, its counts a ms
static int32_t  s_dac_lag, s_dac_was_lag;   // samples the clock is ahead, now and when the block kept back came
static int16_t  s_dac_blk[WIRE_BLOCK], s_dac_out;   // that block; the last sample put into the ring
static bool     s_dac_kept;
static volatile uint32_t s_dac_fill;     // samples put in for missing ones
static uint32_t s_dac_held;              // samples the system had put in itself (1.0.28), made a line
static int16_t  s_flat_v;                // the last sample taken, and how often it has come again since (held back)
static uint32_t s_flat_n;
static volatile uint32_t s_dac_turns;    // times the battery reading had turned the converter back to PC6
static uint32_t s_dac_was[4];            // the mux and the other sources as they were
static uint8_t  s_dac_p33;
static bool     s_dac_on;

static void dac_put(int16_t v)
{
	s_m->ring[s_dac_w] = v;
	s_dac_w = s_dac_w + 1u == RING ? 0 : s_dac_w + 1u;
}

// Where in the block kept back the samples are missing: at its largest step
static uint32_t dac_cut(void)
{
	uint32_t at = 0;
	int32_t most = -1;

	for (uint32_t i = 0; i < WIRE_BLOCK; i++) {
		int32_t d = s_dac_blk[i] - (i ? s_dac_blk[i - 1u] : s_dac_out);
		if (d < 0)
			d = -d;
		if (d > most) {
			most = d;
			at = i;
		}
	}
	return at;
}

static void dac_flush(uint32_t gap)      // the block kept back into the ring, a straight line over so many missing samples
{
	uint32_t cut = gap ? dac_cut() : 0;

	for (uint32_t i = 0; i < WIRE_BLOCK; i++) {
		if (gap && i == cut) {
			int32_t a = i ? s_dac_blk[i - 1u] : s_dac_out;
			for (uint32_t k = 1; k <= gap; k++)
				dac_put((int16_t)(a + (s_dac_blk[i] - a) * (int32_t)k / (int32_t)(gap + 1u)));
		}
		dac_put(s_dac_blk[i]);
	}
	s_dac_out = s_dac_blk[WIRE_BLOCK - 1u];
	s_dac_fill += gap;
}

// In the wire's interrupt.
// While a phone is connected Bluetooth holds the interrupts for 13 samples at each connection event (recorded, 2026-12-28, 255 ms): 0.65
// bits gone at one place, and the rest of the packet that much early. The block it happens in comes late by as many. Each block is
// kept back until the next one tells: during a battery reading the system stops the sampling and then puts the samples in itself, so
// a late block with others right behind it misses nothing (0.73 filled those in again).
// The battery is read with the same converter, which goes back to PC6 then: that block is PC6's, in part at least. The last good
// sample stands in for it, 1.3 ms (1.6 bits). The clock is the timer's own count: SYSTEM_Raw is not made for interrupts.
static void dac_tap(const int16_t *x, uint32_t n)
{
	bool good = (DAC_ADC >> 8 & 15u) == 15u;
	uint16_t now = (uint16_t)DAC_CLOCK;
	uint32_t due = (uint32_t)(uint16_t)(now - s_dac_t) * (WIRE_RATE / 1000u) + s_dac_frac, came;

	if (!good) {
		DAC_ADC = DAC_WORD;
		DAC_ADC |= 0x10u;
		DAC_ADC |= 0x40u;
		s_dac_turns++;
	}
	s_dac_t = now;
	came = due / s_dac_khz;
	s_dac_frac = due - came * s_dac_khz;
	if (s_dac_kept) {
		uint32_t gap;
		s_dac_lag += (int32_t)came - (int32_t)n;
		if (s_dac_lag < 0)               // the clock was set at a late block
			s_dac_lag = 0;
		gap = (uint32_t)(s_dac_lag < s_dac_was_lag ? s_dac_lag : s_dac_was_lag);
		if (gap < GAP_MIN || gap > GAP_MAX || came < n / 4u)
			gap = 0;
		dac_flush(gap);
		s_dac_lag -= (int32_t)gap;
		if (s_dac_lag > (int32_t)GAP_MAX && came >= n / 4u)   // a stop: wire_restart and the overrun see to it
			s_dac_lag = 0;
	}
	s_dac_kept = true;
	s_dac_was_lag = s_dac_lag;
	for (uint32_t i = 0; i < WIRE_BLOCK; i++)
		s_dac_blk[i] = good ? x[i] : s_dac_last;
	if (good)
		s_dac_last = x[n - 1u];
}

static bool dac_start(void)
{
	if (s_dac_on || (!(DAC_CON1 & DAC_RIGHT) && gBtLe.step))   // opening the DAC under Bluetooth can restart the radio (fmrx.c)
		return false;
	if (!FMRX_BeepPrepare() || (DAC_CON1 & DAC_RIGHT) != DAC_RIGHT)   // the FM radio has it
		return false;
	s_dac_w = 0;
	s_dac_last = (int16_t)((414 - 512) * 16);
	s_dac_out = s_dac_last;
	s_dac_kept = false;
	s_dac_lag = s_dac_was_lag = 0;
	s_dac_frac = 0;
	s_dac_khz = SYSTEM_TicksPerSec() / 1000u;
	if (!WIRE_Start(dac_tap))
		return false;
	s_dac_on = true;
	s_dac_was[0] = DAC_MUX;
	s_dac_was[1] = DAC_PLL;
	s_dac_was[2] = DAC_WLA4;
	s_dac_was[3] = DAC_WLA25;
	s_dac_p33 = DAC_P33();
	if (s_dac_p33 & 1u) DAC_P33_SET((uint8_t)(s_dac_p33 & ~1u));   // Bluetooth's too: written only if there is something to turn off
	if (s_dac_was[1] & 1u << 18) DAC_PLL &= ~(1u << 18);
	if (s_dac_was[2] & 1u << 6) DAC_WLA4 &= ~(1u << 6);
	if (s_dac_was[3] & 1u << 19) DAC_WLA25 &= ~(1u << 19);
	DAC_MUX = (DAC_MUX & ~(0x7Fu << 24)) | 0x71u << 24;
	DAC_CON1 &= ~DAC_LET;
	return true;                         // the first block finds the converter on PC6 and turns it
}

static unsigned dac_sources(void)    // for the diagnostics: what should be off on channel 15 and is on: 1 P33, 2, 4, 8 the others, 16 the
{                                    // output itself, 32 the switches moved
	return !s_dac_on ? 0 : (DAC_P33() & 1u) | (DAC_PLL >> 18 & 1u) << 1 | (DAC_WLA4 >> 6 & 1u) << 2 | (DAC_WLA25 >> 19 & 1u) << 3
	       | (DAC_CON1 & DAC_LET ? 16u : 0) | ((DAC_MUX >> 24 & 0x7Fu) != 0x71u ? 32u : 0);
}

static void dac_stop(void)
{
	if (!s_dac_on)
		return;
	s_dac_on = false;
	WIRE_Stop();
	DAC_CON1 |= DAC_LET;
	DAC_MUX = (DAC_MUX & ~(0x7Fu << 24)) | (s_dac_was[0] & 0x7Fu << 24);
	if (s_dac_was[1] & 1u << 18) DAC_PLL |= 1u << 18;
	if (s_dac_was[2] & 1u << 6) DAC_WLA4 |= 1u << 6;
	if (s_dac_was[3] & 1u << 19) DAC_WLA25 |= 1u << 19;
	if (s_dac_p33 & 1u) DAC_P33_SET(s_dac_p33);
}

/* ------------------------------------------------------------------ the input, either one */
static bool stream_start(void)       // the samples into an empty ring, from its beginning
{
	for (unsigned i = 0; i < RING; i++)
		s_m->ring[i] = EMPTY;
	s_rd = 0;
	s_resync = 0;
	return s_wire ? s_claimed && s_io->analog_stream(PIN_WIRE, WIRE_RATE, s_m->ring, RING) : dac_start();
}

static void stream_stop(void)
{
	dac_stop();
	if (s_claimed)
		s_io->analog_stop();
}

static void input_stop(void)
{
	stream_stop();
	if (s_claimed)
		s_io->pin_release(PIN_WIRE);
	s_claimed = s_stream = false;
}

static void stats_clear(void)
{
	s_ovr = s_gap = s_rst = s_miss = 0;
	s_def = 0;
	s_def_n = 0;
	s_def_ok = false;
	s_jump = s_win = s_clean = 0;
	s_dac_turns = s_dac_fill = s_dac_held = 0;
	s_since = s_stat = SYSTEM_Ms();
}

static void input_start(void)        // s_why says what is wrong; A/B can still choose the other input then
{
	s_why = 0;
	if (s_wire && !s_io)
		s_why = "NO IO FEATURE";
	else {
		if (s_wire)
			s_claimed = s_io->pin_claim(PIN_WIRE, IO_MODE_IN);
		s_stream = stream_start();
		if (!s_stream)
			s_why = s_wire ? "WIRE BUSY" : "NO DAC";
	}
	s_open = s_seen = SYSTEM_Ms();   // the samples start now: what came before is no stall and nothing missing
	s_t = SYSTEM_Raw();
	s_lo = 32767;
	s_hi = -32768;
	s_pp = s_count = s_pk = 0;
	stats_clear();
	s_def = -KEPT;
	s_flat_n = 0;
}

static void input_toggle(void)       // A/B: the DAC's output or the wire
{
	input_stop();
	s_wire = !s_wire;
	tw_dual_init(&s_m->dual, DEMOD_RATE);
	input_start();
	save();
	s_redraw = true;
}

static void enter(void)
{
	const IoFeature_t *io = (const IoFeature_t *)SYS_Feature(SYS_FEATURE_IO, IO_FEATURE_REV);
	const SerialFeature_t *se = (const SerialFeature_t *)SYS_Feature(SYS_FEATURE_SERIAL, SERIAL_FEATURE_REV);
	const StorageFeature_t *st = (const StorageFeature_t *)SYS_Feature(SYS_FEATURE_STORE, 1u);   // load and save are all it takes, and systems before 1.0.28 have no more
	const InputFeature_t *in = (const InputFeature_t *)SYS_Feature(SYS_FEATURE_INPUT, INPUT_FEATURE_REV);
	const uint16_t io_need = (uint16_t)(offsetof(IoFeature_t, analog_stop) + sizeof(io->analog_stop));
	const uint16_t se_need = (uint16_t)(offsetof(SerialFeature_t, release) + sizeof(se->release));

	s_frames = s_kiss = s_bkiss = 0;
	s_bt = false;
	s_def_frac = 0;
	s_qn = 0;
	s_btx = false;
	s_late = 0;
	s_txdelay = 300u;                // until the host says: 300 ms of flags, p = 63, a 100 ms slot
	s_persist = 63u;
	s_slot = 100u;
	s_txn = s_den = 0;
	s_free_ms = SYSTEM_Ms();
	s_lastin = s_dcd_ms = s_free_ms - DCD_HOLD;
	s_rnd = SYSTEM_Raw();
	s_rec = false;
	rec_reset();
	s_claimed = s_stream = s_listen = s_flat = false;
	s_redraw = true;
	s_why = 0;
	s_note = 0;
	s_entry_n = 0;
	s_entry[0] = 0;
	s_dirty = false;
	s_st = st && st->size >= offsetof(StorageFeature_t, save) + sizeof(st->save) ? st : 0;
	if (!s_st || s_st->load(KEEP_KEY, &s_keep, sizeof s_keep) != sizeof s_keep || s_keep.src >= SRC_N
	    || (s_keep.typed && !LISTEN_OK(s_keep.typed)) || (s_keep.src == SRC_TYPED && !s_keep.typed))
		memset(&s_keep, 0, sizeof s_keep);
	s_diag = s_bdiag = false;
	s_dg_gap = s_dg_own = s_dg_ovr = s_dg_rst = 0;
	s_fix = !(s_keep.flat & 2u);
	s_wire = (s_keep.flat & 4u) != 0;
	s_fixed = 0;
	s_freq = src_freq(s_keep.src);
	s_io = io && io->size >= io_need ? io : 0;
	s_se = se && se->size >= se_need && se->claim() ? se : 0;
	s_in = in && in->size >= sizeof(InputFeature_t) && in->claim(INPUT_BIT(KEY_HASH)) ? in : 0;
	// BLUETOOTH on in the radio's menu: the system's serial link costs 110 samples a second on 1.0.28, also beside ours to a phone
	// (7 without it; measured). It comes back by itself after leave. Before malloc: a heap of Bluetooth's goes with it.
	if (gMonBt && !BT_IsConnected())     // somebody controls the radio over it: left on, and said on the last row
		BT_Init(0);
	s_remote = gMonBt && BT_IsConnected();
	s_m = (Mem_t *)malloc(sizeof *s_m);
	if (!s_m) {
		s_why = "NO MEMORY";
		return;
	}
	memset(s_m->line, 0, sizeof s_m->line);
	memset(s_m->from, 0, sizeof s_m->from);
	tw_dual_init(&s_m->dual, DEMOD_RATE);

	if (!gBtLe.step)                 // the DAC open before Bluetooth starts, on the wire too: A/B may want it later
		(void)FMRX_BeepPrepare();
	if (s_keep.flat & 8u)            // before the samples run: it takes a while. After s_m: that must not be from a heap that goes with it
		bt_set(true);

	RADIO_ProbeBegin();
	s_keep2b = BK4819_ReadRegister(0x2B);
	RADIO_ProbeListen(s_freq);
	s_listen = true;
	filters((s_keep.flat & 1u) != 0);

	input_start();
}

static void leave(void)
{
	s_qn = 0;
	if (s_dirty)
		save();
	input_stop();                    // before the ring goes
	if (s_listen) {
		BK4819_WriteRegister(0x2B, s_keep2b);
		RADIO_ProbeEnd();
	}
	if (s_se)
		s_se->release();
	if (s_in)
		s_in->release(INPUT_BIT(KEY_HASH));
	s_in = 0;
	free(s_m);                       // before Bluetooth goes: it may be from Bluetooth's heap, if the radio had it on
	s_m = 0;
	BLE_Stop();
	s_bt = false;
	s_io = 0;
	s_se = 0;
	s_st = 0;
	s_claimed = s_stream = s_listen = false;
}

static void rec_toggle(void)         // #: the audio to the cable, or back to KISS
{
	if (!s_se || !s_listen)
		return;
	s_rec = !s_rec;
	if (s_rec && s_qn) {             // no DCD while recording: the waiting frames go
		s_qn = 0;
		refuse("TX: NOT WHILE REC");
	}
	rec_reset();
	tw_dual_init(&s_m->dual, DEMOD_RATE);
	s_redraw = true;
}

static void hash_edges(void)         // the claimed #: its presses arrive as edges, not as key() calls
{
	InputEdge_t e[4];
	uint8_t n;

	if (!s_in)
		return;
	while ((n = s_in->edges(e, 4)) != 0)
		for (uint8_t i = 0; i < n; i++)
			if (e[i].contact == KEY_HASH && e[i].down)
				rec_toggle();
}

static AppsResult_t key(KEY_Code_t k)
{
	int d = KEY_Digit(k);

	if (k == KEY_ACT_EXIT) {
		if (!s_entry_n)
			return APPS_EXIT;
		s_entry_n = 0;               // EXIT while typing: the digits go, the app stays
		s_entry[0] = 0;
		s_redraw = true;
		return APPS_STAY;
	}
	if (!s_listen)
		return APPS_STAY;
	if (!d && !s_entry_n) {          // no frequency begins with it
		s_btx = s_bt && !s_btx;
		if (!s_btx)
			queue_phone_drop();
		s_note = s_btx ? "BT TX ALLOWED" : s_bt ? "BT TX OFF" : "V/M: BLUETOOTH FIRST";
		s_redraw = true;
	} else if (d >= 0)
		digit(d);
	else if (k == KEY_UP || k == KEY_DOWN)
		step_src(k == KEY_UP ? 1 : -1);
	else if (k == KEY_MENU) {
		if (s_flat)                  // STD+, FLAT+, STD, FLAT; + is with the repair
			s_fix = !s_fix;
		filters(!s_flat);
		tw_dual_init(&s_m->dual, DEMOD_RATE);
		save();
		s_redraw = true;
	} else if (k == KEY_HASH && !s_in)   // a claimed # comes as edges (hash_edges), not here
		rec_toggle();
	else if (k == KEY_AB)
		input_toggle();
	else if (k == KEY_VM) {
		input_stop();                // its start can turn channel 15's other sources on again: the DAC is let go of after it
		bt_set(!s_bt);
		tw_dual_init(&s_m->dual, DEMOD_RATE);
		input_start();
		save();
		s_redraw = true;
	}
	else if (k == KEY_STAR) {
		memset(s_m->line, 0, sizeof s_m->line);
		s_pk = 0;
		stats_clear();
		s_txn = s_den = 0;
		s_note = 0;
		s_m->dual.d[0].ax.bad_fcs = s_m->dual.d[1].ax.bad_fcs = 0;
		s_redraw = true;
	}
	return APPS_STAY;
}

static void miss_from(int32_t def)   // the count of missing samples goes on from here, in a new window
{
	s_def = def;
	s_def_n = 0;
	s_def_ok = false;
}

// The wire's sampling stopped by itself (no samples for STALL_MS): stopped and started again, from the ring's beginning.
// The system tells nobody; before 0.4.4 only leaving and opening the app brought it back.
static void wire_restart(void)
{
	stream_stop();
	s_stream = stream_start();       // refused: tried again after STALL_MS
	tw_dual_init(&s_m->dual, DEMOD_RATE);
	miss_from((int32_t)s_miss - KEPT);   // the stall itself is counted in s_rst, not as missing samples
	s_seen = SYSTEM_Ms();
	s_rst++;
	s_dg_rst++;
	s_rst_s = (s_seen - s_open) / 1000u;
	s_redraw = true;
}

static void sample(int16_t x)        // one sample to the demodulators
{
	unsigned n = tw_dual_feed(&s_m->dual, x);

	if (n)
		heard(s_m->dual.last, n, false);
}

// Since 1.0.28 the system notices a late interrupt itself and repeats the last sample for the missing ones. The step at the end of such
// a flat piece disturbs the demodulators more than a line does. Here and not in the interrupt: there the same work made it late, and 90
// to 130 samples a second were lost by it (0.93's first try, measured).
static void smooth(int16_t x)
{
	int32_t a = s_flat_v, n = (int32_t)s_flat_n;

	if (x == s_flat_v && s_flat_n < FLAT_MAX) {
		s_flat_n++;
		return;
	}
	for (int32_t k = 1; k <= n; k++)     // longer ones are battery readings, or silence
		sample((int16_t)(n >= (int32_t)GAP_MIN && s_flat_n < FLAT_MAX ? a + (x - a) * k / (n + 1) : a));
	if (s_flat_n >= GAP_MIN && s_flat_n < FLAT_MAX)
		s_dac_held += s_flat_n;
	s_flat_v = x;
	s_flat_n = 0;
	sample(x);
}

// every slot the wire filled since the last tick: read, marked EMPTY, demodulated; at most one ring's worth
static void drain(void)
{
	int16_t *r = s_m->ring;
	uint32_t now = SYSTEM_Raw(), tps = SYSTEM_TicksPerSec(), ticks = now - s_t;
	uint32_t ms10 = (uint32_t)((uint64_t)ticks * 10000u / tps);
	uint32_t ms = ms10 / 10u, q;
	uint64_t due = (uint64_t)ticks * WIRE_RATE + s_def_frac;
	unsigned k;

	if (ms10 > s_dg_gap)
		s_dg_gap = ms10;
	s_t = now;
	q = (uint32_t)(due / tps);   // both timers run from the crystal, so the counts should agree
	s_def += (int32_t)q;
	s_def_frac = (uint32_t)(due - (uint64_t)q * tps);
	if (!s_resync && SYSTEM_Ms() - s_seen >= STALL_MS && r[s_rd] == EMPTY) {
		wire_restart();
		return;
	}
	if (s_resync == 2u) {            // the transmission held the loop: the ring went round, nothing to count. Emptied,
		s_resync = 1;                // the next drain starts where the wire writes again (the first slot after an EMPTY)
		s_seen = SYSTEM_Ms();        // STALL_MS from here: the wire may have stopped while the loop was held
		for (k = 0; k < RING; k++)
			r[k] = EMPTY;
		return;
	}
	if (s_resync) {
		for (k = 0; k < RING; k++)
			if (r[k] != EMPTY && r[k ? k - 1u : RING - 1u] == EMPTY)
				break;
		if (k == RING) {
			if (r[0] != EMPTY)
				s_resync = 2;        // the wire went round the ring meanwhile: empty it again
			else if (SYSTEM_Ms() - s_seen >= STALL_MS)
				wire_restart();      // nothing written: it has stopped
			return;
		}
		s_rd = k;
		s_resync = 0;
		miss_from((int32_t)s_miss - (int32_t)WIRE_BLOCK);   // where in a block it starts is not known
	}
	if (ms > s_gap) {
		s_gap = ms;
		s_redraw = true;
	}
	for (k = 0; k < RING && r[s_rd] != EMPTY; k++) {
		int16_t x = r[s_rd];

		r[s_rd] = EMPTY;
		if (++s_rd == RING)
			s_rd = 0;
		if (x < s_lo)
			s_lo = x;
		if (x > s_hi)
			s_hi = x;
		if (++s_count >= WIRE_RATE / 4u) {
			uint16_t pp = (uint16_t)((s_hi - s_lo) / 16);
			if (pp != s_pp)
				s_redraw = true;
			s_pp = pp;
			if (pp > s_pk)
				s_pk = pp;
			s_count = 0;
			s_lo = 32767;
			s_hi = -32768;
		}
		if (s_rec) {                 // 24 kHz to 8: three summed
			s_acc += x;
			if (++s_acc_n == 3u) {
				rec_sample(s_acc);
				s_acc = 0;
				s_acc_n = 0;
			}
			continue;
		}
		if (s_wire)
			sample(x);
		else
			smooth(x);
	}
	if (!s_rec && s_fix) {
		unsigned n = fix_run(&s_m->dual, s_m->fixed);
		if (n && tw_take(&s_m->dual, s_m->fixed, n)) {
			s_fixed++;
			heard(s_m->dual.last, n, true);
		}
	}
	if (s_m->dual.dcd) {
		s_m->dual.dcd = false;
		s_dcd_ms = SYSTEM_Ms();
	}
	if (s_rec && s_out_n) {          // the screen only when the kilobytes change: a redraw costs more than a tick
		uint32_t kb = s_rec_n / 1024u, lost = s_lost;
		rec_flush();
		if (s_rec_n / 1024u != kb || s_lost != lost)
			s_redraw = true;
	}
	if (k == RING || ms * (WIRE_RATE / 1000u) >= RING) {   // the wire went round the ring before this drain: samples lost
		s_ovr++;
		s_dg_ovr++;
		s_redraw = true;
		s_seen = SYSTEM_Ms();
		s_resync = 2;                // the wire is past s_rd: reading on from there gave samples out of order for a while and
		return;                      // cost the next packet (host test, up to 0.4.5)
	}
	if (k) {
		s_seen = SYSTEM_Ms();
		s_def -= (int32_t)k;
		if (!s_def_n || s_def < s_def_min)
			s_def_min = s_def;
		if (++s_def_n == WIN_DRAINS) {
			s_def_n = 0;
			if (s_def_ok) {
				int32_t j = s_def_min - s_def_was;
				if (j > (int32_t)s_jump)
					s_jump = (uint32_t)j;
				s_win++;
				if (j <= (int32_t)WIN_CLEAN)
					s_clean++;
			}
			s_def_was = s_def_min;
			s_def_ok = true;
			if (s_def_min > (int32_t)s_miss)
				s_miss = (uint32_t)s_def_min;
		}
	}
}

static uint8_t s_rows;               // rows this tick may still draw: about 14 ms each, and the ring holds 170 ms

static void Show(int row, const char *t, uint16_t c)   // Print, but only when the row changes: a row costs time
{
	char *was = s_m->shown[row];
	unsigned i;

	for (i = 0; i < 21u && t[i] && t[i] == was[i]; i++)
		;
	if (c == s_m->shown_c[row] && t[i] == was[i])  // the same text to its end (21 characters at most) in the same colour
		return;
	if (!s_rows) {                   // the next tick draws it
		s_redraw = true;
		return;
	}
	s_rows--;
	for (i = 0; i < 21u && t[i]; i++)
		was[i] = t[i];
	was[i] = 0;
	s_m->shown_c[row] = c;
	Print(row, t, c);
}

static uint32_t cap(uint32_t v, uint32_t most)   // a 21-character line keeps its end on the screen
{
	return v > most ? most : v;
}

static uint32_t miss_rate(void)      // samples missing a second since the counters were cleared
{
	uint32_t ms = SYSTEM_Ms() - s_since;

	return ms ? (uint32_t)((uint64_t)(s_miss + s_dac_fill + s_dac_held) * 1000u / ms) : 0;
}

// For tools/tnc_test.py: numbers after a D, as a SetHardware frame, which other programs pass over. ms since the start, the
// longest gap between two drains and the longest tick of this app since the last line (both 0.1 ms: a gap much longer than the
// tick was spent in the system), then counts: overruns, restarts, samples missing, bad FCS, packets, repaired ones,
// blocks the battery reading took from the DAC's audio; the phone's link: interval (ms, 0: none), events skipped, frames without room;
// which of the DAC input's sources are on again (dac_sources, should be 0) the audio's swing (as on row 2), and
// samples put in for missing ones (dac_tap), and by the system for battery readings;
// the most a bit was keyed late (0.01 ms), frames sent; samples the system had repeated, made a line; whether the system's Bluetooth
// is on in its menu (1) and its serial link left on for the remote control (2).
static void diag(void)
{
	uint32_t v[] = { SYSTEM_Ms() - s_open, s_dg_gap, s_dg_own, s_dg_ovr, s_dg_rst, s_miss,
	                 (uint32_t)(s_m->dual.d[0].ax.bad_fcs + s_m->dual.d[1].ax.bad_fcs), s_frames, s_fixed, s_dac_turns,
	                 BLE_Interval(), BLE_Latency(), BLE_Dropped(), dac_sources(), s_pp, s_dac_fill, WIRE_Filled(), s_late, s_txn,
	                 s_dac_held, (gMonBt ? 1u : 0u) | (s_remote ? 2u : 0u) };
	char b[1u + 12u * sizeof v / sizeof v[0]], *o = Put(b, "D");

	for (unsigned i = 0; i < sizeof v / sizeof v[0]; i++)
		o = PutInt(Put(o, " "), (int)cap(v[i], 0x7FFFFFFFu));
	(void)kiss_put(K_HARD, (const uint8_t *)b, (unsigned)(o - b), (s_diag ? TO_CABLE : 0u) | (s_bdiag ? TO_PHONE : 0u));
	s_diag_ms = SYSTEM_Ms();
	s_dg_gap = s_dg_own = s_late = 0;
}

static AppsResult_t tick_run(bool full)
{
	char b[22], *o;

	hash_edges();
	if (s_dac_on && (DAC_CON1 & DAC_LET))   // the system opened the output again
		DAC_CON1 &= ~DAC_LET;
	if (s_listen && !s_why)
		drain();
	if (s_listen) {
		kiss_in();
		csma();
	}
	if (s_bt) {
		BLE_Tick(phone_waits(SYSTEM_Ms()));
		bt_in();
	}
	if (s_dirty)
		save();
	if (SYSTEM_Ms() - s_stat >= STAT_MS) {
		s_stat = SYSTEM_Ms();
		s_redraw = true;
	}
	if (full) {
		Clear("SOFT TNC", APP_VERSION);
		memset(s_m->shown, 0, sizeof s_m->shown);   // every row empty on the screen now
		for (unsigned i = 0; i < 10u; i++)
			s_m->shown_c[i] = COLOR_BG;
	}
	if (!full && (!s_redraw || busy(SYSTEM_Ms())))   // no redraw while a packet is on: it costs more than a tick
		return APPS_STAY;
	s_redraw = false;
	s_rows = full ? 10u : 2u;        // after a clear every row at once, else two a tick
	if (s_why) {
		Show(1, s_why, COLOR_WARN);
		Show(2, s_listen ? "A/B: OTHER INPUT" : "", COLOR_TEXT);
		for (int i = 3; i < 9; i++)
			Show(i, "", COLOR_DIM);
		Show(9, "EXIT   LEAVES", COLOR_DIM);
		return APPS_STAY;
	}
	if (s_entry_n) {
		o = Put(Put(b, "TYPE "), s_entry);
		for (unsigned i = s_entry_n; i < 6u; i++)
			*o++ = '_';
		*o = 0;
		Put(o, " KHZ");
	} else {
		o = APPS_FormatMhz(b, s_freq);
		o = Put(Put(o, " "), SRC_NAME[s_keep.src]);
		o = Put(o, s_flat ? " FLAT" : " STD");
		if (s_fix)
			Put(o, "+");
	}
	Show(0, b, s_entry_n ? COLOR_WARN : COLOR_ACCENT);
	if (s_note && !s_rec)
		Show(1, s_note, COLOR_WARN);
	else if (s_rec) {                // before any message: up to 0.71 BT ON hid it
		o = PutInt(Put(b, "REC KB "), (int)(s_rec_n / 1024u));
		PutInt(Put(o, " LOST "), (int)s_lost);
		Show(1, b, COLOR_WARN);
	} else {
		o = PutInt(Put(b, "RX "), (int)s_frames);
		if (s_bt)                    // -: nobody listens, +: the phone may transmit
			o = PutInt(Put(o, !BLE_Listening() ? " BT- " : s_btx ? " BT+ " : " BT "), (int)s_bkiss);
		else if (s_se && s_fixed && s_kiss == s_frames)   // all of them went to the PC: how many were repaired
			o = PutInt(Put(o, " FIX "), (int)s_fixed);
		else
			o = PutInt(Put(o, s_se ? " KISS " : " NO CABLE "), (int)s_kiss);
		PutInt(Put(o, " TX "), (int)s_txn);
		Show(1, b, s_qn ? COLOR_WARN : COLOR_TEXT);
	}
	o = PutInt(Put(b, s_wire ? "PC6 " : "DAC "), (int)s_pp);
	o = PutInt(Put(o, " PK "), (int)s_pk);
	PutInt(Put(o, " F"), (int)cap(s_m->dual.d[0].ax.bad_fcs + s_m->dual.d[1].ax.bad_fcs, 999u));   // 21 at most
	Show(2, b, s_pp > 20u ? COLOR_TEXT : COLOR_WARN);
	for (unsigned i = 0; i < LINES; i++)
		Show(3 + (int)i, s_m->line[i], i ? COLOR_DIM : COLOR_RX);
	// 21 characters at most: sampling restarts; samples missing a second; the most missing in one window, or after a restart
	// T, the seconds from opening to the last one; % of windows with none missing; the longest gap between drains (ms, over 170
	// the ring overran). The wire comes in blocks of 32, so J is up to about 16 too high: only a J well over L / 4 + 16 means samples missing in jumps.
	o = PutInt(Put(b, "R"), (int)cap(s_rst, 99u));
	o = PutInt(Put(o, " L"), (int)cap(miss_rate(), 999u));
	o = s_rst ? PutInt(Put(o, " T"), (int)cap(s_rst_s, 999u)) : PutInt(Put(o, " J"), (int)cap(s_jump, 99u));
	o = PutInt(Put(o, " Z"), (int)(s_win ? cap(s_clean * 100u / s_win, 99u) : 0));
	PutInt(Put(o, " G"), (int)cap(s_gap, 999u));
	if (s_remote && (SYSTEM_Ms() >> 12 & 1u))   // in turns with the counters
		Show(9, "MENU: BLUETOOTH OFF", COLOR_WARN);
	else
		Show(9, b, s_ovr || s_rst ? COLOR_WARN : COLOR_DIM);
	return APPS_STAY;
}

static AppsResult_t tick(bool full)
{
	uint32_t t = SYSTEM_Raw();
	AppsResult_t r;

	if ((s_diag || s_bdiag) && s_listen && !s_rec && SYSTEM_Ms() - s_diag_ms >= (s_bdiag ? DIAG_BT_MS : DIAG_MS))
		diag();
	r = tick_run(full);
	t = (uint32_t)((uint64_t)(SYSTEM_Raw() - t) * 10000u / SYSTEM_TicksPerSec());
	if (t > s_dg_own)
		s_dg_own = t;
	return r;
}

USER_APP_RX("SOFT TNC", enter, key, tick, leave,
            "APRS, KISS ON THE\nCABLE OR BLUETOOTH\nUP/DOWN: APRS, VFO,\n  TYPED FREQUENCY\n6 DIGITS: KHZ\nMENU: FILTERS, + FIX\n*: CLEAR LIST\n#: AUDIO TO CABLE\nA/B: DAC OR WIRE\nV/M: BLUETOOTH\n0: PHONE MAY TX\nTX: ON VFO ONLY");
