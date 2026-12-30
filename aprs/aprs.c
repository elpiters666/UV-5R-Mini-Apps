/* Open-UV5R-Mini: APRS (ENABLE_APP_APRS, Sean asked 2026-11-27): MENU -> APPS -> APRS.
 *
 * While open, the selected side listens on the APRS frequency (`REGION` setting, or the radio's REGION item when
 * AUTO: 144.390 MHz US, 144.800 EU/UK, 145.175 AU; VHF presets for the main countries by ISO 3166-1 alpha-2 code,
 * with the UHF channel of AR, EU, JP, AU and NZ when there is one; or a typed FREQ);
 * the VFO is put back when it closes, and nothing is saved meanwhile (APP_HoldSaves).
 *
 *   Receive   through the BK4819's FSK modem. Heard stations are listed newest first: call, kind, distance or age;
 *             the detail shows the APRS symbol name in words and the text; the line under the title shows sync
 *             words found, good frames and bad checksums. The bounded 16-entry inbox keeps individual messages,
 *             received alerts/emergencies, general bulletins, announcements and configured group bulletins; only
 *             individual messages to us are ACKed. Redraws and the BLE link pause for carrier, TX or a confirmed
 *             preamble/frame (several flag pairs within 150 ms), not for isolated noise flag pairs.
 *   Send      1 sends our position report now (radio/aprs.c, Bell 202 1200/2200 from the BK4819's tone generator,
 *             keyed by the app with RADIO_TxTone(17, false) + REG_71/72 to avoid the NRFB 1.0.26 TxMonitor REG_48
 *             bug), through the normal transmit checks (TX lock: only where the radio may transmit). With BEACON set,
 *             it is also sent every 10, 20 or 30 minutes while the app is open.
 *   Settings  * : MENU picks a row, UP/DOWN change it (call sign, position and frequency are typed), MENU keeps it,
 *             EXIT puts it back. FREQ is typed in MHz (none: AUTO, the radio's region); REGION chooses AUTO or an
 *             APRS frequency template labelled with its ISO 3166-1 code (VHF for the main countries; UHF for AR,
 *             EU, JP, AU and NZ), and CUSTOM when FREQ was typed to something else. The rows: FREQ, REGION, CALL,
 *             SSID, ICON, LAT, LON, BEACON, RX MODE (1200/2200 Bell 202 or 1200/2400 FFSK), BLE (GPS serial link),
 *             FORMAT ($GPS or NMEA), SAVEPOS, ALERT, BLN NOTIF, ANN NOTIF, LISTEN GROUP 1: and LISTEN GROUP 2:.
 *             The list screen shows Callsign: xxxx (yellow) and under it the latest BLE position and its age in blue.
 *             The inbox, options and group names live in one checksummed STATE_KEY record (scratch in background,
 *             flushed to flash in the foreground).
 *
 *   Messages  2 : TO, TEXT, SEND, then the inbox newest first. Individual messages to us open by themselves (unless
 *             something is being typed or set), MENU answers them; numbered messages are ACKed and retried, and the
 *             screen shows when the other station has ours. Bulletins, announcements, configured group bulletins and
 *             alerts/emergencies are stored/notified as classified; * deletes the selected entry.
 *
 *   Mode      MODULATION can be APRS (as the data band of bigger radios): the main screen's side then decodes APRS on its
 *             own frequency in the background, its sound off. A station heard shows on the main screen's bottom for 8 s
 *             (call, distance and direction, or what it sent), a message to us with the envelope, and is acknowledged.
 *             The timed beacon goes out from there too. The list and the messages are here when the app is opened.
 *
 * Timed beacons and acknowledgements wait until nobody else is on the channel (RADIO_Carrier).
 *
 *   GPS       while the app is open or running as the MODULATION=APRS mode it also advertises the firmware's BLE serial
 *             link (Nordic UART Service), unless BLE is OFF in the settings. A paired phone connects, writes
 *             "$GPS,<lat>,<lon>\n" (signed decimal degrees) or an NMEA $GPRMC/$GPGGA line with a fix, and disconnects;
 *             FORMAT chooses which of the two is accepted. The fix is kept in RAM (1/100 minute) and used for beacons
 *             and distances; with SAVE POS on it also becomes the LAT/LON setting, otherwise those stay the static
 *             flash default. The link pauses for TX, carrier or a confirmed preamble/frame and for 3 s after it.
 *
 * Keys on the list: UP/DOWN pick, MENU the station's details, 1 beacon, 2 messages, 3 alert beacon, 4 emergency
 * beacon, 0 the other receive mode, * settings, EXIT back. */
#include "app/userapp.h"
#include "app/scratch.h"
#include "driver/system.h"
#define APP_MODE 1                       /* MODULATION: APRS (gAppMode) */
#include "app/app.h"
#include "app/appdata.h"
#include "app/keys.h"
#include "app/monitor.h"
#include "bt/bt.h"
#include "driver/bk4819.h"
#include "driver/st7735s.h"
#include "radio/aprs.h"
#include "radio/ax25.h"
#include "radio/fskrx.h"
#include "radio/radio.h"
#include "radio/txlock.h"
#include "ui/helper.h"
#include "ui/status.h"
#include "ui/textentry.h"
#include "ui/theme.h"
#include "aprs_inbox.h"

const char *APRS_SymbolName(char table, char code, char *overlay);
unsigned APRS_BuildBeaconAlert(const AprsConf_t *c, const char *prefix, bool emergency, uint8_t *frame, unsigned max);


#define HEARD_N      6u                  /* 8 until 1.3: apps have 1536 bytes of RAM */
#define ROW_Y(r)     ((uint8_t)(26u + 11u * (r)))
#define SAY_MS       2500u
#define DUP_MS       30000u              /* the same packet again (digipeated) within this: counted, not listed */
#define PRE_FLAGS    36u                 /* 240 ms of flags before the frame */

typedef struct {
	AprsHeard_t h;
	uint32_t    t;                       /* gAppsUptimeMs when last heard */
	uint32_t    dist;                    /* cached APRS_Distance tenths */
	uint16_t    brg;                     /* cached bearing */
	uint8_t     count;
	uint8_t     dgen;                    /* generation of dist/brg; 0 = not computed */
} Heard_t;

enum { V_LIST, V_DETAIL, V_MSG, V_READ, V_TYPE, V_SET, V_EDIT, V_CONFIRM };   /* V_TYPE: a field of V_MSG */
enum { S_FREQ, S_REGION, S_CALL, S_SSID, S_ICON, S_LAT, S_LON, S_BEACON, S_MODE,
       S_BLE, S_FMT, S_SAVPOS, S_ALERT, S_BLN, S_ANN, S_GBL1, S_GBL2, S_N };
#define STATE_KEY  0x53544131u          /* "STA1": one app-storage record: options, groups, inbox */
#define FREQ_KEY   0x46525031u          /* old keys, read only for migration */
#define OPT_KEY    0x4F505431u
#define REGION_KEY 0x52454731u
#define OPT_BLE    0x01u                /* 1: BLE serial link for GPS fixes on */
#define OPT_NMEA   0x02u                /* 1: NMEA $GPRMC/$GPGGA instead of $GPS */
#define OPT_SAVEPOS 0x04u               /* 1: a BLE fix updates the LAT/LON setting */
#define OPT_ALERT_SHIFT 3u              /* bits 3-4: 0 off, 1 !ALERT!, 2 !EMERGENCY! */
#define OPT_ALERT_MASK  (3u << OPT_ALERT_SHIFT)
#define OPT_BLN    0x20u                /* 1: notify on general bulletins (default ON) */
#define OPT_ANN    0x40u                /* 1: notify on announcements (default ON) */
#define OPT_MASK   0x7Fu
#define OPT_DEFAULT (OPT_BLE | OPT_BLN | OPT_ANN)
#define ALERT_OFF       0u
#define ALERT_ALERT     1u
#define ALERT_EMERGENCY 2u

/* APRS frequency templates, ISO 3166-1 alpha-2 country code and band. AUTO follows the
 * radio's REGION item (US 144.390, AU 145.175, else 144.800). VHF: aprs.world's 2026
 * country table (144.390 Americas, 144.800 IARU R1, national channels of R3 and UY/PY
 * 144.930, BR 145.570; AR per ENACOM 144.390 VHF and 430.930 UHF); PE and BO have no
 * listed channel and use the Region 2 default 144.390. UHF where a national channel
 * exists: IARU R1 432.500 (EU), IARU R1 432.500 also NL after 430.5125 was phased out,
 * JARL 431.040 (JP), 439.100 (AU), 432.575 (NZ) and ENACOM 430.930 (AR). Kept as the
 * frequency in FREQ_KEY. */
enum { R_AUTO, R_R1, R_R2, R_R3, R_R1UHF };
/* Regions (all three IARU regions for VHF and the IARU R1 UHF channel) plus only the
 * countries whose national channel differs from their region's default. */
static const char REGION_LABEL[][11] = {
	"AUTO",
	"R1 144.800",
	"R2 144.390",
	"R3 144.800",
	"R1 432.500",
	"BR 145.570",
	"PY 144.930",
	"UY 144.930",
	"JP 144.660",
	"CN 144.640",
	"KR 144.620",
	"TH 145.525",
	"AU 145.175",
	"NZ 144.575",
	"AR 430.930",
	"JP 431.040",
	"AU 439.100",
	"NZ 432.575",
};
static const uint32_t REGION_FREQ[] = {
	0u,
	14480000u,
	14439000u,
	14480000u,
	43250000u,
	14557000u,
	14493000u,
	14493000u,
	14466000u,
	14464000u,
	14462000u,
	14552500u,
	14517500u,
	14457500u,
	43093000u,
	43104000u,
	43910000u,
	43257500u,
};
#define R_N ((uint8_t)(sizeof REGION_FREQ / sizeof REGION_FREQ[0]))

static AprsConf_t s_c;
static uint8_t    s_opt = OPT_DEFAULT;    /* OPT_* app options, kept in the state record */
static bool       s_gps_link;            /* BT_Init(gps_rx_cb) has the serial link */
static uint32_t   s_freq;                /* 10 Hz units, 0: the region's */
static uint8_t    s_region = R_AUTO;     /* chosen REGIONS index (R_AUTO) or 0xFF custom */
static char       s_grp[2][APRS_GRP_LEN] = { { ' ', ' ', ' ', ' ', ' ' }, { ' ', ' ', ' ', ' ', ' ' } };  /* configured group names, space padded */
static uint32_t   s_old_freq;            /* the FREQ before editing the REGION row */
static uint8_t    s_old_region;          /* the REGION index before editing it */
static uint8_t    s_old;                 /* a choice row's value before UP/DOWN, for EXIT */
static Vfo_t      s_vfo_was;
static Heard_t    s_heard[HEARD_N];
static uint8_t    s_n, s_sel, s_view, s_row, s_mode;   /* s_mode: 0 Bell 202 1200/2200, 1 FFSK 1200/2400 */
/* 1200/2200 receive: as TNC BLE's, the chip samples at 2400 (2 samples a bit) in ~2 kB windows and both sample
 * streams are decoded here (NRZI, flags, stuffing, FCS); 1200/2400 keeps the firmware's own receive. */
static uint8_t    s_os;                 /* 1: the app's own decoder is on (Bell 202) */
static uint8_t    s_dxph;
static uint16_t   s_dxlast;
static uint32_t   s_dxms, s_flagms;
static bool       s_rearm;              /* a frame was decoded: arm the receiver again for the next packet */
#if DEBUGGING
static uint16_t  *s_dbg;
static uint16_t   s_dbg_n;
#endif
static void dx_reset(void);
#define SY_FLAGS 0xFFFCu                /* two flags at 2 samples a bit (as TNC BLE receives them) */
static void rx_start(void)
{
	s_os = s_mode ? 0u : 1u;
	dx_reset();
	FSKRX_Start(s_mode ? 1u : 0u);
	FSKRX_SetSync(s_os ? SY_FLAGS : 0u, s_os ? SY_FLAGS : 0u);   /* 0: the firmware's own sync word */
}
static bool       s_redraw;
static uint8_t    s_drawn = 0xFF;        /* the view drawn last: another one needs the whole screen */
static uint8_t    s_draw_step, s_draw_view;
static bool       s_draw_active, s_draw_full;
static uint16_t   s_step_mask;           /* targeted content steps to redraw (bit = view step) */
static uint8_t    s_step_view;
static bool       s_title_dirty;         /* frequency/region changed: redraw title on next settings step 0 */
static char       s_say[22];
static uint16_t   s_say_ms, s_stat_ms;
static uint32_t   s_beacon_ms;           /* until the next timed beacon */
static uint32_t s_last;                  /* gAppsUptimeMs when the timers last ran */
static bool     s_vmode;                 /* running as the main screen's mode (gAppMode) */
/* editing a text row */
static char       s_ed[8];
static uint8_t    s_ed_n;
static bool       s_ed_neg;
static TextEntry_t s_te;                 /* the call sign being typed, or a message */

/* messages (as TA1JS's UV-K5 firmware does them): one being written, the bounded inbox in scratch/state */
#define TEXT_N   40u
#define MSG_TEXT_LEN 48u               /* inbox entry text kept (UI sends 40; APRS standard up to 67) */
#define ACK_MS   700u                    /* the other station's receiver needs a moment after its own transmission */
#define MF_GRP1  0x10u                   /* Msg_t.flags: group bulletin slot 1 / 2 */
#define MF_GRP2  0x20u
typedef struct {
	char     from[10], kind[7], text[MSG_TEXT_LEN], seq[6];
	uint32_t t;
	uint8_t  read, flags;                /* flags: APRS_X_* and MF_GRP* */
} Msg_t;
static Msg_t   *s_in;                    /* newest first, in the scratch state record */
static uint8_t  s_in_n, s_read, s_mrow;  /* the one shown; the row: 0 TO, 1 TEXT, 2 SEND, then the messages */
static uint8_t  s_msg_top;               /* first inbox entry shown in the 4-row window */
static uint8_t  s_confirm_alert, s_confirm_from_set, s_confirm_old;   /* alert/emergency confirmation */
static char     s_to[10], s_text[TEXT_N + 1u], s_typed[TEXT_N + 1u];
static uint8_t  s_m_seq, s_m_acked;      /* 0 not sent, 1 sent, 2 acknowledged, 3 rejected, 4 failed */
static uint32_t s_m_tx_ms, s_m_due_ms;  /* first send time and next retry time (gAppsUptimeMs) */
static uint8_t  s_m_retries;             /* retries sent after the first transmission */
static bool     s_m_new = true;          /* changed since it was sent */
#define RETRY_FIRST_MS   30000u          /* first retry after 30 s */
#define RETRY_EARLY_MS   60000u          /* then every 60 s through the first 5 min */
#define RETRY_EARLY_END  300000u
#define RETRY_LATE_MS    300000u         /* then every 5 min until about an hour */
#define RETRY_GIVEUP_MS  3600000u
static char     s_ack_to[10], s_ack_seq[6];
static uint16_t s_ack_ms;                /* until an acknowledgement goes out; 0 = none waits */

/* The inbox, options and groups in a bounded checksummed record. Shared app RAM is cleared when the app opens
 * and the storage API refuses saves from a background tick, so one State_t lives right after the app's receive
 * decoder in the scratch RAM; it is copied to the app's own single flash record in the foreground. A single key
 * is used because APP_Save keeps one newest record and its key. */
#define DX_MAX   332u                   /* longest frame kept, FCS included */
typedef struct {
	uint8_t  lvl, ones, ok;
	uint16_t nb;                        /* bits collected since the last flag */
	uint8_t  buf[DX_MAX];
} Dx_t;
#define STATE_MAGIC      0x41505253u    /* "APRS" */
#define STATE_SCRATCH_OFF ((2u * (unsigned)sizeof(Dx_t) + 3u) & ~3u)   /* after the two Dx_t streams */
typedef struct {
	uint32_t magic, crc;
	uint8_t  n, pad[3];
	uint8_t  opt, region, rpad[2];
	uint32_t freq;
	char     grp[2][APRS_GRP_LEN];
	Msg_t    m[APRS_BOX_N];
} State_t;
#define FONT_SCRATCH_OFF  ((STATE_SCRATCH_OFF + (unsigned)sizeof(State_t) + 3u) & ~3u)  /* 320-byte glyphs after State_t */

/* Old STATE_KEY layout with the 68-byte inbox text: read once to migrate after the text size shrink. */
typedef struct {
	char     from[10], kind[7], text[68], seq[6];
	uint32_t t;
	uint8_t  read, flags;
} LegacyMsg_t;
typedef struct {
	uint32_t magic, crc;
	uint8_t  n, pad[3];
	uint8_t  opt, region, rpad[2];
	uint32_t freq;
	char     grp[2][APRS_GRP_LEN];
	LegacyMsg_t m[APRS_BOX_N];
} LegacyState_t;
#define LEGACY_SCRATCH_OFF 8192u        /* temporary old record area inside the 16 KB scratch */
static uint8_t *s_scratch;              /* gScratch while this app holds it (set by the receive decoder) */
static uint8_t  s_state_dirty;          /* foreground: app storage is older than the state record */
static uint32_t s_state_try;            /* gAppsUptimeMs of the last foreground save attempt */
static uint32_t s_key_ms;               /* gAppsUptimeMs of the last key handled by the app */
#define STATE_IDLE_MS 1000u             /* save flash only after a second without a key */
#define BLE_GUARD_MS 3000u              /* quiet time after the carrier before the BLE GPS link is used again */
static bool     s_ble_seen;             /* the radio has been busy since start */
static uint32_t s_ble_ms;               /* SYSTEM_Ms of the last radio activity (carrier, frame or TX) */
static uint32_t s_flag_prev;            /* the last s_flagms value seen by the guarded activity check */
static uint32_t s_flag_seen_ms;         /* SYSTEM_Ms of the previous flag-pair report */
static uint32_t s_flag_burst_ms;        /* SYSTEM_Ms of the last confirmed flag burst (real preamble/frame) */
static uint8_t  s_flag_hits;            /* consecutive flag-pair reports inside the preamble window */

