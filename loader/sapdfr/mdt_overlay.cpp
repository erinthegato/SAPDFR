/* mdt_overlay.cpp -- SAPDFR: the Mobile Data Terminal (police tablet)
 *
 * Drawn on top of the game right before each frame is shown, using imgui
 * (the same UI library the port's Configurator app uses).
 *
 *   - Slides up from the bottom of the screen.
 *   - Buttons can be tapped, or picked with the D-pad and Cross.
 *   - While it is open, jni_patch.c hides all input from the game.
 *
 * imgui only builds the list of triangles. We draw those triangles ourselves
 * with a small shader program (render_draw_data below), the same kind of
 * drawing the game uses for everything it shows. imgui-vita's own renderer
 * uses vitaGL's "fixed function" mode, which the game never uses, and on the
 * Vita nothing it drew became visible on top of the game.
 *
 * This file only DRAWS. The contents (text and buttons) are filled in by
 * sapdfr.c every frame, and tapped buttons are handed back to sapdfr.c
 * through mdt.pending_action.
 */

#include <vitaGL.h>
#include <imgui_vita.h>
#include <string.h>
#include <stdlib.h>

#include "ui.h"
#include "log.h"

extern "C" int SCREEN_W;
extern "C" int SCREEN_H;

static bool initialised = false;
static float slide = 0.0f;  // 0 = hidden, 1 = fully open

// The game thread rebuilds `mdt` every frame, so we draw from a private copy
// taken under the lock, and hand clicks back under the lock afterwards.
static MdtModel view;
static int clicked_tab = -1;
static int clicked_action = 0;
static bool close_clicked = false;

/* ---------- colours ---------- */

static const ImVec4 COL_BG       = ImVec4(0.06f, 0.08f, 0.13f, 0.96f);
static const ImVec4 COL_HEADER   = ImVec4(0.08f, 0.20f, 0.45f, 1.00f);
static const ImVec4 COL_PANEL    = ImVec4(0.10f, 0.13f, 0.20f, 1.00f);
static const ImVec4 COL_TAB      = ImVec4(0.14f, 0.18f, 0.27f, 1.00f);
static const ImVec4 COL_TAB_ON   = ImVec4(0.17f, 0.40f, 0.80f, 1.00f);
static const ImVec4 COL_BTN      = ImVec4(0.20f, 0.25f, 0.36f, 1.00f);
static const ImVec4 COL_PRIMARY  = ImVec4(0.15f, 0.50f, 0.25f, 1.00f);
static const ImVec4 COL_DANGER   = ImVec4(0.60f, 0.15f, 0.15f, 1.00f);
static const ImVec4 COL_DISABLED = ImVec4(0.16f, 0.17f, 0.20f, 1.00f);
static const ImVec4 COL_ALERT    = ImVec4(0.85f, 0.55f, 0.05f, 1.00f);

static ImVec4 text_colour(char code) {
  switch (code) {
    case 'r': return ImVec4(1.00f, 0.35f, 0.35f, 1.0f);
    case 'g': return ImVec4(0.40f, 0.95f, 0.45f, 1.0f);
    case 'b': return ImVec4(0.45f, 0.70f, 1.00f, 1.0f);
    case 'y': return ImVec4(1.00f, 0.85f, 0.30f, 1.0f);
    default:  return ImVec4(0.92f, 0.94f, 0.97f, 1.0f);
  }
}

/* Draws text that uses the game's colour codes (~r~, ~g~, ~n~ ...). */
static void coloured_text(const char *s) {
  ImVec4 colour = text_colour('w');
  char segment[256];
  int len = 0;
  bool line_has_text = false;

  auto flush = [&]() {
    if (len == 0)
      return;
    segment[len] = 0;
    if (line_has_text)
      ImGui::SameLine(0.0f, 0.0f);
    ImGui::TextColored(colour, "%s", segment);
    line_has_text = true;
    len = 0;
  };

  for (const char *p = s; *p; p++) {
    if (p[0] == '~' && p[1] && p[2] == '~') {
      char code = p[1];
      flush();
      if (code == 'n') {
        if (!line_has_text)
          ImGui::TextUnformatted(" ");
        line_has_text = false;
      } else {
        colour = text_colour(code);
      }
      p += 2;
      continue;
    }
    if (len < (int)sizeof(segment) - 1)
      segment[len++] = *p;
  }
  flush();
}

