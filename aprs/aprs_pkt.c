/* Open-UV5R-Mini: APRS position reports out, heard packets described. See radio/aprs.h. */
#include "radio/aprs.h"
#include "radio/aprsconf.h"
#include "radio/ax25.h"
#include "aprs_inbox.h"

/* APRS symbol descriptions, from the table in the APRS Symbol Reference
 * (APRS-Symbols.pdf, as published on how.aprs.works/aprs-symbols).  The
 * 94 codes are the printable ASCII characters 0x21..0x7e, in order.  Text
 * only: the radio's small font is used instead of bitmap glyphs. */
static const char SYM_PRIMARY_NAMES[] =
	"POLICE, SHERIFF\0"
	"\0"
	"DIGI (GREEN STAR WITH WHITE CENTER)\0"
	"PHONE\0"
	"DX CLUSTER\0"
	"HF GATEWAY\0"
	"SMALL AIRCRAFT\0"
	"MOBILE SATELLITE GROUND STATION\0"
	"WHEELCHAIR (HANDICAPPED)\0"
	"SNOWMOBILE\0"
	"RED CROSS\0"
	"BOY SCOUTS\0"
	"HOUSE QTH (VHF)\0"
	"X\0"
	"RED DOT\0"
	"0 CIRCLE\0"
	"1 CIRCLE\0"
	"2 CIRCLE\0"
	"3 CIRCLE\0"
	"4 CIRCLE\0"
	"5 CIRCLE\0"
	"6 CIRCLE\0"
	"7 CIRCLE\0"
	"8 CIRCLE\0"
	"9 CIRCLE\0"
	"FIRE\0"
	"CAMPGROUND (PORTABLE OPS)\0"
	"MOTORCYCLE\0"
	"RAILROAD ENGINE\0"
	"CAR\0"
	"FILE SERVER\0"
	"HURRICANE FUTURE PREDICTION\0"
	"AID STATION\0"
	"BBS OR PBBS\0"
	"CANOE\0"
	"\0"
	"EYEBALL (EVENTS, ETC.)\0"
	"FARM VEHICLE (TRACTOR)\0"
	"GRID SQUARE (6-CHARACTER)\0"
	"HOTEL (BLUE BED ICON)\0"
	"TCP/IP ON AIR NETWORK STATION\0"
	"\0"
	"SCHOOL\0"
	"PC USER\0"
	"MACAPRS\0"
	"NTS STATION\0"
	"BALLOON\0"
	"POLICE\0"
	"TBD\0"
	"RECREATIONAL VEHICLE\0"
	"SPACE SHUTTLE\0"
	"SSTV\0"
	"BUS\0"
	"AMATEUR TV\0"
	"NATIONAL WEATHER SERVICE SITE\0"
	"HELICOPTER\0"
	"YACHT (SAIL BOAT)\0"
	"WINAPRS\0"
	"JOGGER, HUMAN/PERSON\0"
	"TRIANGLE (DF)\0"
	"MAIL/POST OFFICE\0"
	"LARGE AIRCRAFT\0"
	"WEATHER STATION (BLUE)\0"
	"DISH ANTENNA\0"
	"AMBULANCE\0"
	"BICYCLE\0"
	"INCIDENT COMMAND POST\0"
	"FIRE DEPARTMENT\0"
	"HORSE (EQUESTRIAN)\0"
	"FIRE TRUCK\0"
	"GLIDER\0"
	"HOSPITAL\0"
	"IOTA (ISLANDS ON THE AIR)\0"
	"JEEP\0"
	"TRUCK\0"
	"LAPTOP\0"
	"MIC-E REPEATER\0"
	"NODE (BLACK BULLS-EYE)\0"
	"EMERGENCY OPERATIONS CENTER\0"
	"ROVER (PUPPY DOG)\0"
	"GRID SQUARE SHOWN ABOVE 128M\0"
	"REPEATER\0"
	"SHIP (POWER BOAT)\0"
	"TRUCK STOP\0"
	"TRUCK (18-WHEELER)\0"
	"VAN\0"
	"WATER STATION\0"
	"X-APRS (UNIX)\0"
	"YAGI AT QTH\0"
	"TBD\0"
	"\0"
	"\0"
	"\0"
	"\0";
