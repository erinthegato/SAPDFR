/* mdt_draw.c -- SAPDFR: the Mobile Data Terminal (police tablet), drawn by the game
 *
 * Earlier versions drew the MDT straight onto the screen with imgui and
 * vitaGL, right before each frame was shown. On the Vita nothing of it ever
 * became visible, and that code was the main suspect for a crash inside
 * vitaGL. So now the MDT is drawn the same way the game draws its own HUD:
 *
 *   CSprite2d::DrawRect  -> the coloured boxes
 *   CFont::PrintString   -> the text (the game's ~r~ ~g~ ~n~ codes just work)
 *
 * We hook the game's 2D drawing step (Render2dStuff, or CHud::Draw if that
 * isn't reachable) and draw the MDT right after the HUD, so it sits on top.
 *
 * Taps and the D-pad are handled on the game thread in mdt_ui_input(), using
 * the same layout as the drawing, so what you see is what you tap.
 *
 * All positions below are in 960x544 screen pixels (the touch screen reports
 * the same space once halved) and scaled if the game runs at another size.
 */

#include <string.h>
#include <stdint.h>
#include <psp2/ctrl.h>
#include <psp2/touch.h>

#include "../main.h"
#include "../config.h"
#include "ui.h"
#include "log.h"

typedef struct { float x1, y1, x2, y2; } GameRect;   // CRect's memory layout
typedef struct { uint8_t r, g, b, a; } GameRGBA;      // CRGBA

static void (*CSprite2d__DrawRect)(const GameRect *rect, const GameRGBA *col);
static void (*CFont__PrintString)(float x, float y, uint16_t *text);
static void (*CFont__SetScale2)(float x, float y);
static void (*CFont__SetScale1)(float y);
// CRGBA has a copy constructor, so the game takes it by reference: pass a
// pointer, not the packed colour value (passing the value crashed the game).
static void (*CFont__SetColor)(const GameRGBA *col);
static void (*CFont__SetFontStyle)(uint8_t style);
static void (*CFont__SetOrientation)(uint8_t align);
static void (*CFont__SetJustify)(uint8_t on);
static void (*CFont__SetProportional)(uint8_t on);
static void (*CFont__SetBackground)(uint8_t on, uint8_t only_text);
static void (*CFont__SetWrapx)(float x);
static void (*CFont__SetDropShadowPosition)(int8_t pos);
static void (*CFont__SetEdge)(int8_t size);
static void (*CFont__DrawFonts)(void);
static void (*CFont__RenderFontBuffer)(void);

static int can_draw = 0;

#define FONT_SUBTITLES 1
#define ALIGN_LEFT 1

void mdt_draw_init(void) {
  CSprite2d__DrawRect = (void *)so_symbol(&gtasa_mod, "_ZN9CSprite2d8DrawRectERK5CRectRK5CRGBA");
  CFont__PrintString = (void *)so_symbol(&gtasa_mod, "_ZN5CFont11PrintStringEffPt");
  CFont__SetScale2 = (void *)so_symbol(&gtasa_mod, "_ZN5CFont8SetScaleEff");
  CFont__SetScale1 = (void *)so_symbol(&gtasa_mod, "_ZN5CFont8SetScaleEf");
  CFont__SetColor = (void *)so_symbol(&gtasa_mod, "_ZN5CFont8SetColorE5CRGBA");
  CFont__SetFontStyle = (void *)so_symbol(&gtasa_mod, "_ZN5CFont12SetFontStyleEh");
  CFont__SetOrientation = (void *)so_symbol(&gtasa_mod, "_ZN5CFont14SetOrientationEh");
  CFont__SetJustify = (void *)so_symbol(&gtasa_mod, "_ZN5CFont10SetJustifyEh");
  CFont__SetProportional = (void *)so_symbol(&gtasa_mod, "_ZN5CFont15SetProportionalEh");
  CFont__SetBackground = (void *)so_symbol(&gtasa_mod, "_ZN5CFont13SetBackgroundEhh");
  CFont__SetWrapx = (void *)so_symbol(&gtasa_mod, "_ZN5CFont8SetWrapxEf");
  CFont__SetDropShadowPosition = (void *)so_symbol(&gtasa_mod, "_ZN5CFont21SetDropShadowPositionEa");
  CFont__SetEdge = (void *)so_symbol(&gtasa_mod, "_ZN5CFont7SetEdgeEa");
  CFont__DrawFonts = (void *)so_symbol(&gtasa_mod, "_ZN5CFont9DrawFontsEv");
  CFont__RenderFontBuffer = (void *)so_symbol(&gtasa_mod, "_ZN5CFont16RenderFontBufferEv");

  sapdfr_log("mdt draw symbols: rect=%p print=%p scale2=%p scale1=%p color=%p style=%p orient=%p "
             "justify=%p prop=%p bg=%p wrap=%p shadow=%p edge=%p drawfonts=%p renderbuf=%p",
             CSprite2d__DrawRect, CFont__PrintString, CFont__SetScale2, CFont__SetScale1, CFont__SetColor,
             CFont__SetFontStyle, CFont__SetOrientation, CFont__SetJustify, CFont__SetProportional,
             CFont__SetBackground, CFont__SetWrapx, CFont__SetDropShadowPosition, CFont__SetEdge,
             CFont__DrawFonts, CFont__RenderFontBuffer);

  // Boxes and text are the minimum; everything else is optional.
  can_draw = CSprite2d__DrawRect && CFont__PrintString && CFont__SetColor &&
             (CFont__SetScale2 || CFont__SetScale1) && (CFont__DrawFonts || CFont__RenderFontBuffer);
  if (!can_draw)
    sapdfr_log("mdt draw: a needed game function is missing, the MDT can't be drawn");
}

