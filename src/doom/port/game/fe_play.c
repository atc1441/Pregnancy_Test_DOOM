// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Artur Bieniek
//
// Play mode of the meter (resident, meter only). The game pad driver
// (controller/rc-n1/dmc_dji.c) runs in play mode only, on the meter build.
//
// The results loop that used to live here is gone with the menu entries that reached it: USB
// drive and Benchmark both called into the REPORT and USB overlays, which build.py does not
// compile in, so both ended in the loader's panic rather than in a screen.

#include "doomdef.h"
#include "doomstat.h"
#include "d_loop.h"
#include "d_main.h"
#include "g_game.h"
#include "i_video.h"
#include "m_menu.h"
#include "s_sound.h"

#include "dmc_dji.h"
#include "dmc_fw.h"
#include "fe.h"
#include "ovl.h"
#include "r_strip.h"

void D_Display(void);
extern boolean sendpause;

// D_DoomLoop in real time, with input and sound, from the title loop on. The tics go on from
// the gametic the demo passes left, the first frame sends the whole screen. A crash record
// says play mode, also after a boot straight into it.
static void fe_begin(void)
{
    res_cur_state = RS_PLAY;
    res_cur_demo = 0;
    dmc_render = 1;
    singletics = false;
    fe.exit_k = 0;
    M_Init();
    snd_volume(dmc_set.sound);
    showMessages = !dmc_set.msg_off;
    D_ResetTics();
    R_PaletteChanged();
    /* Vanilla intro: title, DEMO1, then the credits, until a key opens
       the menu. New Game from that menu starts the level. */
    D_StartTitle();
    if ((uintptr_t)__dmc_variant == 1)
        dji_start();
}


void ble_poll(void);
void gauge_poll(void);

void play(void)
{
    fe_begin();
    for (;;) {
        ble_poll();
        gauge_poll();
        I_StartFrame();
        TryRunTics();
        S_UpdateSounds(players[consoleplayer].mo);
        D_Display();
    }
}