static const uint16_t SYM_PRIMARY_OFF[94] = {
	0u, 16u, 17u, 53u, 59u, 70u, 81u, 96u, 128u, 153u, 164u, 174u, 185u, 201u, 203u, 211u,
	220u, 229u, 238u, 247u, 256u, 265u, 274u, 283u, 292u, 301u, 306u, 332u, 343u, 359u, 363u, 375u,
	403u, 415u, 427u, 433u, 434u, 457u, 480u, 506u, 528u, 558u, 559u, 566u, 574u, 582u, 594u, 602u,
	609u, 613u, 634u, 648u, 653u, 657u, 668u, 698u, 709u, 727u, 735u, 756u, 770u, 787u, 802u, 825u,
	838u, 848u, 856u, 878u, 894u, 913u, 924u, 931u, 940u, 966u, 971u, 977u, 984u, 999u, 1022u, 1050u,
	1068u, 1097u, 1106u, 1124u, 1135u, 1154u, 1158u, 1172u, 1186u, 1198u, 1202u, 1203u, 1204u, 1205u,
};
static const char SYM_ALT_NAMES[] =
	"EMERGENCY\0"
	"\0"
	"DIGI (GREEN STAR)\0"
	"BANK OR ATM (GREEN BOX)\0"
	"POWER PLANT\0"
	"I=IGATE R=RX T=1HOPTX 2=2HOPTX\0"
	"CRASH (& INCIDENT SITES)\0"
	"CLOUDY\0"
	"FIRENET MEO, MODIS EARTH OBS.\0"
	"SNOW\0"
	"CHURCH\0"
	"GIRL SCOUTS\0"
	"HOUSE (H=HF) (O = OP PRESENT)\0"
	"AMBIGUOUS (BIG QUESTION MARK)\0"
	"WAYPOINT DESTINATION (NOTE 1)\0"
	"CIRCLE (E/I/W= IRLP/ECHOLINK/WIRES)\0"
	"\0"
	"\0"
	"\0"
	"\0"
	"\0"
	"\0"
	"\0"
	"802.11 OR OTHER NETWORK NODE\0"
	"GAS STATION (BLUE PUMP)\0"
	"HAIL\0"
	"PARK/PICNIC AREA\0"
	"ADVISORY (ONE WX FLAG)\0"
	"APRSTT TOUCHTONE (DTMF USERS)\0"
	"CARS & VEHICLES\0"
	"INFORMATION KIOSK (BLUE BOX WITH ?)\0"
	"HURRICANE/TROPICAL STORM\0"
	"BOX: DTMF, RFID, XO\0"
	"BLOWING SNOW\0"
	"COAST GUARD\0"
	"DRIZZLE\0"
	"SMOKE (& OTHER VIS CODES)\0"
	"FREEZING RAIN\0"
	"SNOW SHOWER\0"
	"HAZE\0"
	"RAIN SHOWER\0"
	"LIGHTNING\0"
	"KENWOOD HT (W)\0"
	"LIGHTHOUSE\0"
	"MARS (A=ARMY, N=NAVY, F=AF)\0"
	"NAVIGATION BUOY\0"
	"ROCKET\0"
	"PARKING\0"
	"EARTHQUAKE\0"
	"RESTAURANT\0"
	"SATELLITE\0"
	"THUNDERSTORM\0"
	"SUNNY\0"
	"VORTAC NAV AID\0"
	"NWS SITE\0"
	"PHARMACY RX\0"
	"RADIOS AND DEVICES\0"
	"\0"
	"WALL CLOUD\0"
	"\0"
	"\0"
	"AIRCRAFT (SHOWS HEADING)\0"
	"WX STATION WITH DIGI (GREEN)\0"
	"RAIN\0"
	"ARRL, ARES, WINLINK, DSTAR, LORA, ETC\0"
	"BLOWING DUST/SAND\0"
	"CD TRIANGLE RACES/SATERN/ETC\0"
	"DX SPOT (FROM CALLSIGN PREFIX)\0"
	"SLEET\0"
	"FUNNEL CLOUD\0"
	"GALE FLAGS\0"
	"STORE OR HAMFEST\0"
	"BOX OR POINTS OF INTEREST\0"
	"WORK ZONE (STEAM SHOVEL)\0"
	"SPECIAL VEHICLE SUV, ATV, 4X4\0"
	"AREA SYMBOLS (BOX, CIRCLE, ETC)\0"
	"VALUE SIGN (3 DIGIT DISPLAY)\0"
	"TRIANGLE\0"
	"SMALL CIRCLE\0"
	"PARTLY CLOUDY\0"
	"\0"
	"RESTROOMS\0"
	"SHIP/BOAT (TOP VIEW)\0"
	"TORNADO\0"
	"TRUCK\0"
	"VAN\0"
	"FLOODING (AVALANCHES/SLIDES)\0"
	"WRECK OR OBSTRUCTION\0"
	"SKYWARN\0"
	"OVERLAYED SHELTER\0"
	"FOG\0"
	"\0"
	"\0"
	"\0";
