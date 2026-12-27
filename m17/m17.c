// M17: M17 read from the receive-audio wire and decoded here; the voice (Codec 2, LGPL 2.1: CODEC2-LICENSE) on the
// speaker. Receive only. m17rx.c has the frames, dvapp.h the app (shared by four modes).
#define APP_VERSION "1.1"
#define APP_MODES "M17"                                  // MODULATION offers it (system 1.0.16)
#define APP_NEEDS "SYS_Feature"
#include "app/userapp.h"
#include "dvapp.h"

USER_APP_RX("M17", enter, key, tick, leave, "MENU  LISTEN/STOP\nUP/DN  TUNE\n1  SCAN CHANNELS\n7/8  WIRE VOLUME\n*  FLIP LEVELS\nEXIT  STOP/LEAVE");
