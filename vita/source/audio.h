#ifndef UDONGE_AUDIO_H
#define UDONGE_AUDIO_H

int  audio_init(void);
void audio_shutdown(void);
void audio_preload_bgm(const char *name);
void audio_play_bgm(const char *name);
/* PC StageClear WinBgm is a one-shot ME, not the looping BGM stream. */
void audio_play_bgm_once(const char *name);
void audio_fade_bgm(float seconds);
void audio_restart_bgm(const char *name);
void audio_stop_bgm(void);
void audio_play_se(const char *name);
/* Decode these SEs now (loading screen) so their first play is a RAM read. */
void audio_preload_se(const char *const *names, int count);
/* Decode every WAV in the SE folder so no gameplay frame ever pays for one. */
void audio_preload_se_all(void);
/* Frame-time attribution counters: SE lookups, WAV decodes and decode time. */
void audio_se_stats(int *calls, int *decodes, double *ms);
void audio_set_bgm_volume(int volume);   /* 0..10 */
void audio_set_se_volume(int volume);    /* 0..10 */

#endif