static const uint16_t SYM_ALT_OFF[94] = {
	0u, 10u, 11u, 29u, 53u, 65u, 96u, 121u, 128u, 158u, 163u, 170u, 182u, 212u, 242u, 272u,
	308u, 309u, 310u, 311u, 312u, 313u, 314u, 315u, 344u, 368u, 373u, 390u, 413u, 443u, 459u, 495u,
	520u, 540u, 553u, 565u, 573u, 599u, 613u, 625u, 630u, 642u, 652u, 667u, 678u, 706u, 722u, 729u,
	737u, 748u, 759u, 769u, 782u, 788u, 803u, 812u, 824u, 843u, 844u, 855u, 856u, 857u, 882u, 911u,
	916u, 954u, 972u, 1001u, 1032u, 1038u, 1051u, 1062u, 1079u, 1105u, 1130u, 1160u, 1192u, 1221u, 1230u, 1243u,
	1257u, 1258u, 1268u, 1289u, 1297u, 1303u, 1307u, 1336u, 1357u, 1365u, 1383u, 1387u, 1388u, 1389u,
};

/* Symbol name for a table identifier and code. Returns "" when the table has
 * no name for that code; *overlay is the APRS overlay character (0 if none).
 * Table '/' is Primary; '\\' is Alternate; 0-9/A-Z are Alternate with that
 * overlay (uncompressed positions); a-j are Alternate with digit 0-9 overlay
 * (compressed positions only). */
const char *APRS_SymbolName(char table, char code, char *overlay)
{
	unsigned char c = (unsigned char)code;
	const char *name = "";

	if (overlay)
		*overlay = 0;
	if (c < 0x21u || c > 0x7eu)
		return name;
	if (table == '/')
		name = SYM_PRIMARY_NAMES + SYM_PRIMARY_OFF[c - 0x21u];
	else if (table == '\\')
		name = SYM_ALT_NAMES + SYM_ALT_OFF[c - 0x21u];
	else if ((table >= '0' && table <= '9') || (table >= 'A' && table <= 'Z')) {
		name = SYM_ALT_NAMES + SYM_ALT_OFF[c - 0x21u];
		if (overlay)
			*overlay = table;
	} else if (table >= 'a' && table <= 'j') {
		name = SYM_ALT_NAMES + SYM_ALT_OFF[c - 0x21u];
		if (overlay)
			*overlay = (char)('0' + table - 'a');
	}
	return name;
}

const char *APRS_IconName(uint8_t i)
{
	return APRSCONF_ICONS[i % APRS_ICONS].name;
}

void APRS_Pack(const AprsConf_t *c, uint8_t out[APRS_PACK_LEN]) { aprsconf_pack(c, out); }
void APRS_Unpack(const uint8_t in[APRS_PACK_LEN], AprsConf_t *c) { aprsconf_unpack(in, c); }

static char *put_num(char *b, uint32_t v, unsigned digits)
{
	for (unsigned k = digits; k; k--) {
		b[k - 1] = (char)('0' + v % 10u);
		v /= 10u;
	}
	return b + digits;
}

