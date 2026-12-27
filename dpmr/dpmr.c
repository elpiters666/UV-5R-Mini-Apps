// DPMR: dPMR read from the receive-audio wire and decoded here; the voice (AMBE+2, by mbelib, ISC: MBELIB-COPYRIGHT) on the
// speaker. Receive only. dpmrrx.c has the frames, dvapp.h the app (shared by four modes).
#define APP_VERSION "1.1"
#define APP_MODES "DPMR"                                  // MODULATION offers it (system 1.0.16)
#define APP_NEEDS "SYS_Feature"
#include "app/userapp.h"
#include "dvapp.h"

USER_APP_RX("DPMR", enter, key, tick, leave, "MENU  LISTEN/STOP\nUP/DN  TUNE\n1  SCAN CHANNELS\n7/8  WIRE VOLUME\n*  FLIP LEVELS\nEXIT  STOP/LEAVE");