/* BLE GPS position updates: the phone writes a line to the BLE serial link (BT_Init handler below); the fix is kept
 * in RAM only, the LAT/LON setting stays the static default in flash. */
#define GPS_RING 64u
static uint8_t  s_gps_ring[GPS_RING];
static uint8_t  s_gps_h, s_gps_t;        /* written by the BLE callback, read in the tick */
static bool     s_gps_ovf;               /* ring overflow: drop the partial line */
static bool     s_gps_line;              /* a line is being parsed */
static uint8_t  s_gps_type;              /* 1 $GPS, 2 $GPRMC, 3 $GPGGA */
static uint8_t  s_gps_field, s_gps_fln;
static char     s_gps_fl[13];            /* current field */
static int32_t  s_gps_flat, s_gps_flon;  /* parsed absolute values, 1/100 minute */
static uint8_t  s_gps_ns, s_gps_ew, s_gps_stat, s_gps_fq;
static bool     s_gps_haslat, s_gps_haslon;
static bool     s_gps_skip;              /* after '*' checksum: ignore until newline */
static uint32_t s_gps_rx_ms;             /* gAppsUptimeMs of the last received byte */
static bool     s_gps_ok;                /* a BLE fix is in RAM */
static int32_t  s_gps_lat, s_gps_lon;    /* 1/100 minute */
static uint32_t s_gps_ms;                /* gAppsUptimeMs of the last fix */

static uint8_t region_from_freq(uint32_t f)   /* R_AUTO, a REGIONS index, or 0xFF custom */
{
	if (!f)
		return R_AUTO;
	for (unsigned i = 1; i < R_N; i++)
		if (REGION_FREQ[i] == f)
			return (uint8_t)i;
	return 0xFFu;
}

static uint8_t region_of_freq(void)       /* the chosen template, kept when frequencies repeat */
{
	return s_region;
}

/* normalize a saved region index to the current region/exception table by its frequency */
static uint8_t region_norm(uint32_t freq, uint8_t region)
{
	if (!freq)
		return R_AUTO;
	if (region < R_N && REGION_FREQ[region] == freq)
		return region;
	return region_from_freq(freq);
}

static uint32_t aprs_freq(void)          /* 10 Hz units */
{
	if (s_freq)
		return s_freq;
	switch (TXLOCK_Region()) {
	case REGION_US: return 14439000u;
	case REGION_AU: return 14517500u;
	default:        return 14480000u;
	}
}

static const StorageFeature_t *store(void)
{
	const StorageFeature_t *st = (const StorageFeature_t *)SYS_Feature(SYS_FEATURE_STORE, APPDATA_FEATURE_REV);

	return st && st->size >= sizeof *st ? st : 0;
}

static State_t *state(void)
{
	return s_scratch ? (State_t *)(void *)(s_scratch + STATE_SCRATCH_OFF) : 0;
}

static uint32_t hash_bytes(const void *data, unsigned n)
{
	const uint8_t *b = data;
	uint32_t h = 2166136261u;

	for (unsigned i = 0; i < n; i++) {
		h ^= b[i];
		h *= 16777619u;
	}
	return h;
}

static uint32_t state_hash(const State_t *p)
{
	return hash_bytes((const uint8_t *)p + 8u, sizeof *p - 8u);
}

/* bounded copy into an inbox text field (the stored text can be shorter than the packet's) */
static void copy_text(char *d, const char *s, unsigned size)
{
	unsigned i = 0;

	while (i + 1u < size && s[i]) {
		d[i] = s[i];
		i++;
	}
	d[i] = 0;
}

/* compare stored (possibly truncated) inbox text with a packet's text */
static bool text_same(const char *a, const char *b)
{
	unsigned i = 0;

	while (i + 1u < MSG_TEXT_LEN && a[i] && a[i] == b[i])
		i++;
	return i + 1u == MSG_TEXT_LEN || a[i] == b[i];
}

static bool state_valid(const State_t *p)
{
	if (!p || p->magic != STATE_MAGIC || p->n > APRS_BOX_N || p->crc != state_hash(p))
		return false;
	for (unsigned i = 0; i < p->n; i++)
		if (p->m[i].read > 1 || p->m[i].from[9] || p->m[i].kind[6] ||
		    p->m[i].text[MSG_TEXT_LEN - 1u] || p->m[i].seq[5])
			return false;
	return true;
}

static void state_zero(State_t *p)
{
	uint8_t *b = (uint8_t *)p;

	for (unsigned i = 0; i < sizeof *p; i++)
		b[i] = 0;
	p->magic = STATE_MAGIC;
	p->opt = OPT_DEFAULT;
	p->region = R_AUTO;
	for (unsigned g = 0; g < 2u; g++)
		for (unsigned i = 0; i < APRS_GRP_LEN; i++)
			p->grp[g][i] = ' ';
}

/* copy the app's live settings and inbox count into the scratch record and recompute its CRC */
static void state_sync_to(State_t *p)
{
	p->opt = (uint8_t)(s_opt & OPT_MASK);
	p->region = s_region;
	p->freq = s_freq;
	for (unsigned g = 0; g < 2u; g++)
		for (unsigned i = 0; i < APRS_GRP_LEN; i++)
			p->grp[g][i] = s_grp[g][i];
	p->n = s_in_n <= APRS_BOX_N ? s_in_n : (uint8_t)APRS_BOX_N;
	p->magic = STATE_MAGIC;
	p->crc = 0;
	p->crc = state_hash(p);
}

/* configured group name (trailing spaces trimmed) for slot 1/2, for inbox labels */
static void group_label(char *out, unsigned slot)
{
	const char *g = s_grp[(slot ? slot - 1u : 0u) & 1u];
	unsigned n = APRS_GRP_LEN;

	while (n && g[n - 1u] == ' ')
		n--;
	for (unsigned i = 0; i < n; i++)
		out[i] = g[i];
	out[n] = 0;
}

static void state_load(void)
{
	State_t *p;
	const StorageFeature_t *st;
	uint32_t scratch_len = 0;
	bool from_scratch, loaded, migrated = false;

	if (!s_scratch) {
		uint32_t len = 0;
		uint8_t *m = SCRATCH_Get(&len);

		if (m && len >= STATE_SCRATCH_OFF + sizeof(State_t)) {
			s_scratch = m;
			s_in = ((State_t *)(void *)(m + STATE_SCRATCH_OFF))->m;
		}
	}
	(void)SCRATCH_Get(&scratch_len);
	p = state();
	if (!p)
		return;
	if (!s_in)
		s_in = p->m;
	from_scratch = state_valid(p);
	loaded = from_scratch;
	st = store();
	if (!loaded && st) {
		if (st->load(STATE_KEY, p, sizeof *p) == sizeof *p && state_valid(p))
			loaded = true;
		else if (s_scratch && scratch_len >= LEGACY_SCRATCH_OFF + sizeof(LegacyState_t)) {
			LegacyState_t *old = (LegacyState_t *)(void *)(s_scratch + LEGACY_SCRATCH_OFF);

			if (st->load(STATE_KEY, old, sizeof *old) == sizeof *old &&
			    old->magic == STATE_MAGIC && old->n <= APRS_BOX_N &&
			    old->crc == hash_bytes((const uint8_t *)old + 8u, sizeof *old - 8u)) {
				bool ok = true;

				for (unsigned i = 0; i < old->n; i++)
					if (old->m[i].read > 1 || old->m[i].from[9] || old->m[i].kind[6] ||
					    old->m[i].text[67] || old->m[i].seq[5])
						ok = false;
				if (ok) {
					state_zero(p);
					p->opt = (uint8_t)(old->opt & OPT_MASK);
					p->region = old->region;
					p->freq = old->freq;
					for (unsigned g = 0; g < 2u; g++)
						for (unsigned i = 0; i < APRS_GRP_LEN; i++)
							p->grp[g][i] = old->grp[g][i];
					p->n = old->n;
					for (unsigned i = 0; i < old->n; i++) {
						Msg_t *d = &p->m[i];
						const LegacyMsg_t *o = &old->m[i];
						unsigned k;

						for (k = 0; k < 9u && o->from[k]; k++)
							d->from[k] = o->from[k];
						d->from[k] = 0;
						for (k = 0; k < 6u && o->kind[k]; k++)
							d->kind[k] = o->kind[k];
						d->kind[k] = 0;
						copy_text(d->text, o->text, sizeof d->text);
						for (k = 0; k < 5u && o->seq[k]; k++)
							d->seq[k] = o->seq[k];
						d->seq[k] = 0;
						d->t = o->t;
						d->read = o->read;
						d->flags = o->flags;
					}
					p->crc = 0;
					p->crc = state_hash(p);
					loaded = true;
					migrated = true;
				}
			}
		}
	}
	if (!loaded) {
		uint32_t freq = 0;
		uint8_t region = R_AUTO, opt = OPT_DEFAULT;

		if (st) {                       /* one old key may still be the newest record: migrate it */
			uint8_t v8;
			if (st->load(OPT_KEY, &v8, sizeof v8) == sizeof v8) {
				opt = (uint8_t)((v8 & 0x1Fu) | OPT_BLN | OPT_ANN);
				migrated = true;
			}
			if (st->load(FREQ_KEY, &freq, sizeof freq) == sizeof freq)
				migrated = true;
			if (st->load(REGION_KEY, &v8, sizeof v8) == sizeof v8 && (v8 < R_N || v8 == 0xFFu)) {
				region = v8;
				migrated = true;
			} else
				region = region_from_freq(freq);
		}
		state_zero(p);
		s_opt = (uint8_t)(opt & OPT_MASK);
		s_freq = freq;
		s_region = region;
		s_in_n = 0;
		for (unsigned g = 0; g < 2u; g++)
			for (unsigned i = 0; i < APRS_GRP_LEN; i++)
				s_grp[g][i] = ' ';
		state_sync_to(p);
	}
	if (migrated)
		s_state_dirty = 1;
	s_opt = (uint8_t)(p->opt & OPT_MASK);
	s_freq = p->freq;
	s_region = region_norm(p->freq, p->region);
	if (s_region != p->region) {
		p->region = s_region;
		p->crc = 0;
		p->crc = state_hash(p);
		s_state_dirty = 1;
	}
	for (unsigned g = 0; g < 2u; g++)
		for (unsigned i = 0; i < APRS_GRP_LEN; i++)
			s_grp[g][i] = (p->grp[g][i] >= 'A' && p->grp[g][i] <= 'Z') ||
			              (p->grp[g][i] >= '0' && p->grp[g][i] <= '9') ||
			              p->grp[g][i] == '-' ? p->grp[g][i] : ' ';
	s_in_n = p->n <= APRS_BOX_N ? p->n : (uint8_t)APRS_BOX_N;
	{
		unsigned w = 0;
		bool changed = false;

		for (unsigned i = 0; i < s_in_n; i++) {
			p->m[i].from[9] = 0;
			p->m[i].kind[6] = 0;
			p->m[i].text[MSG_TEXT_LEN - 1u] = 0;
			p->m[i].seq[5] = 0;
			if (p->m[i].t > gAppsUptimeMs)
				p->m[i].t = gAppsUptimeMs;
			if (p->m[i].kind[0] == 'G' && p->m[i].kind[1] == 'R' && p->m[i].kind[2] == 'P')
				continue;                /* 1.29 non-standard bare group messages: drop on upgrade */
			if (p->m[i].flags & (MF_GRP1 | MF_GRP2)) {
				unsigned slot = (p->m[i].flags & MF_GRP1) ? 1u : 2u;
				char lab[8];

				group_label(lab, slot);
				if (lab[0]) {
					bool diff = false;
					unsigned k = 0;

					for (; k < 6u && lab[k]; k++) {
						if (p->m[i].kind[k] != lab[k])
							diff = true;
						p->m[i].kind[k] = lab[k];
					}
					for (; k < 7u; k++) {
						if (p->m[i].kind[k])
							diff = true;
						p->m[i].kind[k] = 0;
					}
					if (diff)
						changed = true;
				}
			} else if (p->m[i].kind[0] == 'G' && p->m[i].kind[1] == 'B' &&
			           p->m[i].kind[2] == 'L' && p->m[i].kind[3] == 'N') {
				for (unsigned k = 0; k < 7u; k++)
					p->m[i].kind[k] = 0;
				changed = true;
			}
			if (w != i)
				p->m[w] = p->m[i];
			w++;
		}
		if (w != s_in_n || changed) {
			s_in_n = (uint8_t)w;
			p->n = s_in_n;
			p->magic = STATE_MAGIC;
			p->crc = 0;
			p->crc = state_hash(p);
			s_state_dirty = 1;
		}
	}
	if (from_scratch)
		s_state_dirty = 1;              /* background inbox may be newer than storage: save it in foreground */
}

static void state_touch(void)
{
	State_t *p = state();

	if (!p || !s_in)
		return;
	if (s_vmode)                       /* background hand-over needs a valid checksum in scratch right away */
		state_sync_to(p);
	s_state_dirty = 1;                 /* foreground: CRC is done once in state_flush() */
}

static void state_flush(void)
{
	State_t *p;
	const StorageFeature_t *st;

	if (s_vmode || !s_state_dirty)
		return;
	p = state();
	if (!p || !s_in)
		return;
	state_sync_to(p);
	st = store();
	if (st && st->save(STATE_KEY, p, sizeof *p) == sizeof *p)
		s_state_dirty = 0;
}

static bool miles(void)
{
	uint8_t r = region_of_freq();

	if (r == 0xFFu)                      /* a typed frequency: the radio's region decides */
		return TXLOCK_Region() == REGION_US;
	if (r == R_AUTO)
		return TXLOCK_Region() == REGION_US;
	/* Region 2 keeps the US unit only when the radio's own region is US; other Region 2
	 * countries and all other templates use km. */
	return r == R_R2 && TXLOCK_Region() == REGION_US;
}

static uint32_t every_ms(void) { return (uint32_t)s_c.every * 600000u; }

static bool have_pos(void) { return s_gps_ok || s_c.lat || s_c.lon; }

static int32_t my_lat(void) { return s_gps_ok ? s_gps_lat : s_c.lat; }
static int32_t my_lon(void) { return s_gps_ok ? s_gps_lon : s_c.lon; }

/* distance cache: our position / miles setting changes bump the generation */
static uint8_t s_dist_gen = 1;
static int32_t s_dist_lat, s_dist_lon;
static uint8_t s_dist_miles, s_dist_ok;
static uint8_t dist_gen_now(void)
{
	int32_t lat = my_lat(), lon = my_lon();
	uint8_t mi = miles() ? 1u : 0u;

	if (!s_dist_ok || lat != s_dist_lat || lon != s_dist_lon || mi != s_dist_miles) {
		s_dist_lat = lat;
		s_dist_lon = lon;
		s_dist_miles = mi;
		s_dist_ok = 1;
		if (++s_dist_gen == 0u)
			s_dist_gen = 1u;
	}
	return s_dist_gen;
}
static uint32_t heard_distance(Heard_t *e, uint16_t *brg)
{
	uint8_t g = dist_gen_now();

	if (e->dgen != g) {
		e->dist = APRS_Distance(s_dist_lat, s_dist_lon, e->h.lat, e->h.lon, s_dist_miles != 0, &e->brg);
		e->dgen = g;
	}
	if (brg)
		*brg = e->brg;
	return e->dist;
}

static bool same(const char *a, const char *b)
{
	while (*a && *a == *b)
		a++, b++;
	return *a == *b;
}

static void say(const char *t);

/* ------------------------------------------------------- BLE GPS $GPS / $GPRMC / $GPGGA parser */
/* Decimal degrees (signed) -> 1/100 minute (1 degree = 6000 units), no float. */
static bool gps_parse_dec(const char *s, int32_t max, int32_t *out)
{
	bool neg = false;
	uint32_t whole = 0, frac = 0, scale = 1;
	unsigned nw = 0, nf = 0;

	if (*s == '+' || *s == '-') {
		neg = *s == '-';
		s++;
	}
	if (!*s)
		return false;
	while (*s >= '0' && *s <= '9') {
		if (nw >= 3u)
			return false;
		whole = whole * 10u + (uint32_t)(*s - '0');
		nw++;
		s++;
	}
	if (*s == '.') {
		s++;
		while (*s >= '0' && *s <= '9') {
			if (nf < 5u) {
				frac = frac * 10u + (uint32_t)(*s - '0');
				scale *= 10u;
				nf++;
			}
			s++;
		}
		if (!nf)
			return false;
	}
	if (*s || (!nw && !nf))
		return false;
	{
		uint32_t u = whole * 6000u + (nf ? (frac * 6000u + scale / 2u) / scale : 0u);

		if (u > (uint32_t)max)
			return false;
		*out = neg ? -(int32_t)u : (int32_t)u;
	}
	return true;
}