char *APRS_CallText(char *out, const AprsConf_t *c)
{
	char *o = out;
	for (const char *p = c->call; *p; )
		*o++ = *p++;
	if (c->ssid) {
		*o++ = '-';
		if (c->ssid >= 10u)
			*o++ = '1';
		*o++ = (char)('0' + c->ssid % 10u);
	}
	*o = 0;
	return o;
}

/* DDMM.mm or DDDMM.mm and the hemisphere letter */
static char *angle_text(char *b, int32_t v, unsigned deg_digits, char pos, char neg)
{
	uint32_t a = (uint32_t)(v < 0 ? -v : v);
	b = put_num(b, a / 6000u, deg_digits);
	b = put_num(b, a / 100u % 60u, 2);
	*b++ = '.';
	b = put_num(b, a % 100u, 2);
	*b++ = v < 0 ? neg : pos;
	*b = 0;
	return b;
}

char *APRS_LatText(char *b, int32_t lat) { return angle_text(b, lat, 2, 'N', 'S'); }
char *APRS_LonText(char *b, int32_t lon) { return angle_text(b, lon, 3, 'E', 'W'); }

static unsigned position_info(const AprsConf_t *c, const char *prefix, char table, char code,
                              char *out, unsigned max)
{
	char *o = out;
	const char *cm = APRS_COMMENT;
	unsigned plen = 0;

	if (prefix)
		while (prefix[plen])
			plen++;
	if (max < 21u + plen + sizeof APRS_COMMENT)
		return 0;
	*o++ = '=';                           /* position, no time, takes messages */
	o = APRS_LatText(o, c->lat);
	*o++ = table;
	o = APRS_LonText(o, c->lon);
	*o++ = code;
	if (prefix)
		while (*prefix)
			*o++ = *prefix++;
	while (*cm)
		*o++ = *cm++;
	*o = 0;
	return (unsigned)(o - out);
}

unsigned APRS_PositionInfo(const AprsConf_t *c, char *out, unsigned max)
{
	return position_info(c, 0, APRSCONF_ICONS[c->icon % APRS_ICONS].table,
	                     APRSCONF_ICONS[c->icon % APRS_ICONS].code, out, max);
}

unsigned APRS_BuildBeaconAlert(const AprsConf_t *c, const char *prefix, bool emergency, uint8_t *frame, unsigned max)
{
	char info[64], src[10];
	char table = APRSCONF_ICONS[c->icon % APRS_ICONS].table;
	char code = APRSCONF_ICONS[c->icon % APRS_ICONS].code;
	unsigned n;

	if (!c->call[0])
		return 0;
	if (emergency) {                      /* Alternate table, Emergency symbol (APRS Symbol Reference) */
		table = '\\';
		code = '!';
	}
	n = position_info(c, prefix, table, code, info, sizeof info);
	if (!n)
		return 0;
	APRS_CallText(src, c);
	return AX25_BuildUi(frame, max, APRS_TOCALL, src, APRS_PATH, (const uint8_t *)info, n);
}

unsigned APRS_BuildBeacon(const AprsConf_t *c, uint8_t *frame, unsigned max)
{
	return APRS_BuildBeaconAlert(c, 0, false, frame, max);
}

unsigned APRS_BuildMessage(const AprsConf_t *c, const char *to, const char *text, const char *seq, uint8_t *frame, unsigned max)
{
	char info[88], src[10], cs[7];
	uint8_t ssid;
	unsigned n = 0;

	if (!c->call[0] || !text[0] || !AX25_ParseCall(to, cs, &ssid))
		return 0;
	info[n++] = ':';
	for (unsigned i = 0; i < 9u; i++)     /* always 9 characters */
		info[n++] = *to ? *to++ : ' ';
	info[n++] = ':';
	for (unsigned i = 0; i < 67u && text[i]; i++)
		info[n++] = text[i];
	if (*seq)
		info[n++] = '{';
	for (unsigned i = 0; i < 5u && seq[i]; i++)
		info[n++] = seq[i];
	APRS_CallText(src, c);
	return AX25_BuildUi(frame, max, APRS_TOCALL, src, APRS_PATH, (const uint8_t *)info, n);
}

