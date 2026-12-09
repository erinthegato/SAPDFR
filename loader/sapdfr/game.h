/* game.h -- SAPDFR: talking to the game
 *
 * The game has a built-in script language (the one Rockstar used to write
 * every mission). Each script command has a number, called an "opcode".
 * For example 0x009A means "create a person".
 *
 * game.c builds tiny one-command scripts in memory and asks the game to run
 * them. That lets SAPDFR use the same tested commands Rockstar's missions use
 * instead of poking around in the game's memory directly.
 *
 * Every person, car and radar blip the game gives us is a "handle": just a
 * number that names that thing. NO_HANDLE (-1) means "nothing".
 */

#ifndef __SAPDFR_GAME_H__
#define __SAPDFR_GAME_H__

#include <stdint.h>

#define NO_HANDLE (-1)

typedef struct {
  float x, y, z;
} Vec3;

/* ---------- setup and game state ---------- */

void game_init(void);
void game_init_log(void);               // find the game functions we need (call once)
int game_is_running(void);          // 1 = player is in the world, not paused, no cutscene
unsigned int game_time(void);       // game clock in milliseconds
int game_player_on_story_mission(void);

/* ---------- running one script command ----------
 *
 * cmd(opcode, "format", values...)
 *   format letters:  i = whole number      f = decimal number
 *                    s = short text label (7 characters max)
 *                    I = give back a whole number (pass a pointer)
 *                    F = give back a decimal number (pass a pointer)
 *
 *   example:  Vec3 p;  cmd(0x00A0, "iFFF", ped, &p.x, &p.y, &p.z);
 *
 * Returns 1 if the command was a yes/no question and the answer was "yes".
 */
int cmd(uint16_t opcode, const char *format, ...);

/* ---------- small helpers built on cmd() ---------- */

int player_ped(void);                       // handle of the player character
int ped_exists(int ped);
int ped_alive(int ped);                     // exists and not dead
Vec3 ped_pos(int ped);
int ped_in_any_car(int ped);
int ped_car(int ped);                       // car the ped sits in, or NO_HANDLE
int ped_in_police_car(int ped);
int car_exists(int car);
int car_alive(int car);
Vec3 car_pos(int car);
int car_driver(int car);
float car_speed(int car);

float dist2d(Vec3 a, Vec3 b);
float dist3d(Vec3 a, Vec3 b);

/* Models (3D models of people, cars, weapons) must be loaded before use.
 * models_ready() asks for them and returns 1 once all are loaded. */
int models_ready(const int *models, int count);
void models_release(const int *models, int count);

/* Creating things. Everything created here is remembered and released by
 * release_everything(), so SAPDFR never leaves stuff stuck in the world. */
int spawn_ped(int ped_type, int model, Vec3 pos);
int spawn_random_ped(Vec3 pos);
int spawn_car(int model, Vec3 pos, float heading);
int spawn_driver(int car, int ped_type, int model);
int spawn_random_driver(int car);
int random_loaded_car_model(void);
void own_ped(int ped);     // take control of a ped we did not spawn
void own_car(int car);
void release_ped(int ped); // let the game delete it when you look away
void release_car(int car);
void release_everything(void);
void game_forget_tracked(void);  // after loading a save: drop stale handles

int blip_ped(int ped, int colour);
int blip_car(int car, int colour);
int blip_coord(Vec3 pos, int colour);
void blip_remove(int *blip);

/* Road positions */
int road_node_near(Vec3 around, Vec3 *out_pos, float *out_heading);

/* Money */
void give_money(int amount);

/* Random numbers */
int rnd(int min, int max_inclusive);
int chance(int percent);

/* ---------- opcode numbers we use ----------
 * Names match the public Sanny Builder command library for GTA SA mobile. */