/* NMEA ddmm.mmmm / dddmm.mmmm (no hemisphere) -> 1/100 minute; minutes must be < 60. */
static bool gps_parse_ddmm(const char *s, unsigned deg_digits, int32_t max, int32_t *out)
{
	uint32_t whole = 0;
	unsigned nd = 0, hund = 0;

	while (*s >= '0' && *s <= '9') {
		if (nd >= deg_digits + 2u)
			return false;
		whole = whole * 10u + (uint32_t)(*s - '0');
		nd++;
		s++;
	}
	if (nd != deg_digits + 2u)
		return false;
	{
		uint32_t deg = whole / 100u, min = whole % 100u;

		if (min >= 60u)
			return false;
		if (*s == '.') {
			unsigned d[3] = { 0, 0, 0 }, n = 0;

			s++;
			while (*s >= '0' && *s <= '9') {
				if (n < 3u)
					d[n] = (unsigned)(*s - '0');
				n++;
				s++;
			}
			if (!n)
				return false;
			hund = d[0] * 10u + (n >= 2u ? d[1] : 0u);
			if (n >= 3u && d[2] >= 5u)
				hund++;
		}
		if (*s)
			return false;
		if (hund >= 100u) {
			hund = 0;
			if (++min >= 60u) {
				min = 0;
				if (++deg > 180u)
					return false;
			}
		}
		{
			uint32_t u = deg * 6000u + min * 100u + hund;

			if (u > (uint32_t)max)
				return false;
			*out = (int32_t)u;
		}
	}
	return true;
}

static void gps_field_end(void)
{
	s_gps_fl[s_gps_fln] = 0;
	if (s_gps_field == 0) {
		if (same(s_gps_fl, "$GPS"))
			s_gps_type = 1;
		else if (same(s_gps_fl, "$GPRMC"))
			s_gps_type = 2;
		else if (same(s_gps_fl, "$GPGGA"))
			s_gps_type = 3;
		else
			s_gps_type = 0;
	} else if (s_gps_type == 1u) {
		if (s_gps_field == 1)
			s_gps_haslat = gps_parse_dec(s_gps_fl, APRS_LAT_MAX, &s_gps_flat);
		else if (s_gps_field == 2)
			s_gps_haslon = gps_parse_dec(s_gps_fl, APRS_LON_MAX, &s_gps_flon);
	} else if (s_gps_type == 2u) {
		if (s_gps_field == 2)
			s_gps_stat = s_gps_fln ? (uint8_t)s_gps_fl[0] : 0;
		else if (s_gps_field == 3)
			s_gps_haslat = gps_parse_ddmm(s_gps_fl, 2u, APRS_LAT_MAX, &s_gps_flat);
		else if (s_gps_field == 4)
			s_gps_ns = s_gps_fln ? (uint8_t)s_gps_fl[0] : 0;
		else if (s_gps_field == 5)
			s_gps_haslon = gps_parse_ddmm(s_gps_fl, 3u, APRS_LON_MAX, &s_gps_flon);
		else if (s_gps_field == 6)
			s_gps_ew = s_gps_fln ? (uint8_t)s_gps_fl[0] : 0;
	} else if (s_gps_type == 3u) {
		if (s_gps_field == 2)
			s_gps_haslat = gps_parse_ddmm(s_gps_fl, 2u, APRS_LAT_MAX, &s_gps_flat);
		else if (s_gps_field == 3)
			s_gps_ns = s_gps_fln ? (uint8_t)s_gps_fl[0] : 0;
		else if (s_gps_field == 4)
			s_gps_haslon = gps_parse_ddmm(s_gps_fl, 3u, APRS_LON_MAX, &s_gps_flon);
		else if (s_gps_field == 5)
			s_gps_ew = s_gps_fln ? (uint8_t)s_gps_fl[0] : 0;
		else if (s_gps_field == 6)
			s_gps_fq = s_gps_fln ? (uint8_t)s_gps_fl[0] : 0;
	}
}

static void gps_line_end(void)
{
	bool ok = false, nmea = (s_opt & OPT_NMEA) != 0;
	int32_t lat = 0, lon = 0;

	if (s_gps_type == 1u) {
		if (!nmea && s_gps_haslat && s_gps_haslon) {
			lat = s_gps_flat;
			lon = s_gps_flon;
			ok = true;
		}
	} else if ((s_gps_type == 2u || s_gps_type == 3u) && nmea) {
		bool fix = s_gps_type == 2u ? s_gps_stat == 'A' : s_gps_fq >= '1' && s_gps_fq <= '8';

		if (fix && s_gps_haslat && s_gps_haslon
		    && (s_gps_ns == 'N' || s_gps_ns == 'S') && (s_gps_ew == 'E' || s_gps_ew == 'W')) {
			lat = s_gps_ns == 'S' ? -s_gps_flat : s_gps_flat;
			lon = s_gps_ew == 'W' ? -s_gps_flon : s_gps_flon;
			ok = true;
		}
	}
	if (ok) {
		s_gps_lat = lat;
		s_gps_lon = lon;
		s_gps_ms = gAppsUptimeMs;
		s_gps_ok = true;
		if (s_opt & OPT_SAVEPOS) {       /* copy the fix into the LAT/LON settings */
			s_c.lat = lat;
			s_c.lon = lon;
		}
		if (s_vmode)
			say("GPS UPDATED");      /* on the main screen: the mode has no list to show the age */
		else
			s_redraw = true;
	}
	s_gps_line = false;
	s_gps_skip = false;
}

static void gps_byte(uint8_t c)
{
	if (c == '$') {                      /* a new sentence: resynchronise */
		s_gps_line = true;
		s_gps_type = 0;
		s_gps_field = 0;
		s_gps_fl[0] = '$';
		s_gps_fln = 1;
		s_gps_haslat = s_gps_haslon = false;
		s_gps_ns = s_gps_ew = s_gps_stat = s_gps_fq = 0;
		s_gps_flat = s_gps_flon = 0;
		s_gps_skip = false;
		return;
	}
	if (!s_gps_line)
		return;
	if (c == '\r')
		return;
	if (c == '\n') {
		if (!s_gps_skip && s_gps_fln)
			gps_field_end();
		gps_line_end();
		return;
	}
	if (c == '*') {
		if (!s_gps_skip && s_gps_fln)
			gps_field_end();
		s_gps_skip = true;
		return;
	}
	if (s_gps_skip)
		return;
	if (c == ',') {
		gps_field_end();
		s_gps_field++;
		s_gps_fln = 0;
		return;
	}
	if (s_gps_fln < sizeof s_gps_fl - 1u)
		s_gps_fl[s_gps_fln++] = (char)c;
}

static void gps_rx_cb(const uint8_t *d, uint16_t n)
{
	for (uint16_t i = 0; i < n; i++) {
		uint8_t h = (uint8_t)((s_gps_h + 1u) & (GPS_RING - 1u));

		if (h == s_gps_t) {
			s_gps_ovf = true;
			continue;
		}
		s_gps_ring[s_gps_h] = d[i];
		s_gps_h = h;
	}
	s_gps_rx_ms = gAppsUptimeMs;
}

static void gps_clear(void)
{
	s_gps_h = s_gps_t = 0;
	s_gps_ovf = false;
	s_gps_line = false;
	s_gps_type = s_gps_field = s_gps_fln = 0;
	s_gps_fl[0] = 0;
	s_gps_haslat = s_gps_haslon = false;
	s_gps_ns = s_gps_ew = s_gps_stat = s_gps_fq = 0;
	s_gps_flat = s_gps_flon = 0;
	s_gps_skip = false;
}

static void gps_link_off(void)
{
	if (!s_gps_link)
		return;
	if (BT_IsAvailable())
		BT_Init(0);
	s_gps_link = false;
	gps_clear();
}

/* Flags repeated every ~6.7 ms at 1200 baud (several in consecutive ticks) are a real preamble or frame; one
 * isolated flag pair from channel noise is not a reception. Only the confirmed burst holds the BLE link off and
 * the screen redraw, so channel noise does not toggle the BLE controller (slow start/stop) or freeze the UI. */
static bool flag_busy(uint32_t now)
{
	if (!s_os || !s_flagms)
		return false;
	if (s_flagms != s_flag_prev) {
		s_flag_prev = s_flagms;
		if (s_flag_seen_ms && (uint32_t)(now - s_flag_seen_ms) <= 150u) {
			if (s_flag_hits < 4u)
				s_flag_hits++;
		} else {
			s_flag_hits = 1;
		}
		s_flag_seen_ms = now;
		if (s_flag_hits >= 4u)
			s_flag_burst_ms = now;
	}
	return s_flag_burst_ms && (uint32_t)(now - s_flag_burst_ms) < 1500u;
}

/* The radio is busy: transmitting, a carrier is open, or a real frame/preamble was just decoded. The BLE controller
 * draws bursts that disturb the receiver and the transmitted audio, so the link is off for as long as this is true
 * and for BLE_GUARD_MS after the last activity. */
static bool radio_busy(void)
{
	if (RADIO_State() == RADIO_TX || RADIO_Carrier())
		return true;
	return flag_busy(SYSTEM_Ms());
}

static void ble_busy_mark(void)
{
	uint32_t now = SYSTEM_Ms();

	s_ble_seen = true;
	s_ble_ms = now ? now : 1u;
	gps_link_off();
}

static void gps_poll(void)
{
	if (!BT_IsAvailable())
		return;
	if (radio_busy()) {
		ble_busy_mark();
		return;
	}
	if (s_ble_seen && (uint32_t)(SYSTEM_Ms() - s_ble_ms) < BLE_GUARD_MS) {
		gps_link_off();
		return;
	}
	if (!(s_opt & OPT_BLE)) {            /* BLE off in the settings: no serial link, no fixes */
		gps_link_off();
		return;
	}
	BT_Init(gps_rx_cb);                  /* also re-takes the handler from the core monitor */
	s_gps_link = true;
	if (s_gps_ovf)
		gps_clear();
	while (s_gps_t != s_gps_h) {
		uint8_t c = s_gps_ring[s_gps_t];

		s_gps_t = (uint8_t)((s_gps_t + 1u) & (GPS_RING - 1u));
		gps_byte(c);
	}
	/* A "$GPS,lat,lon" without the trailing newline (an intent client): commit once the line has gone idle. */
	if (s_gps_line && s_gps_type == 1u && s_gps_field >= 2u && s_gps_fln
	    && !(s_opt & OPT_NMEA) && gAppsUptimeMs - s_gps_rx_ms >= 200u) {
		gps_field_end();
		gps_line_end();
	}
}

static void gps_stop(void)
{
	if (BT_IsAvailable())
		BT_Init(0);
	s_gps_link = false;
	gps_clear();
}

static unsigned unread(void)
{
	unsigned n = 0;
	for (unsigned i = 0; i < s_in_n; i++)
		n += !s_in[i].read;
	return n;
}

static bool for_me(const AprsHeard_t *h)  /* kind "MSG ME" */
{
	return h->kind[0] == 'M' && h->kind[1] == 'S' && h->kind[4] == 'M';
}

static void say(const char *t)
{
	unsigned i = 0;

	if (s_vmode) {                        /* as a mode: on the main screen */
		APP_ModeSay(t, COLOR_WARN);
		return;
	}
	while (t[i] && i < sizeof s_say - 1u) {
		s_say[i] = t[i];
		i++;
	}
	s_say[i] = 0;
	s_say_ms = SAY_MS;
	s_redraw = true;
}

static char *put(char *o, const char *s) { while (*s) *o++ = *s++; *o = 0; return o; }

static char *pad(char *o, char *start, unsigned w) { while ((unsigned)(o - start) < w) *o++ = ' '; *o = 0; return o; }

/* "12.3" / "123" tenths of km or mi */
static char *dist_text(char *o, uint32_t d)
{
	if (d < 1000u) {
		o = APPS_PutInt(o, (int)(d / 10u));
		*o++ = '.';
		*o++ = (char)('0' + d % 10u);
		*o = 0;
		return o;
	}
	return APPS_PutInt(o, (int)(d / 10u > 9999u ? 9999u : d / 10u));
}

static char *age_text(char *o, uint32_t ms)
{
	uint32_t s = ms / 1000u;
	if (s < 60u) { o = APPS_PutInt(o, (int)s); *o++ = 'S'; }
	else if (s < 3600u) { o = APPS_PutInt(o, (int)(s / 60u)); *o++ = 'M'; }
	else { o = APPS_PutInt(o, (int)(s / 3600u)); *o++ = 'H'; }
	*o = 0;
	return o;
}

/* ------------------------------------------------------------------ drawing */
/* Fast one-line text: one ST7735S window for the whole line instead of one window and End per
 * character (as UI_PrintString does). Glyphs are the firmware's 5x7 ASCII table, kept const in
 * flash (320 bytes) so the app's RAM does not grow. Lowercase folds to uppercase as the UI does. */
static const uint8_t APRS_FONT5X7[64][5] = {
	{ 0x00, 0x00, 0x00, 0x00, 0x00 },
	{ 0x00, 0x00, 0x5F, 0x00, 0x00 },
	{ 0x00, 0x07, 0x00, 0x07, 0x00 },
	{ 0x14, 0x7F, 0x14, 0x7F, 0x14 },
	{ 0x24, 0x2A, 0x7F, 0x2A, 0x12 },
	{ 0x23, 0x13, 0x08, 0x64, 0x62 },
	{ 0x36, 0x49, 0x55, 0x22, 0x50 },
	{ 0x00, 0x05, 0x03, 0x00, 0x00 },
	{ 0x00, 0x1C, 0x22, 0x41, 0x00 },
	{ 0x00, 0x41, 0x22, 0x1C, 0x00 },
	{ 0x14, 0x08, 0x3E, 0x08, 0x14 },
	{ 0x08, 0x08, 0x3E, 0x08, 0x08 },
	{ 0x00, 0x50, 0x30, 0x00, 0x00 },
	{ 0x08, 0x08, 0x08, 0x08, 0x08 },
	{ 0x00, 0x60, 0x60, 0x00, 0x00 },
	{ 0x20, 0x10, 0x08, 0x04, 0x02 },
	{ 0x3E, 0x51, 0x49, 0x45, 0x3E },
	{ 0x00, 0x42, 0x7F, 0x40, 0x00 },
	{ 0x42, 0x61, 0x51, 0x49, 0x46 },
	{ 0x21, 0x41, 0x45, 0x4B, 0x31 },
	{ 0x18, 0x14, 0x12, 0x7F, 0x10 },
	{ 0x27, 0x45, 0x45, 0x45, 0x39 },
	{ 0x3C, 0x4A, 0x49, 0x49, 0x30 },
	{ 0x01, 0x71, 0x09, 0x05, 0x03 },
	{ 0x36, 0x49, 0x49, 0x49, 0x36 },
	{ 0x06, 0x49, 0x49, 0x29, 0x1E },
	{ 0x00, 0x36, 0x36, 0x00, 0x00 },
	{ 0x00, 0x56, 0x36, 0x00, 0x00 },
	{ 0x08, 0x14, 0x22, 0x41, 0x00 },
	{ 0x14, 0x14, 0x14, 0x14, 0x14 },
	{ 0x00, 0x41, 0x22, 0x14, 0x08 },
	{ 0x02, 0x01, 0x51, 0x09, 0x06 },
	{ 0x32, 0x49, 0x79, 0x41, 0x3E },
	{ 0x7E, 0x11, 0x11, 0x11, 0x7E },
	{ 0x7F, 0x49, 0x49, 0x49, 0x36 },
	{ 0x3E, 0x41, 0x41, 0x41, 0x22 },
	{ 0x7F, 0x41, 0x41, 0x22, 0x1C },
	{ 0x7F, 0x49, 0x49, 0x49, 0x41 },
	{ 0x7F, 0x09, 0x09, 0x09, 0x01 },
	{ 0x3E, 0x41, 0x49, 0x49, 0x7A },
	{ 0x7F, 0x08, 0x08, 0x08, 0x7F },
	{ 0x00, 0x41, 0x7F, 0x41, 0x00 },
	{ 0x20, 0x40, 0x41, 0x3F, 0x01 },
	{ 0x7F, 0x08, 0x14, 0x22, 0x41 },
	{ 0x7F, 0x40, 0x40, 0x40, 0x40 },
	{ 0x7F, 0x02, 0x0C, 0x02, 0x7F },
	{ 0x7F, 0x04, 0x08, 0x10, 0x7F },
	{ 0x3E, 0x41, 0x41, 0x41, 0x3E },
	{ 0x7F, 0x09, 0x09, 0x09, 0x06 },
	{ 0x3E, 0x41, 0x51, 0x21, 0x5E },
	{ 0x7F, 0x09, 0x19, 0x29, 0x46 },
	{ 0x46, 0x49, 0x49, 0x49, 0x31 },
	{ 0x01, 0x01, 0x7F, 0x01, 0x01 },
	{ 0x3F, 0x40, 0x40, 0x40, 0x3F },
	{ 0x1F, 0x20, 0x40, 0x20, 0x1F },
	{ 0x3F, 0x40, 0x38, 0x40, 0x3F },
	{ 0x63, 0x14, 0x08, 0x14, 0x63 },
	{ 0x07, 0x08, 0x70, 0x08, 0x07 },
	{ 0x61, 0x51, 0x49, 0x45, 0x43 },
	{ 0x00, 0x7F, 0x41, 0x41, 0x00 },
	{ 0x02, 0x04, 0x08, 0x10, 0x20 },
	{ 0x00, 0x41, 0x41, 0x7F, 0x00 },
	{ 0x04, 0x02, 0x01, 0x02, 0x04 },
	{ 0x40, 0x40, 0x40, 0x40, 0x40 },
};

static const uint8_t *s_font = (const uint8_t *)APRS_FONT5X7;

static void font_use_ram(void)
{
	if (!s_scratch)
		return;
	uint8_t *dst = s_scratch + FONT_SCRATCH_OFF;
	const uint8_t *src = (const uint8_t *)APRS_FONT5X7;

	for (unsigned i = 0; i < sizeof APRS_FONT5X7; i++)
		dst[i] = src[i];
	s_font = dst;
}

