/* backup.c -- SAPDFR: calling other police units for help
 *
 * Two kinds of backup:
 *   Patrol unit    - two officers drive to you (or chase a fleeing suspect),
 *                    get out and help: they cover surrendered suspects and
 *                    go after suspects who run or fight.
 *   Transport unit - picks up a handcuffed suspect and drives them away to
 *                    be booked, so you do not have to.
 *
 * Each unit goes through these steps:
 *   LOADING -> RESPONDING -> (CHASING) -> ON_SCENE / PICKUP -> LEAVING
 */

#include <math.h>
#include <string.h>

#include "sapdfr_internal.h"

#define OP_CREATE_CHAR_AS_PASSENGER 0x01C8
#define OP_WARP_CHAR_INTO_CAR_AS_PASSENGER 0x0430

typedef enum {
  UNIT_FREE,
  UNIT_LOADING,
  UNIT_RESPONDING,
  UNIT_CHASING,
  UNIT_ON_SCENE,
  UNIT_PICKUP,
  UNIT_LEAVING,
} UnitState;

#define MAX_UNITS 3

typedef struct {
  UnitState state;
  int job;
  int car, driver, partner, blip;
  int car_model, ped_model;
  Suspect *prisoner;
  int got_out;
  unsigned int state_time;
  unsigned int retask_time;
  int spawn_tries;
} Unit;

static Unit units[MAX_UNITS];

static void set_state(Unit *u, UnitState st) {
  u->state = st;
  u->state_time = game_time();
  u->retask_time = 0;  // give new orders right away
}

static int due(unsigned int *timer, unsigned int every_ms) {
  unsigned int now = game_time();
  if (now >= *timer) {
    *timer = now + every_ms;
    return 1;
  }
  return 0;
}

static void unit_free(Unit *u) {
  blip_remove(&u->blip);
  if (car_alive(u->car))
    cmd(OP_SWITCH_CAR_SIREN, "ii", u->car, 0);
  release_ped(u->driver);
  release_ped(u->partner);
  release_car(u->car);
  memset(u, 0, sizeof(*u));
  u->state = UNIT_FREE;
  u->car = u->driver = u->partner = u->blip = NO_HANDLE;
}

int backup_count(void) {
  int n = 0;
  for (int i = 0; i < MAX_UNITS; i++)
    if (units[i].state != UNIT_FREE && units[i].state != UNIT_LEAVING)
      n++;
  return n;
}

void backup_request(int job) {
  Unit *u = NULL;
  for (int i = 0; i < MAX_UNITS; i++) {
    if (units[i].state == UNIT_FREE) {
      u = &units[i];
      break;
    }
  }
  if (!u) {
    ui_subtitle(3500, "~b~Dispatch:~w~ Negative, no units available right now.");
    return;
  }

  Suspect *prisoner = NULL;
  if (job == JOB_TRANSPORT) {
    prisoner = suspect_needing_transport();
    if (!prisoner) {
      ui_subtitle(3500, "~b~Dispatch:~w~ No handcuffed suspect to transport.");
      return;
    }
    prisoner->transport_called = 1;
  }

  memset(u, 0, sizeof(*u));
  u->car = u->driver = u->partner = u->blip = NO_HANDLE;
  u->job = job;
  u->prisoner = prisoner;
  Vec3 pp = ped_pos(player_ped());
  u->car_model = region_cop_car_model(pp);
  u->ped_model = region_cop_model(pp);
  set_state(u, UNIT_LOADING);
  ui_subtitle(3500, "~b~Dispatch:~w~ Copy, %s unit is on the way.",
              job == JOB_TRANSPORT ? "a transport" : "a backup");
}

static int try_spawn(Unit *u) {
  int models[3] = { u->car_model, u->ped_model, MODEL_COLT45 };
  if (!models_ready(models, 3))
    return 0;

  // Spawn on a road about 120-180 m away, out of sight.
  Vec3 pp = ped_pos(player_ped());
  float angle = rnd(0, 359) * 3.14159265f / 180.0f;
  float dist = (float)rnd(120, 180);
  Vec3 probe = { pp.x + dist * sinf(angle), pp.y + dist * cosf(angle), pp.z };
  Vec3 node;
  float heading;
  if (!road_node_near(probe, &node, &heading) || dist2d(node, pp) < 70.0f) {
    if (++u->spawn_tries > 20)
      node = probe;  // give up being picky
    else
      return 0;
  }

  u->car = spawn_car(u->car_model, node, heading);
  if (u->car == NO_HANDLE)
    return 0;
  u->driver = spawn_driver(u->car, PEDTYPE_COP, u->ped_model);
  if (u->job == JOB_PATROL) {
    cmd(OP_CREATE_CHAR_AS_PASSENGER, "iiiiI", u->car, PEDTYPE_COP, u->ped_model, SEAT_FRONT_RIGHT, &u->partner);
    own_ped(u->partner);
  }
  int cops[2] = { u->driver, u->partner };
  for (int i = 0; i < 2; i++) {
    if (cops[i] == NO_HANDLE)
      continue;
    cmd(OP_GIVE_WEAPON_TO_CHAR, "iii", cops[i], WEAPON_PISTOL, 200);
    cmd(OP_SET_CHAR_ACCURACY, "ii", cops[i], 60);
  }
  cmd(OP_SWITCH_CAR_SIREN, "ii", u->car, 1);
  u->blip = blip_car(u->car, BLIP_BLUE);
  models_release(models, 3);
  return 1;
}

