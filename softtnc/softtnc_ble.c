// SOFT TNC by OK1CDJ, https://github.com/ok1cdj/UV-5R-Mini-TNC (licence and credits: LICENSE.md)
// See softtnc_ble.h. A GATT server of the app's own through gBtRaw (bt/bt.h), beside the system's serial link: the one of the SSTV app
// (OK1CDJ, sstv_ble.c) with another service. The way of doing it (packets copied in the controller's call, answered in the tick,
// a few packets under way) is that of TNC BLE (KD8IAY).
//
// The service is that of aprs-specs' BLE-KISS-API.md: KISS as a stream of bytes, whatever the packets' ends. ATT MTU 23, so everything
// fits one packet of 27 bytes. No pairing, as the apps for it expect.
#include <stddef.h>
#include "app/userapp.h"
#include "app/scratch.h"
#include "bt/bt.h"
#include "softtnc_ble.h"

#define MTU      23u
#define L2_MAX   (4u + MTU + 8u)     // an L2CAP frame with its header; longer ones are not for us
#define IN_RING  2048u               // the controller's calls to the tick: a transmission holds that for a second or two
#define ANSWERS  6u
#define UNDERWAY 6u                  // packets in the controller, which has room for 8; the serial link has 6 (docs/BLUETOOTH.md)
#define OUT      4096u               // bytes to the phone and from it, powers of two
#define IN       2048u
#define SKIP     6u                  // events the radio may skip while it has nothing to send: 13 to 16 samples a second gone in place of 52
#define INTERVAL 240u                // ms, wanted unless asked otherwise. Each connection event costs the audio samples; two packets an event
                                     // (measured with SSTV at 80 to 100 ms) are 160 bytes a second then, and the air brings 150 at most

enum { IN_FIRST = 1, IN_MORE, IN_UP, IN_DOWN };
// TO: to the TNC (the specification's TX), FROM: from it (its RX)
enum { H_GAP = 1, H_NAME_DECL, H_NAME, H_SVC, H_TO_DECL, H_TO, H_FROM_DECL, H_FROM, H_CCCD, H_LAST = H_CCCD };

typedef struct {
	// written in the controller's calls
	volatile uint16_t w, done, handle;
	volatile uint8_t  lost, taken;       // taken: a link is ours
	volatile uint16_t interval, latency; // of the link, 1.25 ms
	uint8_t  ring[IN_RING];
	// the tick's
	volatile uint16_t r;
	uint8_t  l2[L2_MAX], l2_n;
	bool     skip;                       // the frame under way was too long
	uint8_t  ans[ANSWERS][L2_MAX], ans_n;   // whole L2CAP frames
	uint16_t sent;
	uint32_t sent_ms, dropped;
	bool     up, listens, seen, asked, broken;
	uint32_t out_r, out_w, in_r, in_w;
	uint8_t  out[OUT], in[IN];
} Ble_t;
_Static_assert(sizeof(Ble_t) <= SCRATCH_LEN, "the scratch RAM is 16 KB");

static Ble_t *s_b;
static uint16_t s_lo = 192, s_hi = 204, s_lat;   // asked for: 1.25 ms, and events

#define UUID(n) 0xBB, 0x68, 0x1F, 0x96, 0xB0, 0x01, 0x49, 0xAE, 0xC9, 0x46, 0x2A, 0xBA, n, 0x00, 0x00, 0x00   // 0000000n-ba2a-46c9-ae49-01b0961f68bb, backwards
#define NAME 'U', 'V', '-', '5', 'R', ' ', 'M', 'i', 'n', 'i', ' ', 'T', 'N', 'C'
static const uint8_t ADV[] = { 2, 0x01, 0x06, 17, 0x07, UUID(1), 9, 0x09, 'U', 'V', '5', 'R', ' ', 'T', 'N', 'C' };
_Static_assert(sizeof ADV <= 31, "advertising data is 31 bytes at most");
static const uint8_t V_GAP[]  = { 0x00, 0x18 };
static const uint8_t V_NAMED[] = { 0x02, H_NAME, 0, 0x00, 0x2A };
static const uint8_t V_NAME[] = { NAME };
static const uint8_t V_SVC[]  = { UUID(1) };
static const uint8_t V_TOD[]  = { 0x0C, H_TO, 0, UUID(2) };       // write, with an answer or without
static const uint8_t V_FROMD[] = { 0x12, H_FROM, 0, UUID(3) };    // notify, read (always empty)