static void text_line(uint8_t x, uint8_t y, const char *s, uint8_t cols, uint16_t fg, uint16_t bg)
{
	uint8_t gi[21];                     /* glyph index 0..63 (folded once, no per-pixel division) */
	uint8_t w = (uint8_t)(cols * 6u);

	if (!cols)
		return;
	for (uint8_t i = 0; i < cols; i++) {
		uint8_t ch = s && *s ? (uint8_t)*s++ : (uint8_t)' ';
		if (ch >= 'a' && ch <= 'z')
			ch = (uint8_t)(ch - 32u);
		if (ch < ' ' || ch > '_')
			ch = '?';
		gi[i] = (uint8_t)(ch - ' ');
	}
	ST7735S_SetWindow(x, y, w, 7u);
	for (uint8_t row = 0; row < 7u; row++) {
		for (uint8_t i = 0; i < cols; i++) {
			const uint8_t *g = s_font + (unsigned)gi[i] * 5u;
			ST7735S_PushPixel((g[0] >> row) & 1u ? fg : bg);
			ST7735S_PushPixel((g[1] >> row) & 1u ? fg : bg);
			ST7735S_PushPixel((g[2] >> row) & 1u ? fg : bg);
			ST7735S_PushPixel((g[3] >> row) & 1u ? fg : bg);
			ST7735S_PushPixel((g[4] >> row) & 1u ? fg : bg);
			ST7735S_PushPixel(bg);
		}
	}
	ST7735S_End();
	ST7735S_FillRect(x, (uint8_t)(y + 7u), w, 1u, bg);   /* the 8th row is always background */
}

static void line(uint8_t y, const char *t, uint16_t fg)
{
	text_line(2, y, t, 21u, fg, COLOR_BG);
}

static void bottom(const char *hint)
{
	line(118, s_say_ms ? s_say : hint, s_say_ms ? COLOR_WARN : COLOR_DIM);
}

static void title(void)
{
	char f[12];

	APPS_FormatMhz(f, aprs_freq());
	if (s_view == V_CONFIRM)
		UI_TitleBar("APRS ALERT", "");
	else
		UI_TitleBar(s_view >= V_SET ? "APRS SET" : s_view >= V_MSG ? "APRS MESSAGE" : "APRS", s_view >= V_MSG && s_view < V_SET ? "" : f);
}

/* The list: how many were heard, then a row each: call, what it sent, how far (or how long ago).
 * The row UP/DOWN are on is filled. */
#define LIST_Y(r)   ((uint8_t)(30u + 12u * (r)))

static void draw_list_step(unsigned step)
{
	char b[24], *o;

	if (step == 0) {                       /* header count and separator */
		if (!s_n)
			put(b, "LISTENING");
		else
			put(APPS_PutInt(b, s_n), s_n == 1u ? " STATION" : " STATIONS");
		text_line(4, 16, b, 20u, COLOR_RX, COLOR_BG);
		ST7735S_FillRect(0, 27, LCD_WIDTH, 1, COLOR_FAINT);
		return;
	}
	if (step <= HEARD_N) {                 /* one station row per tick */
		unsigned r = step - 1u;
		bool on = r < s_n && r == s_sel;
		uint16_t bg = on ? COLOR_ACCENT : COLOR_BG;
		Heard_t *e = &s_heard[r];

		for (o = b; o < b + 21; o++)
			*o = ' ';
		b[21] = 0;
		if (r < s_n) {
			char v[12];
			unsigned n = 0;

			for (unsigned k = 0; k < 9u && e->h.from[k]; k++)
				b[k] = e->h.from[k];
			for (unsigned k = 0; k < 5u && e->h.kind[k]; k++)
				b[10u + k] = e->h.kind[k];
			if (e->h.has_pos && have_pos()) {
				o = dist_text(v, heard_distance(e, 0));
				put(o, s_dist_miles ? "MI" : "KM");
			} else
				age_text(v, gAppsUptimeMs - e->t);
			while (v[n])
				n++;
			for (unsigned k = 0; k < n && k < 6u; k++)    /* at the right */
				b[21u - n + k] = v[k];
		}
		ST7735S_FillRect(0, LIST_Y(r), LCD_WIDTH, 2, bg);
		ST7735S_FillRect(0, (uint8_t)(LIST_Y(r) + 2u), 2, 9, bg);
		text_line(2, (uint8_t)(LIST_Y(r) + 2u), b, 21u,
		          on ? COLOR_TEXT : r < s_n && for_me(&e->h) ? COLOR_WARN : COLOR_TEXT, bg);
		ST7735S_FillRect(0, (uint8_t)(LIST_Y(r) + 9u), LCD_WIDTH, 2, bg);
		return;
	}
	if (step == HEARD_N + 1u) {            /* Callsign line */
		o = put(b, "Callsign: ");
		if (s_c.call[0])
			(void)APRS_CallText(o, &s_c);
		else
			put(o, "NOT SET");
		line(106, b, COLOR_WARN);
		return;
	}
	if (step == HEARD_N + 2u) {            /* bottom line: say/unread/GPS position */
		if (s_say_ms)
			bottom("");
		else if (unread()) {
			put(APPS_PutInt(put(b, "2: "), (int)unread()), " NEW MESSAGE");
			bottom(b);
		} else if (s_gps_ok) {
			char l[12], *le = APRS_LonText(l, s_gps_lon), *ls = l;

			o = APRS_LatText(b, s_gps_lat);
			*o++ = '/';
			if (*ls == '0')
				ls++;
			o = put(o, ls);
			if (le - ls <= 8)
				*o++ = ' ';
			age_text(o, gAppsUptimeMs - s_gps_ms);
			line(118, b, COLOR_INFO);
		} else
			line(118, "", COLOR_DIM);
	}
}

static bool draw_list_done(unsigned step) { return step >= HEARD_N + 2u; }

/* one 21-character line of a wrapped text */
static void text_line_at(const char *t, unsigned n, char *b)
{
	for (unsigned i = 0; i < n * 21u && *t; i++)
		t++;
	unsigned k = 0;
	while (*t && k < 21u)
		b[k++] = *t++;
	b[k] = 0;
}

static void draw_detail_step(unsigned step)
{
	const Heard_t *e = &s_heard[s_sel];
	char b[24], *o;
	const char *t = e->h.text;

	if (step == 0) {                       /* from, age, repeat count */
		o = put(b, e->h.from);
		*o++ = ' ';
		o = age_text(o, gAppsUptimeMs - e->t);
		o = put(o, " AGO");
		if (e->count > 1u) {
			o = put(o, " X");
			APPS_PutInt(o, e->count);
		}
		line(15, b, COLOR_TEXT);
		return;
	}
	if (step == 1) {                       /* kind and symbol name */
		o = put(b, e->h.kind);
		if (e->h.sym) {
			char ov;
			const char *nm = APRS_SymbolName(e->h.sym_table, e->h.sym, &ov);
			o = put(o, " ICON ");
			if (nm && *nm) {
				for (; *nm && (unsigned)(o - b) + (ov ? 2u : 0u) < 21u; nm++)
					*o++ = *nm;
				if (ov && (unsigned)(o - b) + 2u <= 21u) {
					*o++ = ' ';
					*o++ = ov;
				}
				*o = 0;
			} else {
				*o++ = e->h.sym_table;
				*o++ = e->h.sym;
				*o = 0;
			}
		}
		line(ROW_Y(0), b, COLOR_INFO);
		return;
	}
	if (step == 2) {
		if (e->h.has_pos) {
			o = put(b, "LAT ");
			APRS_LatText(o, e->h.lat);
			line(ROW_Y(1), b, COLOR_TEXT);
		} else
			line(ROW_Y(1), "", COLOR_TEXT);
		return;
	}
	if (step == 3) {
		if (e->h.has_pos) {
			o = put(b, "LON ");
			APRS_LonText(o, e->h.lon);
			line(ROW_Y(2), b, COLOR_TEXT);
		} else
			line(ROW_Y(2), "", COLOR_TEXT);
		return;
	}
	if (step == 4) {
		if (e->h.has_pos && have_pos()) {
			uint16_t brg;
			uint32_t d = APRS_Distance(my_lat(), my_lon(), e->h.lat, e->h.lon, miles(), &brg);
			o = dist_text(b, d);
			o = put(o, miles() ? " MI  BRG " : " KM  BRG ");
			APPS_PutInt(o, brg);
			line(ROW_Y(3), b, COLOR_TEXT);
		} else
			line(ROW_Y(3), "", COLOR_TEXT);
		return;
	}
	if (step >= 5u && step <= 8u) {
		text_line_at(t, step - 5u, b);
		line(ROW_Y(4u + step - 5u), b, COLOR_DIM);
		return;
	}
	if (step == 9u)
		bottom("EXIT BACK  2 MESSAGE");
}

static bool draw_detail_step_done(unsigned step) { return step >= 9u; }

static bool msg_is_msg(const Msg_t *m)
{
	return m->kind[0] == 'M' && m->kind[1] == 'S' && m->kind[2] == 'G' &&
	       m->kind[3] == ' ' && m->kind[4] == 'M';
}

/* "BLN3" / "ANNQ" / "BRIG1" group name / "EMERG" for the header and list */
static char *msg_kind_text(const Msg_t *m, char *o)
{
	o = put(o, m->kind);
	if (!(m->flags & (MF_GRP1 | MF_GRP2)) &&
	    ((m->kind[0] == 'B' && m->kind[1] == 'L') ||
	     (m->kind[0] == 'A' && m->kind[1] == 'N'))) {
		if (m->seq[0])
			*o++ = m->seq[0];
		*o = 0;
	}
	return o;
}

static void msg_top_update(void)
{
	if (s_mrow >= 3u && s_mrow - 3u < s_in_n) {
		unsigned sel = s_mrow - 3u;
		if (sel < s_msg_top)
			s_msg_top = (uint8_t)sel;
		else if (sel >= (unsigned)s_msg_top + 4u)
			s_msg_top = (uint8_t)(sel - 3u);
	}
	if (s_mrow < 3u || !s_in_n)
		s_msg_top = 0;
}

static void draw_msg_inbox_row(unsigned i)
{
	char b[24], *o;
	unsigned idx = (unsigned)s_msg_top + i;

	b[0] = 0;
	if (s_in && idx < s_in_n) {
		const Msg_t *m = &s_in[idx];
		const char *t = m->text;

		o = put(b, m->from);
		if (!msg_is_msg(m)) {
			if ((unsigned)(o - b) < 20u) {
				*o++ = ' ';
				*o = 0;
				o = msg_kind_text(m, o);
			}
		}
		if ((unsigned)(o - b) < 20u) {
			*o++ = ' ';
			*o = 0;
		}
		while (*t && (unsigned)(o - b) < 21u)
			*o++ = *t++;
		*o = 0;
	}
	line(ROW_Y(4u + i), b,
	     s_mrow == 3u + idx && idx < s_in_n ? COLOR_ACCENT :
	     idx < s_in_n && s_in && !s_in[idx].read ? COLOR_WARN : COLOR_TEXT);
}

static void draw_msg_step(unsigned step)
{
	static const char *const STATE[5] = { "", "SENT, NO ANSWER YET", "IT WAS RECEIVED", "IT WAS REFUSED", "DELIVERY FAILED" };
	char b[24], *o;

	if (step == 0) {
		msg_top_update();
		line(15, STATE[s_m_acked], s_m_acked == 2u ? COLOR_INFO : s_m_acked == 4u ? COLOR_WARN : COLOR_DIM);
		return;
	}
	if (step == 1) {
		o = put(b, "TO   ");
		if (s_view == V_TYPE && s_mrow == 0)
			TEXT_Line(&s_te, o, 12);
		else
			put(o, s_to[0] ? s_to : "-");
		line(ROW_Y(0), b, s_mrow == 0 ? (s_view == V_TYPE ? COLOR_WARN : COLOR_ACCENT) : COLOR_TEXT);
		return;
	}
	if (step == 2) {
		o = put(b, "TEXT ");
		if (s_view == V_TYPE && s_mrow == 1)
			TEXT_Line(&s_te, o, 16);
		else {
			unsigned n = 0;
			while (s_text[n])
				n++;
			put(o, n ? s_text + (n > 16u ? n - 16u : 0u) : "-");
		}
		line(ROW_Y(1), b, s_mrow == 1 ? (s_view == V_TYPE ? COLOR_WARN : COLOR_ACCENT) : COLOR_TEXT);
		return;
	}
	if (step == 3) {
		line(ROW_Y(2), "SEND", s_mrow == 2 ? COLOR_ACCENT : COLOR_TEXT);
		return;
	}
	if (step == 4) {
		line(ROW_Y(3), s_in_n ? "RECEIVED" : "NOTHING RECEIVED", COLOR_DIM);
		return;
	}
	if (step >= 5u && step <= 8u) {
		draw_msg_inbox_row(step - 5u);
		return;
	}
	if (step == 9u) {
		if (s_view == V_TYPE) {
			o = put(b, TEXT_ModeName(&s_te));
			put(o, " F  * DEL  MENU OK");
			bottom(b);
		} else
			bottom(s_mrow == 2 ? "MENU SEND  EXIT BACK" : s_mrow > 2 ? "MENU READ * DEL EXIT" : "MENU EDIT  EXIT BACK");
	}
}

static bool draw_msg_step_done(unsigned step) { return step >= 9u; }

static void draw_read_step(unsigned step)
{
	const Msg_t *m = s_in && s_read < s_in_n ? &s_in[s_read] : 0;
	char b[24], *o;

	if (!m) {
		if (step == 0)
			bottom("EXIT BACK");
		return;
	}
	if (step == 0) {
		o = put(b, m->from);
		if (!msg_is_msg(m)) {
			*o++ = ' ';
			*o = 0;
			o = msg_kind_text(m, o);
		}
		{
			char age[10];
			char *ae = age_text(age, gAppsUptimeMs - m->t);
			put(ae, " AGO");
			if ((unsigned)(o - b) + 1u + (unsigned)(ae - age) <= 21u) {
				*o++ = ' ';
				o = put(o, age);
			} else
				*o = 0;
		}
		line(15, b, COLOR_INFO);
		return;
	}
	if (step == 1) {
		line(ROW_Y(0), "", COLOR_TEXT);
		return;
	}
	if (step >= 2u && step <= 8u) {
		text_line_at(m->text, step - 2u, b);
		line(ROW_Y(1u + step - 2u), b, COLOR_TEXT);
		return;
	}
	if (step == 9u)
		bottom(msg_is_msg(m) ? "MENU REPLY * DEL EXIT" : "EXIT BACK  * DEL");
}

static bool draw_read_step_done(unsigned step) { return step >= 9u; }

static const char *const MODE_NAME[2] = { "1200/2200", "1200/2400" };
static const char *const EVERY_NAME[4] = { "OFF", "10 MIN", "20 MIN", "30 MIN" };

static void group_value(char *o, const char *g)
{
	unsigned n = APRS_GRP_LEN;

	while (n && g[n - 1u] == ' ')
		n--;
	if (!n) {
		put(o, "-----");
		return;
	}
	for (unsigned i = 0; i < n; i++)
		*o++ = g[i];
	*o = 0;
}

static void set_value(char *o, unsigned row)
{
	switch (row) {
	case S_FREQ:
		APPS_FormatMhz(o, aprs_freq());
		while (*o == ' ' || (*o && o[1]))
			o++;
		if (!s_freq)
			put(o + 1, " AUTO");
		break;
	case S_REGION: {
		uint8_t r = region_of_freq();

		if (r == R_AUTO) {
			o = put(o, "AUTO ");
			put(o, TXLOCK_RegionName(TXLOCK_Region()));
		} else if (r == 0xFFu)
			put(o, "CUSTOM");
		else
			put(o, REGION_LABEL[r]);
		break;
	}
	case S_CALL:   put(o, s_c.call[0] ? s_c.call : "NOT SET"); break;
	case S_SSID:   APPS_PutInt(o, s_c.ssid); break;
	case S_ICON:   put(o, APRS_IconName(s_c.icon)); break;
	case S_LAT:    APRS_LatText(o, s_c.lat); break;
	case S_LON:    APRS_LonText(o, s_c.lon); break;
	case S_BEACON: put(o, EVERY_NAME[s_c.every & 3u]); break;
	case S_BLE:    put(o, (s_opt & OPT_BLE) ? "ON" : "OFF"); break;
	case S_FMT:    put(o, (s_opt & OPT_NMEA) ? "NMEA" : "$GPS"); break;
	case S_SAVPOS: put(o, (s_opt & OPT_SAVEPOS) ? "YES" : "NO"); break;
	case S_ALERT: {
		static const char *const A[3] = { "OFF", "ALERT", "EMERGENCY" };
		put(o, A[(s_opt & OPT_ALERT_MASK) >> OPT_ALERT_SHIFT]);
		break;
	}
	case S_BLN:    put(o, (s_opt & OPT_BLN) ? "ON" : "OFF"); break;
	case S_ANN:    put(o, (s_opt & OPT_ANN) ? "ON" : "OFF"); break;
	case S_GBL1:   group_value(o, s_grp[0]); break;
	case S_GBL2:   group_value(o, s_grp[1]); break;
	default:       put(o, MODE_NAME[s_mode]); break;
	}
}