static void cops_get_out(Unit *u) {
  if (u->got_out)
    return;
  cmd(OP_TASK_LEAVE_ANY_CAR, "i", u->driver);
  if (u->partner != NO_HANDLE)
    cmd(OP_TASK_LEAVE_ANY_CAR, "i", u->partner);
  u->got_out = 1;
}

static void cops_get_in(Unit *u) {
  if (!u->got_out)
    return;
  cmd(OP_TASK_ENTER_CAR_AS_DRIVER, "iii", u->driver, u->car, 20000);
  if (u->partner != NO_HANDLE && ped_alive(u->partner))
    cmd(OP_TASK_ENTER_CAR_AS_PASSENGER, "iiii", u->partner, u->car, 20000, SEAT_FRONT_RIGHT);
  u->got_out = 0;
}

/* What an officer on foot should do right now. */
static void officer_orders(int cop, Vec3 cop_pos, int player) {
  if (!ped_alive(cop) || ped_in_any_car(cop))
    return;
  Suspect *s = suspect_nearest(cop_pos, 70.0f);
  if (s && (s->state == SUS_FIGHT)) {
    cmd(OP_TASK_KILL_CHAR_ON_FOOT, "ii", cop, s->ped);
  } else if (s && (s->state == SUS_FLEE_FOOT || s->state == SUS_SURRENDER ||
                   s->state == SUS_CALM)) {
    cmd(OP_TASK_GOTO_CHAR_AIMING, "iiff", cop, s->ped, 3.0f, 8.0f);
  } else {
    cmd(OP_TASK_GOTO_CHAR, "iiif", cop, player, 8000, 4.0f);
  }
}

