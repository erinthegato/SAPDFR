/* callouts.c -- SAPDFR: dispatch sends you to crimes
 *
 * While you are on duty, dispatch offers a callout every minute or two.
 * Accept it in the MDT, drive to the yellow blip, and deal with the suspects.
 * When every suspect is arrested, dead, released or gone, the call is
 * "Code 4" (finished) and you get paid.
 *
 * Callout steps:  OFFERED -> EN_ROUTE -> ON_SCENE -> FINISHED
 */

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "sapdfr_internal.h"

typedef enum {
  CO_STOLEN_CAR,
  CO_STREET_FIGHT,
  CO_ARMED_ROBBERY,
  CO_SUSPICIOUS_PERSON,
  CO_SHOTS_FIRED,
  CO_PURSUIT,
  CO_DUI,
  CO_COUNT
} CalloutType;

typedef struct {
  const char *title;
  const char *radio;         // what dispatch says
  int reward;
  float spawn_dist;          // spawn the scene when you are this close
  float react_dist;          // suspects notice you at this distance (0 = never)
} CalloutInfo;

static const CalloutInfo info[CO_COUNT] = {
  { "Stolen Vehicle",     "a stolen vehicle was spotted",              350, 160.0f, 45.0f },
  { "Street Fight",       "reports of a fight in progress",            250, 130.0f, 25.0f },
  { "Armed Robbery",      "an armed robbery in progress",              500, 130.0f, 35.0f },
  { "Suspicious Person",  "a suspicious person was reported",          200, 120.0f, 12.0f },
  { "Shots Fired",        "reports of shots fired",                    600, 150.0f, 60.0f },
  { "Pursuit in Progress","units are in pursuit of a fleeing vehicle", 550, 220.0f,  1.0f },
  { "Drunk Driver",       "a possible drunk driver was reported",      300, 160.0f,  0.0f },
};

#define MAX_CALL_PEDS 3

static struct {
  CallStage stage;
  CalloutType type;
  Vec3 pos;
  float heading;
  int blip;
  int victim;
  Suspect *suspects[MAX_CALL_PEDS];
  int reacted[MAX_CALL_PEDS];
  int num_suspects;
  unsigned int stage_time;
  unsigned int next_offer_time;
  char area[32];
} call;

int callouts_enabled = 1;
int callout_frequency = 1;

CallStage callout_stage(void) {
  return call.stage;
}

const char *callout_title(void) {
  return call.stage == CALL_NONE ? "" : info[call.type].title;
}

void callouts_reset_timer(void) {
  static const int min_s[3] = { 120, 60, 30 };
  static const int max_s[3] = { 240, 130, 70 };
  int f = callout_frequency;
  if (f < 0 || f > 2)
    f = 1;
  call.next_offer_time = game_time() + rnd(min_s[f], max_s[f]) * 1000;
}

static void set_stage(CallStage st) {
  call.stage = st;
  call.stage_time = game_time();
}

/* ---------- offering a call ---------- */

static int pick_location(Vec3 from, float min_d, float max_d, Vec3 *out, float *heading) {
  for (int tries = 0; tries < 6; tries++) {
    float angle = rnd(0, 359) * 3.14159265f / 180.0f;
    float d = (float)rnd((int)min_d, (int)max_d);
    Vec3 probe = { from.x + d * sinf(angle), from.y + d * cosf(angle), from.z };
    if (road_node_near(probe, out, heading) && dist2d(*out, from) > min_d * 0.6f)
      return 1;
  }
  return 0;
}

