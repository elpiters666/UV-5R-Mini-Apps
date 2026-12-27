// D-STAR: what the shared receiver (dv.h) needs to know of it
#ifndef MODE_H
#define MODE_H
#define DV_NAME  "D-STAR"
#define DV_SPS   5u                              // 4800 bits a second, GMSK
#define DV_KINDS 3u
#define DV_TWO   1
#define DV_AUTO  1                               // which way up the levels are is found by the sync
#define DV_DUE   0.20f
#define DV_ALIVE 0.35f
#define DV_TAPS  9u
#define DV_TAP   { 0.240000f, 0.205000f, 0.127000f, 0.045000f, 0.003000f, 0.0f, 0.0f, 0.0f, 0.0f }
#define DV_VB    22u                             // AVOICE_BITS, and one that is 0
#define DV_FRAME 160u
#define DV_WIDE  0x4048u                         // the narrow filter: 6.25 kHz
#define MODE_ROOM  2600u
#define VOICE_ROOM 4900u
#define VOICE_IMBE 0
#define VOICE_AMBE 1
#define VOICE_PARMS mbe_decodeAmbe2400Parms
#define VOICE_CLEAR 1
#endif