/* ---------- layout (960x544 pixels) ---------- */

#define TAB_X 420
#define TAB_Y 510
#define TAB_W 120
#define TAB_H 34

#define PANEL_W 902.0f
#define PANEL_H 468.0f
#define PANEL_X 29.0f
#define HEADER_H 40.0f
#define LEFT_W 170.0f
#define TAB_BTN_H 52.0f
#define CLOSE_H 44.0f
#define GAP 8.0f
#define BTN_H 44.0f

typedef struct { float x1, y1, x2, y2; } Box;

typedef struct {
  Box panel, header, tabs[TAB_COUNT], close, content, buttons[MDT_MAX_BUTTONS];
  float text_bottom;  // content text must stay above this line
} Layout;

static float slide = 0.0f;   // 0 = hidden, 1 = fully open (main thread only)
static int focus = 0;        // D-pad focus: index of a button in the current tab
static int focus_tab = -1;

static void make_layout(Layout *l, const MdtModel *m, float slide_pos) {
  float eased = 1.0f - (1.0f - slide_pos) * (1.0f - slide_pos);
  float top = 544.0f - 6.0f - PANEL_H * eased;
  l->panel = (Box){ PANEL_X, top, PANEL_X + PANEL_W, top + PANEL_H };
  l->header = (Box){ PANEL_X, top, PANEL_X + PANEL_W, top + HEADER_H };

  float y = top + HEADER_H + GAP;
  float lx = PANEL_X + GAP;
  for (int i = 0; i < TAB_COUNT; i++) {
    l->tabs[i] = (Box){ lx, y, lx + LEFT_W - GAP, y + TAB_BTN_H };
    y += TAB_BTN_H + GAP;
  }
  l->close = (Box){ lx, y, lx + LEFT_W - GAP, y + CLOSE_H };

  float cx = PANEL_X + LEFT_W + GAP;
  l->content = (Box){ cx, top + HEADER_H + GAP, PANEL_X + PANEL_W - GAP, top + PANEL_H - GAP };

  // Buttons sit in rows of two at the bottom of the content area.
  const MdtTab *t = &m->tabs[m->tab];
  int n = t->num_buttons;
  int rows = (n + 1) / 2;
  float bw = (l->content.x2 - l->content.x1 - 3 * GAP) * 0.5f;
  float by = l->content.y2 - GAP - rows * (BTN_H + GAP) + GAP;
  for (int i = 0; i < n; i++) {
    float bx = l->content.x1 + GAP + (i % 2) * (bw + GAP);
    float row_y = by + (i / 2) * (BTN_H + GAP);
    l->buttons[i] = (Box){ bx, row_y, bx + bw, row_y + BTN_H };
  }
  l->text_bottom = n > 0 ? by - GAP : l->content.y2;
}

static int inside(const Box *b, int x, int y) {
  return x >= b->x1 && x < b->x2 && y >= b->y1 && y < b->y2;
}

/* ---------- input (game thread, mdt lock held) ---------- */

static int touching_before = 0;

