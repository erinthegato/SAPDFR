/* traffic.c -- SAPDFR: pulling cars over
 *
 * Drive a police car behind someone, open the MDT, tap "Pull over vehicle
 * ahead". The driver pulls to the side and waits. Walk up to the window and
 * use the MDT to check their ID, give a ticket or warning, or order them out.
 * Some drivers with something to hide will floor it instead.
 */

#include <stdio.h>
#include <string.h>

#include "sapdfr_internal.h"

enum { TS_NONE, TS_PULLING_OVER, TS_STOPPED };

static struct {
  int stage;
  int car, driver;
  int player_car;
  Person person;
  int checked;
  int flee_rolled;
  unsigned int stage_time;
  unsigned int retask_time;
} ts = { TS_NONE, NO_HANDLE, NO_HANDLE, NO_HANDLE };

int traffic_active(void) {
  return ts.stage != TS_NONE;
}

const Person *traffic_person(void) {
  return (ts.stage != TS_NONE && ts.checked) ? &ts.person : NULL;
}

static void set_stage(int st) {
  ts.stage = st;
  ts.stage_time = game_time();
  ts.retask_time = 0;
}

/* Looks for a car with a driver just in front of the player's police car. */
static int find_car_ahead(void) {
  int player = player_ped();
  if (!ped_in_police_car(player))
    return NO_HANDLE;
  int my_car = ped_car(player);
  if (my_car == NO_HANDLE)
    return NO_HANDLE;
  float fx = 0, fy = 0;
  cmd(OP_GET_CAR_FORWARD_X, "iF", my_car, &fx);
  cmd(OP_GET_CAR_FORWARD_Y, "iF", my_car, &fy);
  Vec3 cp = car_pos(my_car);
  static const float distances[] = { 9.0f, 16.0f, 24.0f };
  for (int i = 0; i < 3; i++) {
    float d = distances[i];
    int car = NO_HANDLE;
    cmd(OP_GET_RANDOM_CAR_IN_SPHERE_NO_SAVE, "ffffiI", cp.x + fx * d, cp.y + fy * d, cp.z, 6.0f, -1, &car);
    if (car != NO_HANDLE && car != my_car && car_alive(car) && car_driver(car) != NO_HANDLE)
      return car;
  }
  return NO_HANDLE;
}

int traffic_can_start(void) {
  return ts.stage == TS_NONE && find_car_ahead() != NO_HANDLE;
}

static void hand_over_to_suspects(int run) {
  // The driver becomes a suspect (they ran, or you ordered them out).
  Suspect *s = suspect_add(ts.driver, ts.car, 0);
  if (!s)
    return;
  s->person = ts.person;
  s->checked = ts.checked;
  s->compliance = (ts.person.warrant || ts.person.stolen_car) ? 45 : 85;
  s->aggression = 5;
  if (run)
    suspect_force_flee(s);
  else
    suspect_force_surrender(s);  // gets out and puts hands up
  if (ts.player_car != NO_HANDLE && car_alive(ts.player_car))
    cmd(OP_SWITCH_CAR_SIREN, "ii", ts.player_car, run ? 1 : 0);
  // Ownership of car and driver now belongs to the suspect.
  ts.car = ts.driver = NO_HANDLE;
  set_stage(TS_NONE);
}

void traffic_start(void) {
  int car = find_car_ahead();
  if (car == NO_HANDLE) {
    ui_subtitle(2500, "No vehicle in front of you.");
    return;
  }
  int driver = car_driver(car);
  if (driver == NO_HANDLE)
    return;

  own_car(car);
  own_ped(driver);
  ts.car = car;
  ts.driver = driver;
  ts.player_car = ped_car(player_ped());
  ts.checked = 0;
  ts.flee_rolled = 0;
  person_generate(&ts.person, 0);
  stats_add(&shift_stats.traffic_stops);
  if (ts.player_car != NO_HANDLE)
    cmd(OP_SWITCH_CAR_SIREN, "ii", ts.player_car, 1);
  ui_subtitle(2500, "~b~You:~w~ Pull over to the side of the road!");

  int has_secret = ts.person.warrant || ts.person.stolen_car || ts.person.license == LICENSE_SUSPENDED;
  if ((has_secret && chance(35)) || chance(3)) {
    set_stage(TS_PULLING_OVER);
    hand_over_to_suspects(1);
    return;
  }

  Vec3 stop;
  cmd(OP_GET_OFFSET_FROM_CAR_IN_WORLD_COORDS, "ifffFFF", car, 3.5f, 22.0f, 0.0f, &stop.x, &stop.y, &stop.z);
  cmd(OP_TASK_CAR_DRIVE_TO_COORD, "iiffffiii", driver, car, stop.x, stop.y, stop.z, 10.0f, 0, 0,
      DRIVE_SLOW_FOR_CARS);
  set_stage(TS_PULLING_OVER);
}

