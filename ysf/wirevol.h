// How loud the receiver's raw sound goes onto the wire, the same file in every voice app. The wire and the speaker hear the same output of
// the radio chip: louder reads a weak wire better, quieter leaves less of the signal's own noise under the decoded voice. Keys 7 and 8,
// 1 to 9, kept in the app's own bytes. The level is REG_48: bits 4-9 the gain, bits 0-3 the DAC's gain. 5 is 0xB3B0, Sean's choice by
// ear; below it 3 dB a step off the gain, above it 4 more of the DAC's 15.
#ifndef WIREVOL_H
#define WIREVOL_H
#include "app/appdata.h"

#define WV_KEY 0x31565757u                               // "WWV1"
static uint8_t s_wv = 5u, s_wv_kept = 5u;

static const StorageFeature_t *wv_store(void)            // none on a system without it: the level then lasts until the app is left
{
	return (const StorageFeature_t *)SYS_Feature(SYS_FEATURE_STORE, 1);
}

static void wv_load(void)
{
	const StorageFeature_t *st = wv_store();
	uint8_t v;

	if (st && st->load(WV_KEY, &v, 1) == 1u && v - 1u < 9u)
		s_wv = s_wv_kept = v;
}

static void wv_save(void)                                // on leaving: a write holds the radio up, so not while it listens
{
	const StorageFeature_t *st = wv_store();

	if (st && s_wv != s_wv_kept && st->save(WV_KEY, &s_wv, 1) == 1u)
		s_wv_kept = s_wv;
}

static void wv_set(void)
{
	uint16_t r = (uint16_t)(s_wv > 5u ? 0xB3AFu + (s_wv - 5u) * 4u : 0xB3B0u - (5u - s_wv) * 0x60u);

	if (BK4819_ReadRegister(0x48) != r)
		BK4819_WriteRegister(0x48, r);
}

static bool wv_key(KEY_Code_t k, bool on)                // on: the app holds the receiver, so it is heard at once
{
	if (k != KEY_7 && k != KEY_8)
		return false;
	if (k == KEY_8 ? s_wv < 9u : s_wv > 1u)
		s_wv += k == KEY_8 ? 1u : 0xFFu;
	if (on)
		wv_set();
	return true;
}
#endif
