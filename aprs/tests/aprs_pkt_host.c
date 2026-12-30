/* Host test of aprs_pkt.c's APRS_DescribeEx classification, emergency detection and packed symbol tables. */
#include <stdio.h>
#include <string.h>
#include "aprs_inbox.h"

const char *APRS_SymbolName(char table, char code, char *overlay);

static int fails;
#define CHECK(c, msg) do { if (!(c)) { printf("FAIL: %s\n", msg); fails++; } } while (0)

int main(void)
{
	AprsHeard_t h;
	AprsInfo_t x;

	memset(&x, 0, sizeof x);
	CHECK(APRS_DescribeEx("W1AW>APRS::BLN3     :Snow expected", "KJ7ABC-7", &h, &x),
	      "general bulletin parses");
	CHECK(x.kind == APRS_K_BULLETIN && x.id == '3' && !strcmp(x.to, "BLN3     ") &&
	      !strcmp(h.text, "Snow expected"), "general bulletin fields");

	memset(&x, 0, sizeof x);
	CHECK(APRS_DescribeEx("W1AW>APRS::BLNQ     :Digi QRT", "KJ7ABC-7", &h, &x),
	      "announcement parses");
	CHECK(x.kind == APRS_K_ANNOUNCE && x.id == 'Q' && !strcmp(x.to, "BLNQ     "),
	      "announcement fields");

	memset(&x, 0, sizeof x);
	CHECK(APRS_DescribeEx("W1AW>APRS::BLN4WX    :Stand by", "KJ7ABC-7", &h, &x),
	      "group bulletin parses");
	CHECK(x.kind == APRS_K_GROUP_BULLETIN && x.id == '4' &&
	      !strcmp(x.to, "BLN4WX   "), "group bulletin fields");
	memset(&x, 0, sizeof x);
	CHECK(APRS_DescribeEx("W1AW>APRS::BRIG1    :Bare group addressee", "KJ7ABC-7", &h, &x),
	      "bare group addressee parses");
	CHECK(x.kind == APRS_K_MSG_OTHER && !strcmp(x.to, "BRIG1    ") && h.seq[0] == 0,
	      "bare group addressee is a normal message, not a group bulletin and not ours");

	memset(&x, 0, sizeof x);
	CHECK(APRS_DescribeEx("W1AW>APRS::KJ7ABC-7 :REPLY ACK{AB}07", "KJ7ABC-7", &h, &x),
	      "reply-ack message parses");
	CHECK(x.kind == APRS_K_MSG_ME && !strcmp(h.seq, "AB}07") && !strcmp(h.text, "REPLY ACK"),
	      "reply-ack keeps full number and strips it from text");

	memset(&x, 0, sizeof x);
	CHECK(APRS_DescribeEx("W1AW>234UVT,WIDE1-1:`(_fn\"Oj/]comment", "KJ7ABC-7", &h, &x),
	      "Mic-E emergency parses");
	CHECK((x.flags & APRS_X_EMERGENCY) != 0, "Mic-E emergency flag");

	memset(&x, 0, sizeof x);
	CHECK(APRS_DescribeEx("W1AW>APRS:!4903.50N\\07201.75W!emg", "KJ7ABC-7", &h, &x),
	      "emergency symbol parses");
	CHECK((x.flags & APRS_X_EMERGENCY) != 0, "emergency symbol flag");

	memset(&x, 0, sizeof x);
	CHECK(APRS_DescribeEx("W1AW>APRS:!4903.50N/07201.75W-!ALERT! fire", "KJ7ABC-7", &h, &x),
	      "alert comment parses");
	CHECK((x.flags & APRS_X_ALERT) != 0 && !(x.flags & APRS_X_EMERGENCY), "alert comment flag");

	memset(&x, 0, sizeof x);
	CHECK(APRS_DescribeEx("W1AW>APRS:!4903.50N/07201.75W-!EMERGENCY! help", "KJ7ABC-7", &h, &x),
	      "emergency comment parses");
	CHECK((x.flags & APRS_X_EMERGENCY) != 0, "emergency comment flag");

	memset(&x, 0, sizeof x);
	CHECK(APRS_DescribeEx("W1AW>APRS::KJ7ABC-7 :!EMERGENCY! help{01", "KJ7ABC-7", &h, &x),
	      "emergency message parses");
	CHECK(x.kind == APRS_K_MSG_ME && (x.flags & APRS_X_EMERGENCY) != 0 &&
	      !strcmp(h.seq, "01"), "emergency message still ACKed as individual");

	{
		char ov = 'x';
		CHECK(!strcmp(APRS_SymbolName('/', '>', &ov), "CAR") && ov == 0,
		      "primary symbol name");
		CHECK(!strcmp(APRS_SymbolName('\\', '!', &ov), "EMERGENCY") && ov == 0,
		      "alternate symbol name");
		CHECK(!strcmp(APRS_SymbolName('7', '>', &ov), "CARS & VEHICLES") && ov == '7',
		      "overlay symbol name");
		CHECK(!strcmp(APRS_SymbolName('a', '!', &ov), "EMERGENCY") && ov == '0',
		      "compressed overlay symbol name");
		CHECK(!strcmp(APRS_SymbolName('/', ' ', &ov), ""), "out-of-range symbol code is empty");
	}

	if (fails) {
		printf("%d failure(s)\n", fails);
		return 1;
	}
	printf("aprs_pkt_host: all tests passed\n");
	return 0;
}
