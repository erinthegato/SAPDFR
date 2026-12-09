/* ui.c -- SAPDFR: on-screen text, buttons, and the MDT overlay state
 *
 * Text is shown with the game's own functions:
 *   CHud::SetHelpMessage       -> the help box (top left)
 *   CMessages::AddMessageJumpQ -> subtitles (bottom of the screen)
 * The game stores text as 16-bit characters, so we convert normal text.
 *
 * The MDT overlay itself is drawn by mdt_overlay.cpp.
 */

#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <psp2/touch.h>
#include <pthread.h>
#include <psp2/kernel/processmgr.h>

#include "../main.h"
#include "game.h"
#include "ui.h"
#include "log.h"

#define HELP_MAX_CHARS 380
#define SUBTITLE_SLOTS 8

// The small pull-up tab at the bottom middle of the screen (960x544 pixels)
#define TAB_X 420
#define TAB_Y 510
#define TAB_W 120
#define TAB_H 34

MdtModel mdt;
static pthread_mutex_t mdt_mutex = PTHREAD_MUTEX_INITIALIZER;

void mdt_lock(void) {
  pthread_mutex_lock(&mdt_mutex);
}

void mdt_unlock(void) {
  pthread_mutex_unlock(&mdt_mutex);
}

static void (*CHud__SetHelpMessage)(const char *key, uint16_t *text, int quick, int permanent, int add_to_brief, unsigned int unk);
static void (*CMessages__AddMessageJumpQ)(const char *key, uint16_t *text, unsigned int time, uint16_t flag, int previous_brief);

void ui_init(void) {
  CHud__SetHelpMessage = (void *)so_symbol(&gtasa_mod, "_ZN4CHud14SetHelpMessageEPKcPtbbbj");
  CMessages__AddMessageJumpQ = (void *)so_symbol(&gtasa_mod, "_ZN9CMessages15AddMessageJumpQEPKcPtjtb");
  memset(&mdt, 0, sizeof(mdt));
}

static void to_game_text(uint16_t *out, const char *in, int max) {
  int i = 0;
  for (; in[i] && i < max - 1; i++)
    out[i] = (uint8_t)in[i];
  out[i] = 0;
}

/* ---------- subtitles ---------- */

// The game keeps a pointer to subtitle text, so each one needs its own buffer.
static uint16_t subtitle_text[SUBTITLE_SLOTS][256];
static int subtitle_next = 0;

void ui_subtitle(int ms, const char *fmt, ...) {
  char buf[256];
  va_list args;
  va_start(args, fmt);
  vsnprintf(buf, sizeof(buf), fmt, args);
  va_end(args);

  uint16_t *slot = subtitle_text[subtitle_next];
  subtitle_next = (subtitle_next + 1) % SUBTITLE_SLOTS;
  to_game_text(slot, buf, 256);
  CMessages__AddMessageJumpQ(NULL, slot, ms, 0, 0);
}

/* ---------- help box (short tips) ---------- */

static uint16_t help_text[HELP_MAX_CHARS + 1];

void ui_help(const char *fmt, ...) {
  char buf[HELP_MAX_CHARS + 1];
  va_list args;
  va_start(args, fmt);
  vsnprintf(buf, sizeof(buf), fmt, args);
  va_end(args);
  to_game_text(help_text, buf, HELP_MAX_CHARS + 1);
  CHud__SetHelpMessage(NULL, NULL, 0, 0, 0, 0);       // clear the old tip
  CHud__SetHelpMessage(NULL, help_text, 1, 0, 0, 0);  // the game copies the text
}

/* ---------- buttons and touch ---------- */

static unsigned int buttons_now = 0;
static unsigned int buttons_before = 0;
static int tab_touched_now = 0;
static int tab_touched_before = 0;
static uint64_t overlay_closed_us = 0;  // real time the MDT last closed, 0 = never

static uint64_t now_us(void) {
  return sceKernelGetProcessTimeWide();
}

int sapdfr_touch_on_tab(int x, int y) {
  if (!mdt.show_tab_handle || mdt.open)
    return 0;
  return x >= TAB_X && x < TAB_X + TAB_W && y >= TAB_Y && y < TAB_Y + TAB_H;
}