/* ------------------------------------------------------------------ heard packets */
static void copy(char *d, const char *s, unsigned n)
{
	while (n-- > 1 && *s)
		*d++ = *s++;
	*d = 0;
}

static bool digit(char c) { return c >= '0' && c <= '9'; }

/* "DDMM.mmN" (spaces of position ambiguity count as 0) -> 1/100 minute; false if not that */
static bool parse_angle(const char *s, unsigned deg_digits, char pos, char neg, int32_t *out)
{
	uint32_t v = 0;
	unsigned n = deg_digits + 2u;

	for (unsigned i = 0; i < n + 3u; i++) {
		char c = s[i];
		if (i == n) {
			if (c != '.')
				return false;
			continue;
		}
		if (c == ' ')
			c = '0';
		if (!digit(c))
			return false;
		v = v * 10u + (uint32_t)(c - '0');
	}
	/* v = degrees, minutes, hundredths as decimal digits */
	{
		uint32_t deg = v / 10000u, rest = v % 10000u;
		if (rest >= 6000u)
			return false;
		v = deg * 6000u + rest;
	}
	if (s[n + 3u] == pos)
		*out = (int32_t)v;
	else if (s[n + 3u] == neg)
		*out = -(int32_t)v;
	else
		return false;
	return true;
}

static bool b91(const char *s, uint32_t *out)
{
	uint32_t v = 0;
	for (int i = 0; i < 4; i++) {
		if (s[i] < 33 || s[i] > 124)
			return false;
		v = v * 91u + (uint32_t)(s[i] - 33);
	}
	*out = v;
	return true;
}

/* a position after its type character: plain or compressed; returns the comment that follows, or 0 */
static const char *parse_pos(const char *p, AprsHeard_t *h)
{
	uint32_t y, x;

	if (digit(p[0]) || p[0] == ' ') {     /* plain: DDMM.mmN T DDDMM.mmW C */
		if (!parse_angle(p, 2, 'N', 'S', &h->lat) || !p[8] || !parse_angle(p + 9, 3, 'E', 'W', &h->lon) || !p[18])
			return 0;
		h->sym_table = p[8];
		h->sym = p[18];
		h->has_pos = true;
		return p + 19;
	}
	if (b91(p + 1, &y) && b91(p + 5, &x) && p[9]) {   /* compressed: T YYYY XXXX C cs T */
		/* latitude 90 - y / 380926 degrees, longitude -180 + x / 190463 degrees; in 1/100 minute */
		h->lat = 540000 - (int32_t)(y / 380926u * 6000u + y % 380926u * 6000u / 380926u);
		h->lon = -1080000 + (int32_t)(x / 190463u * 6000u + x % 190463u * 6000u / 190463u);
		h->sym_table = p[0];
		h->sym = p[9];
		h->has_pos = true;
		{
			const char *c = p + 10;
			for (int k = 0; k < 3 && *c; k++)
				c++;
			return c;
		}
	}
	return 0;
}

/* Mic-E: the latitude is in the destination address, the longitude in the information (APRS 1.01 chapter 10) */
static void parse_mice(const char *dst, const char *p, AprsHeard_t *h)
{
	uint32_t v = 0;
	bool north, west, plus100;
	int deg, min, hun;

	for (int i = 0; i < 6; i++) {
		char c = dst[i];
		int d;
		if (c >= '0' && c <= '9') d = c - '0';
		else if (c >= 'A' && c <= 'J') d = c - 'A';
		else if (c >= 'P' && c <= 'Y') d = c - 'P';
		else if (c == 'K' || c == 'L' || c == 'Z') d = 0;
		else return;
		v = v * 10u + (uint32_t)d;
	}
	north = dst[3] >= 'P' && dst[3] <= 'Z';
	plus100 = dst[4] >= 'P' && dst[4] <= 'Z';
	west = dst[5] >= 'P' && dst[5] <= 'Z';
	if (!p[0] || !p[1] || !p[2] || !p[3] || !p[4] || !p[5] || !p[6] || !p[7])
		return;
	deg = p[0] - 28 + (plus100 ? 100 : 0);
	if (deg >= 180 && deg <= 189) deg -= 80;
	else if (deg >= 190 && deg <= 199) deg -= 190;
	min = p[1] - 28;
	if (min >= 60) min -= 60;
	hun = p[2] - 28;
	if (deg < 0 || deg > 179 || min < 0 || min > 59 || hun < 0 || hun > 99 || v / 10000u > 89u)
		return;
	h->lat = (int32_t)(v / 10000u * 6000u + v % 10000u);
	if (!north)
		h->lat = -h->lat;
	h->lon = deg * 6000 + min * 100 + hun;
	if (west)
		h->lon = -h->lon;
	h->sym = p[6];
	h->sym_table = p[7];
	h->has_pos = true;
	copy(h->text, p + 8, sizeof h->text);
}