typedef struct { uint16_t type; uint8_t n; const uint8_t *v; } Attr_t;   // type 0: the 16 bytes at v, and not readable
static const Attr_t ATTR[H_LAST] = {
	{ 0x2800, sizeof V_GAP, V_GAP }, { 0x2803, sizeof V_NAMED, V_NAMED }, { 0x2A00, sizeof V_NAME, V_NAME },
	{ 0x2800, sizeof V_SVC, V_SVC }, { 0x2803, sizeof V_TOD, V_TOD }, { 0, 16, V_TOD + 3 },
	{ 0x2803, sizeof V_FROMD, V_FROMD }, { 0, 16, V_FROMD + 3 }, { 0x2902, 2, 0 },
};

/* ------------------------------------------------------------------ inside the controller's calls: only copy */
static void in(uint8_t kind, uint16_t handle, const uint8_t *p, unsigned n)
{
	Ble_t *b = (Ble_t *)gBtRaw.own;
	uint16_t w;

	if (!b)
		return;
	w = b->w;
	if ((uint16_t)(w - b->r) + n + 4u > IN_RING) {
		b->lost = 1;
		return;
	}
	b->ring[w++ % IN_RING] = kind;
	b->ring[w++ % IN_RING] = (uint8_t)n;
	b->ring[w++ % IN_RING] = (uint8_t)handle;
	b->ring[w++ % IN_RING] = (uint8_t)(handle >> 8);
	while (n--)
		b->ring[w++ % IN_RING] = *p++;
	b->w = w;
}

static uint16_t handle_at(const uint8_t *p) { return (uint16_t)((p[0] | p[1] << 8) & 0x0FFF); }

static bool on_acl(const uint8_t *p, uint16_t size)
{
	unsigned n = size < 4u ? 0u : (unsigned)(p[2] | p[3] << 8);

	if (n && n + 4u <= size && n < 256u)
		in((p[1] & 0x30u) == 0x10u ? IN_MORE : IN_FIRST, handle_at(p), p + 4, n);
	return true;
}

static bool on_event(const uint8_t *p, uint16_t n)       // true: it was about our link
{
	Ble_t *b = (Ble_t *)gBtRaw.own;

	if (!b || n < 3u)
		return false;
	if (p[0] == 0x3E && p[2] == 0x01 && n >= 14u) {      // LE Connection Complete, from our advertising
		if (!p[3] && !b->taken) {
			b->handle = handle_at(p + 4);
			b->done = 0;
			b->interval = n >= 20u ? (uint16_t)(p[14] | p[15] << 8) : 0;
			b->latency = n >= 20u ? (uint16_t)(p[16] | p[17] << 8) : 0;
			b->taken = 1;
			in(IN_UP, b->handle, 0, 0);
		}
		return true;
	}
	if (!b->taken)
		return false;
	if (p[0] == 0x13) {                                  // Number Of Completed Packets
		bool ours = false;
		for (unsigned i = 0; i < p[2] && 7u + 4u * i <= n; i++)
			if (handle_at(p + 3 + 4u * i) == b->handle) {
				b->done = (uint16_t)(b->done + (p[5u + 4u * i] | p[6u + 4u * i] << 8));
				ours = true;
			}
		return ours;
	}
	if (p[0] == 0x05 && n >= 6u) {                       // Disconnection Complete
		if (handle_at(p + 3) != b->handle)
			return false;
		in(IN_DOWN, b->handle, 0, 0);
		return true;
	}
	if (p[0] == 0x3E && n >= 6u && (p[2] == 0x03 || p[2] == 0x04)) {   // connection update, features
		if (handle_at(p + 4) != b->handle)
			return false;
		if (p[2] == 0x03 && !p[3] && n >= 10u) {
			b->interval = (uint16_t)(p[6] | p[7] << 8);
			b->latency = (uint16_t)(p[8] | p[9] << 8);
		}
		return true;
	}
	if (n >= 5u && ((p[0] == 0x3E && p[2] == 0x07) || p[0] == 0x08 || p[0] == 0x30))   // data length, encryption
		return handle_at(p + 3) == b->handle;
	return false;
}

