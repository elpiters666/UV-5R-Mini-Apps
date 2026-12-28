/* APRS inbox support shared by the app and its host tests (APRS 1.2 chapter 14). */
#ifndef APRS_INBOX_H
#define APRS_INBOX_H

#include <stdbool.h>
#include <stdint.h>
#include "radio/aprs.h"

#define APRS_BOX_N   16u                 /* bounded inbox entries kept in scratch and app storage */
#define APRS_GRP_LEN 5u                  /* group bulletin / group message name, space padded */

#define APRS_X_EMERGENCY 0x01u           /* Mic-E Emergency, \! symbol, !EMERGENCY! text */
#define APRS_X_ALERT     0x02u           /* !ALERT! text */

enum {
	APRS_K_OTHER = 0,
	APRS_K_MSG_ME,                       /* individual message addressed to our call sign */
	APRS_K_MSG_OTHER,                    /* individual message addressed to another station */
	APRS_K_ACK,
	APRS_K_REJ,
	APRS_K_BULLETIN,                     /* :BLNn     :text (general bulletin) */
	APRS_K_ANNOUNCE,                     /* :BLNx     :text (announcement) */
	APRS_K_GROUP_BULLETIN,               /* :BLNnNAME :text */
	APRS_K_GROUP_MSG                     /* addressed to a configured group name (set by the app) */
};

typedef struct {
	uint8_t kind;                        /* APRS_K_* */
	uint8_t flags;                       /* APRS_X_* */
	uint8_t id;                          /* bulletin/announcement id character, 0 if none */
	uint8_t grp;                         /* group slot 1/2, 0 if none */
	char    to[10];                      /* raw 9-character addressee of a message, "" otherwise */
} AprsInfo_t;

/* Like APRS_Describe, with the raw message addressee, message class and emergency flags. */
bool APRS_DescribeEx(const char *tnc2, const char *me, AprsHeard_t *h, AprsInfo_t *inf);

/* True when raw 9-character addressee `to` is the configured 5-character group name padded with spaces. */
bool APRS_GroupMatch(const char *to, const char *grp);

#endif