enum {
  OP_CREATE_CHAR                      = 0x009A,
  OP_DELETE_CHAR                      = 0x009B,
  OP_GET_CHAR_COORDINATES             = 0x00A0,
  OP_SET_CHAR_COORDINATES             = 0x00A1,
  OP_CREATE_CAR                       = 0x00A5,
  OP_GET_CAR_COORDINATES              = 0x00AA,
  OP_SET_CAR_CRUISE_SPEED             = 0x00AD,
  OP_SET_CAR_DRIVING_STYLE            = 0x00AE,
  OP_IS_CHAR_IN_ANY_CAR               = 0x00DF,
  OP_ADD_SCORE                        = 0x0109,
  OP_CLEAR_WANTED_LEVEL               = 0x0110,
  OP_IS_CHAR_DEAD                     = 0x0118,
  OP_IS_CAR_DEAD                      = 0x0119,
  OP_CREATE_CHAR_INSIDE_CAR           = 0x0129,
  OP_REMOVE_BLIP                      = 0x0164,
  OP_CHANGE_BLIP_COLOUR               = 0x0165,
  OP_SET_CAR_HEADING                  = 0x0175,
  OP_ADD_BLIP_FOR_CAR                 = 0x0186,
  OP_ADD_BLIP_FOR_CHAR                = 0x0187,
  OP_ADD_BLIP_FOR_COORD               = 0x018A,
  OP_GIVE_WEAPON_TO_CHAR              = 0x01B2,
  OP_SET_CURRENT_CHAR_WEAPON          = 0x01B9,
  OP_IS_CAR_STOPPED                   = 0x01C1,
  OP_MARK_CHAR_AS_NO_LONGER_NEEDED    = 0x01C2,
  OP_MARK_CAR_AS_NO_LONGER_NEEDED     = 0x01C3,
  OP_SET_MAX_WANTED_LEVEL             = 0x01F0,
  OP_GET_PLAYER_CHAR                  = 0x01F5,
  OP_SET_POLICE_IGNORE_PLAYER         = 0x01F7,
  OP_GENERATE_RANDOM_INT_IN_RANGE     = 0x0209,
  OP_SET_CHAR_HEALTH                  = 0x0223,
  OP_GET_CAR_HEALTH                   = 0x0227,
  OP_REQUEST_MODEL                    = 0x0247,
  OP_HAS_MODEL_LOADED                 = 0x0248,
  OP_MARK_MODEL_AS_NO_LONGER_NEEDED   = 0x0249,
  OP_IS_CHAR_SHOOTING                 = 0x02E0,
  OP_SET_CHAR_ACCURACY                = 0x02E2,
  OP_GET_CAR_SPEED                    = 0x02E3,
  OP_GET_CAR_FORWARD_X                = 0x02F8,
  OP_GET_CAR_FORWARD_Y                = 0x02F9,
  OP_ADD_ARMOUR_TO_CHAR               = 0x035F,
  OP_CREATE_RANDOM_CHAR               = 0x0376,
  OP_SWITCH_CAR_SIREN                 = 0x0397,
  OP_STORE_CAR_CHAR_IS_IN_NO_SAVE     = 0x03C0,
  OP_ADD_STUCK_CAR_CHECK              = 0x03CC,
  OP_IS_CAR_STUCK                     = 0x03CE,
  OP_GET_CLOSEST_CAR_NODE_WITH_HEADING= 0x03D3,
  OP_GET_OFFSET_FROM_CAR_IN_WORLD_COORDS = 0x0407,
  OP_IS_CHAR_SITTING_IN_CAR           = 0x0448,
  OP_IS_CHAR_SITTING_IN_ANY_CAR       = 0x0449,
  OP_IS_CHAR_ON_FOOT                  = 0x044B,
  OP_IS_PLAYER_TARGETTING_CHAR        = 0x0457,
  OP_GET_DRIVER_OF_CAR                = 0x046C,
  OP_REMOVE_ALL_CHAR_WEAPONS          = 0x048F,
  OP_SET_CAR_FORWARD_SPEED            = 0x04BA,
  OP_GET_OFFSET_FROM_CHAR_IN_WORLD_COORDS = 0x04C4,
  OP_GET_CHAR_ARMOUR                  = 0x04DD,
  OP_REMOVE_STUCK_CAR_CHECK           = 0x03CD,
  OP_CREATE_RANDOM_CHAR_AS_DRIVER     = 0x0560,
  OP_IS_CHAR_IN_ANY_POLICE_VEHICLE    = 0x056C,
  OP_DOES_CHAR_EXIST                  = 0x056D,
  OP_DOES_VEHICLE_EXIST               = 0x056E,
  OP_TASK_STAND_STILL                 = 0x05BA,
  OP_TASK_LOOK_AT_CHAR                = 0x05BF,
  OP_TASK_COWER                       = 0x05C3,
  OP_TASK_HANDS_UP                    = 0x05C4,
  OP_TASK_ENTER_CAR_AS_PASSENGER      = 0x05CA,
  OP_TASK_ENTER_CAR_AS_DRIVER         = 0x05CB,
  OP_TASK_LEAVE_CAR                   = 0x05CD,
  OP_TASK_LEAVE_CAR_AND_FLEE          = 0x05CF,
  OP_TASK_CAR_DRIVE_TO_COORD          = 0x05D1,
  OP_TASK_CAR_DRIVE_WANDER            = 0x05D2,
  OP_TASK_GOTO_CHAR                   = 0x05D9,
  OP_TASK_SMART_FLEE_CHAR             = 0x05DD,
  OP_TASK_WANDER_STANDARD             = 0x05DE,
  OP_TASK_KILL_CHAR_ON_FOOT           = 0x05E2,
  OP_TASK_LEAVE_ANY_CAR               = 0x0633,
  OP_TASK_TURN_CHAR_TO_FACE_CHAR      = 0x0639,
  OP_CLEAR_CHAR_TASKS                 = 0x0687,
  OP_TASK_CAR_TEMP_ACTION             = 0x06C7,
  OP_TASK_CAR_MISSION                 = 0x06E1,
  OP_BUILD_PLAYER_MODEL               = 0x070D,
  OP_GET_RANDOM_CAR_IN_SPHERE_NO_SAVE = 0x073E,
  OP_TASK_FLEE_CHAR_ANY_MEANS         = 0x0751,
  OP_SET_CAR_AS_MISSION_CAR           = 0x0763,
  OP_CLEAR_CHAR_TASKS_IMMEDIATELY     = 0x0792,
  OP_TASK_GOTO_CHAR_AIMING            = 0x07A3,
  OP_SET_CAR_ENGINE_ON                = 0x0918,
  OP_SET_CHAR_KEEP_TASK               = 0x0961,
  OP_GET_RANDOM_CAR_MODEL_IN_MEMORY   = 0x09B2,
  OP_SET_CHAR_WANTED_BY_POLICE        = 0x09B6,
  OP_SET_PLAYER_MODEL                 = 0x09C7,
  OP_SET_INT_STAT                     = 0x0629,
  OP_GET_INT_STAT                     = 0x0652,
  OP_REMOVE_IPL                       = 0x0777,
};

