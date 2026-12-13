#include "plugins.h"
#include "game.h"

#include <psp2/appmgr.h>
#include <psp2/kernel/threadmgr.h>
#include <psp2/power.h>
#include <psp2/types.h>

#include <stdio.h>
#include <string.h>

/* The app's param.sfo requests ATTRIBUTE2=12 (365 MiB main budget).  DMR can
 * lift the game budget to 381 MiB; ask for exactly the remaining headroom so
 * the request also works on a stock install (where it simply fails). */
#define DMR_MAX_MAIN_BYTES (381ull * 1024ull * 1024ull)
#define DMR_FALLBACK_GROW_BYTES (16ull * 1024ull * 1024ull)

/* CPU3 is the core stock firmware reserves for the system.  CapUnlocker
 * removes the kernel check that rejects this affinity mask for game
 * applications; without it the change below simply fails. */
#define CPU3_AFFINITY_MASK 0x80000

/* Not present in older VitaSDK headers, but exported by SceAppMgr.  DMR hooks
 * the kernel grow-budget call so this succeeds past the stock limit when the
 * player installed DMR.skprx.  Without DMR the call returns an error and the
 * app continues unchanged. */
extern int sceAppMgrGrowMemory(SceSize size, int killMiniApps);

static int st_cpu, st_bus, st_gpu, st_xbar;
static unsigned int st_grow_requested, st_grow_granted;

/* -1 = not attempted, 0 = refused, 1 = granted. */
static int st_cpu3_state = -1;

static unsigned int grow_main_memory(unsigned int *requested_out)
{
    if (requested_out) *requested_out = 0;
    SceAppMgrBudgetInfo info;
    memset(&info, 0, sizeof(info));
    info.size = sizeof(info);

    unsigned int total = 0;
    if (sceAppMgrGetBudgetInfo(&info) == 0)
        total = info.total_user_rw_mem;

    unsigned long long grow = DMR_FALLBACK_GROW_BYTES;
    if (total > 0) {
        if ((unsigned long long)total >= DMR_MAX_MAIN_BYTES)
            return 0;
        grow = DMR_MAX_MAIN_BYTES - (unsigned long long)total;
    }
    if (grow > 125ull * 1024ull * 1024ull)
        grow = 125ull * 1024ull * 1024ull;   /* DMR sample's documented test size */
    if (grow < 1024ull * 1024ull)
        return 0;
    if (requested_out) *requested_out = (unsigned int)grow;

    int rc = sceAppMgrGrowMemory((SceSize)grow, 0);
    if (rc < 0)
        return 0;
    return (unsigned int)grow;
}

int plugins_move_to_cpu3(SceUID thid)
{
    if (thid < 0)
        return 0;
    if (sceKernelChangeThreadCpuAffinityMask(thid, CPU3_AFFINITY_MASK) < 0) {
        st_cpu3_state = 0;
        return 0;
    }
    st_cpu3_state = 1;
    return 1;
}

/* PLUGINS.txt is maintained once, at the repository root, and packaged into
 * the VPK at sce_sys/PLUGINS.txt.  Copying the package file over the data
 * folder's copy keeps the in-game document identical to the README's source
 * instead of maintaining a second embedded copy in this translation unit. */
static void copy_plugins_readme(void)
{
    static const char *const roots[] = {
        "app0:/sce_sys/PLUGINS.txt",
        "ux0:app/UDONGCAVE/sce_sys/PLUGINS.txt"
    };
    FILE *src = NULL;
    for (int i = 0; i < 2 && !src; i++)
        src = fopen(roots[i], "rb");
    if (!src) return;
    const char *dst_path = UDONGE_DATA_DIR "/PLUGINS.txt";
    const char *tmp_path = UDONGE_DATA_DIR "/PLUGINS.txt.tmp";
    FILE *dst = fopen(tmp_path, "wb");
    if (!dst) { fclose(src); return; }
    char buf[4096];
    size_t n;
    int ok = 1;
    while ((n = fread(buf, 1, sizeof(buf), src)) > 0) {
        if (fwrite(buf, 1, n, dst) != n) { ok = 0; break; }
    }
    if (ferror(src)) ok = 0;
    fclose(src);
    if (fclose(dst) != 0) ok = 0;
    if (!ok) { remove(tmp_path); return; }
    if (rename(tmp_path, dst_path) != 0)
        remove(tmp_path);
}

static void write_plugin_status(void)
{
    FILE *f = fopen(UDONGE_DATA_DIR "/plugin-status.txt", "w");
    if (!f) return;
    const char *cpu3;
    if (st_cpu3_state == 1)
        cpu3 = "granted: BGM loader thread moved to CPU3 (CapUnlocker active)";
    else if (st_cpu3_state == 0)
        cpu3 = "not granted: CapUnlocker absent, or the system denied the mask "
               "(game stays on CPU0-CPU2)";
    else
        cpu3 = "not requested (BGM loader thread was not created)";
    fprintf(f,
            "Interspecies Cave - optional plugin status\n"
            "==========================================\n\n"
            "CPU:  requested up to 500 MHz (stock limit 444); running %d MHz%s\n"
            "BUS:  requested 222 MHz; running %d MHz\n"
            "GPU:  requested 222 MHz; running %d MHz\n"
            "XBAR: requested 166 MHz; running %d MHz\n"
            "Memory grow: requested %u MiB; granted %u MiB%s\n"
            "4th core: %s\n\n"
            "No plugin files are included with the game.  See PLUGINS.txt\n"
            "for installation instructions and links.\n",
            st_cpu, st_cpu >= 500 ? " (overclock request granted)" : "",
            st_bus, st_gpu, st_xbar,
            st_grow_requested / (1024u * 1024u),
            st_grow_granted / (1024u * 1024u),
            st_grow_granted ? " (grow request accepted)"
                            : " (not granted: DMR absent/unsupported, busy, or denied)",
            cpu3);
    fclose(f);
}

unsigned int plugins_apply(void)
{
    /* Start from the official maximum, then ask for the community 500 MHz
     * step.  Stock firmware rejects the second call and stays at 444; path_oc
     * (or a compatible overclock plugin) can grant it.  PSVshell profiles, if
     * the player saved one, override both requests at the kernel level. */
    scePowerSetArmClockFrequency(444);
    if (scePowerSetArmClockFrequency(500) < 0)
        scePowerSetArmClockFrequency(444);   /* reject must not lower baseline */
    scePowerSetBusClockFrequency(222);
    scePowerSetGpuClockFrequency(222);
    scePowerSetGpuXbarClockFrequency(166);

    st_cpu = scePowerGetArmClockFrequency();
    st_bus = scePowerGetBusClockFrequency();
    st_gpu = scePowerGetGpuClockFrequency();
    st_xbar = scePowerGetGpuXbarClockFrequency();

    st_grow_granted = grow_main_memory(&st_grow_requested);
    return st_grow_granted;
}

void plugins_report(int data_folder_ready)
{
    if (!data_folder_ready)
        return;
    copy_plugins_readme();
    write_plugin_status();
}