static bool styled_button(const char *label, int style, ImVec2 size) {
  ImVec4 c = COL_BTN;
  if (style == BTN_PRIMARY) c = COL_PRIMARY;
  if (style == BTN_DANGER) c = COL_DANGER;
  if (style == BTN_DISABLED) c = COL_DISABLED;
  ImGui::PushStyleColor(ImGuiCol_Button, c);
  ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(c.x + 0.08f, c.y + 0.08f, c.z + 0.08f, 1.0f));
  ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(c.x + 0.15f, c.y + 0.15f, c.z + 0.15f, 1.0f));
  bool pressed = ImGui::Button(label, size);
  ImGui::PopStyleColor(3);
  return pressed && style != BTN_DISABLED;
}

static void init_imgui(void) {
  sapdfr_log("overlay: imgui init, screen %dx%d", SCREEN_W, SCREEN_H);
  ImGui::CreateContext();
  ImGui_ImplVitaGL_Init();
  ImGui_ImplVitaGL_TouchUsage(true);
  ImGui_ImplVitaGL_GamepadUsage(true);
  ImGuiIO &io = ImGui::GetIO();
  io.ConfigFlags |= ImGuiConfigFlags_NavEnableGamepad;
  io.MouseDrawCursor = false;
  io.IniFilename = NULL;  // do not write imgui.ini to the memory card

  ImGuiStyle &style = ImGui::GetStyle();
  ImGui::StyleColorsDark();
  style.WindowRounding = 10.0f;
  style.ChildRounding = 6.0f;
  style.FrameRounding = 6.0f;
  style.WindowBorderSize = 0.0f;
  style.ItemSpacing = ImVec2(8.0f, 8.0f);
  style.Colors[ImGuiCol_WindowBg] = COL_BG;
  style.Colors[ImGuiCol_ChildBg] = COL_PANEL;
  style.Colors[ImGuiCol_NavHighlight] = ImVec4(1.0f, 0.85f, 0.3f, 1.0f);
  initialised = true;
}

static void draw_tab_handle(float scale) {
  // The small "MDT" pull-up tab at the bottom middle of the screen.
  ImGui::SetNextWindowPos(ImVec2(420.0f * scale, 510.0f * scale), ImGuiCond_Always);
  ImGui::SetNextWindowSize(ImVec2(120.0f * scale, 34.0f * scale), ImGuiCond_Always);
  ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.08f, 0.20f, 0.45f, view.alert ? 0.95f : 0.75f));
  ImGui::Begin("##mdt_handle", NULL,
               ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
               ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoNav |
               ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing);
  ImGui::SetCursorPosX(30.0f * scale);
  ImGui::TextColored(view.alert ? COL_ALERT : ImVec4(1, 1, 1, 1), "^ MDT");
  ImGui::End();
  ImGui::PopStyleColor();
}