// A piece of the stream is lost: what waits goes with it, so that no frame is put together over the gap
static void broken(Ble_t *b)
{
	b->in_r = b->in_w;
	b->broken = true;
	b->dropped++;
}

/* ------------------------------------------------------------------ the answers */
static void answer(uint8_t cid, const uint8_t *p, unsigned n)
{
	uint8_t *f;

	if (s_b->ans_n == ANSWERS || n + 4u > L2_MAX)
		return;
	f = s_b->ans[s_b->ans_n++];
	f[0] = (uint8_t)n;
	f[1] = 0;
	f[2] = cid;
	f[3] = 0;
	memcpy(f + 4, p, n);
}

static void refuse(uint8_t op, unsigned h, uint8_t why)
{
	const uint8_t e[5] = { 0x01, op, (uint8_t)h, (uint8_t)(h >> 8), why };

	answer(4, e, sizeof e);
}

static bool same(const uint8_t *a, const uint8_t *b, unsigned n)
{
	while (n--)
		if (*a++ != *b++)
			return false;
	return true;
}

static bool is_type(const Attr_t *a, const uint8_t *t, unsigned n)   // n: 2 or 16 bytes of type
{
	return n == 2u ? a->type == (t[0] | t[1] << 8) && a->type : !a->type && same(a->v, t, 16);
}

static unsigned value(unsigned h, uint8_t *o, unsigned from, unsigned most)   // of a readable one, from a place on
{
	const Attr_t *a = &ATTR[h - 1u];
	const uint8_t cccd[2] = { s_b->listens, 0 }, *v = h == H_CCCD ? cccd : a->v;
	unsigned n = 0;

	for (; from + n < a->n && n < most; n++)
		o[n] = v[from + n];
	return n;
}

static uint8_t end_of(unsigned h) { return h < H_SVC ? H_NAME : H_LAST; }   // a service's last handle