/* a message to us: its number off the end ("{01", or "{01}" and an answer's number), or is it an answer to one of ours */
static void message(AprsHeard_t *h, const char *from)
{
	char *t = h->text;
	const char *s = t;
	bool ack = t[0] == 'a' && t[1] == 'c' && t[2] == 'k', rej = t[0] == 'r' && t[1] == 'e' && t[2] == 'j';
	unsigned n = 0;

	if ((ack || rej) && t[3]) {
		for (s = t + 3; n < 5u && (digit(*s) || (*s >= 'A' && *s <= 'Z') || (*s >= 'a' && *s <= 'z')); )
			h->seq[n++] = *s++;
		h->seq[n] = 0;
		if (n && (!*s || *s == '}')) {
			copy(h->kind, ack ? "ACK" : "REJ", sizeof h->kind);
			return;
		}
		h->seq[0] = 0;
		n = 0;
	}
	for (s = from; *s && *s != '{'; s++)  /* in the packet: a long text's number is past what h->text takes */
		;
	if (!*s)
		return;
	if ((unsigned)(s - from) < sizeof h->text)
		t[s - from] = 0;
	s++;
	/* Keep the whole 1-5 character message number, including the reply-ack form
	 * "MM}AA" (or "MM}"), so the acknowledgement copies it exactly (APRS 1.2
	 * chapter 14, "New Message Number Format (December 1999)", steps 4-5). */
	while (n < 5u && *s)
		h->seq[n++] = *s++;
	h->seq[n] = 0;
}

static bool starts_with(const char *s, const char *p)
{
	while (*p)
		if (*s++ != *p++)
			return false;
	return true;
}

static bool all_spaces(const char *s, unsigned n)
{
	while (n--)
		if (*s++ != ' ')
			return false;
	return true;
}

/* Mic-E destination bytes 1-3 carry the position-comment bits A/B/C in their
 * character ranges (APRS 1.2 chapter 10): plain digits (and L for a space
 * digit) are 0, A-K are 1 (Custom), P-Z are 1 (Std). All three 0 is Emergency. */
static bool mice_comment_emergency(const char *dst, unsigned n)
{
	if (n < 3u)
		return false;
	for (unsigned i = 0; i < 3u; i++) {
		char c = dst[i];
		if (!((c >= '0' && c <= '9') || c == 'L'))
			return false;
	}
	return true;
}

/* APRS 1.2 chapter 14 message classification from the raw 9-character addressee. */
static uint8_t message_class(const char *to)
{
	if (to[0] == 'B' && to[1] == 'L' && to[2] == 'N') {
		if (digit(to[3]) && all_spaces(to + 4, 5u))
			return APRS_K_BULLETIN;
		if (to[3] >= 'A' && to[3] <= 'Z' && all_spaces(to + 4, 5u))
			return APRS_K_ANNOUNCE;
		if (digit(to[3]) && !all_spaces(to + 4, 5u))
			return APRS_K_GROUP_BULLETIN;
	}
	return APRS_K_MSG_OTHER;
}

