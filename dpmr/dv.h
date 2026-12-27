// The receiver and the app around it that YSF, D-STAR, DPMR and M17 share: dvrx.c (samples to symbols), dvfec.c (the codes), dvapp.c
// (the wire, the speaker, the keys, the screen). These files are the same in the four folders (tests/dv_host.py checks it); a mode's
// own part is mode.h and the MODE_ functions.
#ifndef DV_H
#define DV_H
#include <stdbool.h>
#include <stdint.h>

typedef struct {                                 // a sync, and what follows it
	int8_t   s[24];                              // its symbols, 3 1 -1 -3 (two levels: 1 and -1)
	uint8_t  n;
	uint8_t  next;                               // the kind due after the body; DV_NONE: the end
	uint16_t body;                               // symbols up to the next sync
	float    alone;                              // how alike it must be (0 to 1, squared) where none is due
} DvKind_t;
#define DV_NONE 255u

#include "mode.h"
// mode.h: DV_NAME, DV_SPS (samples a symbol, of 24 000 a second), DV_KINDS, DV_TWO (1: two levels), DV_AUTO, DV_TAPS and DV_TAP (the receive
// filter, from the middle out), DV_DUE and DV_ALIVE (how alike a sync is where one is due), DV_VB (bytes a voice frame),
// DV_FRAME (samples of sound a voice frame, at 8 kHz), DV_WIDE (register 0x43), MODE_ROOM and VOICE_ROOM (bytes)
extern const DvKind_t DV_KIND[DV_KINDS];

typedef struct {
	uint32_t syncs, good, bad, voice, lost;      // syncs seen; frames whose own check was right, or wrong; voice frames; samples lost
	uint32_t calls;                              // a change of who talks
	uint8_t  wrong;                              // wrong bits of the voice lately, percent
	bool     sealed;                             // the call is encrypted: its voice is not played
	float    dev, mid;                           // a level's size, the middle
} Dv_t;
extern Dv_t gDv;
extern bool gDvInvert;                           // the receiver gives the deviation upside down

#define DV_ROOM 5600u
void DV_Reset(void *room);                       // DV_ROOM + MODE_ROOM bytes, aligned; 0: off
void DV_Push(const int16_t *x, uint32_t n);      // samples at 24 000 a second, in an interrupt
void DV_Poll(void);
void DV_Voice(const uint8_t *bits);              // the app's: a voice frame, DV_VB bytes

// the mode's part of it
void MODE_Reset(void *room);                     // MODE_ROOM bytes, zero; 0: off
void MODE_Begin(unsigned kind, float r);         // a frame begins; r: how alike its sync was, 0: there was none
bool MODE_Symbol(unsigned k, int soft);          // the body's symbol k, 16 a level (two levels: 32); false: nothing there, look for a sync
bool MODE_End(void);                             // the body is over; true: the call goes on, whether the next sync can be seen or not
bool MODE_Call(void);                            // in a call: only then the next sync is taken where it is due
void MODE_Line(unsigned row, char *b);           // the screen's lines 1 to 5
bool MODE_Who(char *b);                          // who talks, for the main screen (23 characters); false: not known

void VOICE_Reset(void *room);                    // VOICE_ROOM bytes; 0: off
void VOICE_Frame(const uint8_t *bits, int16_t *out);

// dvfec.c. A soft bit is 0 (a sure 0) to 16 (a sure 1), 8: no telling
unsigned FEC_Viterbi(const uint8_t *sym, unsigned steps, uint8_t *out, uint16_t *room);   // K=5, 1+D3+D4 and 1+D+D2+D4; steps words of room;
                                                 // back: how far off the best path is, 16 for a sure wrong bit
uint32_t FEC_Golay(uint32_t w, unsigned *off);   // the nearest word of 24 bits (12 of data above), and how many bits off
static inline int dv_bit(const uint8_t *b, unsigned i) { return b[i >> 3] >> (7u - (i & 7u)) & 1; }
static inline void dv_put(uint8_t *b, unsigned i, int v) { if (v) b[i >> 3] |= (uint8_t)(0x80u >> (i & 7u)); else b[i >> 3] &= (uint8_t)~(0x80u >> (i & 7u)); }
static inline uint32_t dv_get(const uint8_t *b, unsigned i, unsigned n) { uint32_t v = 0; while (n--) v = v << 1 | (uint32_t)dv_bit(b, i++); return v; }
// a symbol's two bits: +3 is 01, +1 00, -1 10, -3 11
static inline int dv_hi(int s) { return -s; }
static inline int dv_lo(int s) { return (s < 0 ? -s : s) - 32; }
static inline uint8_t dv_sure(int v) { v = 8 + (v + 1024) / 4 - 256; return (uint8_t)(v < 0 ? 0 : v > 16 ? 16 : v); }
#endif