static void offer_call(void) {
  Vec3 pp = ped_pos(player_ped());
  CalloutType type = (CalloutType)rnd(0, CO_COUNT - 1);
  float min_d = (type == CO_PURSUIT) ? 250.0f : 350.0f;
  float max_d = (type == CO_PURSUIT) ? 350.0f : 800.0f;
  if (!pick_location(pp, min_d, max_d, &call.pos, &call.heading)) {
    call.next_offer_time = game_time() + 5000;  // try again soon
    return;
  }
  memset(call.suspects, 0, sizeof(call.suspects));
  memset(call.reacted, 0, sizeof(call.reacted));
  call.num_suspects = 0;
  call.blip = NO_HANDLE;
  call.victim = NO_HANDLE;
  call.type = type;
  snprintf(call.area, sizeof(call.area), "%s", area_name(call.pos));
  set_stage(CALL_OFFERED);
  mdt.alert = 1;
  ui_subtitle(6000, "~b~Dispatch:~w~ Any unit, %s in %s. Respond Code 3.", info[type].radio, call.area);
  ui_help("New callout: ~y~%s~w~~n~Open the MDT (SELECT+R1 or tap ^MDT) to respond.", info[type].title);
}

void callout_accept(void) {
  if (call.stage != CALL_OFFERED)
    return;
  mdt.alert = 0;
  call.blip = blip_coord(call.pos, BLIP_YELLOW);
  set_stage(CALL_EN_ROUTE);
  ui_subtitle(4000, "~b~You:~w~ %s, show me responding.", callsign);
  if (call.type == CO_PURSUIT)
    backup_request(JOB_PATROL);  // another unit is already chasing
}

void callout_decline(void) {
  if (call.stage != CALL_OFFERED)
    return;
  mdt.alert = 0;
  ui_subtitle(3000, "~b~Dispatch:~w~ Copy, another unit will take it.");
  set_stage(CALL_NONE);
  callouts_reset_timer();
}

/* ---------- building the scene ---------- */

static Suspect *add_suspect(int ped, int car, int compliance, int aggression) {
  if (ped == NO_HANDLE || call.num_suspects >= MAX_CALL_PEDS)
    return NULL;
  Suspect *s = suspect_add(ped, car, 1);
  if (!s)
    return NULL;
  s->compliance = compliance;
  s->aggression = aggression;
  call.suspects[call.num_suspects++] = s;
  return s;
}

static Vec3 offset(Vec3 p, float dx, float dy) {
  Vec3 r = { p.x + dx, p.y + dy, p.z + 1.0f };
  return r;
}

static int weapons_ready(void) {
  int models[2] = { MODEL_COLT45, MODEL_TEC9 };
  return models_ready(models, 2);
}

