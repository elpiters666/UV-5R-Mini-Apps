// M17: what the shared receiver (dv.h) needs to know of it
#ifndef MODE_H
#define MODE_H
#define DV_NAME  "M17"
#define DV_SPS   5u                              // 4800 symbols a second
#define DV_KINDS 4u
#define DV_TWO   0
#define DV_AUTO  (k == 0u)                       // which way up the levels are: only the call's start tells (one sync is another upside down)
#define DV_DUE   0.30f
#define DV_ALIVE 0.50f
#define DV_TAPS  16u
#define DV_TAP   { 0.229121f, 0.207823f, 0.151756f, 0.080754f, 0.017654f, -0.021388f, -0.032495f, -0.023264f, \
                   -0.006843f, 0.005386f, 0.008555f, 0.004599f, -0.001086f, -0.003920f, -0.002702f, 0.000611f }   // root raised cosine, 0.5
#define DV_VB    10u                             // 8 bytes of Codec 2, which kind, how good (0: lost)
#define DV_FRAME 160u
#define DV_WIDE  0x3028u                         // the filter for 12.5 kHz
#define MODE_ROOM  2000u
#define VOICE_ROOM 4400u
#endif