void ui_read_buttons(void) {
  SceCtrlData pad;
  buttons_before = buttons_now;
  if (sceCtrlPeekBufferPositiveExt2(0, &pad, 1) >= 0)
    buttons_now = pad.buttons;

  tab_touched_before = tab_touched_now;
  tab_touched_now = 0;
  SceTouchData touch;
  if (sceTouchPeek(SCE_TOUCH_PORT_FRONT, &touch, 1) >= 0) {
    for (int i = 0; i < touch.reportNum; i++) {
      // The front panel reports 1920x1088; the screen is 960x544.
      int x = touch.report[i].x / 2;
      int y = touch.report[i].y / 2;
      if (sapdfr_touch_on_tab(x, y))
        tab_touched_now = 1;
    }
  }
}

int ui_pressed(unsigned int button) {
  return (buttons_now & button) && !(buttons_before & button);
}

int ui_held(unsigned int button) {
  return (buttons_now & button) != 0;
}

int ui_menu_combo_pressed(void) {
  int both_now = (buttons_now & SCE_CTRL_SELECT) && (buttons_now & SCE_CTRL_R1);
  int both_before = (buttons_before & SCE_CTRL_SELECT) && (buttons_before & SCE_CTRL_R1);
  if ((buttons_now & SCE_CTRL_SELECT) && !(buttons_before & SCE_CTRL_SELECT))
    sapdfr_log("SELECT pressed, buttons=%08X", buttons_now);
  if (both_now && !both_before)
    sapdfr_log("SELECT+R1 combo");
  return both_now && !both_before;
}

int ui_tab_tapped(void) {
  return tab_touched_now && !tab_touched_before;
}

int sapdfr_blocks_game_input(void) {
  // While the MDT is open (and for a moment after closing it, so the button
  // you closed it with does not also fire in the game), the game sees nothing.
  if (mdt.open)
    return 1;
  // Real time, not the game clock: the game clock sits near 0 on the main
  // menu, which made this block all input there.
  if (overlay_closed_us != 0 && now_us() - overlay_closed_us < 300000)
    return 1;
  return 0;
}

unsigned int sapdfr_blocked_buttons(void) {
  // SELECT + R1 toggles the MDT, so the game should not react to that combo.
  if ((buttons_now & SCE_CTRL_SELECT) && (buttons_now & SCE_CTRL_R1))
    return SCE_CTRL_SELECT | SCE_CTRL_R1;
  return 0;
}

/* ---------- MDT model helpers ---------- */

void mdt_open(void) {
  if (!mdt.open) {
    sapdfr_log("MDT open");
    mdt.open = 1;
    mdt.pending_action = 0;
    if (mdt.alert)
      mdt.tab = TAB_CALLOUT;  // a new call is waiting
  }
}

void mdt_close(void) {
  if (mdt.open) {
    sapdfr_log("MDT close");
    mdt.open = 0;
    overlay_closed_us = now_us();
  }
}

int mdt_take_action(void) {
  int a = mdt.pending_action;
  mdt.pending_action = 0;
  return a;
}

void mdt_tab_begin(int tab) {
  mdt.tabs[tab].text[0] = 0;
  mdt.tabs[tab].num_buttons = 0;
}

void mdt_text(int tab, const char *fmt, ...) {
  MdtTab *t = &mdt.tabs[tab];
  int len = strlen(t->text);
  if (len >= MDT_TEXT - 1)
    return;
  va_list args;
  va_start(args, fmt);
  vsnprintf(t->text + len, MDT_TEXT - len, fmt, args);
  va_end(args);
}

void mdt_button(int tab, int id, int style, const char *fmt, ...) {
  MdtTab *t = &mdt.tabs[tab];
  if (t->num_buttons >= MDT_MAX_BUTTONS)
    return;
  MdtButton *b = &t->buttons[t->num_buttons++];
  b->id = id;
  b->style = style;
  va_list args;
  va_start(args, fmt);
  vsnprintf(b->label, sizeof(b->label), fmt, args);
  va_end(args);
}
