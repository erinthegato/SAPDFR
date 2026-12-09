/* scripts_patch.c -- make hard modifications to game scripts
 *
 * Copyright (C) 2021 Andy Nguyen
 *
 * This software may be modified and distributed under the terms
 * of the MIT license.  See the LICENSE file for details.
 */

#include <vitasdk.h>

#include <stdlib.h>
#include <string.h>

#include "dialog.h"
#include "config.h"

static char orig_opcode_00E1[6] = { 0xE1, 0x00, 0x04, 0x00, 0x04, 0x10 };
static char orig_opcode_80E1[6] = { 0xE1, 0x80, 0x04, 0x00, 0x04, 0x10 };

static char patch_0A90_nop[6] = { 0x90, 0x0A, 0x04, 0x40, 0x00, 0x00 };
static char patch_8A90_nop[6] = { 0x90, 0x8A, 0x04, 0x40, 0x00, 0x00 };

void patch_script(SceUID fd, char *orig, char *patch, size_t size, SceOff offset) {
  char *buf = malloc(size);
  sceIoPread(fd, buf, size, offset);
  if (memcmp(buf, orig, size) == 0)
    sceIoPwrite(fd, patch, size, offset);
  free(buf);
}

/* SAPDFR free-roam start: the INTRO mission (In the Beginning) body starts at
 * file offset 0x53C27 with "SET_VAR_INT $1632 1; DISPLAY_ZONE_NAMES 0".
 * Replace that with "fade in, reset camera, zone names on, RETURN", so the
 * mission ends straight away and its normal cleanup starts the rest of the
 * story (Big Smoke's marker, Grove Street, player control). */
static char orig_intro_body[15] = {
  0x04, 0x00, 0x02, 0x60, 0x06, 0x04, 0x01, // SET_VAR_INT $1632 1
  0xBA, 0x09, 0x04, 0x00,                   // DISPLAY_ZONE_NAMES 0
  0xD6, 0x00, 0x04, 0x00,                   // IF 0 (only used by the skipped body)
};
static char patch_intro_skip[15] = {
  0x6A, 0x01, 0x05, 0xF4, 0x01, 0x04, 0x01, // DO_FADE 500 1 (fade in)
  0xEB, 0x02,                               // RESTORE_CAMERA_JUMPCUT
  0xBA, 0x09, 0x04, 0x01,                   // DISPLAY_ZONE_NAMES 1
  0x51, 0x00,                               // RETURN -> mission cleanup runs
};

void patch_scripts(void) {
  // Fix ITB
  SceUID scm = sceIoOpen(SCRIPT_SCM_PATH, SCE_O_RDWR, 0);
  if (scm < 0)
    fatal_error("Error could not load script %s.", SCRIPT_SCM_PATH);
  patch_script(scm, orig_opcode_00E1, patch_0A90_nop, 6, 0x00066703);
  patch_script(scm, orig_opcode_00E1, patch_0A90_nop, 6, 0x0006675A);
  patch_script(scm, orig_intro_body, patch_intro_skip, 15, 0x00053C27);
  sceIoClose(scm);

  // Fix gym treadmill
  SceUID img = sceIoOpen(SCRIPT_IMG_PATH, SCE_O_RDWR, 0);
  if (img < 0)
    fatal_error("Error could not load script %s.", SCRIPT_IMG_PATH);
  patch_script(img, orig_opcode_00E1, patch_0A90_nop, 6, 0x0004C0FF);
  patch_script(img, orig_opcode_80E1, patch_8A90_nop, 6, 0x0004C131);
  sceIoClose(img);
}
