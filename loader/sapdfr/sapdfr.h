/* sapdfr.h -- SAPDFR police mod: the two functions the loader calls */

#ifndef __SAPDFR_H__
#define __SAPDFR_H__

void sapdfr_init(void);    // once, from patch_game() in main.c
void sapdfr_update(void);  // every frame, from ProcessEvents() in main.c

#endif