/* the row being typed: "41 42.8_ N" */
static void edit_value(char *o, unsigned row)
{
	if (row == S_CALL || row == S_GBL1 || row == S_GBL2) {
		TEXT_Line(&s_te, o, row == S_CALL ? 7u : APRS_GRP_LEN);
		if (row == S_CALL) {
			while (*o)
				o++;
			*o++ = ' ';
			for (const char *m = TEXT_ModeName(&s_te); *m; )
				*o++ = *m++;
			*o = 0;
		}
		return;
	}
	if (row == S_FREQ) {                 /* "144.3__" */
		for (unsigned k = 0; k < 6u; k++) {
			if (k == 3u)
				*o++ = '.';
			*o++ = k < s_ed_n ? s_ed[k] : '_';
		}
		*o = 0;
		return;
	}
	if (row != S_LAT && row != S_LON) {  /* a choice: UP/DOWN change it */
		set_value(o, row);
		return;
	}
	{
		unsigned dd = row == S_LAT ? 2u : 3u;
		for (unsigned k = 0; k < dd + 3u; k++) {
			if (k == dd || k == dd + 2u)
				*o++ = k == dd ? ' ' : '.';
			*o++ = k < s_ed_n ? s_ed[k] : '_';
		}
		*o++ = ' ';
		*o++ = row == S_LAT ? (s_ed_neg ? 'S' : 'N') : (s_ed_neg ? 'W' : 'E');
		*o = 0;
	}
}

#define SET_ROWS 8u
static const char *const SET_LABEL[S_N] = { "FREQ", "REGION", "CALL", "SSID", "ICON", "LAT", "LON", "BEACON", "RX MODE",
                                             "BLE", "FORMAT", "SAVEPOS", "ALERT", "BLN NOTIF", "ANN NOTIF",
                                             "LISTEN GROUP 1:", "LISTEN GROUP 2:" };
static uint8_t s_set_top;

static void set_top_update(void)
{
	if (s_row < s_set_top)
		s_set_top = s_row;
	else if (s_row >= (unsigned)s_set_top + SET_ROWS)
		s_set_top = (uint8_t)(s_row - SET_ROWS + 1u);
}

static void draw_set_step(unsigned step)
{
	if (step == 0 && !s_draw_full && s_title_dirty) {
		title();                         /* only after a FREQ/REGION change, not on row scrolling */
		s_title_dirty = false;
	}
	if (step == 0)
		set_top_update();
	if (step < SET_ROWS) {
		unsigned r = (unsigned)s_set_top + step;
		char b[24], *o;
		uint16_t bg, fg;
		uint8_t y = (uint8_t)(15u + 11u * step);

		if (r >= S_N)
			return;
		unsigned ll = 0;
		while (SET_LABEL[r][ll])
			ll++;
		o = put(b, SET_LABEL[r]);
		bg = r != s_row ? COLOR_BG : s_view == V_EDIT ? COLOR_WARN : COLOR_ACCENT;
		fg = r == s_row && s_view == V_EDIT ? COLOR_BG : COLOR_TEXT;
		o = pad(o, b, ll >= 9u ? ll + 1u : 9u);
		if (s_view == V_EDIT && r == s_row)
			edit_value(o, r);
		else
			set_value(o, r);
		ST7735S_FillRect(0, y, LCD_WIDTH, 11, bg);
		text_line(2, (uint8_t)(y + 2u), b, 21u, fg, bg);
		return;
	}
	if (step == SET_ROWS) {
		if (s_view != V_EDIT)
			bottom("MENU PICK  EXIT DONE");
		else if (s_row == S_CALL || s_row == S_GBL1 || s_row == S_GBL2)
			bottom("F 123/ABC * DEL MENU");
		else if (s_row == S_FREQ || s_row == S_LAT || s_row == S_LON)
			bottom("TYPE, THEN MENU");
		else
			bottom("UP/DN, THEN MENU");
	}
}

static bool draw_set_step_done(unsigned step) { return step >= SET_ROWS; }

static void draw_confirm_step(unsigned step)
{
	if (step == 0)
		line(15, s_confirm_alert == ALERT_EMERGENCY ? "EMERGENCY BEACON" : "ALERT BEACON", COLOR_WARN);
	else if (step == 1)
		line(30, "SENDS LOCATION WITH", COLOR_TEXT);
	else if (step == 2)
		line(42, s_confirm_alert == ALERT_EMERGENCY ? "!EMERGENCY! COMMENT" : "!ALERT! COMMENT.", COLOR_TEXT);
	else if (step == 3)
		line(54, s_confirm_alert == ALERT_EMERGENCY ? "AND EMERGENCY SYMBOL." : "OTHERS MAY SEE IT", COLOR_TEXT);
	else if (step == 4)
		line(70, s_confirm_alert == ALERT_EMERGENCY ? "ONLY FOR REAL DANGER!" : "AND RESPOND OR ALERT.", s_confirm_alert == ALERT_EMERGENCY ? COLOR_WARN : COLOR_TEXT);
	else if (step == 5)
		line(118, "MENU SEND EXIT CANCEL", COLOR_DIM);
}

static bool draw_confirm_step_done(unsigned step) { return step >= 5u; }

/* Cooperative screen drawing: one small piece per APRS tick (2 clear bands when a full clear is needed,
 * then the title, then one row/line per tick), so the main loop keeps polling the keypad and debouncing keys. */
#define DRAW_CLEAR_BANDS 2u

static void draw_content_step(uint8_t view, unsigned step)
{
	switch (view) {
	case V_LIST:    draw_list_step(step); break;
	case V_DETAIL:  draw_detail_step(step); break;
	case V_MSG:
	case V_TYPE:    draw_msg_step(step); break;
	case V_READ:    draw_read_step(step); break;
	case V_CONFIRM: draw_confirm_step(step); break;
	default:        draw_set_step(step); break;
	}
}

static void redraw_steps(uint16_t mask)
{
	if (!mask)
		return;
	if (s_draw_active || s_drawn != s_view || s_step_mask) {
		s_step_mask = 0;               /* a newer key arrived before the previous rows finished: full content redraw */
		s_redraw = true;
		return;
	}
	if (s_step_view != s_view)
		s_step_mask = 0;
	s_step_view = s_view;
	s_step_mask |= mask;
	s_redraw = false;
}

static bool draw_content_done(uint8_t view, unsigned step)
{
	switch (view) {
	case V_LIST:    return draw_list_done(step);
	case V_DETAIL:  return draw_detail_step_done(step);
	case V_MSG:
	case V_TYPE:    return draw_msg_step_done(step);
	case V_READ:    return draw_read_step_done(step);
	case V_CONFIRM: return draw_confirm_step_done(step);
	default:        return draw_set_step_done(step);
	}
}

static bool draw_step(void)
{
	if (s_draw_full) {
		if (s_draw_step < DRAW_CLEAR_BANDS) {
			uint8_t rows = (uint8_t)(LCD_HEIGHT / DRAW_CLEAR_BANDS);
			ST7735S_FillRect(0, (uint8_t)(s_draw_step * rows), LCD_WIDTH, rows, COLOR_BG);
			s_draw_step++;
			return false;
		}
		if (s_draw_step == DRAW_CLEAR_BANDS) {
			title();
			s_draw_step++;
			return false;
		}
	}
	{
		unsigned n = 0;
		bool done = false;

		do {
			unsigned step = (unsigned)s_draw_step - (s_draw_full ? DRAW_CLEAR_BANDS + 1u : 0u);
			draw_content_step(s_draw_view, step);
			done = draw_content_done(s_draw_view, step);
			s_draw_step++;
			n++;
		} while (!done && n < 3u);
		return done;
	}
}

/* ------------------------------------------------------------------ sending */
/* Workaround for NRFB 1.0.26 (BK4819 0x4829): RADIO_SendAfsk calls
 * BK4819_TxMonitor(true), whose REG_48 = 0xB8A2 write kills the tone
 * modulation on the air. RADIO_TxTone(17, false) takes the same single-tone
 * TxToneMode path with the monitor off; key Bell 202 1200/2200 at 1200 baud
 * directly on REG_71/REG_72 with the core's HDLC/NRZI and pacing rules. */
#define AFSK_MARK_HZ  1200u
#define AFSK_SPACE_HZ 2200u

static uint16_t tx_tone_word(uint16_t hz)
{
	return (uint16_t)(((uint32_t)hz * 1032444u + 50000u) / 100000u);
}

static void aprs_tx_start(Ax25Tx_t *t, const uint8_t *frame, unsigned len, unsigned pre, unsigned post)
{
	t->p = frame;
	t->n = (uint16_t)len;
	t->i = 0;
	t->pre = (uint16_t)(pre ? pre : 1u);
	t->post = (uint16_t)(post ? post : 1u);
	t->bit = 8;
	t->ones = 0;
	t->flag = t->stuff = t->done = false;
	t->level = true;
}

static int aprs_tx_next(Ax25Tx_t *t)
{
	int b;

	if (t->stuff) {
		t->stuff = false;
		t->ones = 0;
		b = 0;
	} else {
		if (t->bit >= 8u) {
			if (t->pre) {
				t->pre--;
				t->byte = 0x7Eu;
				t->flag = true;
			} else if (t->i < t->n) {
				t->byte = t->p[t->i++];
				t->flag = false;
			} else if (t->post) {
				t->post--;
				t->byte = 0x7Eu;
				t->flag = true;
			} else {
				t->done = true;
				return -1;
			}
			t->bit = 0;
		}
		b = t->byte >> t->bit++ & 1;
		if (t->flag)
			t->ones = 0;
		else if (b) {
			if (++t->ones == 5u)
				t->stuff = true;
		} else
			t->ones = 0;
	}
	if (!b)
		t->level = !t->level;
	return t->level ? 1 : 0;
}

static bool send_afsk(const uint8_t *frame, unsigned len, unsigned pre)
{
	Ax25Tx_t t;
	const uint16_t mark = tx_tone_word(AFSK_MARK_HZ), space = tx_tone_word(AFSK_SPACE_HZ);
	uint32_t t0, tps = SYSTEM_TicksPerSec(), k = 0;
	int lv;

	if (!RADIO_TxTone(17, false))
		return false;
	aprs_tx_start(&t, frame, len, pre, 3u);
	t0 = SYSTEM_Raw();
	while ((lv = aprs_tx_next(&t)) >= 0) {
		BK4819_WriteRegister(0x71, lv ? mark : space);
		BK4819_WriteRegister(0x72, 0);
		k++;
		while (SYSTEM_Raw() - t0 < k * (tps / 8u) / 150u)  /* k / 1200 s */
			;
		if (!(k & 63u))
			SYSTEM_WatchdogClear();
	}
	RADIO_TxToneOff();
	return true;
}

/* on the air now, through the usual transmit checks; done: what to say then (0: nothing, nor why not) */
static bool tx_frame(const uint8_t *f, unsigned n, const char *done)
{
	uint16_t tone = gVfo.tx_tone;        /* as a mode: the side's own VFO, but no tone or PTT ID over the packet */
	uint8_t  pid = gVfo.ptt_id;
	bool ok;

	ble_busy_mark();                       /* the GPS link goes off before the PA keys */
	FSKRX_Stop();
	gVfo.tx_tone = 0;
	gVfo.ptt_id = 0;
	ok = RADIO_StartTx();
	if (ok) {
		if (!s_vmode)
			line(118, "SENDING...", COLOR_TX);
		(void)send_afsk(f, n, PRE_FLAGS);
		RADIO_EndTx();
	}
	gVfo.tx_tone = tone;
	gVfo.ptt_id = pid;
	rx_start();
	ble_busy_mark();                       /* the quiet guard starts when our own carrier ends */
	if (!ok) {
		const char *why = RADIO_TxRefusal();
		if (done)
			say(why ? why : "TX REFUSED");
		return false;
	}
	if (done)
		say(done);
	s_redraw = true;
	return true;
}

static uint8_t alert_mode(void)
{
	return (uint8_t)((s_opt & OPT_ALERT_MASK) >> OPT_ALERT_SHIFT);
}

static void confirm_alert(uint8_t a, uint8_t from_set, uint8_t old)
{
	s_confirm_alert = a;
	s_confirm_from_set = from_set;
	s_confirm_old = old;
	s_say_ms = 0;
	s_view = V_CONFIRM;
	s_redraw = true;
}

static void send_beacon_alert(uint8_t a)
{
	uint8_t f[128];
	AprsConf_t c = s_c;
	unsigned n;
	const char *prefix = a == ALERT_ALERT ? "!ALERT! " : a == ALERT_EMERGENCY ? "!EMERGENCY! " : 0;

	if (s_gps_ok) {
		c.lat = s_gps_lat;
		c.lon = s_gps_lon;
	}
	s_beacon_ms = every_ms();
	if (!c.call[0]) {
		say("NO CALL SIGN SET");
		return;
	}
	if (!c.lat && !c.lon) {               /* never send 0,0 when no position is set or supplied by BLE */
		say("NO POSITION SET");
		return;
	}
	n = APRS_BuildBeaconAlert(&c, prefix, a == ALERT_EMERGENCY, f, sizeof f);
	if (!n)
		say("NO CALL SIGN SET");
	else
		tx_frame(f, n, a == ALERT_EMERGENCY ? "EMERGENCY SENT" : a == ALERT_ALERT ? "ALERT SENT" : "BEACON SENT");
}

static void send_beacon(void)
{
	send_beacon_alert(alert_mode());
}

/* The message. A new one gets the next number; the same one again keeps it, so the other station knows it already. */
static void send_message(void)
{
	uint8_t f[160];
	unsigned n;
	char seq[3];

	if (s_m_new || !s_m_seq) {
		s_m_new = false;
		s_m_acked = 0;
		s_m_seq = (uint8_t)(s_m_seq % 99u + 1u);
	}
	seq[0] = (char)('0' + s_m_seq / 10u);
	seq[1] = (char)('0' + s_m_seq % 10u);
	seq[2] = 0;
	n = APRS_BuildMessage(&s_c, s_to, s_text, seq, f, sizeof f);
	if (!n)
		say(!s_c.call[0] ? "NO CALL SIGN SET" : !s_text[0] ? "NO TEXT" : "NOT A CALL SIGN");
	else if (tx_frame(f, n, "SENT")) {
		s_m_acked = 1;
		s_m_tx_ms = gAppsUptimeMs;
		s_m_due_ms = gAppsUptimeMs + RETRY_FIRST_MS;
		s_m_retries = 0;
		s_redraw = true;
	}
}

/* Repeat an unacknowledged message with the same number until ACK/REJ or timeout.
 * APRS 1.2 chapter 14: repeated until acknowledged, cancelled or timed out; the
 * de-facto schedule is immediate, after 30 s, every 60 s for the first 5 min,
 * then every 5 min for about an hour. */
static void message_retry(void)
{
	uint8_t f[160];
	unsigned n;
	char seq[3];
	uint32_t elapsed = gAppsUptimeMs - s_m_tx_ms;

	if (elapsed >= RETRY_GIVEUP_MS) {
		s_m_acked = 4;
		s_m_due_ms = 0;
		s_redraw = true;
		RADIO_Beep(500, 200);
		return;
	}
	seq[0] = (char)('0' + s_m_seq / 10u);
	seq[1] = (char)('0' + s_m_seq % 10u);
	seq[2] = 0;
	n = APRS_BuildMessage(&s_c, s_to, s_text, seq, f, sizeof f);
	if (!n) {
		s_m_acked = 4;
		s_m_due_ms = 0;
		s_redraw = true;
		return;
	}
	if (tx_frame(f, n, 0)) {
		s_m_retries++;
		s_m_due_ms = gAppsUptimeMs + (elapsed >= RETRY_EARLY_END ? RETRY_LATE_MS : RETRY_EARLY_MS);
		s_redraw = true;
	} else {
		s_m_due_ms = gAppsUptimeMs + 1000u;
	}
}

static void send_ack(void)
{
	uint8_t f[160];
	char t[10], *o = put(t, "ack");
	unsigned n;

	put(o, s_ack_seq);
	n = APRS_BuildMessage(&s_c, s_ack_to, t, "", f, sizeof f);
	if (n)
		tx_frame(f, n, 0);
}

/* ------------------------------------------------------------------ messages */
static void reply_to(const char *call)
{
	if (!same(s_to, call)) {
		put(s_to, call);
		s_m_new = true;
		s_m_acked = 0;
		s_m_due_ms = 0;
		s_m_retries = 0;
	}
}

static void type_start(void)
{
	put(s_typed, s_mrow ? s_text : s_to);
	TEXT_Start(&s_te, s_typed, s_mrow ? TEXT_N : 9u, s_mrow ? TEXT_FREE : TEXT_CALL);
	s_view = V_TYPE;
}

static void type_key(KEY_Code_t k)
{
	TextResult_t r = TEXT_Key(&s_te, k, gAppsUptimeMs);

	if (r == TEXT_EDITING)
		return;
	s_view = V_MSG;
	if (r == TEXT_CANCEL || same(s_typed, s_mrow ? s_text : s_to))
		return;
	put(s_mrow ? s_text : s_to, s_typed);
	s_m_new = true;
	s_m_acked = 0;
	s_m_due_ms = 0;
	s_m_retries = 0;
	if (s_mrow < 2u)
		s_mrow++;                        /* TO, TEXT, SEND: MENU goes on */
}

static void read_message(uint8_t i)
{
	if (!s_in || i >= s_in_n)
		return;
	s_read = i;
	s_in[i].read = true;
	s_view = V_READ;
	state_touch();
}

static void inbox_delete(unsigned idx)
{
	if (!s_in || idx >= s_in_n)
		return;
	for (unsigned i = idx; i + 1u < s_in_n; i++)
		s_in[i] = s_in[i + 1u];
	s_in_n--;
	if (s_read >= s_in_n)
		s_read = s_in_n ? (uint8_t)(s_in_n - 1u) : 0;
	if (s_mrow >= 3u) {
		unsigned sel = s_mrow - 3u;
		if (sel > idx)
			s_mrow--;
		else if (sel == idx || sel >= s_in_n)
			s_mrow = s_in_n ? (uint8_t)(3u + (idx < s_in_n ? idx : s_in_n - 1u)) : 2u;
	}
	if (s_msg_top >= s_in_n)
		s_msg_top = s_in_n ? (uint8_t)(s_in_n > 4u ? s_in_n - 4u : 0u) : 0;
	state_touch();
}