bool APRS_DescribeEx(const char *t, const char *me, AprsHeard_t *h, AprsInfo_t *inf)
{
	const char *gt = t, *info, *k;
	char dst[7];
	unsigned n = 0;

	h->from[0] = h->kind[0] = h->text[0] = h->seq[0] = 0;
	h->has_pos = false;
	h->lat = h->lon = 0;
	h->sym_table = h->sym = 0;
	if (inf) {
		inf->kind = APRS_K_OTHER;
		inf->flags = 0;
		inf->id = 0;
		inf->grp = 0;
		for (unsigned i = 0; i < sizeof inf->to; i++)
			inf->to[i] = 0;
	}
	while (*gt && *gt != '>')
		gt++;
	if (*gt != '>' || gt == t)
		return false;
	for (const char *p = t; p < gt && n < sizeof h->from - 1u; p++)
		h->from[n++] = *p;
	h->from[n] = 0;
	for (n = 0, k = gt + 1; *k && *k != ',' && *k != ':' && *k != '-' && n < 6u; k++)
		dst[n++] = *k;
	dst[n] = 0;
	for (info = gt; *info && *info != ':'; info++)
		;
	if (!*info)
		return false;
	info++;

	switch (info[0]) {
	case '!': case '=':
		copy(h->kind, "POS", sizeof h->kind);
		k = parse_pos(info + 1, h);
		copy(h->text, k ? k : info + 1, sizeof h->text);
		break;
	case '/': case '@':                   /* with a time stamp first (7 characters) */
		copy(h->kind, "POS", sizeof h->kind);
		k = info[1] && info[7] ? parse_pos(info + 8, h) : 0;
		copy(h->text, k ? k : info + 1, sizeof h->text);
		break;
	case '`': case '\'': case 0x1C: case 0x1D:
		copy(h->kind, "MIC-E", sizeof h->kind);
		if (n == 6u)
			parse_mice(dst, info + 1, h);
		if (mice_comment_emergency(dst, n) && inf)
			inf->flags |= APRS_X_EMERGENCY;
		break;
	case ':': {                           /* :ADDRESSEE:text */
		char raw[10], to[10];
		unsigned m = 0, r = 0;
		for (k = info + 1; r < 9u && *k && *k != ':'; k++)
			raw[r++] = *k;
		while (r < 9u)
			raw[r++] = ' ';
		raw[9] = 0;
		for (unsigned i = 0; i < 9u; i++)
			if (raw[i] != ' ')
				to[m++] = raw[i];
		to[m] = 0;
		{
			bool mine = me && *me;
			const char *a = to, *b = me;
			while (mine && (*a || *b))
				if (*a++ != *b++)
					mine = false;
			copy(h->kind, mine ? "MSG ME" : "MSG", sizeof h->kind);
			copy(h->text, *k == ':' ? k + 1 : info + 1, sizeof h->text);
			if (inf) {
				for (unsigned i = 0; i < 10u; i++)
					inf->to[i] = raw[i];
			}
			if (mine) {
				message(h, *k == ':' ? k + 1 : info + 1);
				if (inf) {
					if (h->kind[0] == 'A' && h->kind[1] == 'C')
						inf->kind = APRS_K_ACK;
					else if (h->kind[0] == 'R' && h->kind[1] == 'E')
						inf->kind = APRS_K_REJ;
					else
						inf->kind = APRS_K_MSG_ME;
				}
			} else if (inf) {
				inf->kind = message_class(raw);
				if (inf->kind == APRS_K_BULLETIN)
					inf->id = (uint8_t)raw[3];
				else if (inf->kind == APRS_K_ANNOUNCE)
					inf->id = (uint8_t)raw[3];
				else if (inf->kind == APRS_K_GROUP_BULLETIN)
					inf->id = (uint8_t)raw[3];
			}
		}
		break;
	}
	case '>': copy(h->kind, "STATUS", sizeof h->kind); copy(h->text, info + 1, sizeof h->text); break;
	case ';': copy(h->kind, "OBJECT", sizeof h->kind); copy(h->text, info + 1, sizeof h->text); break;
	case ')': copy(h->kind, "ITEM", sizeof h->kind);   copy(h->text, info + 1, sizeof h->text); break;
	case '_': copy(h->kind, "WX", sizeof h->kind);     copy(h->text, info + 1, sizeof h->text); break;
	case 'T': copy(h->kind, "TELEM", sizeof h->kind);  copy(h->text, info + 1, sizeof h->text); break;
	case '}': copy(h->kind, "3RD PT", sizeof h->kind); copy(h->text, info + 1, sizeof h->text); break;
	default:  copy(h->kind, "OTHER", sizeof h->kind);  copy(h->text, info, sizeof h->text); break;
	}
	if (inf) {
		if (h->has_pos && h->sym == '!' && h->sym_table != '/')
			inf->flags |= APRS_X_EMERGENCY;
		if (starts_with(h->text, "!EMERGENCY!"))
			inf->flags |= APRS_X_EMERGENCY;
		else if (starts_with(h->text, "!ALERT!"))
			inf->flags |= APRS_X_ALERT;
	}
	return true;
}

