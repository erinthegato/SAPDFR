/* ui.h -- SAPDFR: on-screen text, buttons, and the MDT overlay state */

#ifndef __SAPDFR_UI_H__
#define __SAPDFR_UI_H__

#include <psp2/ctrl.h>

#ifdef __cplusplus
extern "C" {
#endif

void ui_init(void);

/* Text shown by the game itself. Colour codes work inside the text:
 *   ~r~ red   ~g~ green   ~b~ blue   ~y~ yellow   ~w~ white   ~n~ new line */
void ui_subtitle(int ms, const char *fmt, ...);   // bottom of the screen
void ui_help(const char *fmt, ...);               // help box, top left

/* Buttons (read once per frame by ui_read_buttons) */
void ui_read_buttons(void);
int ui_pressed(unsigned int button);   // went down this frame
int ui_held(unsigned int button);      // is down right now
int ui_menu_combo_pressed(void);       // SELECT + R1
int ui_tab_tapped(void);               // the little "MDT" tab was tapped

/* ---------- The MDT overlay ----------
 * sapdfr.c fills in this "model" every frame while the overlay is open, and
 * mdt_overlay.cpp draws it on top of the game. When a button is tapped the
 * overlay stores its id; sapdfr.c picks it up with mdt_take_action(). */

#define MDT_MAX_BUTTONS 14
#define MDT_TEXT 900

enum { BTN_NORMAL, BTN_PRIMARY, BTN_DANGER, BTN_DISABLED };
enum { TAB_ACTIONS, TAB_CALLOUT, TAB_BACKUP, TAB_RECORDS, TAB_SHIFT, TAB_COUNT };

typedef struct {
  int id;
  int style;
  char label[48];
} MdtButton;

typedef struct {
  char text[MDT_TEXT];          // colour codes allowed
  MdtButton buttons[MDT_MAX_BUTTONS];
  int num_buttons;
} MdtTab;

typedef struct {
  int open;                     // overlay is showing
  int show_tab_handle;          // show the small "MDT" pull-up tab
  int tab;                      // which tab is selected
  char header[96];              // e.g. "1-ADAM-12  |  ON DUTY  |  Los Santos"
  MdtTab tabs[TAB_COUNT];
  int pending_action;           // set by the overlay when a button is tapped
  int alert;                    // 1 = flash the Callout tab
} MdtModel;

extern MdtModel mdt;

/* The game draws on its own "RenderQueue" thread, while SAPDFR's logic runs
 * on the game thread. Both touch `mdt`, so every access goes through this lock. */
void mdt_lock(void);
void mdt_unlock(void);

void mdt_open(void);
void mdt_close(void);
int mdt_take_action(void);
void mdt_tab_begin(int tab);
void mdt_text(int tab, const char *fmt, ...);
void mdt_button(int tab, int id, int style, const char *fmt, ...);

/* Called from jni_patch.c */
int sapdfr_blocks_game_input(void);       // 1 = the game must not see any input
unsigned int sapdfr_blocked_buttons(void); // buttons to hide from the game
int sapdfr_touch_on_tab(int x, int y);     // touch (screen pixels) is on the MDT tab
void mdt_overlay_render(void);             // old imgui overlay (mdt_overlay.cpp), no longer called

/* The MDT drawn with the game's own HUD functions (mdt_draw.c) */
void mdt_draw_init(void);                 // find the game's drawing functions
void mdt_draw_frame(void);                // called from the game's 2D drawing step
void mdt_ui_input(void);                  // taps and D-pad, game thread, mdt lock held

#ifdef __cplusplus
}
#endif

#endif
