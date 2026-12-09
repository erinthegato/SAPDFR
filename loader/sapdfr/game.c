/* game.c -- SAPDFR: talking to the game (see game.h for the big picture)
 *
 * How cmd() works, step by step:
 *   1. We keep one fake "running script" object (the game's CRunningScript).
 *   2. For each command we write the opcode and its values into a small
 *      buffer, exactly the way they are stored inside the game's main.scm.
 *   3. We point the fake script at that buffer and call the game's own
 *      CRunningScript::ProcessOneCommand(), which runs that one command.
 *   4. Results are written into the fake script's local variables, and we
 *      read them back from there.
 *
 * The memory layout below was read from libGTASA.so v2.00 (the version the
 * Vita port needs) by disassembling CRunningScript::Init, CollectParameters
 * and UpdateCompareFlag.
 */

#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

#include "../main.h"
#include "game.h"
#include "log.h"

/* ---- CRunningScript layout (libGTASA.so v2.00, 32-bit ARM) ---- */
#define SCRIPT_SIZE          0x100
#define SCRIPT_NAME          0x08  // 8 characters
#define SCRIPT_BASE_IP       0x10  // start of the script code
#define SCRIPT_CURRENT_IP    0x14  // next byte to run
#define SCRIPT_LOCAL_VARS    0x3C  // 40 local variables, 4 bytes each
#define SCRIPT_COND_RESULT   0xE5  // answer to the last yes/no command
#define SCRIPT_LOGICAL_OP    0xF0  // used by AND/OR chains, keep 0
#define SCRIPT_NOT_FLAG      0xF2  // set when a command is negated, keep 0
#define SCRIPT_IS_MISSION    0xFC  // 0 = use our own local variables

/* ---- How values are stored in script code ---- */
#define ARG_INT32      0x01
#define ARG_LOCAL_VAR  0x03
#define ARG_FLOAT      0x06
#define ARG_STRING8    0x09

#define MAX_OUTPUTS 8

static uint8_t script[SCRIPT_SIZE] __attribute__((aligned(16)));
static int script_ready = 0;
static uint8_t code[128];

/* Game functions and variables */
static void (*CRunningScript__Init)(void *self);
static int8_t (*CRunningScript__ProcessOneCommand)(void *self);
static void *(*FindPlayerPed)(int player);
static int (*CTheScripts__IsPlayerOnAMission)(void);
static uint32_t *CTimer__m_snTimeInMilliseconds;
static uint8_t *CTimer__m_UserPause;
static uint8_t *CTimer__m_CodePause;
static uint8_t *CCutsceneMgr__ms_running;

void game_init_log(void) {
  sapdfr_log("symbols: Init=%p POC=%p FindPlayerPed=%p timer=%p upause=%p cpause=%p cutscene=%p",
             CRunningScript__Init, CRunningScript__ProcessOneCommand, FindPlayerPed,
             CTimer__m_snTimeInMilliseconds, CTimer__m_UserPause, CTimer__m_CodePause,
             CCutsceneMgr__ms_running);
}

void game_init(void) {
  CRunningScript__Init = (void *)so_symbol(&gtasa_mod, "_ZN14CRunningScript4InitEv");
  CRunningScript__ProcessOneCommand = (void *)so_symbol(&gtasa_mod, "_ZN14CRunningScript17ProcessOneCommandEv");
  FindPlayerPed = (void *)so_symbol(&gtasa_mod, "_Z13FindPlayerPedi");
  CTheScripts__IsPlayerOnAMission = (void *)so_symbol(&gtasa_mod, "_ZN11CTheScripts18IsPlayerOnAMissionEv");
  CTimer__m_snTimeInMilliseconds = (uint32_t *)so_symbol(&gtasa_mod, "_ZN6CTimer22m_snTimeInMillisecondsE");
  CTimer__m_UserPause = (uint8_t *)so_symbol(&gtasa_mod, "_ZN6CTimer11m_UserPauseE");
  CTimer__m_CodePause = (uint8_t *)so_symbol(&gtasa_mod, "_ZN6CTimer11m_CodePauseE");
  CCutsceneMgr__ms_running = (uint8_t *)so_symbol(&gtasa_mod, "_ZN12CCutsceneMgr10ms_runningE");
}