void mdt_ui_input(void) {
  SceTouchData touch;
  int touching = 0, tx = 0, ty = 0;
  if (sceTouchPeek(SCE_TOUCH_PORT_FRONT, &touch, 1) >= 0 && touch.reportNum > 0) {
    touching = 1;
    tx = touch.report[0].x / 2;   // the panel reports 1920x1088
    ty = touch.report[0].y / 2;
  }
  int tapped = touching && !touching_before;
  touching_before = touching;

  if (!mdt.open || slide < 1.0f)
    return;

  if (focus_tab != mdt.tab) {
    focus_tab = mdt.tab;
    focus = 0;
  }
  MdtTab *t = &mdt.tabs[mdt.tab];
  if (focus >= t->num_buttons)
    focus = t->num_buttons > 0 ? t->num_buttons - 1 : 0;

  Layout l;
  make_layout(&l, &mdt, 1.0f);

  if (tapped) {
    for (int i = 0; i < TAB_COUNT; i++) {
      if (inside(&l.tabs[i], tx, ty)) {
        mdt.tab = i;
        return;
      }
    }
    if (inside(&l.close, tx, ty)) {
      mdt_close();
      return;
    }
    for (int i = 0; i < t->num_buttons; i++) {
      if (inside(&l.buttons[i], tx, ty)) {
        focus = i;
        if (t->buttons[i].style != BTN_DISABLED)
          mdt.pending_action = t->buttons[i].id;
        return;
      }
    }
  }

  // D-pad: left/right change tab, up/down move between buttons, Cross presses.
  if (ui_pressed(SCE_CTRL_LEFT))
    mdt.tab = (mdt.tab + TAB_COUNT - 1) % TAB_COUNT;
  else if (ui_pressed(SCE_CTRL_RIGHT))
    mdt.tab = (mdt.tab + 1) % TAB_COUNT;
  else if (t->num_buttons > 0) {
    if (ui_pressed(SCE_CTRL_DOWN))
      focus = (focus + 1) % t->num_buttons;
    else if (ui_pressed(SCE_CTRL_UP))
      focus = (focus + t->num_buttons - 1) % t->num_buttons;
    else if (ui_pressed(SCE_CTRL_CROSS) && t->buttons[focus].style != BTN_DISABLED)
      mdt.pending_action = t->buttons[focus].id;
  }
}

/* ---------- drawing (game's 2D step, main thread) ---------- */

static float sx_ = 1.0f, sy_ = 1.0f;

static GameRGBA rgba(int r, int g, int b, int a) {
  GameRGBA c = { (uint8_t)r, (uint8_t)g, (uint8_t)b, (uint8_t)a };
  return c;
}

static void box(const Box *b, GameRGBA c) {
  GameRect r = { b->x1 * sx_, b->y1 * sy_, b->x2 * sx_, b->y2 * sy_ };
  CSprite2d__DrawRect(&r, &c);
}

static void box_outline(const Box *b, float w, GameRGBA c) {
  Box o = { b->x1 - w, b->y1 - w, b->x2 + w, b->y2 + w };
  box(&o, c);
}

static uint16_t game_text[MDT_TEXT + 1];