static void att(const uint8_t *p, unsigned n)
{
	uint8_t o[MTU], op = p[0];
	unsigned a = n >= 3u ? (unsigned)(p[1] | p[2] << 8) : 0u, z = n >= 5u ? (unsigned)(p[3] | p[4] << 8) : 0u, k = 2;

	o[0] = (uint8_t)(op + 1u);
	switch (op) {
	case 0x02:                               // Exchange MTU
		o[1] = MTU;
		o[2] = 0;
		answer(4, o, 3);
		return;
	case 0x04:                               // Find Information
	case 0x06:                               // Find By Type Value
	case 0x08:                               // Read By Type
	case 0x10:                               // Read By Group Type
		if (n < (op == 0x04 ? 5u : 7u) || !a || a > z) {
			refuse(op, a, n < 5u ? 0x04 : 0x01);
			return;
		}
		if (op == 0x06)
			k = 1;
		if (op == 0x10 && (n != 7u || !is_type(&ATTR[0], p + 5, 2))) {
			refuse(op, a, 0x10);             // only primary services are groups
			return;
		}
		if (op == 0x08 && n != 7u && n != 21u) {
			refuse(op, a, 0x04);
			return;
		}
		for (unsigned h = a; h <= z && h <= H_LAST; h++) {
			const Attr_t *t = &ATTR[h - 1u];
			unsigned item, size;             // the item's length, all of one answer alike
			if (op == 0x04) {
				size = t->type ? 2u : 16u;
				item = 2u + size;
				if ((k > 2u && o[1] != (t->type ? 1 : 2)) || k + item > MTU)
					break;
				o[1] = t->type ? 1 : 2;
				o[k] = (uint8_t)h;
				o[k + 1u] = 0;
				if (t->type) {
					o[k + 2u] = (uint8_t)t->type;
					o[k + 3u] = (uint8_t)(t->type >> 8);
				} else
					memcpy(o + k + 2u, t->v, 16);
				k += item;
			} else if (op == 0x06) {
				if (!is_type(t, p + 5, 2) || t->type != 0x2800 || t->n != n - 7u || !same(t->v, p + 7, t->n))
					continue;
				if (k + 4u > MTU)
					break;
				o[k++] = (uint8_t)h;
				o[k++] = 0;
				o[k++] = end_of(h);
				o[k++] = 0;
			} else {
				unsigned head = op == 0x10 ? 4u : 2u;
				if (!is_type(t, p + 5, n - 5u))
					continue;
				if (!t->type) {              // the stream is not for reading
					if (k == 2u) {
						refuse(op, h, 0x02);
						return;
					}
					break;
				}
				size = t->n > MTU - 2u - head ? MTU - 2u - head : t->n;
				item = head + size;
				if ((k > 2u && o[1] != item) || k + item > MTU)
					break;
				o[1] = (uint8_t)item;
				o[k] = (uint8_t)h;
				o[k + 1u] = 0;
				if (op == 0x10) {
					o[k + 2u] = end_of(h);
					o[k + 3u] = 0;
				}
				value(h, o + k + head, 0, size);
				k += item;
			}
		}
		if (k <= 2u)
			refuse(op, a, 0x0A);             // not found: how every search ends
		else
			answer(4, o, k);
		return;
	case 0x0A:                               // Read
	case 0x0C:                               // Read Blob
		if (n < (op == 0x0C ? 5u : 3u) || !a || a > H_LAST)
			refuse(op, a, 0x01);
		else if (a == H_FROM)
			answer(4, o, 1);                 // the specification has it readable; what there is comes as notifications
		else if (!ATTR[a - 1u].type)
			refuse(op, a, 0x02);
		else if (op == 0x0C && z > ATTR[a - 1u].n)
			refuse(op, a, 0x07);
		else
			answer(4, o, 1u + value(a, o + 1, op == 0x0C ? z : 0u, MTU - 1u));
		return;
	case 0x12:                               // Write Request
	case 0x52:                               // Write Command
		if (a == H_CCCD && n >= 4u) {
			s_b->listens = p[3] & 1u;
			if (!s_b->listens)
				s_b->out_r = s_b->out_w;
		} else if (a == H_TO) {
			if (IN - (s_b->in_w - s_b->in_r) < n - 3u)
				broken(s_b);
			else
				for (unsigned i = 3; i < n; i++)
					s_b->in[s_b->in_w++ % IN] = p[i];
		} else {
			if (op == 0x12)
				refuse(op, a, a && a <= H_LAST ? 0x03 : 0x01);
			return;
		}
		if (op == 0x12)
			answer(4, o, 1);
		return;
	default:
		if (!(op & 0x41u))                   // a request we don't have; commands and answers need none
			refuse(op, 0, 0x06);
	}
}

static void l2cap(const uint8_t *f, unsigned n)
{
	const uint8_t *p = f + 4;

	if (!n || f[3])
		return;
	if (f[2] == 4)
		att(p, n);
	else if (f[2] == 6 && p[0] == 0x01) {    // SMP: pairing not supported
		const uint8_t no[2] = { 0x05, 0x05 };
		answer(6, no, sizeof no);
	} else if (f[2] == 5 && n >= 4u && !(p[0] & 1u)) {   // signalling: command not understood
		const uint8_t no[6] = { 0x01, p[1], 2, 0, 0, 0 };
		answer(5, no, sizeof no);
	}
}