static int spawn_scene(void) {
  Vec3 p = call.pos;
  switch (call.type) {
    case CO_STOLEN_CAR:
    case CO_DUI:
    case CO_PURSUIT: {
      int model = random_loaded_car_model();
      if (model == NO_HANDLE)
        return 0;
      int car = spawn_car(model, p, call.heading);
      if (car == NO_HANDLE)
        return 0;
      int driver = spawn_random_driver(car);
      if (call.type == CO_STOLEN_CAR) {
        cmd(OP_TASK_CAR_DRIVE_WANDER, "iifi", driver, car, 14.0f, DRIVE_STOP_FOR_CARS);
        Suspect *s = add_suspect(driver, car, 30, 5);
        if (s) s->person.stolen_car = 1;
      } else if (call.type == CO_DUI) {
        cmd(OP_TASK_CAR_DRIVE_WANDER, "iifi", driver, car, 22.0f, DRIVE_PLOUGH);
        Suspect *s = add_suspect(driver, car, 75, 5);
        if (s) s->person.drunk = 1;
        ui_help("Find the ~y~drunk driver~w~ and pull them over:~n~get close, open the MDT and order them to stop.");
      } else {
        Suspect *s = add_suspect(driver, car, 0, 0);  // will run straight away
        if (s) s->person.stolen_car = chance(50);
      }
      break;
    }

    case CO_STREET_FIGHT: {
      int a = spawn_random_ped(offset(p, 1.5f, 0.0f));
      int b = spawn_random_ped(offset(p, -1.5f, 0.0f));
      if (a == NO_HANDLE || b == NO_HANDLE)
        return 0;
      cmd(OP_REMOVE_ALL_CHAR_WEAPONS, "i", a);
      cmd(OP_REMOVE_ALL_CHAR_WEAPONS, "i", b);
      cmd(OP_TASK_KILL_CHAR_ON_FOOT, "ii", a, b);
      cmd(OP_TASK_KILL_CHAR_ON_FOOT, "ii", b, a);
      add_suspect(a, NO_HANDLE, 50, 20);
      add_suspect(b, NO_HANDLE, 50, 20);
      break;
    }

    case CO_ARMED_ROBBERY: {
      if (!weapons_ready())
        return 0;
      int robber = spawn_random_ped(offset(p, 0.0f, 0.0f));
      int victim = spawn_random_ped(offset(p, 2.0f, 1.0f));
      if (robber == NO_HANDLE)
        return 0;
      cmd(OP_GIVE_WEAPON_TO_CHAR, "iii", robber, WEAPON_PISTOL, 60);
      cmd(OP_SET_CURRENT_CHAR_WEAPON, "ii", robber, WEAPON_PISTOL);
      if (victim != NO_HANDLE) {
        cmd(OP_TASK_COWER, "i", victim);
        cmd(OP_TASK_GOTO_CHAR_AIMING, "iiff", robber, victim, 2.0f, 4.0f);
        call.victim = victim;
      }
      Suspect *s = add_suspect(robber, NO_HANDLE, 25, 45);
      if (s) s->armed = 1;
      break;
    }

    case CO_SUSPICIOUS_PERSON: {
      int ped = spawn_random_ped(offset(p, 2.0f, 2.0f));
      if (ped == NO_HANDLE)
        return 0;
      cmd(OP_TASK_WANDER_STANDARD, "i", ped);
      add_suspect(ped, NO_HANDLE, 70, 5);
      break;
    }

    case CO_SHOTS_FIRED: {
      if (!weapons_ready())
        return 0;
      for (int i = 0; i < 2; i++) {
        int ped = spawn_random_ped(offset(p, i * 2.5f, 1.0f));
        if (ped == NO_HANDLE)
          continue;
        cmd(OP_GIVE_WEAPON_TO_CHAR, "iii", ped, WEAPON_TEC9, 300);
        cmd(OP_SET_CURRENT_CHAR_WEAPON, "ii", ped, WEAPON_TEC9);
        cmd(OP_SET_CHAR_ACCURACY, "ii", ped, 35);
        Suspect *s = add_suspect(ped, NO_HANDLE, 15, 60);
        if (s) s->armed = 1;
      }
      if (call.num_suspects == 0)
        return 0;
      break;
    }

    default:
      return 0;
  }
  return call.num_suspects > 0;
}

/* ---------- ending ---------- */

void callout_end(int code4) {
  if (call.stage == CALL_NONE)
    return;
  blip_remove(&call.blip);
  // Anyone still involved is let go (they stay in the world as normal people).
  for (int i = 0; i < call.num_suspects; i++) {
    Suspect *s = call.suspects[i];
    if (s && s->used && !suspect_finished(s))
      suspect_set_state(s, SUS_RELEASED);
  }
  if (call.victim != NO_HANDLE)
    release_ped(call.victim);
  call.victim = NO_HANDLE;
  call.num_suspects = 0;
  mdt.alert = 0;

  if (code4) {
    stats_add(&shift_stats.callouts);
    pay(info[call.type].reward, info[call.type].title);
    ui_subtitle(5000, "~b~You:~w~ %s, show me Code 4.  ~b~Dispatch:~w~ Copy, good work.", callsign);
  } else if (call.stage != CALL_OFFERED) {
    ui_subtitle(3500, "~b~Dispatch:~w~ Copy, callout cancelled.");
  }
  set_stage(CALL_NONE);
  callouts_reset_timer();
}

/* ---------- each frame ---------- */