static void script_prepare(void) {
  if (!script_ready) {
    memset(script, 0, sizeof(script));
    CRunningScript__Init(script);
    memcpy(script + SCRIPT_NAME, "sapdfr\0\0", 8);
    script[SCRIPT_IS_MISSION] = 0;
    script_ready = 1;
  }
  // Point the script at our code buffer and reset the yes/no state.
  *(uint8_t **)(script + SCRIPT_BASE_IP) = code;
  *(uint8_t **)(script + SCRIPT_CURRENT_IP) = code;
  *(uint16_t *)(script + SCRIPT_LOGICAL_OP) = 0;
  script[SCRIPT_NOT_FLAG] = 0;
  script[SCRIPT_COND_RESULT] = 0;
}

int cmd(uint16_t opcode, const char *format, ...) {
  void *outputs[MAX_OUTPUTS];
  char output_types[MAX_OUTPUTS];
  int num_outputs = 0;
  uint8_t *p = code;

  memcpy(p, &opcode, 2);
  p += 2;

  va_list args;
  va_start(args, format);
  for (const char *f = format; *f; f++) {
    switch (*f) {
      case 'i': {
        int32_t v = va_arg(args, int);
        *p++ = ARG_INT32;
        memcpy(p, &v, 4);
        p += 4;
        break;
      }
      case 'f': {
        float v = (float)va_arg(args, double);
        *p++ = ARG_FLOAT;
        memcpy(p, &v, 4);
        p += 4;
        break;
      }
      case 's': {
        // short text label, e.g. an IPL or GXT name (max 7 characters)
        const char *text = va_arg(args, const char *);
        char label[8] = { 0 };
        strncpy(label, text, 7);
        *p++ = ARG_STRING8;
        memcpy(p, label, 8);
        p += 8;
        break;
      }
      case 'I':
      case 'F': {
        // Results go into local variable 0, 1, 2...
        uint16_t slot = num_outputs;
        outputs[num_outputs] = va_arg(args, void *);
        output_types[num_outputs] = *f;
        num_outputs++;
        *p++ = ARG_LOCAL_VAR;
        memcpy(p, &slot, 2);
        p += 2;
        break;
      }
    }
  }
  va_end(args);

  script_prepare();
  int32_t *locals = (int32_t *)(script + SCRIPT_LOCAL_VARS);
  for (int i = 0; i < num_outputs; i++)
    locals[i] = -1;

  CRunningScript__ProcessOneCommand(script);

  for (int i = 0; i < num_outputs; i++) {
    if (output_types[i] == 'I')
      *(int *)outputs[i] = locals[i];
    else
      memcpy(outputs[i], &locals[i], 4);
  }

  return script[SCRIPT_COND_RESULT] ? 1 : 0;
}

/* ---------- game state ---------- */

unsigned int game_time(void) {
  return *CTimer__m_snTimeInMilliseconds;
}

static int running_reason(void) {
  if (!FindPlayerPed || !FindPlayerPed(-1))
    return 1;  // no player yet
  if (*CTimer__m_UserPause)
    return 2;  // pause menu
  if (*CTimer__m_CodePause)
    return 3;  // paused by the game
  if (*CCutsceneMgr__ms_running)
    return 4;  // cutscene
  return 0;
}

int game_is_running(void) {
  static int last = -1;
  int reason = running_reason();
  if (reason != last) {
    static const char *names[] = { "RUNNING", "no player", "pause menu", "code pause", "cutscene" };
    sapdfr_log("game state: %s", names[reason]);
    last = reason;
  }
  return reason == 0;
}

int game_player_on_story_mission(void) {
  return CTheScripts__IsPlayerOnAMission() ? 1 : 0;
}

/* ---------- helpers ---------- */

int player_ped(void) {
  int ped = NO_HANDLE;
  cmd(OP_GET_PLAYER_CHAR, "iI", 0, &ped);
  return ped;
}

int ped_exists(int ped) {
  if (ped == NO_HANDLE)
    return 0;
  return cmd(OP_DOES_CHAR_EXIST, "i", ped);
}

int ped_alive(int ped) {
  if (!ped_exists(ped))
    return 0;
  return !cmd(OP_IS_CHAR_DEAD, "i", ped);
}