static void draw_terminal(float scale) {
  const float W = 960.0f * scale, H = 544.0f * scale;
  const float panel_w = W * 0.94f, panel_h = H * 0.86f;
  const float x = (W - panel_w) * 0.5f;
  float eased = 1.0f - (1.0f - slide) * (1.0f - slide);
  const float y = H - panel_h * eased - 6.0f * scale;

  ImGui::SetNextWindowPos(ImVec2(x, y), ImGuiCond_Always);
  ImGui::SetNextWindowSize(ImVec2(panel_w, panel_h), ImGuiCond_Always);
  ImGui::Begin("##mdt", NULL,
               ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
               ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoSavedSettings);

  // Header bar
  ImGui::PushStyleColor(ImGuiCol_ChildBg, COL_HEADER);
  ImGui::BeginChild("##header", ImVec2(0, 40.0f * scale), false, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoNav);
  ImGui::SetCursorPos(ImVec2(12.0f * scale, 10.0f * scale));
  ImGui::TextColored(ImVec4(1, 1, 1, 1), "SAPDFR  MOBILE DATA TERMINAL");
  ImGui::SameLine(panel_w * 0.40f);
  ImGui::TextColored(ImVec4(0.8f, 0.9f, 1.0f, 1.0f), "%s", view.header);
  ImGui::EndChild();
  ImGui::PopStyleColor();

  // Left: tab buttons
  static const char *tab_names[TAB_COUNT] = { "Actions", "Callout", "Backup", "Records", "Shift" };
  const float left_w = 170.0f * scale;
  const float body_h = panel_h - 70.0f * scale;
  ImGui::BeginChild("##tabs", ImVec2(left_w, body_h), false, ImGuiWindowFlags_NoScrollbar);
  for (int i = 0; i < TAB_COUNT; i++) {
    ImVec4 c = (view.tab == i) ? COL_TAB_ON : COL_TAB;
    if (i == TAB_CALLOUT && view.alert && view.tab != i)
      c = COL_ALERT;
    ImGui::PushStyleColor(ImGuiCol_Button, c);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, c);
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, COL_TAB_ON);
    if (ImGui::Button(tab_names[i], ImVec2(left_w - 8.0f * scale, 52.0f * scale)))
      clicked_tab = i;
    ImGui::PopStyleColor(3);
  }
  if (styled_button("Close", BTN_NORMAL, ImVec2(left_w - 8.0f * scale, 44.0f * scale)))
    close_clicked = true;
  ImGui::EndChild();

  // Right: the selected tab's text and buttons
  ImGui::SameLine();
  ImGui::BeginChild("##content", ImVec2(0, body_h), true);
  MdtTab *t = &view.tabs[view.tab];
  coloured_text(t->text);
  if (t->num_buttons > 0) {
    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();
    float bw = (ImGui::GetContentRegionAvailWidth() - 8.0f * scale) * 0.5f;
    for (int i = 0; i < t->num_buttons; i++) {
      MdtButton *b = &t->buttons[i];
      ImGui::PushID(i);
      if (styled_button(b->label, b->style, ImVec2(bw, 50.0f * scale)))
        clicked_action = b->id;
      ImGui::PopID();
      if (i % 2 == 0 && i + 1 < t->num_buttons)
        ImGui::SameLine();
    }
  }
  ImGui::EndChild();

  ImGui::End();
}

/* ---------- drawing imgui's triangles with our own shader ---------- */

// Cg shaders, written the same way as the game's own (see opengl_patch.c).
// Positions come in screen pixels; uScale turns them into -1..1 screen space.
static const char *MDT_VERTEX_SHADER =
  "void main(\n"
  "  float2 aPos,\n"
  "  float2 aUV,\n"
  "  float4 aCol,\n"
  "  uniform float2 uScale,\n"
  "  half2 out vUV : TEXCOORD0,\n"
  "  half4 out vCol : COLOR0,\n"
  "  float4 out gl_Position : POSITION\n"
  ") {\n"
  "  gl_Position = float4(aPos.x * uScale.x - 1.0, 1.0 - aPos.y * uScale.y, 0.5, 1.0);\n"
  "  vUV = aUV;\n"
  "  vCol = aCol;\n"
  "}\n";

static const char *MDT_FRAGMENT_SHADER =
  "half4 main(\n"
  "  half2 vUV : TEXCOORD0,\n"
  "  half4 vCol : COLOR0,\n"
  "  uniform sampler2D uTex\n"
  ") {\n"
  "  return tex2D(uTex, vUV) * vCol;\n"
  "}\n";

static int shader_state = 0;  // 0 = not tried yet, 1 = ready, -1 = failed (use imgui-vita's renderer)
static GLuint shader_program = 0;
static GLint loc_pos = -1, loc_uv = -1, loc_col = -1, loc_scale = -1;

