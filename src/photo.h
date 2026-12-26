#ifndef QUIET_HORIZON_PHOTO_H
#define QUIET_HORIZON_PHOTO_H

#include <gsKit.h>

/* Capture the currently active gsKit framebuffer and store a 320x224 TGA
   thumbnail in Memory Card slot 0, under /BESLES-00000QH/PHOTOxx.TGA. */
int photo_capture_to_mc(GSGLOBAL *gs, int slot);

/* Load a saved TGA into a reusable GS texture and draw it in the album viewer. */
int photo_album_load(GSGLOBAL *gs, int slot);
void photo_album_draw(GSGLOBAL *gs);

#endif