static void unit_update(Unit *u) {
  unsigned int now = game_time();
  unsigned int in_state = now - u->state_time;
  int player = player_ped();
  Vec3 pp = ped_pos(player);

  if (u->state == UNIT_LOADING) {
    if (try_spawn(u))
      set_state(u, UNIT_RESPONDING);
    else if (in_state > 15000) {
      ui_subtitle(3000, "~b~Dispatch:~w~ Unit could not reach you, try again.");
      if (u->prisoner)
        u->prisoner->transport_called = 0;
      unit_free(u);
    }
    return;
  }

  // Unit wrecked or officers down: it is out of action.
  if (!car_alive(u->car) || !ped_alive(u->driver)) {
    if (u->state != UNIT_LEAVING)
      ui_subtitle(3500, "~b~Dispatch:~w~ We lost contact with your backup unit.");
    if (u->prisoner && u->prisoner->state == SUS_TRANSPORT)
      suspect_set_state(u->prisoner, SUS_CUFFED);
    if (u->prisoner)
      u->prisoner->transport_called = 0;
    unit_free(u);
    return;
  }

  Vec3 cp = car_pos(u->car);

  switch (u->state) {
    case UNIT_RESPONDING: {
      Suspect *runner = (u->job == JOB_PATROL) ? suspect_fleeing_in_car() : NULL;
      if (runner && car_alive(runner->car)) {
        set_state(u, UNIT_CHASING);
        break;
      }
      Vec3 target = pp;
      if (u->job == JOB_TRANSPORT) {
        if (!u->prisoner || suspect_finished(u->prisoner) || u->prisoner->state != SUS_CUFFED) {
          set_state(u, UNIT_LEAVING);
          break;
        }
        target = ped_pos(u->prisoner->ped);
      }
      if (dist2d(cp, target) < 22.0f) {
        if (u->job == JOB_TRANSPORT) {
          set_state(u, UNIT_PICKUP);
        } else {
          cops_get_out(u);
          set_state(u, UNIT_ON_SCENE);
        }
        break;
      }
      if (due(&u->retask_time, 5000))
        cmd(OP_TASK_CAR_DRIVE_TO_COORD, "iiffffiii", u->driver, u->car, target.x, target.y, target.z,
            30.0f, 0, 0, DRIVE_AVOID_CARS);
      break;
    }

    case UNIT_CHASING: {
      Suspect *runner = suspect_fleeing_in_car();
      if (!runner || !car_alive(runner->car)) {
        set_state(u, UNIT_RESPONDING);
        break;
      }
      if (due(&u->retask_time, 6000))
        cmd(OP_TASK_CAR_MISSION, "iiiifi", u->driver, u->car, runner->car, CARMISSION_BLOCK_CAR,
            40.0f, DRIVE_AVOID_CARS);
      break;
    }

    case UNIT_ON_SCENE: {
      // A suspect drove off: everyone back in the car and give chase.
      if (suspect_fleeing_in_car()) {
        cops_get_in(u);
        if (ped_in_any_car(u->driver))
          set_state(u, UNIT_CHASING);
        break;
      }
      if (due(&u->retask_time, 4000)) {
        officer_orders(u->driver, ped_pos(u->driver), player);
        officer_orders(u->partner, ped_pos(u->partner), player);
      }
      break;
    }

    case UNIT_PICKUP: {
      Suspect *p = u->prisoner;
      if (!p || suspect_finished(p)) {
        set_state(u, UNIT_LEAVING);
        break;
      }
      if (p->state == SUS_CUFFED) {
        cmd(OP_TASK_ENTER_CAR_AS_PASSENGER, "iiii", p->ped, u->car, 20000, SEAT_REAR_LEFT);
        suspect_set_state(p, SUS_TRANSPORT);
        ui_subtitle(3000, "Transport unit is taking the suspect.");
      }
      if (p->state != SUS_TRANSPORT) {
        // The player took the suspect themselves.
        set_state(u, UNIT_LEAVING);
        break;
      }
      if (cmd(OP_IS_CHAR_SITTING_IN_CAR, "ii", p->ped, u->car)) {
        cmd(OP_TASK_CAR_DRIVE_WANDER, "iifi", u->driver, u->car, 15.0f, DRIVE_STOP_FOR_CARS);
        set_state(u, UNIT_LEAVING);
      } else if (in_state > 25000) {
        cmd(OP_WARP_CHAR_INTO_CAR_AS_PASSENGER, "iii", p->ped, u->car, SEAT_REAR_LEFT);
      }
      break;
    }

    case UNIT_LEAVING: {
      if (u->got_out)
        cops_get_in(u);
      if (ped_in_any_car(u->driver) && due(&u->retask_time, 8000)) {
        cmd(OP_SWITCH_CAR_SIREN, "ii", u->car, 0);
        cmd(OP_TASK_CAR_DRIVE_WANDER, "iifi", u->driver, u->car, 15.0f, DRIVE_STOP_FOR_CARS);
      }
      if (in_state > 15000 || dist2d(cp, pp) > 100.0f) {
        if (u->prisoner && u->prisoner->state == SUS_TRANSPORT) {
          ui_subtitle(3500, "~b~Dispatch:~w~ Transport unit has booked your suspect.");
          suspect_book(u->prisoner);
        }
        unit_free(u);
      }
      break;
    }

    default:
      break;
  }
}

void backup_dismiss_all(void) {
  int any = 0;
  for (int i = 0; i < MAX_UNITS; i++) {
    Unit *u = &units[i];
    if (u->state == UNIT_LOADING) {
      unit_free(u);
      any = 1;
    } else if (u->state != UNIT_FREE && u->state != UNIT_LEAVING && u->job == JOB_PATROL) {
      set_state(u, UNIT_LEAVING);
      any = 1;
    }
  }
  if (any)
    ui_subtitle(3000, "~b~You:~w~ Code 4, thanks for the help.");
}

void backup_update(void) {
  for (int i = 0; i < MAX_UNITS; i++)
    if (units[i].state != UNIT_FREE)
      unit_update(&units[i]);
}

void backup_clear(void) {
  for (int i = 0; i < MAX_UNITS; i++) {
    if (units[i].state != UNIT_FREE)
      unit_free(&units[i]);
    units[i].car = units[i].driver = units[i].partner = units[i].blip = NO_HANDLE;
  }
}

void backup_forget(void) {
  memset(units, 0, sizeof(units));
  for (int i = 0; i < MAX_UNITS; i++)
    units[i].car = units[i].driver = units[i].partner = units[i].blip = NO_HANDLE;
}