bool APRS_Describe(const char *t, const char *me, AprsHeard_t *h)
{
	return APRS_DescribeEx(t, me, h, 0);
}

/* ------------------------------------------------------------------ distance */
/* sine of whole degrees, Q14 (Bhaskara's formula: within 0.2 %) */
static int32_t sin_deg(int32_t d)
{
	int32_t s = 1;
	d %= 360;
	if (d < 0)
		d += 360;
	if (d >= 180) {
		d -= 180;
		s = -1;
	}
	return s * (4 * d * (180 - d) * 16384 / (40500 - d * (180 - d)));
}

static uint32_t isqrt(uint32_t v)
{
	uint32_t r = 0, b = 1u << 30;
	while (b > v)
		b >>= 2;
	while (b) {
		if (v >= r + b) {
			v -= r + b;
			r = (r >> 1) + b;
		} else
			r >>= 1;
		b >>= 2;
	}
	return r;
}

/* degrees of atan(n / d) for 0 <= n <= d, d > 0 */
static int32_t atan_deg(uint32_t n, uint32_t d)
{
	uint32_t z = (uint32_t)((n >> 4) * 1024u / ((d >> 4) ? (d >> 4) : 1u));    /* Q10 */
	if (z > 1024u)
		z = 1024u;
	/* atan z ~ 45 z + 15.64 z (1 - z) degrees */
	return (int32_t)((45u * z + 1564u * z / 100u * (1024u - z) / 1024u + 512u) / 1024u);
}

uint32_t APRS_Distance(int32_t lat1, int32_t lon1, int32_t lat2, int32_t lon2, bool miles, uint16_t *bearing)
{
	int32_t dy = lat2 - lat1, dl = lon2 - lon1, dx;
	uint32_t ax, ay, hyp;
	unsigned sh = 0;
	int32_t b;

	if (dl > APRS_LON_MAX) dl -= 2 * APRS_LON_MAX;
	if (dl < -APRS_LON_MAX) dl += 2 * APRS_LON_MAX;
	dx = dl * (sin_deg((lat1 + lat2) / 12000 + 90) >> 4) / 1024;   /* times cos(mean latitude); no 64-bit sums */
	ax = (uint32_t)(dx < 0 ? -dx : dx);
	ay = (uint32_t)(dy < 0 ? -dy : dy);
	while ((ax >> sh) > 46000u || (ay >> sh) > 46000u)
		sh++;
	hyp = isqrt((ax >> sh) * (ax >> sh) + (ay >> sh) * (ay >> sh)) << sh;
	if (bearing) {                        /* clockwise from north */
		if (!ax && !ay)
			b = 0;
		else if (ax <= ay)
			b = atan_deg(ax, ay);
		else
			b = 90 - atan_deg(ay, ax);
		if (dy < 0) b = 180 - b;
		if (dx < 0) b = 360 - b;
		*bearing = (uint16_t)(b % 360);
	}
	/* 1/100 minute = 18.52 m = 0.1852 tenths of a km, or 0.11508 tenths of a mile */
	return miles ? hyp / 10u * 11508u / 10000u : hyp / 10u * 1852u / 1000u;
}