/* ------------------------------------------------------------------ the bytes */
bool BLE_Put(const uint8_t *d, unsigned n)
{
	Ble_t *b = s_b;

	if (!b || !b->listens)
		return false;
	if (OUT - (b->out_w - b->out_r) < n) {
		b->dropped++;
		return false;
	}
	while (n--)
		b->out[b->out_w++ % OUT] = *d++;
	return true;
}

unsigned BLE_Get(uint8_t *d, unsigned most)
{
	unsigned n = 0;

	while (s_b && n < most && s_b->in_r != s_b->in_w)
		d[n++] = s_b->in[s_b->in_r++ % IN];
	return n;
}

static void pump(Ble_t *b, bool hold)                   // answers first, then the stream, 20 bytes a packet
{
	static uint8_t pkt[4 + L2_MAX];

	while (b->up) {
		unsigned n = 0;
		if ((uint16_t)(b->sent - b->done) >= UNDERWAY) {
			if (SYSTEM_Ms() - b->sent_ms <= 7000u)
				return;
			b->done = b->sent;               // longer than a link lives without the phone (6 s): the controller's word was lost
		}
		if (b->ans_n) {
			n = 4u + b->ans[0][0];
			memcpy(pkt + 4, b->ans[0], n);
			b->ans_n--;
			for (unsigned i = 0; i < b->ans_n; i++)
				memcpy(b->ans[i], b->ans[i + 1u], L2_MAX);
		} else if (!hold && b->listens && b->out_r != b->out_w) {
			while (n < MTU - 3u && b->out_r != b->out_w)
				pkt[11u + n++] = b->out[b->out_r++ % OUT];
			pkt[4] = (uint8_t)(3u + n);
			pkt[5] = 0;
			pkt[6] = 4;
			pkt[7] = 0;
			pkt[8] = 0x1B;                   // Handle Value Notification
			pkt[9] = H_FROM;
			pkt[10] = 0;
			n += 7u;
		} else
			return;
		pkt[0] = (uint8_t)b->handle;
		pkt[1] = (uint8_t)(b->handle >> 8);
		pkt[2] = (uint8_t)n;
		pkt[3] = 0;
		b->sent++;
		b->sent_ms = SYSTEM_Ms();
		(void)le_hci_send_acl_packet(pkt, (uint16_t)(4u + n));
	}
}

/* ------------------------------------------------------------------ the tick */
static void link_up(Ble_t *b)
{
	b->up = true;
	b->listens = b->skip = b->asked = false;
	b->ans_n = b->l2_n = 0;
	b->sent = b->done;
	b->out_r = b->out_w;
	b->in_r = b->in_w;
	b->broken = true;                    // a new stream: nothing of the last one goes on in it
}

void BLE_Tick(bool hold)
{
	Ble_t *b = s_b;

	if (!b)
		return;
	while (b->r != b->w) {
		uint16_t r = b->r;
		uint8_t kind = b->ring[r % IN_RING];
		unsigned n = b->ring[(r + 1u) % IN_RING];
		uint16_t h = (uint16_t)(b->ring[(r + 2u) % IN_RING] | b->ring[(r + 3u) % IN_RING] << 8);
		r = (uint16_t)(r + 4u);
		if (kind == IN_UP)
			link_up(b);
		else if (kind == IN_DOWN) {
			b->up = b->listens = b->seen = false;
			b->interval = b->latency = 0;
			b->out_r = b->out_w;
			b->taken = 0;
		} else if (b->up && h == b->handle) {
			if (kind == IN_FIRST) {
				b->l2_n = 0;
				b->skip = false;
			}
			if (b->skip || b->l2_n + n > L2_MAX)
				b->skip = true;
			else {
				for (unsigned i = 0; i < n; i++)
					b->l2[b->l2_n++] = b->ring[(uint16_t)(r + i) % IN_RING];
				if (b->l2_n >= 4u && b->l2_n >= 4u + b->l2[0] + (b->l2[1] << 8)) {
					b->skip = true;          // what follows is a new frame's
					l2cap(b->l2, b->l2[0]);
				}
			}
		}
		b->r = (uint16_t)(r + n);
	}
	if (b->lost) {
		b->lost = 0;
		b->skip = true;
		broken(b);
	}
	if (b->listens && !b->asked && b->ans_n < ANSWERS) {   // once it listens: finding the service goes at the phone's own, faster pace
		const uint8_t ask[12] = { 0x12, 1, 8, 0, (uint8_t)s_lo, (uint8_t)(s_lo >> 8), (uint8_t)s_hi, (uint8_t)(s_hi >> 8),
		                          (uint8_t)s_lat, 0, 600 & 255, 600 >> 8 };
		b->asked = true;
		answer(5, ask, sizeof ask);
	}
	if (!b->up && !b->seen)                  // to be found (again)
		b->seen = BT_Raw(true);
	gBtRaw.links = b->up;
	pump(b, hold);
}

