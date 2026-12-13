#include "game.h"
#include "gfx.h"
#include "audio.h"
#include "input.h"
#include "pack.h"
#include "plugins.h"

#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/clib.h>
#include <psp2/kernel/threadmgr.h>
#include <psp2/power.h>
#include <psp2/io/fcntl.h>
#include <psp2/io/stat.h>
#include <psp2/display.h>
#include <psp2/rtc.h>

#include <stdio.h>
#include <string.h>

/* VitaSDK's newlib heap defaults to 32 MB.  The title and boss BGM tracks are
 * 23-24 MB each, and the stage/UI packs are allocated from the same heap, so
 * the stock heap can reject a BGM allocation (silent music) or a SE buffer.
 * 96 MB still leaves room for the largest track plus a 9 MB stage pack and
 * the PNG decode scratch buffers.  The 32 MB removed from the old 128 MB
 * heap goes to vitaGL's texture pool: Stage 1 needs 27.5 MiB of native enemy
 * banks, and Stage 3 needs its 4.5 MiB lean e13 movement bank after the
 * 68 MiB stage upload.  The total app request stays at 380 MiB
 * (96 + 4 + 224 + 32 + 16 + 8), inside the 381 MiB budget requested by
 * ATTRIBUTE2=12. */
#ifndef UDONGE_HEAP_MIB
#define UDONGE_HEAP_MIB 96
#endif
unsigned int _newlib_heap_size_user __attribute__((used)) =
    (unsigned int)UDONGE_HEAP_MIB * 1024u * 1024u;

/* The PC build runs its gameplay in Unity's fixed 50 Hz physics step and the
 * port's mechanics mirror per-frame counters (jump hold 10 frames, web 180
 * frames, crouch drop 10 frames).  Feeding game_update the wall-clock delta
 * made those last longer at 30 fps and shorter at 60.  Advance the simulation
 * in fixed 1/60 steps instead; rendering still follows the display. */
#define FIXED_STEP (1.0f / 60.0f)

static void input_consume_edges(Input *in)
{
    in->jump_pressed = 0;
    in->fire_pressed = 0;
    in->attack_pressed = 0;
    in->submit_pressed = 0;
    in->square_pressed = 0;
    in->triangle_pressed = 0;
    in->menu_pressed = 0;
    in->back_pressed = 0;
    in->shoulder_l_pressed = 0;
    in->shoulder_r_pressed = 0;
}

static int file_exists(const char *path)
{
    SceUID fd = sceIoOpen(path, SCE_O_RDONLY, 0);
    if (fd < 0) return 0;
    sceIoClose(fd);
    return 1;
}

static int dir_exists(const char *path)
{
    SceIoStat st;
    return sceIoGetstat(path, &st) == 0 && SCE_S_ISDIR(st.st_mode);
}

static int write_text(const char *path, const char *text)
{
    FILE *f = fopen(path, "w");
    if (!f) return 0;
    if (fputs(text, f) < 0) { fclose(f); return 0; }
    return fclose(f) == 0;
}

static int prepare_data_folder(void)
{
    sceIoMkdir("ux0:data", 0777);
    sceIoMkdir(UDONGE_DATA_DIR, 0777);
    if (!dir_exists(UDONGE_DATA_DIR)) return 0;
    if (!file_exists(UDONGE_DATA_DIR "/README-FIRST.txt")) {
        write_text(UDONGE_DATA_DIR "/README-FIRST.txt",
            "Interspecies Cave - PS Vita data folder\n"
            "=======================================\n\n"
            "This port does not include any game data. You must build it from\n"
            "your own Steam copy of 'Udonge in Interspecies Cave'.\n\n"
            "On your PC:\n"
            "  1. Install Python 3 and run:\n"
            "       pip install -r tools/requirements.txt\n"
            "  2. Convert your game (the --raw build keeps every authored\n"
            "     stage pixel):\n"
            "       python tools/udonge_pack.py --game \"<path to UdonGame>\" "
            "--out \"Interspecies Cave\" --raw\n"
            "  3. Copy the generated 'Interspecies Cave' folder here, so that\n"
            "     manifest.json is directly inside this folder.  Do not copy\n"
            "     UdonGame_Data itself; the Vita cannot read it directly.\n\n"
            "Optional performance plugins (not included; install them yourself):\n"
            "  see PLUGINS.txt in this folder.  The game runs fine without them.\n\n"
            "Expected layout (manifest.json must be at this level):\n"
            "  ux0:/data/Interspecies Cave/manifest.json\n"
            "  ux0:/data/Interspecies Cave/stats.dat\n"
            "  ux0:/data/Interspecies Cave/ui/*.png\n"
            "  ux0:/data/Interspecies Cave/actors.udp\n"
            "  ux0:/data/Interspecies Cave/e12_stage.udp\n"
            "  ux0:/data/Interspecies Cave/e13_stage.udp\n"
            "  ux0:/data/Interspecies Cave/e14_stage.udp\n"
            "  ux0:/data/Interspecies Cave/stage2_shot.udp\n"
            "  ux0:/data/Interspecies Cave/e9_ball.udp\n"
            "  ux0:/data/Interspecies Cave/gallery/pl.udp\n"
            "  ux0:/data/Interspecies Cave/gallery/e*.udp\n"
            "  ux0:/data/Interspecies Cave/h/*.udp\n"
            "  ux0:/data/Interspecies Cave/hg/*.udp\n"
            "  ux0:/data/Interspecies Cave/story/*\n"
            "  ux0:/data/Interspecies Cave/audio/bgm/0_Title.wav\n"
            "  ux0:/data/Interspecies Cave/audio/se/*.wav\n"
            "  ux0:/data/Interspecies Cave/stages/stage1.udp ...\n\n"
            "Then start the game again.\n");
    }
    return 1;
}