Vec3 ped_pos(int ped) {
  Vec3 v = { 0, 0, 0 };
  if (ped_exists(ped))
    cmd(OP_GET_CHAR_COORDINATES, "iFFF", ped, &v.x, &v.y, &v.z);
  return v;
}

int ped_in_any_car(int ped) {
  return ped_alive(ped) && cmd(OP_IS_CHAR_SITTING_IN_ANY_CAR, "i", ped);
}

int ped_car(int ped) {
  int car = NO_HANDLE;
  if (ped_alive(ped) && cmd(OP_IS_CHAR_IN_ANY_CAR, "i", ped))
    cmd(OP_STORE_CAR_CHAR_IS_IN_NO_SAVE, "iI", ped, &car);
  return car;
}

int ped_in_police_car(int ped) {
  return ped_alive(ped) && cmd(OP_IS_CHAR_IN_ANY_POLICE_VEHICLE, "i", ped);
}

int car_exists(int car) {
  if (car == NO_HANDLE)
    return 0;
  return cmd(OP_DOES_VEHICLE_EXIST, "i", car);
}

int car_alive(int car) {
  if (!car_exists(car))
    return 0;
  return !cmd(OP_IS_CAR_DEAD, "i", car);
}

Vec3 car_pos(int car) {
  Vec3 v = { 0, 0, 0 };
  if (car_exists(car))
    cmd(OP_GET_CAR_COORDINATES, "iFFF", car, &v.x, &v.y, &v.z);
  return v;
}

int car_driver(int car) {
  int ped = NO_HANDLE;
  if (car_alive(car))
    cmd(OP_GET_DRIVER_OF_CAR, "iI", car, &ped);
  return ped;
}

float car_speed(int car) {
  float s = 0.0f;
  if (car_alive(car))
    cmd(OP_GET_CAR_SPEED, "iF", car, &s);
  return s;
}

float dist2d(Vec3 a, Vec3 b) {
  float dx = a.x - b.x, dy = a.y - b.y;
  return sqrtf(dx * dx + dy * dy);
}

float dist3d(Vec3 a, Vec3 b) {
  float dx = a.x - b.x, dy = a.y - b.y, dz = a.z - b.z;
  return sqrtf(dx * dx + dy * dy + dz * dz);
}

int models_ready(const int *models, int count) {
  int all = 1;
  for (int i = 0; i < count; i++) {
    if (!cmd(OP_HAS_MODEL_LOADED, "i", models[i])) {
      cmd(OP_REQUEST_MODEL, "i", models[i]);
      all = 0;
    }
  }
  return all;
}

void models_release(const int *models, int count) {
  for (int i = 0; i < count; i++)
    cmd(OP_MARK_MODEL_AS_NO_LONGER_NEEDED, "i", models[i]);
}

/* ---------- remembering what we created ---------- */

#define MAX_TRACKED 64
static int tracked_peds[MAX_TRACKED];
static int tracked_cars[MAX_TRACKED];
static int num_tracked_peds = 0;
static int num_tracked_cars = 0;

static void track(int *list, int *count, int handle) {
  if (handle == NO_HANDLE)
    return;
  for (int i = 0; i < *count; i++)
    if (list[i] == handle)
      return;
  if (*count < MAX_TRACKED)
    list[(*count)++] = handle;
}

static void untrack(int *list, int *count, int handle) {
  for (int i = 0; i < *count; i++) {
    if (list[i] == handle) {
      list[i] = list[--(*count)];
      return;
    }
  }
}

int spawn_ped(int ped_type, int model, Vec3 pos) {
  int ped = NO_HANDLE;
  cmd(OP_CREATE_CHAR, "iifffI", ped_type, model, pos.x, pos.y, pos.z, &ped);
  track(tracked_peds, &num_tracked_peds, ped);
  return ped;
}

int spawn_random_ped(Vec3 pos) {
  int ped = NO_HANDLE;
  cmd(OP_CREATE_RANDOM_CHAR, "fffI", pos.x, pos.y, pos.z, &ped);
  track(tracked_peds, &num_tracked_peds, ped);
  return ped;
}

int spawn_car(int model, Vec3 pos, float heading) {
  int car = NO_HANDLE;
  cmd(OP_CREATE_CAR, "ifffI", model, pos.x, pos.y, pos.z, &car);
  if (car != NO_HANDLE)
    cmd(OP_SET_CAR_HEADING, "if", car, heading);
  track(tracked_cars, &num_tracked_cars, car);
  return car;
}

