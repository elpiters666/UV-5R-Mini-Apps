// The app around the receiver, the same for YSF, D-STAR, DPMR and M17: the wire from the receive audio (PC6, pin 34; the system's sampler,
// WIRE_Start), the voice on the speaker, the keys, the screen, the memory channels' scan, and the mode of the main screen. Part of an
// app's main file, which has userapp.h before it and USER_APP_RX after it. Receive only; encrypted calls stay silent.
// On the radio: MENU listens on the side's frequency until MENU again; UP / DOWN tune; 1 scans the memory channels and stays on a call;
// 7 / 8 the wire's volume; * turns the levels upside down (a sure sync finds that out by itself).
// From the PC (radiomon `!app ...`):  f F  listen on F (10 Hz units)    x  stop    s  the totals    p  voice frames as they come (@a), on / off
#include "app/monitor.h"
#include "bsp/ac695n.h"
#include "driver/bk4819.h"
#include "driver/gpio.h"
#include "driver/system.h"
#include "platform/jl_sdk/fmrx.h"
#include "store/channels.h"
#include "dv.h"
#include "wirevol.h"

void *malloc(size_t n);
void free(void *p);

// voice: frames queued as they come, made into sound one at a time between the decoder's turns, the sound handed to the system's
// DAC queue as it empties
#define VQ      48u                                      // almost a second
#define PCMN    2048u                                    // samples kept, 256 ms
#define LEAD    1360u                                    // 170 ms made before the speaker starts
static void     *s_rx, *s_vroom;
static uint8_t  (*s_vq)[DV_VB];
static int16_t  *s_pcm;
static volatile uint32_t s_pin, s_pout;                   // the sound made, and gone on to the DAC (feed(), in the interrupt)
static volatile bool s_feed;
static uint32_t s_vin, s_vout, s_nvoice, s_vus_max, s_vus_sum, s_vlost, s_freq;
static uint32_t s_got_ms;                                // when the last voice frame came
static uint16_t s_keep2b, s_keep48;
static bool     s_got, s_on, s_run, s_scan, s_stream, s_sound, s_hold, s_cont;