/* Values for some command settings */
enum { PEDTYPE_CIVMALE = 4, PEDTYPE_COP = 6, PEDTYPE_CRIMINAL = 20, PEDTYPE_MISSION1 = 24 };
enum { BLIP_RED = 0, BLIP_GREEN = 1, BLIP_BLUE = 2, BLIP_WHITE = 3, BLIP_YELLOW = 4 };
enum { DRIVE_STOP_FOR_CARS = 0, DRIVE_SLOW_FOR_CARS = 1, DRIVE_AVOID_CARS = 2, DRIVE_PLOUGH = 3 };
enum { CARMISSION_RAM_CAR = 15, CARMISSION_BLOCK_CAR = 17 };
enum { TEMPACTION_WAIT = 1 };
enum { SEAT_FRONT_RIGHT = 0, SEAT_REAR_LEFT = 1, SEAT_REAR_RIGHT = 2 };

/* Model numbers */
enum {
  MODEL_LAPD1 = 280, MODEL_SFPD1 = 281, MODEL_LVPD1 = 282, MODEL_CSHER = 283,
  MODEL_COPCARLA = 596, MODEL_COPCARSF = 597, MODEL_COPCARVG = 598, MODEL_COPCARRU = 599,
  MODEL_NITESTICK = 334, MODEL_COLT45 = 346, MODEL_CHROMEGUN = 349,
  MODEL_KNIFE = 335, MODEL_BAT = 336, MODEL_TEC9 = 372,
};

/* Weapon numbers */
enum {
  WEAPON_NIGHTSTICK = 3, WEAPON_KNIFE = 4, WEAPON_BAT = 5,
  WEAPON_PISTOL = 22, WEAPON_SHOTGUN = 25, WEAPON_TEC9 = 32,
};

#endif
