// D-STAR: D-STAR read from the receive-audio wire and decoded here; the voice (AMBE, by mbelib, ISC: MBELIB-COPYRIGHT) on the
// speaker. Receive only. dstarrx.c has the frames, dvapp.h the app (shared by four modes).
#define APP_VERSION "1.0"
#define APP_MODES "D-STAR"                                  // MODULATION offers it (system 1.0.16)
#define APP_NEEDS "SYS_Feature"
#include "app/userapp.h"
#include "dvapp.h"

USER_APP_RX("D-STAR", enter, key, tick, leave, "MENU  LISTEN/STOP\nUP/DN  TUNE\n1  SCAN CHANNELS\n7/8  WIRE VOLUME\n*  FLIP LEVELS\nEXIT  STOP/LEAVE");