/* ------------------------------------------------------------------ on and off */
static void release(void)
{
	gBtRaw.adv = 0;
	gBtRaw.adv_len = 0;
	gBtRaw.ver = 0;
	gBtRaw.addr = 0;
	gBtRaw.links = 0;
	gBtRaw.own = 0;
	s_b = 0;
}

bool BLE_Start(void)
{
	uint32_t len = 0;
	Ble_t *b;

	if (gBtRaw.acl)                          // another app's links
		return false;
	b = (Ble_t *)SCRATCH_Get(&len);
	if (!b || len < sizeof *b)
		return false;
	memset(b, 0, sizeof *b);
	(void)BLE_Ask(INTERVAL, SKIP);
	s_b = b;
	gBtRaw.own = b;
	gBtRaw.adv = ADV;
	gBtRaw.adv_len = sizeof ADV;
	gBtRaw.addr = 1;                         // an address of its own, not the serial link's
	gBtRaw.ver = 1;
	gBtRaw.acl = on_acl;
	gBtRaw.evt = on_event;
	b->seen = BT_Raw(true);
	if (b->seen)
		return true;
	gBtRaw.acl = 0;
	gBtRaw.evt = 0;
	release();
	return false;
}

void BLE_Stop(void)
{
	if (!s_b || gBtRaw.acl != on_acl)
		return;
	if (s_b->taken) {
		(void)ll_hci_disconnect(s_b->handle, 0x13);
		for (unsigned i = 0; i < 25u; i++) {
			BT_LeReport_t none;
			SYSTEM_WatchdogClear();
			SYSTEM_DelayMs(10);
			(void)BT_LePoll(&none);          // the stack runs in it
		}
	}
	gBtRaw.acl = 0;
	gBtRaw.evt = 0;
	BT_Raw(false);
	release();
}

// Apple's rules: the interval in steps of 15 ms, the longest 15 ms over the shortest, times the events skipped at most 2 s, and three
// of those within the timeout (6 s, its longest)
bool BLE_Ask(unsigned ms, unsigned latency)
{
	unsigned lo = ms / 15u * 12u, hi = lo + 12u;

	if (ms < 15u || ms > 1500u || latency > 30u || hi * (latency + 1u) >= 1600u)
		return false;
	s_lo = (uint16_t)lo;
	s_hi = (uint16_t)hi;
	s_lat = (uint16_t)latency;
	if (s_b)
		s_b->asked = false;
	return true;
}

bool BLE_Listening(void) { return s_b && s_b->listens; }
bool BLE_Broken(void)
{
	bool was = s_b && s_b->broken;

	if (was)
		s_b->broken = false;
	return was;
}

unsigned BLE_Interval(void) { return s_b && s_b->up ? s_b->interval * 5u / 4u : 0; }
unsigned BLE_Latency(void) { return s_b && s_b->up ? s_b->latency : 0; }
uint32_t BLE_Dropped(void) { return s_b ? s_b->dropped : 0; }