// The game's font only has some characters. Anything else (for example '|',
// '^' or '~', which the game treats as a colour code) can crash
// CFont::PrintString, so swap those for something safe.
static uint16_t safe_char(char ch) {
  if ((ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9'))
    return (uint8_t)ch;
  switch (ch) {
  case ' ': case '.': case ',': case '-': case ':': case '!': case '?':
  case '\'': case '(': case ')':
    return (uint8_t)ch;
  case '|':
    return '-';
  default:
    return ' ';
  }
}

static void text(float x, float y, float wrap_x, float size, GameRGBA c, const char *s) {
  int i = 0, visible = 0;
  for (; s[i] && i < MDT_TEXT; i++) {
    game_text[i] = safe_char(s[i]);
    if (game_text[i] != ' ')
      visible = 1;
  }
  game_text[i] = 0;
  // Printing an empty or all-space string is pointless and may upset the game.
  if (!visible)
    return;
  if (CFont__SetFontStyle) CFont__SetFontStyle(FONT_SUBTITLES);
  if (CFont__SetOrientation) CFont__SetOrientation(ALIGN_LEFT);
  if (CFont__SetJustify) CFont__SetJustify(0);
  if (CFont__SetProportional) CFont__SetProportional(1);
  if (CFont__SetBackground) CFont__SetBackground(0, 0);
  if (CFont__SetDropShadowPosition) CFont__SetDropShadowPosition(0);
  if (CFont__SetEdge) CFont__SetEdge(0);
  if (CFont__SetWrapx) CFont__SetWrapx(wrap_x * sx_);
  // Same sizing idea as the game's HUD: scale relative to a 640x448 screen.
  float scale_y = size * (544.0f / 448.0f) * sy_;
  float scale_x = size * 0.5f * (960.0f / 640.0f) * sx_;
  if (CFont__SetScale2)
    CFont__SetScale2(scale_x, scale_y);
  else
    CFont__SetScale1(scale_y);
  CFont__SetColor(&c);
  CFont__PrintString(x * sx_, y * sy_, game_text);
}

static const char *tab_names[TAB_COUNT] = { "Actions", "Callout", "Backup", "Records", "Shift" };
static MdtModel view;  // private copy, taken under the lock

void mdt_draw_frame(void) {
  static int first = 1;
  if (first) {
    first = 0;
    sapdfr_log("mdt draw: first call from the game's 2D step (can_draw=%d)", can_draw);
  }
  if (!can_draw)
    return;

  mdt_lock();
  memcpy(&view, &mdt, sizeof(view));
  mdt_unlock();

  float target = view.open ? 1.0f : 0.0f;
  if (slide < target) slide = (slide + 0.12f > 1.0f) ? 1.0f : slide + 0.12f;
  if (slide > target) slide = (slide - 0.16f < 0.0f) ? 0.0f : slide - 0.16f;

  int show_panel = slide > 0.0f;
  int show_handle = view.show_tab_handle && !view.open && slide == 0.0f;
  if (!show_panel && !show_handle)
    return;

  sx_ = (float)SCREEN_W / 960.0f;
  sy_ = (float)SCREEN_H / 544.0f;

  if (show_handle) {
    Box h = { TAB_X, TAB_Y, TAB_X + TAB_W, TAB_Y + TAB_H };
    box(&h, rgba(20, 51, 115, view.alert ? 245 : 200));
    text(TAB_X + 30, TAB_Y + 7, TAB_X + TAB_W, 0.7f, view.alert ? rgba(217, 140, 13, 255) : rgba(255, 255, 255, 255), "MDT");
  } else {
    static int logged = 0;
    if (!logged) {
      logged = 1;
      sapdfr_log("mdt draw: drawing the MDT panel");
    }
    Layout l;
    make_layout(&l, &view, slide);
    box(&l.panel, rgba(15, 20, 33, 245));
    box(&l.header, rgba(20, 51, 115, 255));
    text(l.header.x1 + 12, l.header.y1 + 10, l.header.x2, 0.7f, rgba(255, 255, 255, 255), "SAPDFR  MOBILE DATA TERMINAL");
    text(l.header.x1 + PANEL_W * 0.45f, l.header.y1 + 10, l.header.x2 - 8, 0.7f, rgba(204, 230, 255, 255), view.header);

    for (int i = 0; i < TAB_COUNT; i++) {
      GameRGBA c = (view.tab == i) ? rgba(43, 102, 204, 255) : rgba(36, 46, 69, 255);
      if (i == TAB_CALLOUT && view.alert && view.tab != i)
        c = rgba(217, 140, 13, 255);
      box(&l.tabs[i], c);
      text(l.tabs[i].x1 + 12, l.tabs[i].y1 + 15, l.tabs[i].x2, 0.75f, rgba(255, 255, 255, 255), tab_names[i]);
    }
    box(&l.close, rgba(51, 64, 92, 255));
    text(l.close.x1 + 12, l.close.y1 + 11, l.close.x2, 0.75f, rgba(255, 255, 255, 255), "Close");

    box(&l.content, rgba(26, 33, 51, 255));
    MdtTab *t = &view.tabs[view.tab];
    // Text first (it may be long); buttons are drawn on top of anything below text_bottom.
    text(l.content.x1 + 12, l.content.y1 + 10, l.content.x2 - 12, 0.65f, rgba(235, 240, 247, 255), t->text);
    for (int i = 0; i < t->num_buttons; i++) {
      MdtButton *b = &t->buttons[i];
      GameRGBA c = rgba(51, 64, 92, 255);
      if (b->style == BTN_PRIMARY) c = rgba(38, 128, 64, 255);
      if (b->style == BTN_DANGER) c = rgba(153, 38, 38, 255);
      if (b->style == BTN_DISABLED) c = rgba(41, 43, 51, 255);
      if (i == focus && focus_tab == view.tab)
        box_outline(&l.buttons[i], 3.0f, rgba(255, 217, 77, 255));
      box(&l.buttons[i], c);
      text(l.buttons[i].x1 + 10, l.buttons[i].y1 + 11, l.buttons[i].x2 - 6, 0.7f,
           b->style == BTN_DISABLED ? rgba(140, 140, 150, 255) : rgba(255, 255, 255, 255), b->label);
    }
  }

  // Text is collected in a buffer and only drawn when the buffer is flushed.
  if (CFont__DrawFonts)
    CFont__DrawFonts();
  else
    CFont__RenderFontBuffer();
}