int traffic_driver_in_car(void) {
  return ts.stage != TS_NONE && ped_alive(ts.driver) && car_exists(ts.car) &&
         cmd(OP_IS_CHAR_SITTING_IN_CAR, "ii", ts.driver, ts.car);
}

int traffic_driver_near_player(void) {
  if (ts.stage != TS_STOPPED || !ped_alive(ts.driver))
    return 0;
  int player = player_ped();
  return !ped_in_any_car(player) && dist3d(ped_pos(player), ped_pos(ts.driver)) < 6.0f;
}

void traffic_check_id(void) {
  if (ts.stage == TS_NONE)
    return;
  ts.checked = 1;
  records_add(&ts.person);
  ui_subtitle(4500, "~b~Dispatch:~w~ %s, licence %s%s%s.", ts.person.name,
              ts.person.license == LICENSE_VALID ? "valid" : "~r~not valid~w~",
              ts.person.warrant ? ", ~r~active warrant~w~" : "",
              ts.person.stolen_car ? ", ~r~vehicle reported stolen~w~" : "");
}

void traffic_end(void) {
  if (ts.stage == TS_NONE)
    return;
  if (ped_alive(ts.driver) && car_alive(ts.car) &&
      cmd(OP_IS_CHAR_SITTING_IN_CAR, "ii", ts.driver, ts.car)) {
    cmd(OP_CLEAR_CHAR_TASKS, "i", ts.driver);
    cmd(OP_TASK_CAR_DRIVE_WANDER, "iifi", ts.driver, ts.car, 14.0f, DRIVE_STOP_FOR_CARS);
  }
  if (ts.player_car != NO_HANDLE && car_alive(ts.player_car))
    cmd(OP_SWITCH_CAR_SIREN, "ii", ts.player_car, 0);
  release_ped(ts.driver);
  release_car(ts.car);
  ts.driver = ts.car = NO_HANDLE;
  set_stage(TS_NONE);
}

void traffic_ticket(void) {
  if (ts.stage == TS_NONE)
    return;
  int fine = ts.person.license == LICENSE_VALID ? 150 : 350;
  stats_add(&shift_stats.tickets);
  records_add(&ts.person);
  records_set_result(&ts.person, "Ticket");
  ui_subtitle(3500, "~b~You:~w~ Here's a $%d citation. Drive safe.", fine);
  pay(50, "Citation written");
  traffic_end();
}

void traffic_warning(void) {
  if (ts.stage == TS_NONE)
    return;
  stats_add(&shift_stats.warnings);
  records_add(&ts.person);
  records_set_result(&ts.person, "Warning");
  ui_subtitle(3000, "~b~You:~w~ I'll let you off with a warning this time.");
  traffic_end();
}

void traffic_order_out(void) {
  if (ts.stage != TS_STOPPED)
    return;
  ui_subtitle(2500, "~b~You:~w~ Step out of the vehicle, please.");
  int risky = ts.person.warrant || ts.person.stolen_car;
  hand_over_to_suspects(risky && chance(30));
}

void traffic_update(void) {
  if (ts.stage == TS_NONE)
    return;
  unsigned int in_stage = game_time() - ts.stage_time;
  if (!ped_alive(ts.driver) || !car_alive(ts.car)) {
    traffic_end();
    return;
  }
  Vec3 pp = ped_pos(player_ped());
  if (dist2d(pp, car_pos(ts.car)) > 150.0f) {
    ui_subtitle(3000, "You left the traffic stop.");
    traffic_end();
    return;
  }

  switch (ts.stage) {
    case TS_PULLING_OVER:
      if ((in_stage > 2500 && cmd(OP_IS_CAR_STOPPED, "i", ts.car)) || in_stage > 12000) {
        cmd(OP_TASK_CAR_TEMP_ACTION, "iiii", ts.driver, ts.car, TEMPACTION_WAIT, 600000);
        ui_help("Vehicle stopped. Walk up to the ~y~driver~w~ and open the MDT to talk to them.");
        set_stage(TS_STOPPED);
      }
      break;

    case TS_STOPPED:
      // Keep the car parked (the game sometimes forgets the order).
      if (game_time() >= ts.retask_time) {
        ts.retask_time = game_time() + 20000;
        if (traffic_driver_in_car())
          cmd(OP_TASK_CAR_TEMP_ACTION, "iiii", ts.driver, ts.car, TEMPACTION_WAIT, 600000);
      }
      // A nervous driver might take off when you walk up.
      if (!ts.flee_rolled && dist3d(pp, ped_pos(ts.driver)) < 8.0f) {
        ts.flee_rolled = 1;
        if ((ts.person.warrant || ts.person.stolen_car) && chance(15)) {
          ui_subtitle(3000, "~r~The driver is taking off!");
          hand_over_to_suspects(1);
        }
      }
      break;
  }
}

void traffic_clear(void) {
  ts.stage = TS_NONE;
  ts.car = ts.driver = ts.player_car = NO_HANDLE;
}
