#ifndef UDONGE_PLUGINS_H
#define UDONGE_PLUGINS_H

#include <psp2/types.h>

/* Optional, player-installed PS Vita plugins.
 *
 * Nothing in this project packages, loads or requires a plugin.  These calls
 * are requests that stock firmware is free to reject; when a compatible
 * plugin is installed it can grant them.  See PLUGINS.txt in the data folder
 * and the README for the supported options.
 *
 * plugins_apply() asks for the clocks and, when the optional DMR plugin is
 * present, grows the app's main-memory budget.  It returns the number of extra
 * bytes actually granted (0 when DMR is absent), so the renderer can put them
 * to use.  Call it once, before gfx_init().
 *
 * plugins_move_to_cpu3() is called by the audio code after the BGM loader
 * thread exists.  It returns 1 when the affinity mask was accepted (CapUnlocker
 * installed) and 0 otherwise; failure leaves the thread on the user cores.
 *
 * plugins_report() writes PLUGINS.txt and plugin-status.txt, including the
 * memory grow and 4th-core results, so it must run after the audio thread has
 * been created and after plugins_apply(). */
unsigned int plugins_apply(void);
int plugins_move_to_cpu3(SceUID thid);
void plugins_report(int data_folder_ready);

#endif