static uint32_t ms(void)                                 // the app's clock stands still while it holds the radio: this one runs
{                                                        // (on past the raw count's own end, after three hours)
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

void DV_Voice(const uint8_t *bits)
{
	s_got_ms = ms();
	s_got = true;
	if (s_vq && !gDv.sealed) {
		if (s_vin - s_vout < VQ) {
			for (unsigned i = 0; i < DV_VB; i++)
				s_vq[s_vin % VQ][i] = bits[i];
			s_vin++;
		} else
			s_vlost++;
	}
	if (s_stream) {
		static const char H[] = "0123456789ABCDEF";
		char b[4 + 2 * DV_VB], *o = b;
		*o++ = '@'; *o++ = 'a'; *o++ = ' ';
		for (unsigned i = 0; i < DV_VB; i++) {
			*o++ = H[bits[i] >> 4];
			*o++ = H[bits[i] & 15u];
		}
		*o = 0;
		MON_Line(b);
	}
}

static const char *num(const char *s, uint32_t *v)
{
	while (*s == ' ')
		s++;
	for (*v = 0; *s >= '0' && *s <= '9'; s++)
		*v = *v * 10u + (uint32_t)(*s - '0');
	return s;
}

// The wire hears the chip's audio output, which lies before the speaker's amplifier. So the amplifier stays off until there is a voice
// (FMRX_PcmStart turns it on, FMRX_PcmStop off): no hiss between the calls. RADIO_ProbeListen turns both on, with 0 both off again.
static void hear(uint32_t f)
{
	RADIO_ProbeListen(f);
	uint16_t af = BK4819_ReadRegister(0x47);
	RADIO_ProbeListen(0);
	BK4819_WriteRegister(0x47, af);
}

static void listen(uint32_t f)
{
	if (!s_on) {
		RADIO_ProbeBegin();
		s_keep2b = BK4819_ReadRegister(0x2B);
		s_keep48 = BK4819_ReadRegister(0x48);
	}
	s_on = true;
	s_freq = f;
	hear(f);
	BK4819_WriteRegister(0x2B, (uint16_t)(s_keep2b | 0x0700u));
	BK4819_WriteRegister(0x43, DV_WIDE);
	wv_set();                                            // the chip's own sound down, to the level of keys 7 and 8 (wirevol.h)
}

static void quiet(void)
{
	if (!s_on)
		return;
	BK4819_WriteRegister(0x2B, s_keep2b);
	BK4819_WriteRegister(0x48, s_keep48);
	RADIO_ProbeEnd();
	s_on = false;
}

static void feed(void);

static void tap(const int16_t *x, uint32_t n)            // in the wire's interrupt
{
	DV_Push(x, n);
	if (s_feed)
		feed();
}

// The sound on to the system's DAC queue, in the wire's interrupt: that queue is 64 ms, and a turn of the main loop is longer in a
// busy call (the speaker ran dry and frames were dropped: one NRF radio, 2026-12-26). play() says when.
static void feed(void)
{
	while (s_pout != s_pin) {
		uint32_t k = s_pin - s_pout, at = s_pout % PCMN, n;
		if (k > PCMN - at)
			k = PCMN - at;
		n = FMRX_PcmPut(s_pcm + at, k);
		s_pout += n;
		if (n < k)
			break;
	}
}

// The sound on to the DAC, with a head start: frames come in bunches (four every 80 ms), so without some in hand
// the speaker runs dry before each bunch and the voice is chopped. LEAD samples are made first, and again whenever it ran dry.
static void play(void)
{
	uint32_t have = s_pin - s_pout;

	if (!s_sound || (!have && FMRX_PcmQueued() == 0u))
		s_hold = true, s_feed = false;
	if (s_hold) {
		if (!have || (have < LEAD && (s_vout != s_vin || ms() - s_got_ms < 200u)))
			return;                                      // more of the call is still to come
		if (!s_sound)
			s_sound = FMRX_PcmStart();
		if (!s_sound)
			return;
		s_hold = false;
	}
	s_feed = WIRE_On();
	if (!s_feed)                                         // no interrupt to do it
		feed();
}

// Voice frames into sound while there is room: up to three a turn, eight once more than six wait (in a busy call a turn takes
// 60 ms and more; one a turn was too few once it took longer than a frame's 20 ms). The sound then on to the DAC.
static void sound(void)
{
	for (unsigned done = 0; done < (s_vin - s_vout > 6u ? 8u : 3u) && s_vout != s_vin && s_vroom && s_pcm && PCMN - (s_pin - s_pout) >= 160u; done++) {
		int16_t out[160];
		uint32_t t = SYSTEM_Raw(), us;

		VOICE_Frame(s_vq[s_vout++ % VQ], out);
		us = (uint32_t)(((uint64_t)(SYSTEM_Raw() - t) * 1000000u) / SYSTEM_TicksPerSec());
		s_vus_sum += us;
		if (us > s_vus_max)
			s_vus_max = us;
		s_nvoice++;
		for (unsigned i = 0; i < 160u; i++)
			s_pcm[(s_pin + i) % PCMN] = out[i];
		s_pin += 160u;
		DV_Poll();                                     // the signal read between: a frame takes 4 ms
	}
	play();
}

static void sound_end(void)                              // the call is over: the amplifier off once what was made has played
{
	if (s_sound && s_vout == s_vin && s_pout == s_pin && ms() - s_got_ms > 500u && FMRX_PcmQueued() == 0u) {
		s_feed = false, FMRX_PcmStop();
		s_sound = false;
	}
}

static void sound_cut(void)                              // off now
{
	if (s_sound)
		s_feed = false, FMRX_PcmStop();
	s_sound = false;
	s_vout = s_vin;
	s_feed = false;
	s_pout = s_pin;
}

static void cont_stop(void)
{
	if (s_cont)
		WIRE_Stop();
	s_cont = false;
	sound_cut();
}

static bool cont_go(uint32_t f)                          // decoding on f from here on, the wire running on over a retune
{
	listen(f);
	DV_Reset(s_rx);
	if (!s_cont && !WIRE_Start(tap))
		return false;
	s_cont = true;
	return true;
}

static void cont_turn(void)                              // what came since the last turn
{
	DV_Poll();
	sound();
	sound_end();
}

static void live(bool on)                                // listening on the side's frequency, decoded between the screen's turns
{
	cont_stop();
	quiet();
	s_run = on && s_rx && cont_go(gVfo.freq);
	if (!s_run)
		quiet();
}

// the memory channels the modes are used on (30 to 520 MHz), one after the other from n; 0: none
static uint32_t chan_after(int *n)
{
	Channel_t c;

	for (unsigned k = 0; k < CHANNEL_COUNT; k++) {
		int m = CHANNEL_Next(*n, 1);
		if (m < 0)
			return 0;
		*n = m;
		if (CHANNEL_Load((uint16_t)m, &c) && c.rx >= 3000000u && c.rx <= 52000000u)
			return c.rx;
	}
	return 0;
}
#define DWELL 1500u                                      // ms on a channel without a call
#define STAY  4000u                                      // and after the last voice of one
static int      s_at;
static uint32_t s_since;

static void scan_turn(void)
{
	uint32_t f;

	cont_turn();
	if (MODE_Call() || (s_got && ms() - s_got_ms < STAY) || ms() - s_since < DWELL)
		return;
	f = chan_after(&s_at);
	s_since = ms();
	if (f)
		cont_go(f);
	s_got = false;
}

static void scan(bool on)
{
	live(false);
	s_scan = on && s_rx;
	s_at = -1;
	s_since = ms() - DWELL;
	s_got = false;
	if (!on)
		return;
	uint32_t f = chan_after(&s_at);
	s_since = ms();
	if (!f || !cont_go(f)) {
		s_scan = false;
		cont_stop();
		quiet();
	}
}

static int16_t dbm(void)
{
	return (int16_t)((int)(BK4819_ReadRegister(0x67) & 0x1FFu) / 2 - 160);
}

static char *fq(char *o, uint32_t f)                     // 45012500 -> "450.12500"
{
	uint32_t r = f % 100000u, d = 10000u;
	o = PutInt(o, (int)(f / 100000u));
	*o++ = '.';
	for (; d; d /= 10u)
		*o++ = (char)('0' + r / d % 10u);
	*o = 0;
	return o;
}

static bool command(const char *s0)
{
	char b[120], *o;
	uint32_t v;

	if (!s_rx)
		return false;
	switch (*s0) {
	case 'f':
		num(s0 + 1, &v);
		if (v < 1800000u || v > 130000000u)
			return false;
		live(false);
		s_scan = false;
		s_run = cont_go(v);
		MON_Line(s_run ? "@f ok" : "@f no wire");
		return true;
	case 'x':
		live(false);
		s_scan = false;
		MON_Line("@x");
		return true;
	case 'p':
		s_stream = !s_stream;
		MON_Line(s_stream ? "@p on" : "@p off");
		return true;
	case 's':
		o = PutInt(Put(b, "@s syncs "), (int)gDv.syncs);
		o = PutInt(Put(o, " good "), (int)gDv.good);
		o = PutInt(Put(o, " bad "), (int)gDv.bad);
		o = PutInt(Put(o, " voice "), (int)gDv.voice);
		o = PutInt(Put(o, " wrong "), gDv.wrong);
		o = PutInt(Put(o, " calls "), (int)gDv.calls);
		o = PutInt(Put(o, " missed "), (int)gDv.lost);
		PutInt(Put(o, " inv "), gDvInvert);
		MON_Line(b);
		o = PutInt(Put(b, "@o voice "), (int)s_nvoice);
		o = PutInt(Put(o, " us "), s_nvoice ? (int)(s_vus_sum / s_nvoice) : 0);
		o = PutInt(Put(o, " max "), (int)s_vus_max);
		PutInt(Put(o, " vlost "), (int)s_vlost);
		MON_Line(b);
		return true;
	}
	return false;
}

static void room_free(void)
{
	WIRE_Stop();
	s_cont = false;
	sound_cut();
	DV_Reset(0);
	VOICE_Reset(0);
	free(s_pcm);
	free(s_vq);
	free(s_vroom);
	free(s_rx);
	s_pcm = 0;
	s_vq = 0;
	s_vroom = 0;
	s_rx = 0;
}

static bool room_get(void)
{
	s_rx = malloc(DV_ROOM + MODE_ROOM);
	s_vroom = malloc(VOICE_ROOM);
	s_vq = malloc(VQ * DV_VB);
	s_pcm = malloc(PCMN * 2u);
	s_feed = s_sound = s_got = false;
	s_vin = s_vout = s_pin = s_pout = 0;
	s_nvoice = s_vus_max = s_vus_sum = s_vlost = 0;
	if (!s_rx || !s_vroom || !s_vq || !s_pcm) {
		room_free();
		return false;
	}
	DV_Reset(s_rx);
	VOICE_Reset(s_vroom);
	return true;
}

// ---- as a mode of the main screen (MODULATION: this app's name) ----
// The system enters the app with gAppMode set (the main screen's frequency, already tuned) and leaves it at once; it then goes on here in the
// background. Ended (tick(false)) when another app opens or the side, its mode or frequency changes; the radio's own settings back
// with RADIO_Apply.
static bool     s_vmode;
static uint32_t s_vm_ms;
static char     s_said[48];

static void vm_who(void)                                 // who talks, on the main screen once a call
{
	char b[48], c[24];
	unsigned i = 0;

	if (!MODE_Call()) {
		if (ms() - s_got_ms > 3000u)
			s_said[0] = 0;                               // the next one is said again
		return;
	}
	if (!MODE_Who(b))
		return;
	while (b[i] && b[i] == s_said[i])
		i++;
	if (b[i] == s_said[i])
		return;
	for (i = 0; b[i] && i < sizeof s_said - 1u; i++)
		s_said[i] = b[i];
	s_said[i] = 0;
	for (i = 0; b[i] && i < sizeof c - 1u; i++)
		c[i] = b[i];
	c[i] = 0;
	APP_ModeSay(c, gDv.sealed ? COLOR_WARN : COLOR_INFO);
}

static void vm_regs(void)                                // the receive filters off, the mode's width, the chip's own sound down; again after the radio
{
	uint16_t r = BK4819_ReadRegister(0x2B);

	if ((r & 0x0700u) != 0x0700u)
		BK4819_WriteRegister(0x2B, (uint16_t)(r | 0x0700u));
	if (BK4819_ReadRegister(0x43) != DV_WIDE)
		BK4819_WriteRegister(0x43, DV_WIDE);
	wv_set();
}

// The wire hears what the chip's audio output gives, and the squelch mutes that: a digital signal sounds like noise to it, so it closed
// in the middle of a call, and the tail cut did on every fade. The output stays open (REG_47 bits 8-11: 1, FM); the speaker's
// amplifier is still the squelch's and the voice's.
static void vm_open(void)
{
	uint16_t r = BK4819_ReadRegister(0x47);

	if ((r & 0x0F00u) != 0x0100u)
		BK4819_WriteRegister(0x47, (uint16_t)((r & ~0x0F00u) | 0x0100u));
}

static void vm_end(void)
{
	if (!s_vmode)
		return;
	room_free();
	RADIO_Apply();
	s_vmode = false;
}

static void vm_tick(bool run)
{
	if (!run) {
		vm_end();
		return;
	}
	vm_open();
	DV_Poll();
	sound();
	vm_who();
	if (ms() - s_vm_ms >= 250u) {
		s_vm_ms = ms();
		vm_regs();
		sound_end();
	}
}

static void vm_start(void)
{
	if (!room_get())
		return;
	vm_regs();
	vm_open();
	if (!WIRE_Start(tap)) {
		room_free();
		RADIO_Apply();
		return;
	}
	s_vm_ms = ms();
	s_said[0] = 0;
	s_vmode = true;
}

static uint8_t  s_row;
static uint32_t s_next;

static void enter(void)
{
	wv_load(DV_NAME);
	s_on = s_run = s_scan = s_cont = s_stream = false;
	if (gAppMode) {                                      // as the main screen's mode
		vm_start();
		return;
	}
	APP_HoldSaves(true);
	APP_OwnSide();
	room_get();
	gMonApp = command;
}

static void leave(void)
{
	if (s_vmode) {
		if (!APP_Background(vm_tick))
			vm_end();
		return;
	}
	wv_save();
	live(false);
	s_scan = false;
	gMonApp = 0;
	room_free();
	APP_HoldSaves(false);
}

static AppsResult_t key(KEY_Code_t k)
{
	if (wv_key(k, s_on))
		return APPS_STAY;
	if (k == KEY_ACT_EXIT) {
		if (!s_run && !s_scan)
			return APPS_EXIT;
		scan(false);
	} else if (k == KEY_1 && s_rx)
		scan(!s_scan);
	else if (k == KEY_ACT_MENU && s_rx) {
		bool on = !s_run && !s_scan;
		s_scan = false;
		live(on);
	} else if (k == KEY_STAR)
		gDvInvert = !gDvInvert;
	else if ((k == KEY_UP || k == KEY_DOWN) && !s_scan) {   // tune: the next channel or frequency step, as on the main screen
		APP_Step(k == KEY_UP ? 1 : -1);
		if (s_run)
			live(true);
	}
	return APPS_STAY;
}

static AppsResult_t tick(bool full)
{
	char b[48], *o;
	uint32_t ago;

	if (full) {
		Clear(DV_NAME, "RX ONLY");
		s_row = 0;
	}
	if (s_scan)
		scan_turn();
	else if (s_run)                                      // listening: what came since the last tick, the voice made
		cont_turn();
	if (s_row >= 10u) {
		if (gAppsUptimeMs < s_next)
			return APPS_STAY;
		s_next = gAppsUptimeMs + 500u;
		s_row = 0;
	}
	b[0] = 0;
	switch (s_row) {
	case 0:
		if (!s_rx)
			Put(b, "NO ROOM");
		else
			Put(fq(b, s_run || s_scan ? s_freq : gVfo.freq), s_scan ? " SCAN" : s_run ? " LISTENING" : " MENU: LISTEN");
		break;
	case 6:
		PutInt(Put(PutInt(Put(b, "VOICE "), (int)gDv.voice), " BAD% "), gDv.wrong);
		break;
	case 7:
		o = PutInt(Put(b, "DBM "), dbm());
		if (s_got && (ago = (ms() - s_got_ms) / 1000u) < 3600u)
			Put(PutInt(Put(o, " LAST "), (int)(ago < 60u ? ago : ago / 60u)), ago < 60u ? " S AGO" : " MIN AGO");
		break;
	case 8: Put(b, gDvInvert ? "* LEVELS: FLIPPED" : "* LEVELS: NORMAL"); break;
	case 9: PutInt(Put(Put(b, s_scan ? "EXIT STOPS" : "1 SCANS"), "  7/8WIRE "), s_wv); break;
	default:
		if (s_rx)
			MODE_Line(s_row, b);
		b[21] = 0;
		break;
	}
	Print(s_row, b, s_row < 7u ? COLOR_TEXT : COLOR_DIM);
	s_row++;
	return APPS_STAY;
}