/* message number before the reply-ack "}" (APRS 1.2 chapter 14: dedupe on MM, ignoring AA) */
static unsigned seq_mm_len(const char *s)
{
	unsigned n = 0;

	while (s[n] && s[n] != '}')
		n++;
	return n;
}

static bool seq_mm_same(const char *a, const char *b)
{
	unsigned na = seq_mm_len(a), nb = seq_mm_len(b);

	if (na != nb)
		return false;
	for (unsigned i = 0; i < na; i++)
		if (a[i] != b[i])
			return false;
	return true;
}

static unsigned entry_group_slot(const Msg_t *m)
{
	if (m->flags & MF_GRP1)
		return 1u;
	if (m->flags & MF_GRP2)
		return 2u;
	return 0u;
}

/* insert at the top of the bounded inbox, newest first; adjust the read/selection indices */
static void inbox_add(const char *from, const char *kind, const char *text,
                      const char *seq, uint8_t flags)
{
	Msg_t *m;

	if (!s_in)
		return;
	if (s_in_n < APRS_BOX_N)
		s_in_n++;
	for (unsigned i = s_in_n - 1u; i; i--)
		s_in[i] = s_in[i - 1u];
	m = &s_in[0];
	m->from[9] = m->kind[6] = m->text[MSG_TEXT_LEN - 1u] = m->seq[5] = 0;
	m->from[0] = m->kind[0] = m->text[0] = m->seq[0] = 0;
	put(m->from, from);
	put(m->kind, kind);
	copy_text(m->text, text, sizeof m->text);
	put(m->seq, seq);
	m->t = gAppsUptimeMs;
	m->read = 0;
	m->flags = flags;
	if (s_view == V_READ) {
		if (s_read + 1u < s_in_n)
			s_read++;
		else
			read_message(0);
	}
	if (s_mrow > 2u && s_mrow < 2u + s_in_n)
		s_mrow++;
	state_touch();
}

static void notify_entry(const Msg_t *m, bool enabled)
{
	char b[32], *o;

	if (!enabled)
		return;
	if (m->flags & APRS_X_EMERGENCY) {
		o = put(b, "EMERG FROM ");
		put(o, m->from);
	} else if (m->flags & APRS_X_ALERT) {
		o = put(b, "ALERT FROM ");
		put(o, m->from);
	} else if (msg_is_msg(m)) {
		o = put(b, "MSG FROM ");
		put(o, m->from);
	} else {
		o = msg_kind_text(m, b);
		o = put(o, " FROM ");
		put(o, m->from);
	}
	if (s_vmode) {                       /* the main screen: who, and the envelope; read when the app is opened */
		APP_ModeSay(b, COLOR_WARN);
		APP_Notify();
	} else {
		if ((s_view == V_LIST || s_view == V_DETAIL) && s_in_n)
			read_message(0);             /* shown at once, unless something is being written or set */
		if (m->flags & APRS_X_EMERGENCY)
			say("EMERGENCY RECEIVED");
		else if (m->flags & APRS_X_ALERT)
			say("ALERT RECEIVED");
		else if (msg_is_msg(m))
			say("MESSAGE FOR YOU");
		else {
			char k[12];

			msg_kind_text(m, k);
			if (m->flags & (MF_GRP1 | MF_GRP2))
				say("GROUP BULLETIN");
			else if (k[0] == 'B' && k[1] == 'L')
				say("BULLETIN RECEIVED");
			else if (k[0] == 'A' && k[1] == 'N')
				say("ANNOUNCEMENT");
			else
				say("MESSAGE RECEIVED");
		}
	}
	RADIO_Beep(1500, 120);
}

/* a message to us, or an ack/rej to one of ours */
static void message(const AprsHeard_t *h, uint8_t flags)
{
	char seq[3] = { (char)('0' + s_m_seq / 10u), (char)('0' + s_m_seq % 10u), 0 };
	unsigned i;

	if (h->kind[0] != 'M') {             /* ACK, REJ: of the one just sent, by the station it went to */
		if (s_m_acked && same(h->from, s_to) && same(h->seq, seq)) {
			s_m_acked = h->kind[0] == 'A' ? 2u : 3u;
			s_m_due_ms = 0;
			say(h->kind[0] == 'A' ? "MESSAGE RECEIVED" : "MESSAGE REFUSED");
			RADIO_Beep(1500, 60);
		}
		return;
	}
	if (h->seq[0]) {                     /* each copy is acknowledged: our last one may have been lost */
		put(s_ack_to, h->from);
		put(s_ack_seq, h->seq);
		s_ack_ms = ACK_MS;
	}
	{                                    /* reply-ack "{MM}AA": AA acknowledges our outgoing message number */
		const char *aa = h->seq;

		while (*aa && *aa != '}')
			aa++;
		if (*aa == '}' && aa[1] && s_m_acked == 1 && same(h->from, s_to) && same(aa + 1, seq)) {
			s_m_acked = 2;
			s_m_due_ms = 0;
			say("MESSAGE RECEIVED");
			RADIO_Beep(1500, 60);
		}
	}
	for (i = 0; i < s_in_n && s_in; i++)
		if (msg_is_msg(&s_in[i]) && same(s_in[i].from, h->from) &&
		    seq_mm_same(s_in[i].seq, h->seq) && text_same(s_in[i].text, h->text))
			return;                      /* heard already (a digipeater's copy, or sent again) */
	inbox_add(h->from, "MSG ME", h->text, h->seq, flags);
	if (s_in)
		notify_entry(&s_in[0], true);
}

/* group name equality: configured 5 chars (space padded) and a raw 5 or 9 char field */
static bool group5_configured(const char *g)
{
	for (unsigned i = 0; i < APRS_GRP_LEN; i++)
		if (g[i] != ' ')
			return true;
	return false;
}

static bool group5_same(const char *a, const char *b)
{
	for (unsigned i = 0; i < APRS_GRP_LEN; i++)
		if (a[i] != b[i])
			return false;
	return true;
}

static unsigned group_slot_field5(const char *field)
{
	for (unsigned g = 0; g < 2u; g++)
		if (group5_configured(s_grp[g]) && group5_same(field, s_grp[g]))
			return g + 1u;
	return 0u;
}

/* general bulletin, announcement or configured group bulletin into the inbox */
static bool handle_inbox_message(const AprsHeard_t *h, const AprsInfo_t *inf)
{
	char kind[7], seq[3] = { 0, 0, 0 };
	uint8_t mflags = inf->flags;
	unsigned slot = 0, found = APRS_BOX_N;
	bool enabled = false, notify = false, same_text = false;

	switch (inf->kind) {
	case APRS_K_BULLETIN:
		put(kind, "BLN");
		seq[0] = (char)inf->id;
		enabled = (s_opt & OPT_BLN) != 0;
		break;
	case APRS_K_ANNOUNCE:
		put(kind, "ANN");
		seq[0] = (char)inf->id;
		enabled = (s_opt & OPT_ANN) != 0;
		break;
	case APRS_K_GROUP_BULLETIN:
		slot = group_slot_field5(inf->to + 4);
		if (!slot)
			return false;            /* group not configured: not adopted or notified */
		group_label(kind, slot);
		seq[0] = (char)inf->id;
		mflags |= slot == 1u ? MF_GRP1 : MF_GRP2;
		enabled = true;                  /* configured group implies notifications ON */
		break;
	default:
		return false;
	}
	if (s_in) {
		for (unsigned i = 0; i < s_in_n; i++) {
			const Msg_t *e = &s_in[i];

			if (!same(e->from, h->from) || !same(e->kind, kind))
				continue;
			if (inf->kind == APRS_K_BULLETIN || inf->kind == APRS_K_ANNOUNCE ||
			    inf->kind == APRS_K_GROUP_BULLETIN) {
				if (e->seq[0] != seq[0])
					continue;
				if (inf->kind == APRS_K_GROUP_BULLETIN &&
				    entry_group_slot(e) != slot)
					continue;
				found = i;
				same_text = text_same(e->text, h->text);
				break;
			}
			if (text_same(e->text, h->text)) {
				found = i;
				same_text = true;
				break;
			}
		}
	}
	if (found < APRS_BOX_N && s_in) {
		Msg_t *e = &s_in[found];

		if (same_text) {
			e->t = gAppsUptimeMs;
			e->flags = mflags;
			state_touch();
		} else {
			copy_text(e->text, h->text, sizeof e->text);
			e->t = gAppsUptimeMs;
			e->read = 0;
			e->flags = mflags;
			state_touch();
			notify = true;
		}
		if (notify)
			notify_entry(e, enabled || (mflags & (APRS_X_EMERGENCY | APRS_X_ALERT)));
		return true;
	}
	inbox_add(h->from, kind, h->text, seq, mflags);
	if (s_in)
		notify_entry(&s_in[0], enabled || (mflags & (APRS_X_EMERGENCY | APRS_X_ALERT)));
	return true;
}

/* any alert or emergency packet not already stored as a message/bulletin */
static void handle_alert(const AprsHeard_t *h, uint8_t flags)
{
	const char *kind = (flags & APRS_X_EMERGENCY) ? "EMERG" : "ALERT";
	uint8_t clean = flags & (APRS_X_EMERGENCY | APRS_X_ALERT);
	unsigned found = APRS_BOX_N;
	bool same_text = false;

	if (s_in && clean) {
		for (unsigned i = 0; i < s_in_n; i++) {
			const Msg_t *e = &s_in[i];

			if (same(e->from, h->from) && same(e->kind, kind)) {
				found = i;
				same_text = text_same(e->text, h->text);
				break;
			}
		}
	}
	if (found < APRS_BOX_N && s_in) {
		Msg_t *e = &s_in[found];

		e->t = gAppsUptimeMs;
		e->flags = clean;
		if (!same_text) {
			copy_text(e->text, h->text, sizeof e->text);
			e->read = 0;
			state_touch();
			notify_entry(e, true);
		} else
			state_touch();
		return;
	}
	inbox_add(h->from, kind, h->text, "", clean);
	if (s_in)
		notify_entry(&s_in[0], true);
}

/* As a mode: a station heard (not again within DUP_MS) on the main screen: "N0CALL-9 12.3MI NE", or what it is */
static void pop(Heard_t *e)
{
	static const char DIR[] = "N\0\0NE\0E\0\0SE\0S\0\0SW\0W\0\0NW";   /* 3 bytes each: no table of pointers */
	char b[24], *o = put(b, e->h.from);

	*o++ = ' ';
	*o = 0;
	if (e->h.has_pos && have_pos()) {
		uint16_t brg;
		o = dist_text(o, heard_distance(e, &brg));
		o = put(o, s_dist_miles ? "MI " : "KM ");
		put(o, &DIR[(unsigned)((brg + 22u) / 45u) % 8u * 3u]);
	} else
		put(o, e->h.kind);
	APP_ModeSay(b, COLOR_INFO);
}

/* ------------------------------------------------------------------ receiving */
static void heard(const uint8_t *frame, unsigned len)
{
	static char text[200];
	char me[10];
	AprsHeard_t h;
	AprsInfo_t inf;
	bool handled = false;

	ble_busy_mark();                       /* a frame decoded: keep the BLE link off and restart the guard */
	if (!AX25_ToText(frame, len, text, sizeof text))
		return;
	MON_Event("aprs", text);
	APRS_CallText(me, &s_c);
	if (!APRS_DescribeEx(text, me, &h, &inf))
		return;
	if (for_me(&h) || h.kind[0] == 'R' || (h.kind[0] == 'A' && h.kind[1] == 'C')) {
		message(&h, inf.flags);
		handled = true;
	} else if (inf.kind == APRS_K_BULLETIN || inf.kind == APRS_K_ANNOUNCE ||
	           inf.kind == APRS_K_GROUP_BULLETIN) {
		handled = handle_inbox_message(&h, &inf);
		if (inf.kind == APRS_K_BULLETIN)
			put(h.kind, "BLN");
		else if (inf.kind == APRS_K_ANNOUNCE)
			put(h.kind, "ANN");
		else if (inf.kind == APRS_K_GROUP_BULLETIN && handled)
			put(h.kind, "GBLN");
	}
	if (!handled && (inf.flags & (APRS_X_EMERGENCY | APRS_X_ALERT)) &&
	    !(h.kind[0] == 'A' && h.kind[1] == 'C') && !(h.kind[0] == 'R' && h.kind[1] == 'E')) {
		handle_alert(&h, inf.flags);
		handled = true;
	}
	for (unsigned i = 0; i < s_n; i++) {  /* heard before: to the top */
		Heard_t e = s_heard[i];
		bool same = true;
		for (unsigned k = 0; same && (e.h.from[k] || h.from[k]); k++)
			same = e.h.from[k] == h.from[k];
		if (!same)
			continue;
		if (gAppsUptimeMs - e.t < DUP_MS && e.count < 255u)
			e.count++;
		else
			e.count = 1;
		e.h = h;
		e.t = gAppsUptimeMs;
		e.dgen = 0;
		for (unsigned j = i; j; j--)
			s_heard[j] = s_heard[j - 1];
		s_heard[0] = e;
		if (s_vmode && e.count == 1u && !for_me(&h) && !handled)
			pop(&e);
		s_redraw = true;
		return;
	}
	for (unsigned j = (s_n < HEARD_N ? s_n : HEARD_N - 1u); j; j--)
		s_heard[j] = s_heard[j - 1];
	s_heard[0].h = h;
	s_heard[0].t = gAppsUptimeMs;
	s_heard[0].count = 1;
	s_heard[0].dgen = 0;
	if (s_n < HEARD_N)
		s_n++;
	if (s_view == V_LIST)
		s_sel = 0;
	if (!for_me(&h)) {
		if (!handled)
			RADIO_Beep(1000, 60);
		if (s_vmode && !handled)
			pop(&s_heard[0]);
	}
	s_redraw = true;
}

/* ---- 1200/2200 receive (see "The firmware writes its own REG_72..." below) */
static Dx_t    *s_dx;                   /* [2] in the scratch RAM, 0 if there is no room */
static uint32_t s_wstart, s_quiet;      /* window start, last carrier */

static void dx_reset(void)
{
	if (!s_dx) {
		uint32_t len = 0;
		uint8_t *m = s_scratch;
		if (!m) {
			m = SCRATCH_Get(&len);
			if (!m || len < 2u * sizeof(Dx_t))
				return;
		}
		s_dx = (Dx_t *)m;
		if (!s_scratch) {
			if (len >= STATE_SCRATCH_OFF + sizeof(State_t)) {
				s_scratch = m;
				s_in = ((State_t *)(void *)(m + STATE_SCRATCH_OFF))->m;
			}
		}
	}
	for (unsigned k = 0; k < 2u; k++) {
		s_dx[k].ones = 0;
		s_dx[k].ok = 0;
		s_dx[k].nb = 0;
	}
	s_dxph = 0;
}

/* CRC-16/X.25, low byte first on the air: the core's AX25_Fcs is not in the app API. */
static uint16_t ax25_fcs(const uint8_t *p, unsigned n)
{
	uint16_t crc = 0xFFFFu;

	while (n--) {
		crc ^= *p++;
		for (int k = 0; k < 8; k++)
			crc = (crc & 1u) ? (uint16_t)((crc >> 1) ^ 0x8408u) : (uint16_t)(crc >> 1);
	}
	return (uint16_t)~crc;
}

static void dx_frame(Dx_t *x, unsigned nbytes)
{
	uint16_t f;
	uint32_t now;

	if (nbytes < 18u)
		return;
	f = ax25_fcs(x->buf, nbytes - 2u);
	if (f != (uint16_t)(x->buf[nbytes - 2u] | (x->buf[nbytes - 1u] << 8)))
		return;
	now = SYSTEM_Ms();
	if (f == s_dxlast && now - s_dxms < 3000u)
		return;                         /* the other stream's copy */
	s_dxlast = f;
	s_dxms = now;
	heard(x->buf, nbytes - 2u);
	s_rearm = true;
}

static void dx_bit(Dx_t *x, uint8_t bit)
{
	if (bit) {
		if (x->ones < 7u)
			x->ones++;
		if (x->ones >= 7u) {
			x->ok = 0;              /* 7 ones: not a frame, wait for a flag */
			return;
		}
		if (x->ok) {
			if (x->nb >= DX_MAX * 8u) {
				x->ok = 0;
				return;
			}
			if (!(x->nb & 7u))
				x->buf[x->nb >> 3] = 0;
			x->buf[x->nb >> 3] |= (uint8_t)(1u << (x->nb & 7u));
			x->nb++;
		}
		return;
	}
	if (x->ones == 5u) {                /* a stuffed 0 */
		x->ones = 0;
		return;
	}
	if (x->ones == 6u) {                /* a flag: what came before it is a frame, if it fits */
		if (x->ok && x->nb == 7u)
			s_flagms = SYSTEM_Ms();  /* flag right after flag: a preamble or a frame's end */
		if (x->ok && x->nb >= 7u && !((x->nb - 7u) & 7u))
			dx_frame(x, (x->nb - 7u) >> 3);
		x->ok = 1;
		x->nb = 0;
		x->ones = 0;
		return;
	}
	x->ones = 0;
	if (x->ok) {
		if (x->nb >= DX_MAX * 8u) {
			x->ok = 0;
			return;
		}
		if (!(x->nb & 7u))
			x->buf[x->nb >> 3] = 0;
		x->nb++;
	}
}