// The GPU reads vertex data straight from our memory after this function
// returns (vitaGL is built with DRAW_SPEEDHACK), so each frame gets its own
// copy and a copy is only reused three frames later.
#define VTX_RING_SLOTS 3
#define VTX_RING_MAX 24000
static ImDrawVert *vtx_ring[VTX_RING_SLOTS];
static int vtx_ring_slot = 0;

static GLuint compile_shader(GLenum type, const char *source, const char *name) {
  GLuint shader = glCreateShader(type);
  glShaderSource(shader, 1, &source, NULL);
  glCompileShader(shader);
  GLint ok = 0;
  glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
  if (!ok) {
    char info[200] = { 0 };
    GLsizei len = 0;
    glGetShaderInfoLog(shader, sizeof(info) - 1, &len, info);
    sapdfr_log("overlay: %s shader failed to compile: %s", name, info);
    return 0;
  }
  return shader;
}

static void init_shader(void) {
  shader_state = -1;
  GLuint vs = compile_shader(GL_VERTEX_SHADER, MDT_VERTEX_SHADER, "vertex");
  GLuint fs = compile_shader(GL_FRAGMENT_SHADER, MDT_FRAGMENT_SHADER, "fragment");
  if (!vs || !fs)
    return;
  shader_program = glCreateProgram();
  glAttachShader(shader_program, vs);
  glAttachShader(shader_program, fs);
  glLinkProgram(shader_program);
  GLint linked = 0;
  glGetProgramiv(shader_program, GL_LINK_STATUS, &linked);
  loc_pos = glGetAttribLocation(shader_program, "aPos");
  loc_uv = glGetAttribLocation(shader_program, "aUV");
  loc_col = glGetAttribLocation(shader_program, "aCol");
  loc_scale = glGetUniformLocation(shader_program, "uScale");
  sapdfr_log("overlay: shader linked=%d attribs pos=%d uv=%d col=%d uniform=%d",
             linked, loc_pos, loc_uv, loc_col, loc_scale);
  if (!linked || loc_pos < 0 || loc_uv < 0 || loc_col < 0 || loc_scale < 0)
    return;
  for (int i = 0; i < VTX_RING_SLOTS; i++) {
    vtx_ring[i] = (ImDrawVert *)malloc(sizeof(ImDrawVert) * VTX_RING_MAX);
    if (!vtx_ring[i]) {
      sapdfr_log("overlay: out of memory for vertex copies");
      return;
    }
  }
  shader_state = 1;
}

// Everything the game had set for one vertex input, so we can put it back.
typedef struct {
  GLint enabled, buffer, size, type, normalized, stride;
  void *pointer;
} SavedAttrib;

static void save_attrib(GLint index, SavedAttrib *a) {
  glGetVertexAttribiv(index, GL_VERTEX_ATTRIB_ARRAY_ENABLED, &a->enabled);
  glGetVertexAttribiv(index, GL_VERTEX_ATTRIB_ARRAY_BUFFER_BINDING, &a->buffer);
  glGetVertexAttribiv(index, GL_VERTEX_ATTRIB_ARRAY_SIZE, &a->size);
  glGetVertexAttribiv(index, GL_VERTEX_ATTRIB_ARRAY_TYPE, &a->type);
  glGetVertexAttribiv(index, GL_VERTEX_ATTRIB_ARRAY_NORMALIZED, &a->normalized);
  glGetVertexAttribiv(index, GL_VERTEX_ATTRIB_ARRAY_STRIDE, &a->stride);
  a->pointer = NULL;
  glGetVertexAttribPointerv(index, GL_VERTEX_ATTRIB_ARRAY_POINTER, &a->pointer);
}

static void restore_attrib(GLint index, const SavedAttrib *a) {
  glBindBuffer(GL_ARRAY_BUFFER, a->buffer);
  if (a->size >= 1 && a->size <= 4)
    glVertexAttribPointer(index, a->size, a->type, a->normalized ? GL_TRUE : GL_FALSE, a->stride, a->pointer);
  if (a->enabled)
    glEnableVertexAttribArray(index);
  else
    glDisableVertexAttribArray(index);
}