int spawn_driver(int car, int ped_type, int model) {
  int ped = NO_HANDLE;
  cmd(OP_CREATE_CHAR_INSIDE_CAR, "iiiI", car, ped_type, model, &ped);
  track(tracked_peds, &num_tracked_peds, ped);
  return ped;
}

int spawn_random_driver(int car) {
  int ped = NO_HANDLE;
  cmd(OP_CREATE_RANDOM_CHAR_AS_DRIVER, "iI", car, &ped);
  track(tracked_peds, &num_tracked_peds, ped);
  return ped;
}

int random_loaded_car_model(void) {
  int model = NO_HANDLE, car_class = 0;
  cmd(OP_GET_RANDOM_CAR_MODEL_IN_MEMORY, "iII", 1, &model, &car_class);
  return model;
}

void own_ped(int ped) {
  track(tracked_peds, &num_tracked_peds, ped);
}

void own_car(int car) {
  if (car_exists(car)) {
    cmd(OP_SET_CAR_AS_MISSION_CAR, "i", car);
    track(tracked_cars, &num_tracked_cars, car);
  }
}

void release_ped(int ped) {
  if (ped_exists(ped))
    cmd(OP_MARK_CHAR_AS_NO_LONGER_NEEDED, "i", ped);
  untrack(tracked_peds, &num_tracked_peds, ped);
}

void release_car(int car) {
  if (car_exists(car))
    cmd(OP_MARK_CAR_AS_NO_LONGER_NEEDED, "i", car);
  untrack(tracked_cars, &num_tracked_cars, car);
}

void game_forget_tracked(void) {
  num_tracked_peds = 0;
  num_tracked_cars = 0;
  script_ready = 0;
}

void release_everything(void) {
  while (num_tracked_peds > 0)
    release_ped(tracked_peds[0]);
  while (num_tracked_cars > 0)
    release_car(tracked_cars[0]);
}

/* ---------- radar blips ---------- */

int blip_ped(int ped, int colour) {
  int blip = NO_HANDLE;
  if (ped_exists(ped)) {
    cmd(OP_ADD_BLIP_FOR_CHAR, "iI", ped, &blip);
    if (blip != NO_HANDLE)
      cmd(OP_CHANGE_BLIP_COLOUR, "ii", blip, colour);
  }
  return blip;
}

int blip_car(int car, int colour) {
  int blip = NO_HANDLE;
  if (car_exists(car)) {
    cmd(OP_ADD_BLIP_FOR_CAR, "iI", car, &blip);
    if (blip != NO_HANDLE)
      cmd(OP_CHANGE_BLIP_COLOUR, "ii", blip, colour);
  }
  return blip;
}

int blip_coord(Vec3 pos, int colour) {
  int blip = NO_HANDLE;
  cmd(OP_ADD_BLIP_FOR_COORD, "fffI", pos.x, pos.y, pos.z, &blip);
  if (blip != NO_HANDLE)
    cmd(OP_CHANGE_BLIP_COLOUR, "ii", blip, colour);
  return blip;
}

void blip_remove(int *blip) {
  if (*blip != NO_HANDLE)
    cmd(OP_REMOVE_BLIP, "i", *blip);
  *blip = NO_HANDLE;
}

/* ---------- roads, money, random ---------- */

int road_node_near(Vec3 around, Vec3 *out_pos, float *out_heading) {
  Vec3 n = { 0, 0, 0 };
  float h = 0.0f;
  cmd(OP_GET_CLOSEST_CAR_NODE_WITH_HEADING, "fffFFFF", around.x, around.y, around.z, &n.x, &n.y, &n.z, &h);
  if (n.x == 0.0f && n.y == 0.0f)
    return 0;
  *out_pos = n;
  if (out_heading)
    *out_heading = h;
  return 1;
}

void give_money(int amount) {
  cmd(OP_ADD_SCORE, "ii", 0, amount);
}

int rnd(int min, int max_inclusive) {
  if (max_inclusive <= min)
    return min;
  return min + rand() % (max_inclusive - min + 1);
}

int chance(int percent) {
  return rnd(1, 100) <= percent;
}