static void dx_sample(uint8_t lv)
{
	unsigned p = s_dxph;
	Dx_t *x = &s_dx[p];
	uint8_t bit = (uint8_t)(lv == x->lvl);   /* NRZI: no change = 1 */

	if (++s_dxph > s_os)
		s_dxph = 0;
	x->lvl = lv;
	dx_bit(x, bit);
}

static void dx_word(uint16_t w)
{
	uint8_t b[2] = { (uint8_t)w, (uint8_t)(w >> 8) };   /* low byte first on air, its high bit first */
	for (unsigned i = 0; i < 2u; i++)
		for (int k = 7; k >= 0; k--)
			dx_sample((uint8_t)((b[i] >> k) & 1u));
}

/* The firmware writes its own REG_72 (1200 bit clock) and REG_5D (250-byte window) at every arm: put ours in then and
 * restart the receive FIFO. Never mid-window: once our long window is set this is a no-op until the next arm. */
static void rx_patch(void)
{
	uint16_t r = BK4819_ReadRegister(0x58), r59;
	uint16_t d = BK4819_ReadRegister(0x5D), c = BK4819_ReadRegister(0x72);

	if (!s_os || !(r & 1u))
		return;                         /* not ours, or FSK receive not on */
	if ((d & 0x00E0u) == 0x00E0u && c == 24778u)
		return;
	r59 = (uint16_t)(BK4819_ReadRegister(0x59) & 0x00FFu);
	BK4819_WriteRegister(0x72, 24778u);  /* 2400: two samples a bit */
	BK4819_WriteRegister(0x5D, (uint16_t)(d | 0x00E0u));
	BK4819_WriteRegister(0x59, (uint16_t)(0x4000u | r59));
	BK4819_WriteRegister(0x59, (uint16_t)(0x1000u | r59));
}

/* A window ends after its 2042 bytes (6.8 s) wherever it is, maybe in a frame; the next one starts at the next sync, and
 * the chip finds none while a strong signal is on. So a window over 5 s old is restarted early in a quiet moment: no
 * squelch for 300 ms and no flag pair in the decoder for 1 s. */
static void win_tick(void)
{
	uint32_t now = SYSTEM_Ms();

	if (RADIO_Carrier())
		s_quiet = now;
	if (!s_os || now - s_wstart < 5000u || now - s_quiet < 300u || now - s_flagms < 1000u)
		return;
	s_wstart = now;
	s_quiet = now;
	FSKRX_Start(s_mode ? 1u : 0u);       /* rx_patch follows on this tick, as RNS TNC does */
}

/* feed the app's decoder with the words the chip took since the last tick */
static void raw_stream(void)
{
	static uint16_t lw, ls;
	const FskRxStat_t *st = FSKRX_Stat();
	uint16_t w[FSKRX_RAW];
	unsigned n, d, i;

	if (!st)
		return;
	if (st->syncs != ls) {
		ls = st->syncs;
		s_wstart = SYSTEM_Ms();
		dx_reset();                     /* a new window: the samples start over */
#if DEBUGGING
		if (!s_dbg) {
			uint32_t dl = 0;
			uint8_t *dm = SCRATCH_Get(&dl);
			if (dm && dl >= 4096u)
				s_dbg = (uint16_t *)(dm + 2048);
		}
		s_dbg_n = 0;
#endif
	}
	d = (uint16_t)(st->words - lw);
	if (!d)
		return;
	lw = st->words;
	n = FSKRX_Raw(w);
	if (d > n) {                        /* fell behind: what is left is not contiguous */
		dx_reset();
		d = n;
	}
	if (s_os && s_dx)
		for (i = n - d; i < n; i++) {
#if DEBUGGING
			if (s_dbg && s_dbg_n < 1024u)
				s_dbg[s_dbg_n++] = w[i];
#endif
			dx_word(w[i]);
		}
}

static void rx_rearm(void)
{
	if (!s_rearm)
		return;
	s_rearm = false;
	rx_start();                           /* ready for the next packet at once, not after the 5 s window */
}

/* The acknowledgement and the timed beacon, both only when nobody else is on the channel. beacon: it may go now (the app:
 * only on the list, not while something is typed) */
static void timers(bool beacon)
{
	uint32_t dt = gAppsUptimeMs - s_last;

	s_last = gAppsUptimeMs;
	if (s_ack_ms) {
		if (s_ack_ms > dt)
			s_ack_ms = (uint16_t)(s_ack_ms - dt);
		else if (RADIO_Carrier())
			s_ack_ms = 1;                /* again next time */
		else {
			s_ack_ms = 0;
			send_ack();
		}
	}
	if (beacon && s_c.every && s_c.call[0]) {
		if (s_beacon_ms > dt)
			s_beacon_ms -= dt;
		else if (RADIO_Carrier())
			s_beacon_ms = 0;
		else
			send_beacon();
	}
	if (!s_vmode && s_m_acked == 1 && s_m_due_ms && (int32_t)(gAppsUptimeMs - s_m_due_ms) >= 0
	    && RADIO_State() != RADIO_TX && !RADIO_Carrier())
		message_retry();
}


/* APRS is 1200/2200 AFSK: the radio has to stay in WIDE FM while the app uses it (the narrow filter cuts the 2200 Hz
 * tone). Set it before any use and check the chip's filter register; put it back if the radio changed it. */
static void wide_set(void)
{
	bool ch = false;

	if (gVfo.narrow || gVfo.wfm) {
		gVfo.narrow = false;
		gVfo.wfm = false;
		ch = true;
	}
	if (gVfo.mod != MOD_FM) {
		gVfo.mod = MOD_FM;
		ch = true;
	}
	if (ch)
		RADIO_Apply();
	if (BK4819_ReadRegister(0x43) != 0x3028) {   /* BK4819_SetFilterBandwidth: the wide FM filter */
		RADIO_Apply();
		if (BK4819_ReadRegister(0x43) != 0x3028)
			BK4819_WriteRegister(0x43, 0x3028);
	}
}

/* ------------------------------------------------------------------ as a mode of the main screen */
/* The system enters the app with gAppMode set (the main screen's frequency, already tuned) and leaves it at once; it goes on
 * here in the background. Ended (tick(false)) when another app opens or the side, its mode or frequency changes; the
 * radio's own settings back with RADIO_Apply. This app's RAM stays as it is, so the list is here when the app opens. */
static void vm_regs(void)               /* a data band: the chip's own sound down; again after the radio sets it */
{
	uint16_t r = BK4819_ReadRegister(0x48);

	if (r & 0xFu)
		BK4819_WriteRegister(0x48, (uint16_t)(r & ~0xFu));
}

static void vm_end(void)
{
	if (!s_vmode)
		return;
	gps_stop();
	if (s_os)
		FSKRX_SetSync(0, 0);
	FSKRX_Stop();
	RADIO_Apply();
	s_vmode = false;
}

static void vm_tick(bool run)
{
	const uint8_t *f;
	unsigned n;

	if (!run) {
		vm_end();
		return;
	}
	gps_poll();
	if (s_os) {
		for (unsigned k = 0; k < 8u; k++)
			(void)FSKRX_Poll(&f);
		win_tick();
		rx_patch();
		raw_stream();
		rx_rearm();
	} else if ((n = FSKRX_Poll(&f)) != 0)
		heard(f, n);
	timers(true);
	vm_regs();                           /* one register read a tick */
}

/* the settings, the receiver and the timers: as the app (fresh = the beacon timer from the start) or as a mode */
static void start(bool fresh)
{
	uint8_t p[APRS_PACK_LEN];

	APP_AprsConf(p);
	APRS_Unpack(p, &s_c);
	if (fresh || !s_beacon_ms || s_beacon_ms > every_ms())
		s_beacon_ms = every_ms();        /* as a mode: kept while it stops and starts again */
	s_last = gAppsUptimeMs;
	s_flag_prev = 0;
	s_flag_seen_ms = s_flag_burst_ms = 0;
	s_flag_hits = 0;
	rx_start();
	font_use_ram();                      /* glyphs read from scratch RAM while drawing, not flash */
}

static void vm_start(void)
{
	wide_set();
	vm_regs();
	start(false);
	gps_clear();
	s_vmode = true;
}

/* ------------------------------------------------------------------ editing */
/* a choice row's value, and one step of it (by = 0: only read) */
static uint8_t choice(int by)
{
	switch (s_row) {
	case S_SSID:   return s_c.ssid = (uint8_t)((s_c.ssid + 16 + by) & 15);
	case S_ICON:   return s_c.icon = (uint8_t)((s_c.icon + (int)APRS_ICONS + by) % (int)APRS_ICONS);
	case S_BEACON: return s_c.every = (uint8_t)((s_c.every + 4 + by) & 3);
	case S_BLE:    if (by) s_opt ^= OPT_BLE; return (s_opt & OPT_BLE) != 0;
	case S_FMT:    if (by) s_opt ^= OPT_NMEA; return (s_opt & OPT_NMEA) != 0;
	case S_SAVPOS: if (by) s_opt ^= OPT_SAVEPOS; return (s_opt & OPT_SAVEPOS) != 0;
	case S_ALERT: {
		uint8_t a = (uint8_t)((s_opt & OPT_ALERT_MASK) >> OPT_ALERT_SHIFT);
		if (by)
			a = (uint8_t)((a + 3u + by) % 3u);
		s_opt = (uint8_t)((s_opt & ~OPT_ALERT_MASK) | (a << OPT_ALERT_SHIFT));
		return a;
	}
	case S_BLN:    if (by) s_opt ^= OPT_BLN; return (s_opt & OPT_BLN) != 0;
	case S_ANN:    if (by) s_opt ^= OPT_ANN; return (s_opt & OPT_ANN) != 0;
	case S_REGION: {
		uint8_t r = region_of_freq();
		int idx = r == 0xFFu ? 0 : (int)r;

		if (by) {
			idx += by;
			if (idx < 0)
				idx += R_N;
			else if (idx >= R_N)
				idx -= R_N;
			s_region = (uint8_t)idx;
			s_freq = REGION_FREQ[idx];
			s_title_dirty = true;
		}
		return (uint8_t)idx;
	}
	default:
		if (by) {
			s_mode ^= 1u;
			rx_start();
		}
		return s_mode;
	}
}

static bool text_row(void) { return s_row == S_CALL || s_row == S_GBL1 || s_row == S_GBL2; }
static bool typed_row(void) { return s_row == S_FREQ || text_row() || s_row == S_LAT || s_row == S_LON; }

static void edit_start(void)
{
	s_view = V_EDIT;
	s_ed_n = 0;
	s_old_freq = s_freq;
	s_old_region = s_region;
	if (!typed_row())
		s_old = choice(0);
	else if (s_row == S_CALL) {
		for (; s_c.call[s_ed_n] && s_ed_n < 6u; s_ed_n++)
			s_ed[s_ed_n] = s_c.call[s_ed_n];
		s_ed[s_ed_n] = 0;
		TEXT_Start(&s_te, s_ed, 6, TEXT_CALL);   /* keypad letters, F numbers (ui/textentry.h) */
	} else if (s_row == S_GBL1 || s_row == S_GBL2) {
		const char *g = s_grp[s_row == S_GBL1 ? 0 : 1];

		for (; s_ed_n < APRS_GRP_LEN && g[s_ed_n] != ' '; s_ed_n++)
			s_ed[s_ed_n] = g[s_ed_n];
		s_ed[s_ed_n] = 0;
		TEXT_Start(&s_te, s_ed, APRS_GRP_LEN, TEXT_CALL);
	} else
		s_ed_neg = (s_row == S_LAT ? s_c.lat : s_c.lon) < 0;
}

static void edit_done(void)
{
	if (s_row == S_FREQ) {
		uint32_t f = 0;

		if (s_ed_n) {
			for (unsigned k = 0; k < 6u; k++)
				f = f * 10u + (k < s_ed_n ? (uint32_t)(s_ed[k] - '0') : 0u);
			f *= 100u;                       /* kHz to 10 Hz */
			if (s_ed_n < 3u || f < 13000000u || f > 52000000u) {
				say("130 TO 520 MHZ");
				return;
			}
		}
		s_freq = f;                          /* none typed: the region's again */
		s_region = region_from_freq(s_freq);
		s_title_dirty = true;
	} else if (s_row == S_CALL) {
		char cs[7];
		uint8_t ss;
		s_ed[s_ed_n] = 0;
		if (!s_ed_n)
			s_c.call[0] = 0;
		else if (AX25_ParseCall(s_ed, cs, &ss))
			for (unsigned k = 0; k < 7u; k++)
				s_c.call[k] = cs[k];
		else {
			say("NOT A CALL SIGN");
			TEXT_Start(&s_te, s_ed, 6, TEXT_CALL);   /* go on typing */
			return;
		}
	} else if (s_row == S_GBL1 || s_row == S_GBL2) {
		unsigned g = s_row == S_GBL1 ? 0u : 1u;

		for (unsigned i = 0; i < APRS_GRP_LEN; i++)
			s_grp[g][i] = i < s_ed_n ? s_ed[i] : ' ';
		state_touch();
	} else {
		unsigned dd = s_row == S_LAT ? 2u : 3u;
		uint32_t deg = 0, min10 = 0;
		int32_t v;
		if (s_ed_n < dd + 3u) {
			say("TYPE ALL DIGITS");
			return;
		}
		for (unsigned k = 0; k < dd; k++)
			deg = deg * 10u + (uint32_t)(s_ed[k] - '0');
		for (unsigned k = dd; k < dd + 3u; k++)
			min10 = min10 * 10u + (uint32_t)(s_ed[k] - '0');
		if (min10 >= 600u || deg > (s_row == S_LAT ? 89u : 179u)) {
			say("OUT OF RANGE");
			return;
		}
		v = (int32_t)(deg * 6000u + min10 * 10u);
		if (s_ed_neg)
			v = -v;
		if (s_row == S_LAT)
			s_c.lat = v;
		else
			s_c.lon = v;
	}
	s_view = V_SET;
}

static void edit_key(KEY_Code_t k)
{
	int d = KEY_Digit(k);

	if (!typed_row()) {
		if (k == KEY_ACT_UP || k == KEY_ACT_DOWN)
			(void)choice(k == KEY_ACT_UP ? 1 : -1);
		else if (k == KEY_ACT_MENU) {
			uint8_t a = alert_mode();
			if (s_row == S_ALERT && a && a != s_old)
				confirm_alert(a, 1, s_old);
			else
				s_view = V_SET;
		} else if (k == KEY_ACT_EXIT) {        /* as it was */
			if (s_row == S_SSID)
				s_c.ssid = s_old;
			else if (s_row == S_ICON)
				s_c.icon = s_old;
			else if (s_row == S_BEACON)
				s_c.every = s_old;
			else if (s_row == S_REGION) {
				s_freq = s_old_freq;
				s_region = s_old_region;
			}
			else if (s_row == S_BLE || s_row == S_FMT || s_row == S_SAVPOS || s_row == S_BLN || s_row == S_ANN) {
				if (choice(0) != s_old)
					(void)choice(1);
			} else if (s_row == S_ALERT)
				s_opt = (uint8_t)((s_opt & ~OPT_ALERT_MASK) | (s_old << OPT_ALERT_SHIFT));
			else if (s_mode != s_old)
				(void)choice(1);
			s_view = V_SET;
		}
	} else if (text_row()) {
		TextResult_t r = TEXT_Key(&s_te, k, gAppsUptimeMs);
		s_ed_n = s_te.len;
		if (r == TEXT_DONE)
			edit_done();
		else if (r == TEXT_CANCEL)
			s_view = V_SET;
	} else if (k == KEY_ACT_EXIT) {
		s_view = V_SET;
	} else if (k == KEY_ACT_MENU) {
		edit_done();
	} else if (k == KEY_STAR) {
		if (s_row == S_FREQ)
			s_ed_n = 0;
		else
			s_ed_neg = !s_ed_neg;
	} else if (d >= 0) {
		unsigned dd = s_row == S_LAT ? 2u : 3u;
		if (s_ed_n < (s_row == S_FREQ ? 6u : dd + 3u))
			s_ed[s_ed_n++] = (char)('0' + d);
	}
	s_redraw = true;
}

/* ------------------------------------------------------------------ the cable monitor (debug builds) */
#if DEBUGGING
static char *ph(char *o, uint32_t v, unsigned d)
{
	for (unsigned k = d; k; k--) {
		unsigned x = v >> (4u * (k - 1u)) & 15u;
		*o++ = (char)(x < 10u ? '0' + x : 'A' + x - 10u);
	}
	*o = 0;
	return o;
}

static bool mword(const char **s, const char *w)
{
	const char *p = *s;
	while (*w)
		if (*p++ != *w++)
			return false;
	if (*p && *p != ' ')
		return false;
	while (*p == ' ')
		p++;
	*s = p;
	return true;
}

static uint32_t mhex(const char **s)
{
	uint32_t v = 0;
	const char *p = *s;
	for (;; p++) {
		char c = *p;
		if (c >= '0' && c <= '9') v = v << 4 | (uint32_t)(c - '0');
		else if (c >= 'A' && c <= 'F') v = v << 4 | (uint32_t)(c - 'A' + 10);
		else if (c >= 'a' && c <= 'f') v = v << 4 | (uint32_t)(c - 'a' + 10);
		else break;
	}
	while (*p == ' ')
		p++;
	*s = p;
	return v;
}