static void render_draw_data(ImDrawData *draw_data) {
  if (shader_state == 0)
    init_shader();
  if (shader_state != 1) {
    // Shader could not be built: fall back to imgui-vita's own renderer.
    ImGui_ImplVitaGL_RenderDrawData(draw_data);
    return;
  }

  ImGuiIO &io = ImGui::GetIO();
  const float fb_w = io.DisplaySize.x, fb_h = io.DisplaySize.y;
  if (fb_w <= 0.0f || fb_h <= 0.0f || !draw_data)
    return;

  SavedAttrib saved[3];
  const GLint locs[3] = { loc_pos, loc_uv, loc_col };
  for (int i = 0; i < 3; i++)
    save_attrib(locs[i], &saved[i]);

  glUseProgram(shader_program);
  glUniform2f(loc_scale, 2.0f / fb_w, 2.0f / fb_h);
  glEnable(GL_BLEND);
  glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
  glDisable(GL_CULL_FACE);
  glDisable(GL_DEPTH_TEST);
  glEnable(GL_SCISSOR_TEST);
  glActiveTexture(GL_TEXTURE0);
  glBindBuffer(GL_ARRAY_BUFFER, 0);
  glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
  for (int i = 0; i < 3; i++)
    glEnableVertexAttribArray(locs[i]);

  ImDrawVert *ring = vtx_ring[vtx_ring_slot];
  vtx_ring_slot = (vtx_ring_slot + 1) % VTX_RING_SLOTS;
  int ring_used = 0;
  int draws = 0;

  for (int n = 0; n < draw_data->CmdListsCount; n++) {
    const ImDrawList *cmd_list = draw_data->CmdLists[n];
    int vtx_count = cmd_list->VtxBuffer.Size;
    if (ring_used + vtx_count > VTX_RING_MAX) {
      sapdfr_log("overlay: too many vertices (%d), skipping the rest", ring_used + vtx_count);
      break;
    }
    ImDrawVert *vtx = ring + ring_used;
    memcpy(vtx, cmd_list->VtxBuffer.Data, sizeof(ImDrawVert) * vtx_count);
    ring_used += vtx_count;

    glVertexAttribPointer(loc_pos, 2, GL_FLOAT, GL_FALSE, sizeof(ImDrawVert), (const char *)vtx + IM_OFFSETOF(ImDrawVert, pos));
    glVertexAttribPointer(loc_uv, 2, GL_FLOAT, GL_FALSE, sizeof(ImDrawVert), (const char *)vtx + IM_OFFSETOF(ImDrawVert, uv));
    glVertexAttribPointer(loc_col, 4, GL_UNSIGNED_BYTE, GL_TRUE, sizeof(ImDrawVert), (const char *)vtx + IM_OFFSETOF(ImDrawVert, col));

    const ImDrawIdx *idx = cmd_list->IdxBuffer.Data;
    for (int c = 0; c < cmd_list->CmdBuffer.Size; c++) {
      const ImDrawCmd *pcmd = &cmd_list->CmdBuffer[c];
      if (pcmd->UserCallback) {
        pcmd->UserCallback(cmd_list, pcmd);
      } else if (pcmd->ElemCount > 0) {
        glBindTexture(GL_TEXTURE_2D, (GLuint)(intptr_t)pcmd->TextureId);
        glScissor((int)pcmd->ClipRect.x, (int)(fb_h - pcmd->ClipRect.w),
                  (int)(pcmd->ClipRect.z - pcmd->ClipRect.x), (int)(pcmd->ClipRect.w - pcmd->ClipRect.y));
        glDrawElements(GL_TRIANGLES, (GLsizei)pcmd->ElemCount,
                       sizeof(ImDrawIdx) == 2 ? GL_UNSIGNED_SHORT : GL_UNSIGNED_INT, idx);
        draws++;
      }
      idx += pcmd->ElemCount;
    }
  }

  static int logged = 0;
  if (logged < 3) {
    logged++;
    sapdfr_log("overlay: shader renderer drew %d batches, %d vertices", draws, ring_used);
  }

  for (int i = 0; i < 3; i++)
    restore_attrib(locs[i], &saved[i]);
}

