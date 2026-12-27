// dPMR: what the shared receiver (dv.h) needs to know of it
#ifndef MODE_H
#define MODE_H
#define DV_NAME  "DPMR"
#define DV_SPS   10u                             // 2400 symbols a second
#define DV_KINDS 2u
#define DV_TWO   0
#define DV_AUTO  1                               // which way up the levels are is found by the sync
#define DV_DUE   0.29f
#define DV_ALIVE 0.45f
#define DV_TAPS  21u
#define DV_TAP   { 0.129581f, 0.125689f, 0.114499f, 0.097394f, 0.076427f, 0.053988f, 0.032440f, 0.013770f, \
                   -0.000662f, -0.010253f, -0.015148f, -0.016103f, -0.014256f, -0.010873f, -0.007102f, -0.003798f, \
                   -0.001436f, -0.000116f, 0.000349f, 0.000301f, 0.000099f }     // NXDN48's
#define DV_VB    22u                             // AVOICE_BITS, and one that is 0
#define DV_FRAME 160u
#define DV_WIDE  0x4048u                         // the narrow filter
#define MODE_ROOM  1200u
#define VOICE_ROOM 4900u
#define VOICE_IMBE 0
#define VOICE_AMBE 1
#define VOICE_CLEAR 1
#endif