int main(void)
{
    int folder_ok = prepare_data_folder();
    /* This asks for the highest clocks and, when the optional DMR plugin is
     * installed, grows the app's main-memory budget.  Stock firmware ignores
     * the 500 MHz step and the grow request; no plugin is bundled or loaded
     * by the game itself.  See PLUGINS.txt in the data folder. */
    unsigned int extra_ram = plugins_apply();
    int have_data = file_exists(UDONGE_DATA_DIR "/manifest.json");

    input_init();
    if (!gfx_init(extra_ram)) {
        sceKernelExitProcess(1);
        return 1;
    }
    audio_init();
    /* Written after the audio thread exists so the report can say whether
     * CapUnlocker granted CPU3. */
    plugins_report(folder_ok);
    game_init();

    if (!have_data) {
        game_set_no_data(folder_ok);
        audio_stop_bgm();
    }
    /* One overwritten diagnostics file, so a hardware launch can be compared
     * with the same launch in Vita3K. */
    game_log_boot(have_data, folder_ok);

    uint64_t last = sceKernelGetProcessTimeWide();
    uint64_t prev_end = last;
    float acc = 0.0f;
    while (!game_wants_exit()) {
        uint64_t now = sceKernelGetProcessTimeWide();
        /* Clamped below so a hitch cannot fast-forward the simulation. */
        float dt = (float)(now - last) / 1000000.0f;
        last = now;
        /* Some emulators return a constant process clock; do not freeze the game. */
        if (!(dt > 0.0f)) dt = FIXED_STEP;
        if (dt > 0.25f) dt = 0.25f;

        Input in;
        input_poll(&in);
        if (game_uses_wall_clock()) {
            /* Gallery playback must follow real time even through a long
             * render hitch; its timelines are not gameplay counters. */
            game_update(&in, dt);
            acc = 0.0f;
        } else {
            acc += dt;
            int steps = 0;
            while (acc >= FIXED_STEP - 0.0005f && steps < 4) {
                Input step_in = in;
                /* Only the first sub-step sees a button edge; held buttons
                 * stay held so jump-hold and movement continue correctly. */
                if (steps > 0) input_consume_edges(&step_in);
                game_update(&step_in, FIXED_STEP);
                acc -= FIXED_STEP;
                steps++;
            }
            if (steps == 0 && (in.jump_pressed || in.fire_pressed ||
                               in.attack_pressed || in.submit_pressed ||
                               in.menu_pressed || in.back_pressed ||
                               in.square_pressed || in.triangle_pressed ||
                               in.shoulder_l_pressed ||
                               in.shoulder_r_pressed)) {
                /* A short frame must not swallow an edge. */
                game_update(&in, FIXED_STEP);
                acc = 0.0f;
            }
            /* A long gameplay hitch pauses rather than fast-forwarding. */
            if (acc > FIXED_STEP * 4.0f) acc = FIXED_STEP * 4.0f;
        }
        game_draw();

        /* Hard 60 Hz cap.  vitaGL's vblank wait is not honoured by every
         * Vita3K build; without this the menu loop presented hundreds of
         * times a second and looked like a hyperactive flashing screen. */
        uint64_t frame_end = sceKernelGetProcessTimeWide();
        uint64_t frame_us = frame_end - now;
        /* Preview builds log the frame-time distribution (update+draw work and
         * the real frame interval) so stutter can be measured on the device.
         * The interval is this frame's own period (its end minus the previous
         * frame's end), so work and interval describe the same frame. */
        game_perf_sample((float)frame_us / 1000.0f,
                         (float)(frame_end - prev_end) / 1000.0f);
        prev_end = frame_end;
        uint64_t spent = sceKernelGetProcessTimeWide() - now;
        if (spent < 16667u) {
            /* Buffered preview log lines go out here, in the idle time this
             * frame would sleep through anyway, so the logger never costs a
             * frame.  The remaining delay is recomputed afterwards. */
            game_log_service((int)(16667u - spent));
            spent = sceKernelGetProcessTimeWide() - now;
            if (spent < 16667u) sceKernelDelayThread(16667u - spent);
        }
    }

    /* Preview builds buffer their log lines in RAM while a stage plays (card
     * writes inside the frame loop were themselves a 10 ms hitch); write them
     * out now that no frame is being measured. */
    game_log_flush();
    audio_shutdown();
    gfx_shutdown();
    sceKernelExitProcess(0);
    return 0;
}