extern "C" void mdt_overlay_render(void) {
  static int render_calls = 0;
  if (render_calls++ == 0)
    sapdfr_log("overlay: first render call");
  mdt_lock();
  memcpy(&view, &mdt, sizeof(view));
  mdt_unlock();

  // Slide animation
  float target = view.open ? 1.0f : 0.0f;
  if (slide < target) slide = (slide + 0.12f > 1.0f) ? 1.0f : slide + 0.12f;
  if (slide > target) slide = (slide - 0.16f < 0.0f) ? 0.0f : slide - 0.16f;

  bool show_terminal = slide > 0.0f;
  bool show_handle = view.show_tab_handle && !view.open && slide == 0.0f;
  if (!show_terminal && !show_handle)
    return;

  if (!initialised)
    init_imgui();

  // Save the game's drawing state so the game keeps rendering correctly
  // after we draw on top of it.
  GLint program, framebuffer, array_buffer, element_buffer, active_texture, texture;
  GLint viewport[4], scissor[4];
  GLint blend_src_rgb, blend_dst_rgb, blend_src_a, blend_dst_a, blend_eq_rgb, blend_eq_a;
  GLboolean depth_mask;
  GLboolean blend_on = glIsEnabled(GL_BLEND);
  GLboolean cull_on = glIsEnabled(GL_CULL_FACE);
  GLboolean depth_on = glIsEnabled(GL_DEPTH_TEST);
  GLboolean scissor_on = glIsEnabled(GL_SCISSOR_TEST);
  GLboolean stencil_on = glIsEnabled(GL_STENCIL_TEST);
  GLboolean alpha_test_on = glIsEnabled(GL_ALPHA_TEST);
  GLboolean offset_on = glIsEnabled(GL_POLYGON_OFFSET_FILL);
  GLboolean color_mask[4] = { GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE };
  glGetBooleanv(GL_COLOR_WRITEMASK, color_mask);
  glGetIntegerv(GL_CURRENT_PROGRAM, &program);
  glGetIntegerv(GL_FRAMEBUFFER_BINDING, &framebuffer);
  glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &array_buffer);
  glGetIntegerv(GL_ELEMENT_ARRAY_BUFFER_BINDING, &element_buffer);
  glGetIntegerv(GL_ACTIVE_TEXTURE, &active_texture);
  glActiveTexture(GL_TEXTURE0);
  glGetIntegerv(GL_TEXTURE_BINDING_2D, &texture);
  glGetIntegerv(GL_VIEWPORT, viewport);
  glGetIntegerv(GL_SCISSOR_BOX, scissor);
  glGetIntegerv(GL_BLEND_SRC_RGB, &blend_src_rgb);
  glGetIntegerv(GL_BLEND_DST_RGB, &blend_dst_rgb);
  glGetIntegerv(GL_BLEND_SRC_ALPHA, &blend_src_a);
  glGetIntegerv(GL_BLEND_DST_ALPHA, &blend_dst_a);
  glGetIntegerv(GL_BLEND_EQUATION_RGB, &blend_eq_rgb);
  glGetIntegerv(GL_BLEND_EQUATION_ALPHA, &blend_eq_a);
  glGetBooleanv(GL_DEPTH_WRITEMASK, &depth_mask);

  glBindFramebuffer(GL_FRAMEBUFFER, 0);
  glUseProgram(0);
  glBindBuffer(GL_ARRAY_BUFFER, 0);
  glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
  glViewport(0, 0, SCREEN_W, SCREEN_H);
  glBlendEquation(GL_FUNC_ADD);
  glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
  // The game can end its frame with settings that would hide anything drawn
  // after it (stencil/alpha tests, a closed colour mask). Open them up.
  glDisable(GL_STENCIL_TEST);
  glDisable(GL_ALPHA_TEST);
  glDisable(GL_POLYGON_OFFSET_FILL);
  glDisable(GL_DEPTH_TEST);
  glDepthMask(GL_FALSE);
  glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);

  float scale = (float)SCREEN_W / 960.0f;
  ImGui::GetIO().FontGlobalScale = 1.5f * scale;

  clicked_tab = -1;
  clicked_action = 0;
  close_clicked = false;
  static bool logged_terminal = false;
  if (show_terminal && !logged_terminal) {
    logged_terminal = true;
    GLint fb = 0, vp[4] = { 0 };
    glGetIntegerv(GL_FRAMEBUFFER_BINDING, &fb);
    glGetIntegerv(GL_VIEWPORT, vp);
    sapdfr_log("overlay: drawing MDT (saved fb=%d viewport=%d,%d %dx%d)", fb, vp[0], vp[1], vp[2], vp[3]);
    sapdfr_log("overlay: game state blend=%d cull=%d depth=%d scissor=%d stencil=%d alphatest=%d offset=%d mask=%d%d%d%d prog=%d",
               blend_on, cull_on, depth_on, scissor_on, stencil_on, alpha_test_on, offset_on,
               color_mask[0], color_mask[1], color_mask[2], color_mask[3], program);
  }
  ImGui_ImplVitaGL_NewFrame();
  if (show_terminal)
    draw_terminal(scale);
  else
    draw_tab_handle(scale);
  ImGui::Render();
  ImDrawData *draw_data = ImGui::GetDrawData();
  static int logged_draws = 0;
  if (show_terminal && logged_draws < 3) {
    logged_draws++;
    sapdfr_log("overlay: draw lists=%d vertices=%d indices=%d slide=%.2f gl_error_before=%x",
               draw_data ? draw_data->CmdListsCount : -1, draw_data ? draw_data->TotalVtxCount : -1,
               draw_data ? draw_data->TotalIdxCount : -1, slide, glGetError());
  }
  render_draw_data(draw_data);
  if (show_terminal && logged_draws <= 3) {
    GLenum err = glGetError();
    if (err)
      sapdfr_log("overlay: gl error after draw %x", err);
  }

  // Hand taps back to the game thread.
  if (view.open && (clicked_tab >= 0 || clicked_action || close_clicked)) {
    mdt_lock();
    if (mdt.open) {
      if (clicked_tab >= 0)
        mdt.tab = clicked_tab;
      if (clicked_action)
        mdt.pending_action = clicked_action;
      if (close_clicked)
        mdt_close();
    }
    mdt_unlock();
  }

  // Put the game's drawing state back.
  glDisable(GL_TEXTURE_2D);
  glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
  glUseProgram(program);
  glBindBuffer(GL_ARRAY_BUFFER, array_buffer);
  glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, element_buffer);
  glBindTexture(GL_TEXTURE_2D, texture);
  glActiveTexture(active_texture);
  glViewport(viewport[0], viewport[1], viewport[2], viewport[3]);
  glScissor(scissor[0], scissor[1], scissor[2], scissor[3]);
  glBlendFuncSeparate(blend_src_rgb, blend_dst_rgb, blend_src_a, blend_dst_a);
  glBlendEquationSeparate(blend_eq_rgb, blend_eq_a);
  glDepthMask(depth_mask);
  if (blend_on) glEnable(GL_BLEND); else glDisable(GL_BLEND);
  if (cull_on) glEnable(GL_CULL_FACE); else glDisable(GL_CULL_FACE);
  if (depth_on) glEnable(GL_DEPTH_TEST); else glDisable(GL_DEPTH_TEST);
  if (scissor_on) glEnable(GL_SCISSOR_TEST); else glDisable(GL_SCISSOR_TEST);
  if (stencil_on) glEnable(GL_STENCIL_TEST); else glDisable(GL_STENCIL_TEST);
  if (alpha_test_on) glEnable(GL_ALPHA_TEST); else glDisable(GL_ALPHA_TEST);
  if (offset_on) glEnable(GL_POLYGON_OFFSET_FILL); else glDisable(GL_POLYGON_OFFSET_FILL);
  glColorMask(color_mask[0], color_mask[1], color_mask[2], color_mask[3]);
}
