#ifndef QUIET_HORIZON_AUDIO_H
#define QUIET_HORIZON_AUDIO_H

/* Audio runs on its own EE thread; game/render code only sends small events. */
int audio_init(void);
void audio_set_world(int level, float x, float z, float daylight);
void audio_footstep(int surface);
void audio_shutdown(void);

enum {
    AUDIO_SURFACE_GRASS = 0,
    AUDIO_SURFACE_DIRT = 1,
    AUDIO_SURFACE_STONE = 2
};

#endif