void callouts_update(void) {
  unsigned int now = game_time();
  Vec3 pp = ped_pos(player_ped());

  switch (call.stage) {
    case CALL_NONE:
      if (!callouts_enabled || traffic_active() || game_player_on_story_mission())
        break;
      if (!suspects_all_finished(0))
        break;
      if (call.next_offer_time == 0)
        callouts_reset_timer();
      if (now >= call.next_offer_time)
        offer_call();
      break;

    case CALL_OFFERED:
      if (now - call.stage_time > 30000) {
        mdt.alert = 0;
        ui_subtitle(3000, "~b~Dispatch:~w~ Disregard, another unit is responding.");
        set_stage(CALL_NONE);
        callouts_reset_timer();
      }
      break;

    case CALL_EN_ROUTE: {
      float d = dist2d(pp, call.pos);
      if (d < info[call.type].spawn_dist) {
        if (spawn_scene()) {
          blip_remove(&call.blip);
          set_stage(CALL_ON_SCENE);
          ui_subtitle(3500, "~b~Dispatch:~w~ You are approaching the scene. Suspect marked in ~r~red~w~.");
          if (call.type == CO_PURSUIT) {
            for (int i = 0; i < call.num_suspects; i++) {
              suspect_react_to_police(call.suspects[i]);
              call.reacted[i] = 1;
            }
          }
        } else if (now - call.stage_time > 120000) {
          callout_end(0);
        }
      }
      break;
    }

    case CALL_ON_SCENE: {
      for (int i = 0; i < call.num_suspects; i++) {
        Suspect *s = call.suspects[i];
        if (call.reacted[i] || !s || !s->used || suspect_finished(s))
          continue;
        float rd = info[call.type].react_dist;
        if (rd > 0.0f && dist3d(pp, ped_pos(s->ped)) < rd) {
          call.reacted[i] = 1;
          suspect_react_to_police(s);
        }
      }
      if (suspects_all_finished(1)) {
        set_stage(CALL_FINISHED);
      }
      break;
    }

    case CALL_FINISHED:
      if (now - call.stage_time > 2500)
        callout_end(1);
      break;
  }
}

void callout_describe(char *out, int out_size) {
  Vec3 pp = ped_pos(player_ped());
  char dir[48];
  int n = 0;
  switch (call.stage) {
    case CALL_NONE:
      snprintf(out, out_size, "No active callout.~n~~n~Status: %s",
               callouts_enabled ? "~g~Available for calls" : "~y~Callouts paused (see Shift tab)");
      return;
    case CALL_OFFERED:
      direction_text(pp, call.pos, dir, sizeof(dir));
      snprintf(out, out_size, "~y~NEW CALL: %s~w~~n~Area: %s~n~Location: %s~n~Priority: Code 3~n~~n~Respond?",
               info[call.type].title, call.area, dir);
      return;
    default:
      break;
  }
  direction_text(pp, call.pos, dir, sizeof(dir));
  n += snprintf(out + n, out_size - n, "~b~%s~w~~n~Area: %s~n~", info[call.type].title, call.area);
  if (call.stage == CALL_EN_ROUTE)
    n += snprintf(out + n, out_size - n, "Status: ~y~En route~w~ - %s~n~", dir);
  else
    n += snprintf(out + n, out_size - n, "Status: ~g~On scene~w~~n~");
  for (int i = 0; i < call.num_suspects && n < out_size - 60; i++) {
    static const char *names[] = {
      "-", "Not yet contacted", "FLEEING (vehicle)", "FLEEING (on foot)", "ATTACKING",
      "Hands up", "Cuffed", "Being escorted", "In your car", "With transport",
      "Booked", "Released", "Deceased", "Escaped",
    };
    Suspect *s = call.suspects[i];
    if (!s)
      continue;
    n += snprintf(out + n, out_size - n, "Suspect %d: %s~n~", i + 1, names[s->state]);
  }
}

void callouts_clear(void) {
  blip_remove(&call.blip);
  memset(&call, 0, sizeof(call));
  call.blip = NO_HANDLE;
  call.victim = NO_HANDLE;
  mdt.alert = 0;
}