static bool mon(const char *a)
{
	char b[120], *o;
	const FskRxStat_t *st = FSKRX_Stat();

	if (mword(&a, "stat")) {
		o = put(b, "@syncs ");
		o = APPS_PutInt(o, st->syncs);
		o = put(o, " done ");
		o = APPS_PutInt(o, st->done);
		o = put(o, " words ");
		o = APPS_PutInt(o, st->words);
		o = put(o, " frames ");
		o = APPS_PutInt(o, st->frames);
		o = put(o, " bad ");
		o = APPS_PutInt(o, st->bad);
		o = put(o, " mode ");
		o = APPS_PutInt(o, st->mode);
		o = put(o, " order ");
		o = APPS_PutInt(o, st->order == 0xFF ? -1 : st->order);
		o = put(o, FSKRX_Inverted() ? " sync 0101" : " sync FEFE");
		MON_Line(b);
		o = put(b, "@regs");
		{
			static const uint8_t R[] = { 0x02, 0x0C, 0x3F, 0x58, 0x59, 0x5A, 0x5B, 0x5C, 0x5D, 0x5E, 0x70, 0x72 };
			for (unsigned i = 0; i < sizeof R; i++) {
				*o++ = ' ';
				o = ph(o, R[i], 2);
				*o++ = '=';
				o = ph(o, BK4819_ReadRegister(R[i]), 4);
			}
		}
		MON_Line(b);
		return true;
	}
	if (mword(&a, "raw")) {
		uint16_t w[FSKRX_RAW];           /* not static: the debug build's module RAM is full */
		unsigned n = FSKRX_Raw(w);
		for (unsigned i = 0; i < n; ) {
			o = put(b, "@");
			for (unsigned k = 0; k < 16u && i < n; k++, i++) {
				o = ph(o, w[i], 4);
				*o++ = ' ';
			}
			*o = 0;
			MON_Line(b);
		}
		return true;
	}
	if (mword(&a, "dump")) {
		o = put(b, "@dbg ");
		o = APPS_PutInt(o, s_dbg_n);
		*o = 0;
		MON_Line(b);
		for (unsigned i = 0; s_dbg && i < s_dbg_n; ) {
			o = put(b, "@");
			for (unsigned k = 0; k < 24u && i < s_dbg_n; k++, i++) {
				o = ph(o, s_dbg[i], 4);
				*o++ = ' ';
			}
			*o = 0;
			MON_Line(b);
		}
		return true;
	}
	if (mword(&a, "fw")) {            /* TEMP: the firmware's own mode 0 decoder, no patch */
		s_mode = 0;
		s_os = 0;
		FSKRX_Start(0);
		dx_reset();
		s_redraw = true;
		return true;
	}
	if (mword(&a, "mode")) {
		s_mode = (uint8_t)(mhex(&a) & 1u);
		rx_start();
		s_redraw = true;
		return true;
	}
	if (mword(&a, "sync")) {             /* sync HHHH LLLL, or sync 0 0 = the flags, taking turns */
		uint16_t hi = (uint16_t)mhex(&a);
		FSKRX_SetSync(hi, (uint16_t)mhex(&a));
		return true;
	}
	if (mword(&a, "restart")) {
		rx_start();
		return true;
	}
	if (mword(&a, "beacon")) {
		send_beacon();
		MON_Line(s_say);
		return true;
	}
	if (mword(&a, "conf")) {
		o = put(b, "@call ");
		o = APRS_CallText(o, &s_c);
		o = put(o, " lat ");
		o = APRS_LatText(o, s_c.lat);
		o = put(o, " lon ");
		o = APRS_LonText(o, s_c.lon);
		o = put(o, " icon ");
		o = put(o, APRS_IconName(s_c.icon));
		o = put(o, " every ");
		APPS_PutInt(o, s_c.every * 10);
		MON_Line(b);
		return true;
	}
	if (mword(&a, "heard")) {            /* heard <tnc2 text>: as if received (tests the list without a signal) */
		uint8_t f[AX25_MAX_FRAME];
		char src[10], dst[8], *p = src;
		const char *t = a, *info;
		unsigned n;
		while (*t && *t != '>' && p < src + 9)
			*p++ = *t++;
		*p = 0;
		if (*t++ != '>')
			return false;
		for (p = dst; *t && *t != ':' && *t != ',' && p < dst + 7; )
			*p++ = *t++;
		*p = 0;
		for (info = t; *info && *info != ':'; info++)
			;
		if (!*info)
			return false;
		info++;
		{
			unsigned il = 0;
			while (info[il])
				il++;
			n = AX25_BuildUi(f, sizeof f, dst, src, "", (const uint8_t *)info, il);
		}
		if (!n)
			return false;
		heard(f, n - 2u);
		return true;
	}
	MON_Line("@app: stat raw dump mode N fw sync HHHH LLLL restart beacon conf heard TNC2");
	return mword(&a, "help");
}
#endif

/* ------------------------------------------------------------------ the app */
static void enter(void)
{
	state_load();
	if (gAppMode) {                      /* as the main screen's mode */
		vm_start();
		return;
	}
	s_vfo_was = gVfo;
	APP_HoldSaves(true);
	gVfo.freq = aprs_freq();
	gVfo.tx_freq = 0;
	gVfo.rx_only = false;
	gVfo.rx_tone = gVfo.tx_tone = 0;
	gVfo.narrow = false;
	gVfo.mod = MOD_FM;
	gVfo.ptt_id = 0;
	RADIO_Apply();
	wide_set();
	start(true);
	gps_clear();
#if DEBUGGING
	gMonApp = mon;
#endif
	s_view = V_LIST;
	s_sel = 0;
	s_mrow = 0;
	s_msg_top = 0;
	s_say_ms = 0;
	s_redraw = true;
	s_drawn = 0xFF;
	s_draw_active = false;
	s_draw_step = 0;
	s_step_mask = 0;
	s_set_top = 0;
	s_title_dirty = false;
	if (unread()) {                      /* a message taken in the background: show it at once */
		unsigned i = 0;
		while (i < s_in_n && s_in[i].read)
			i++;
		if (i < s_in_n)
			read_message((uint8_t)i);
	}
}

static void leave(void)
{
	uint8_t p[APRS_PACK_LEN];

	if (s_vmode) {
		if (!APP_Background(vm_tick))
			vm_end();
		return;
	}
	state_touch();
	state_flush();                       /* foreground: keep the state record in app storage */
	gps_stop();
	if (s_os)
		FSKRX_SetSync(0, 0);             /* give the firmware its own sync word back */
	FSKRX_Stop();
#if DEBUGGING
	gMonApp = 0;
#endif
	gVfo = s_vfo_was;
	RADIO_Apply();
	APP_HoldSaves(false);
	APRS_Pack(&s_c, p);
	APP_SetAprsConf(p);
}

static AppsResult_t key(KEY_Code_t k)
{
	s_key_ms = gAppsUptimeMs;
	if (s_view == V_EDIT) {
		edit_key(k);
		if (s_view == V_EDIT) {
			unsigned st = (unsigned)s_row >= s_set_top ? (unsigned)s_row - s_set_top : 0u;
			if (st < SET_ROWS)
				redraw_steps((uint16_t)(1u << st));
		} else
			s_redraw = true;
		return APPS_STAY;
	}
	if (s_view == V_TYPE) {
		type_key(k);
		if (s_view == V_TYPE && s_mrow < 2u)
			redraw_steps((uint16_t)((1u << (s_mrow + 1u)) | (1u << 9)));
		else
			s_redraw = true;
		return APPS_STAY;
	}
	if (s_view == V_CONFIRM) {
		if (k == KEY_ACT_MENU) {
			uint8_t a = s_confirm_alert;
			uint8_t from_set = s_confirm_from_set;
			s_confirm_alert = 0;
			if (from_set)
				s_view = V_SET;
			else {
				s_view = V_LIST;
				send_beacon_alert(a);
			}
		} else if (k == KEY_ACT_EXIT) {
			if (s_confirm_from_set)
				s_opt = (uint8_t)((s_opt & ~OPT_ALERT_MASK) | (s_confirm_old << OPT_ALERT_SHIFT));
			s_confirm_alert = 0;
			s_view = s_confirm_from_set ? V_SET : V_LIST;
		}
		s_redraw = true;
		return APPS_STAY;
	}
	if (s_view == V_READ) {
		if (!s_in || !s_in_n) {
			s_view = V_MSG;
		} else if (k == KEY_ACT_EXIT)
			s_view = V_MSG;
		else if (k == KEY_ACT_MENU) {
			if (s_read < s_in_n && msg_is_msg(&s_in[s_read])) {
				reply_to(s_in[s_read].from);
				s_mrow = 1;
				type_start();
			}
		} else if (k == KEY_STAR) {
			inbox_delete(s_read);
			if (!s_in_n)
				s_view = V_MSG;
			else
				read_message(s_read);
		} else if (k == KEY_ACT_UP && s_read)
			read_message((uint8_t)(s_read - 1u));
		else if (k == KEY_ACT_DOWN && s_read + 1u < s_in_n)
			read_message((uint8_t)(s_read + 1u));
		s_redraw = true;
		return APPS_STAY;
	}
	if (s_view == V_MSG) {
		unsigned rows = 3u + s_in_n;
		if (k == KEY_ACT_UP || k == KEY_ACT_DOWN) {
			unsigned old_mrow = s_mrow, old_top = s_msg_top;
			uint16_t mask = 0;

			s_mrow = (uint8_t)((s_mrow + rows + (k == KEY_ACT_UP ? rows - 1u : 1u)) % rows);
			msg_top_update();
			if (old_mrow < 3u)
				mask |= (uint16_t)(1u << (old_mrow + 1u));
			if (s_mrow < 3u)
				mask |= (uint16_t)(1u << (s_mrow + 1u));
			if (old_top != s_msg_top) {
				mask |= (uint16_t)(((1u << 5) | (1u << 6) | (1u << 7) | (1u << 8)));
			} else {
				if (old_mrow >= 3u && old_mrow - 3u - old_top < 4u)
					mask |= (uint16_t)(1u << (5u + old_mrow - 3u - old_top));
				if (s_mrow >= 3u && s_mrow - 3u - s_msg_top < 4u)
					mask |= (uint16_t)(1u << (5u + s_mrow - 3u - s_msg_top));
			}
			mask |= (uint16_t)(1u << 9);
			redraw_steps(mask);
			return APPS_STAY;
		}
		if (k == KEY_ACT_EXIT)
			s_view = V_LIST;
		else if (k == KEY_STAR && s_mrow >= 3u && s_mrow - 3u < s_in_n)
			inbox_delete((unsigned)(s_mrow - 3u));
		else if (k == KEY_ACT_MENU) {
			if (s_mrow < 2u)
				type_start();
			else if (s_mrow == 2u)
				send_message();
			else if (s_mrow - 3u < s_in_n)
				read_message((uint8_t)(s_mrow - 3u));
		}
		s_redraw = true;
		return APPS_STAY;
	}
	if (s_view == V_SET) {
		if (k == KEY_ACT_UP || k == KEY_ACT_DOWN) {
			unsigned old_row = s_row, old_top = s_set_top;
			uint16_t mask = (uint16_t)(1u << SET_ROWS);

			s_row = (uint8_t)((s_row + S_N + (k == KEY_ACT_UP ? S_N - 1u : 1u)) % S_N);
			set_top_update();
			if (old_top != s_set_top) {
				mask |= (uint16_t)((1u << SET_ROWS) - 1u);
			} else {
				if (old_row >= old_top && old_row - old_top < SET_ROWS)
					mask |= (uint16_t)(1u << (old_row - old_top));
				if (s_row >= s_set_top && s_row - s_set_top < SET_ROWS)
					mask |= (uint16_t)(1u << (s_row - s_set_top));
			}
			redraw_steps(mask);
			return APPS_STAY;
		}
		if (k == KEY_ACT_EXIT) {
			uint8_t p[APRS_PACK_LEN];
			APRS_Pack(&s_c, p);
			APRS_Unpack(p, &s_c);             /* as it will be kept (1/10 minute) */
			s_beacon_ms = every_ms();
			state_touch();
			s_view = V_LIST;
			if (gVfo.freq != aprs_freq()) {
				gVfo.freq = aprs_freq();
				RADIO_Apply();
				rx_start();
			}
		} else if (k == KEY_ACT_MENU)
			edit_start();
		s_redraw = true;
		return APPS_STAY;
	}
	if (s_view == V_DETAIL) {
		if (k == KEY_ACT_EXIT || k == KEY_ACT_MENU)
			s_view = V_LIST;
		else if (k == KEY_2) {               /* a message to this station */
			reply_to(s_heard[s_sel].h.from);
			s_mrow = 1;
			s_view = V_MSG;
		}
		else if (k == KEY_ACT_UP && s_sel)
			s_sel--;
		else if (k == KEY_ACT_DOWN && s_sel + 1u < s_n)
			s_sel++;
		s_redraw = true;
		return APPS_STAY;
	}
	if (k == KEY_ACT_EXIT)
		return APPS_EXIT;
	if ((k == KEY_ACT_UP && s_sel) || (k == KEY_ACT_DOWN && s_sel + 1u < s_n)) {
		unsigned old_sel = s_sel;
		uint16_t mask = 0;

		if (k == KEY_ACT_UP)
			s_sel--;
		else
			s_sel++;
		if (old_sel < s_n)
			mask |= (uint16_t)(1u << (1u + old_sel));
		if (s_sel < s_n)
			mask |= (uint16_t)(1u << (1u + s_sel));
		redraw_steps(mask);
		return APPS_STAY;
	}
	if (k == KEY_ACT_MENU && s_n)
		s_view = V_DETAIL;
	else if (k == KEY_STAR) {
		s_view = V_SET;
		s_row = 0;
	} else if (k == KEY_2) {
		s_view = V_MSG;
		s_mrow = unread() ? 3u : s_to[0] ? 1u : 0u;
	} else if (k == KEY_1) {
		uint8_t a = alert_mode();
		if (a)
			confirm_alert(a, 0, 0);
		else
			send_beacon_alert(ALERT_OFF);
	} else if (k == KEY_3)
		confirm_alert(ALERT_ALERT, 0, 0);
	else if (k == KEY_4)
		confirm_alert(ALERT_EMERGENCY, 0, 0);
	else if (k == KEY_0) {
		s_mode ^= 1u;
		rx_start();
		say(s_mode ? "RX 1200/2400" : "RX 1200/2200");
	}
	s_redraw = true;
	return APPS_STAY;
}

static AppsResult_t tick(bool full)
{
	const uint8_t *f;
	unsigned n;

	gps_poll();
	if (!s_vmode && !s_draw_active && s_state_dirty &&
	    (!s_state_try || gAppsUptimeMs - s_state_try >= 1000u) &&
	    gAppsUptimeMs - s_key_ms >= STATE_IDLE_MS) {
		s_state_try = gAppsUptimeMs ? gAppsUptimeMs : 1u;
		state_flush();                   /* storage rate-limits itself to one save every 5 s */
	}
	if (s_os) {                         /* Bell 202: the app's own decoder reads the samples */
		for (unsigned k = 0; k < 8u; k++)
			(void)FSKRX_Poll(&f);
		win_tick();
		rx_patch();
		raw_stream();
		rx_rearm();
	} else if ((n = FSKRX_Poll(&f)) != 0)
		heard(f, n);
#if DEBUGGING
	{
		static uint16_t syn;
		if (FSKRX_Stat()->syncs != syn) {
			char b[12];
			syn = FSKRX_Stat()->syncs;
			APPS_PutInt(b, syn);
			MON_Event("fsk sync", b);
		}
	}
#endif
	if (s_say_ms && (s_say_ms = s_say_ms > APP_TICK_MS ? (uint16_t)(s_say_ms - APP_TICK_MS) : 0) == 0)
		s_redraw = true;
	if ((s_stat_ms = (uint16_t)(s_stat_ms + APP_TICK_MS)) >= 1000u) {   /* counts and ages */
		s_stat_ms = 0;
		if (s_view == V_LIST)
			s_redraw = true;
	}
	timers(s_view == V_LIST);
	/* Keep the existing reception guard untouched: no drawing while receiving, so the 32-word FSK raw
	 * FIFO cannot overflow during a frame. */
	if (!(s_os && (RADIO_Carrier() || flag_busy(SYSTEM_Ms())))) {
		/* A full redraw or a view change cancels pending targeted steps. */
		if (s_step_mask && (s_step_view != s_view || s_redraw || full))
			s_step_mask = 0;
		if (s_step_mask && !s_draw_active) {
			unsigned done_steps = 0;

			for (unsigned bit = 0; bit < 16u && done_steps < 9u; bit++)
				if (s_step_mask & (1u << bit)) {
					s_step_mask &= (uint16_t)~(1u << bit);
					draw_content_step(s_step_view, bit);
					done_steps++;
				}
		} else if (s_draw_active || full || s_redraw || s_drawn != s_view) {
			bool need_full = full || (s_draw_active && s_draw_full) ||
			                 (s_drawn != s_view && s_view <= V_DETAIL) ||
			                 (s_drawn >= V_SET) != (s_view >= V_SET) ||
			                 (s_drawn >= V_MSG) != (s_view >= V_MSG) ||
			                 s_view == V_CONFIRM;

			if (!s_draw_active || full || s_redraw || s_draw_view != s_view) {
				s_draw_active = true;
				s_draw_step = 0;
				s_draw_view = s_view;
				s_draw_full = need_full;
				s_redraw = false;
			}
			if (s_draw_active && draw_step()) {
				s_draw_active = false;
				s_drawn = s_draw_view;
			}
		}
	}
	return APPS_STAY;
}

USER_APP_FULL("APRS", enter, key, tick, leave, false, false,
	"UP/DN  PICK\nMENU  DETAILS\n1  BEACON\n2  MESSAGES\n3  ALERT BEACON\n4  EMERGENCY BEACON\n*  SETTINGS\n0  RX MODE\nEXIT  LEAVE\nIN MESSAGES:\nMENU  READ OR SEND\n*  DELETE\nIN SETTINGS:\nMENU  PICK OR KEEP\nUP/DN  CHANGE\n*  N/S OR E/W", 0);
