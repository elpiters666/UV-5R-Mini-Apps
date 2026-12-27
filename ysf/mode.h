// YSF (Yaesu System Fusion): what the shared receiver (dv.h) needs to know of it
#ifndef MODE_H
#define MODE_H
#define DV_NAME  "YSF"
#define DV_SPS   5u                              // 4800 symbols a second
#define DV_KINDS 1u
#define DV_TWO   0
#define DV_AUTO  1                               // which way up the levels are is found by the sync
#define DV_DUE   0.25f
#define DV_ALIVE 0.4f
#define DV_TAPS  16u
#define DV_TAP   { 0.205099f, 0.190074f, 0.149035f, 0.092776f, 0.035370f, -0.010219f, -0.035894f, -0.040323f, \
                   -0.028439f, -0.008956f, 0.009060f, 0.019235f, 0.019527f, 0.012062f, 0.001481f, -0.007338f }
#define DV_VB    22u                             // AVOICE_BITS and which voice coder: 0 AMBE+2, 1 IMBE (11 bytes, wrong bits)
#define DV_FRAME 160u
#define DV_WIDE  0x3028u                         // the 12.5 kHz filter
#define MODE_ROOM  2200u
#define VOICE_ROOM 4900u
#define VOICE_IMBE 1
#define VOICE_AMBE 1
#define VOICE_CLEAR 1
#endif
