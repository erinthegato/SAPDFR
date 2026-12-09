/* suspects.c -- SAPDFR: how suspects behave and how you arrest them
 *
 * Every suspect has a "state" (fleeing, fighting, hands up, cuffed...).
 * suspects_update() runs a few times per second and moves each suspect
 * from one state to the next depending on what the player does.
 *
 *   CALM --(sees police)--> FLEE / FIGHT / stays calm
 *   any  --("Stop! Police!")--> SURRENDER (hands up)   or flee / fight
 *   SURRENDER --(cuff)--> CUFFED --(put in car)--> ESCORTED --> IN_CUSTODY
 *   IN_CUSTODY --(drive to a station)--> BOOKED
 *   CUFFED --(transport unit)--> TRANSPORT --> BOOKED
 */

#include <stdio.h>
#include <string.h>

#include "sapdfr_internal.h"

#define OP_GET_CHAR_HEALTH                0x0226
#define OP_WARP_CHAR_INTO_CAR_AS_PASSENGER 0x0430

Suspect suspects[MAX_SUSPECTS];

static int ped_health(int ped) {
  int h = 100;
  if (ped_alive(ped))
    cmd(OP_GET_CHAR_HEALTH, "iI", ped, &h);
  return h;
}

/* Returns 1 (and restarts the timer) every `every_ms` milliseconds. Used to
 * repeat an order now and then, because the game can drop a ped's task. */
static int due(unsigned int *timer, unsigned int every_ms) {
  unsigned int now = game_time();
  if (now >= *timer) {
    *timer = now + every_ms;
    return 1;
  }
  return 0;
}

int suspect_finished(const Suspect *s) {
  return s->state >= SUS_BOOKED;
}

static int blip_colour_for(SuspectState st) {
  switch (st) {
    case SUS_SURRENDER: return BLIP_YELLOW;
    case SUS_CUFFED:
    case SUS_ESCORTED:
    case SUS_IN_CUSTODY:
    case SUS_TRANSPORT: return BLIP_GREEN;
    default:            return BLIP_RED;
  }
}

Suspect *suspect_add(int ped, int car, int from_callout) {
  for (int i = 0; i < MAX_SUSPECTS; i++) {
    Suspect *s = &suspects[i];
    if (s->used && !suspect_finished(s))
      continue;
    if (s->used)
      blip_remove(&s->blip);
    memset(s, 0, sizeof(*s));
    s->used = 1;
    s->ped = ped;
    s->car = car;
    s->blip = NO_HANDLE;
    s->custody_car = NO_HANDLE;
    s->from_callout = from_callout;
    s->compliance = 50;
    s->aggression = 15;
    person_generate(&s->person, 1);
    suspect_set_state(s, SUS_CALM);
    return s;
  }
  return NULL;
}

void suspect_set_state(Suspect *s, SuspectState st) {
  SuspectState old = s->state;
  s->state = st;
  s->state_time = game_time();
  s->aim_time = 0;
  s->far_time = 0;
  s->retask_time = s->state_time + 10000;

  if (suspect_finished(s)) {
    blip_remove(&s->blip);
    if (st != SUS_BOOKED)
      release_ped(s->ped);
    if (s->car != NO_HANDLE)
      release_car(s->car);
    return;
  }

  // Blip colour shows the suspect's state on the radar.
  if (old == SUS_NONE || blip_colour_for(old) != blip_colour_for(st)) {
    blip_remove(&s->blip);
    s->blip = blip_ped(s->ped, blip_colour_for(st));
  }
}

static void finish(Suspect *s, SuspectState st) {
  switch (st) {
    case SUS_BOOKED:
      stats_add(&shift_stats.arrests);
      records_set_result(&s->person, "Arrested");
      pay(s->person.warrant ? 400 : 250, "Suspect booked");
      if (ped_exists(s->ped))
        cmd(OP_DELETE_CHAR, "i", s->ped);
      release_ped(s->ped);
      break;
    case SUS_DEAD:
      stats_add(&shift_stats.suspects_killed);
      records_set_result(&s->person, "Deceased");
      ui_subtitle(4000, "~b~Dispatch:~w~ Copy, suspect is down. Coroner en route.");
      break;
    case SUS_ESCAPED:
      stats_add(&shift_stats.suspects_escaped);
      records_set_result(&s->person, "Escaped");
      ui_subtitle(4000, "~b~Dispatch:~w~ All units, suspect has evaded police.");
      break;
    case SUS_RELEASED:
      records_set_result(&s->person, "Released");
      break;
    default:
      break;
  }
  suspect_set_state(s, st);
}

void suspect_book(Suspect *s) {
  if (!suspect_finished(s))
    finish(s, SUS_BOOKED);
}

Suspect *suspect_nearest(Vec3 pos, float max_dist) {
  Suspect *best = NULL;
  float best_d = max_dist;
  for (int i = 0; i < MAX_SUSPECTS; i++) {
    Suspect *s = &suspects[i];
    if (!s->used || suspect_finished(s) || !ped_alive(s->ped))
      continue;
    float d = dist3d(pos, ped_pos(s->ped));
    if (d < best_d) {
      best_d = d;
      best = s;
    }
  }
  return best;
}

Suspect *suspect_fleeing_in_car(void) {
  for (int i = 0; i < MAX_SUSPECTS; i++)
    if (suspects[i].used && suspects[i].state == SUS_FLEE_CAR)
      return &suspects[i];
  return NULL;
}

Suspect *suspect_needing_transport(void) {
  for (int i = 0; i < MAX_SUSPECTS; i++)
    if (suspects[i].used && suspects[i].state == SUS_CUFFED && !suspects[i].transport_called)
      return &suspects[i];
  return NULL;
}

/* ---------- reactions ---------- */

static void start_flee(Suspect *s) {
  int player = player_ped();
  int car = ped_car(s->ped);
  if (car != NO_HANDLE && cmd(OP_IS_CHAR_SITTING_IN_ANY_CAR, "i", s->ped)) {
    s->car = car;
    own_car(car);
    cmd(OP_ADD_STUCK_CAR_CHECK, "ifi", car, 2.0f, 4000);
    cmd(OP_TASK_CAR_DRIVE_WANDER, "iifi", s->ped, car, 40.0f, DRIVE_AVOID_CARS);
    if (s->state != SUS_FLEE_CAR) {
      stats_add(&shift_stats.pursuits);
      ui_subtitle(4000, "~r~Suspect is fleeing in a vehicle!~w~ Pursuit in progress.");
    }
    suspect_set_state(s, SUS_FLEE_CAR);
  } else {
    cmd(OP_TASK_SMART_FLEE_CHAR, "iifi", s->ped, player, 200.0f, 60000);
    if (s->state != SUS_FLEE_FOOT)
      ui_subtitle(3500, "~r~Suspect is fleeing on foot!");
    suspect_set_state(s, SUS_FLEE_FOOT);
  }
}

static void start_fight(Suspect *s) {
  int player = player_ped();
  cmd(OP_TASK_KILL_CHAR_ON_FOOT, "ii", s->ped, player);
  cmd(OP_SET_CHAR_WANTED_BY_POLICE, "ii", s->ped, 1);  // other cops will help
  ui_subtitle(3500, "~r~Suspect is attacking!");
  suspect_set_state(s, SUS_FIGHT);
}

static void start_surrender(Suspect *s) {
  int car = ped_car(s->ped);
  if (car != NO_HANDLE) {
    // Stop the car first, then get out with hands up (see suspects_update).
    cmd(OP_TASK_CAR_TEMP_ACTION, "iiii", s->ped, car, TEMPACTION_WAIT, 5000);
    s->exiting_car = 1;
  } else {
    cmd(OP_CLEAR_CHAR_TASKS, "i", s->ped);
    cmd(OP_TASK_HANDS_UP, "ii", s->ped, 12000);
    s->exiting_car = 0;
  }
  cmd(OP_SET_CHAR_WANTED_BY_POLICE, "ii", s->ped, 0);
  suspect_set_state(s, SUS_SURRENDER);
}

void suspect_force_flee(Suspect *s) {
  start_flee(s);
}

void suspect_force_surrender(Suspect *s) {
  start_surrender(s);
}

void suspect_react_to_police(Suspect *s) {
  if (s->state != SUS_CALM)
    return;
  int r = rnd(1, 100);
  if (r <= s->compliance) {
    // Stays calm: on foot they stop what they were doing and wait for you.
    if (!ped_in_any_car(s->ped)) {
      cmd(OP_CLEAR_CHAR_TASKS, "i", s->ped);
      cmd(OP_TASK_TURN_CHAR_TO_FACE_CHAR, "ii", s->ped, player_ped());
    }
    return;
  }
  if (r <= s->compliance + s->aggression)
    start_fight(s);
  else
    start_flee(s);
}

void suspect_order_stop(Suspect *s) {
  if (s->state != SUS_CALM && s->state != SUS_FLEE_CAR &&
      s->state != SUS_FLEE_FOOT && s->state != SUS_FIGHT)
    return;
  ui_subtitle(2500, "~b~You:~w~ Police! Stop right there!");
  int r = rnd(1, 100);
  int bonus = (s->state == SUS_CALM) ? 25 : 0;  // calm people listen more
  if (r <= s->compliance + bonus) {
    ui_subtitle(3000, "~y~Suspect:~w~ Okay, okay! Don't shoot!");
    start_surrender(s);
  } else if (r <= s->compliance + bonus + s->aggression && !ped_in_any_car(s->ped)) {
    start_fight(s);
  } else {
    start_flee(s);
  }
}

void suspect_cuff(Suspect *s) {
  if (s->state != SUS_SURRENDER || s->exiting_car)
    return;
  cmd(OP_TASK_HANDS_UP, "ii", s->ped, 12000);
  records_add(&s->person);
  ui_subtitle(3000, "~g~Suspect is in handcuffs.");
  suspect_set_state(s, SUS_CUFFED);
}

void suspect_frisk(Suspect *s) {
  static const char *finds[] = {
    "nothing illegal", "a small bag of weed", "a stolen wallet",
    "a switchblade", "nothing illegal", "a crack pipe", "lock picks",
  };
  if (s->armed)
    snprintf(s->frisk_result, sizeof(s->frisk_result), "a loaded handgun");
  else
    snprintf(s->frisk_result, sizeof(s->frisk_result), "%s", finds[rnd(0, 6)]);
  s->frisked = 1;
  ui_subtitle(3500, "~b~Frisk:~w~ You found %s.", s->frisk_result);
}

void suspect_check_id(Suspect *s) {
  s->checked = 1;
  records_add(&s->person);
  ui_subtitle(4500, "~b~Dispatch:~w~ ID returns %s. %s", s->person.name,
              s->person.warrant ? "~r~Active warrant!" : "No warrants.");
}

void suspect_escort_to_car(Suspect *s, int car) {
  if (s->state != SUS_CUFFED || !car_alive(car))
    return;
  s->custody_car = car;
  cmd(OP_TASK_ENTER_CAR_AS_PASSENGER, "iiii", s->ped, car, 20000, SEAT_REAR_LEFT);
  suspect_set_state(s, SUS_ESCORTED);
}

void suspect_release(Suspect *s) {
  if (!ped_alive(s->ped))
    return;
  cmd(OP_CLEAR_CHAR_TASKS, "i", s->ped);
  cmd(OP_TASK_WANDER_STANDARD, "i", s->ped);
  ui_subtitle(3000, "~b~You:~w~ You're free to go.");
  finish(s, SUS_RELEASED);
}

/* ---------- the per-frame brain ---------- */

static void think(Suspect *s, int player, Vec3 pp, unsigned int now) {
  if (!ped_exists(s->ped)) {
    // The game removed the ped (far away, or handed over to transport).
    finish(s, (s->state == SUS_TRANSPORT) ? SUS_BOOKED : SUS_ESCAPED);
    return;
  }
  if (!ped_alive(s->ped)) {
    finish(s, SUS_DEAD);
    return;
  }

  Vec3 sp = ped_pos(s->ped);
  float d = dist3d(pp, sp);
  unsigned int in_state = now - s->state_time;
  int player_on_foot = !ped_in_any_car(player);

  switch (s->state) {
    case SUS_FLEE_CAR: {
      int car = ped_car(s->ped);
      if (car == NO_HANDLE) {
        start_flee(s);  // got out: now runs on foot
        break;
      }
      int car_health = 1000;
      cmd(OP_GET_CAR_HEALTH, "iI", car, &car_health);
      if (car_health < 350 || cmd(OP_IS_CAR_STUCK, "i", car)) {
        cmd(OP_TASK_LEAVE_CAR_AND_FLEE, "iifff", s->ped, car, pp.x, pp.y, pp.z);
        ui_subtitle(3000, "~r~Suspect is bailing out on foot!");
        suspect_set_state(s, SUS_FLEE_FOOT);
        break;
      }
      if (due(&s->retask_time, 10000))
        cmd(OP_TASK_CAR_DRIVE_WANDER, "iifi", s->ped, car, 40.0f, DRIVE_AVOID_CARS);
      break;
    }

    case SUS_FLEE_FOOT:
      if (due(&s->retask_time, 10000))
        cmd(OP_TASK_SMART_FLEE_CHAR, "iifi", s->ped, player, 200.0f, 60000);
      // Aiming your gun at a fleeing suspect may make them give up.
      if (d < 30.0f && cmd(OP_IS_PLAYER_TARGETTING_CHAR, "ii", 0, s->ped)) {
        s->aim_time += 300;
        if (s->aim_time >= 1500) {
          s->aim_time = 0;
          if (chance(s->compliance + 20)) {
            ui_subtitle(3000, "~y~Suspect:~w~ Alright! I give up!");
            start_surrender(s);
            break;
          }
        }
      }
      // Catching up to them on foot = tackle.
      if (d < 2.0f && player_on_foot && chance(40)) {
        ui_subtitle(3000, "~g~You tackled the suspect!");
        start_surrender(s);
        break;
      }
      if (ped_health(s->ped) < 50 && chance(30)) {
        start_surrender(s);
        break;
      }
      break;

    case SUS_FIGHT:
      if (due(&s->retask_time, 10000))
        cmd(OP_TASK_KILL_CHAR_ON_FOOT, "ii", s->ped, player);
      if (ped_health(s->ped) < 40 && chance(15)) {
        ui_subtitle(3000, "~y~Suspect:~w~ Stop! I surrender!");
        start_surrender(s);
      }
      break;

    case SUS_SURRENDER:
      if (s->exiting_car) {
        int car = ped_car(s->ped);
        if (car == NO_HANDLE) {
          s->exiting_car = 0;
          cmd(OP_TASK_HANDS_UP, "ii", s->ped, 12000);
        } else if (car_speed(car) < 1.5f) {
          cmd(OP_TASK_LEAVE_CAR, "ii", s->ped, car);
        }
        break;
      }
      if (due(&s->retask_time, 10000))
        cmd(OP_TASK_HANDS_UP, "ii", s->ped, 12000);
      // Wander too far away and they might take their chance.
      if (d > 60.0f) {
        s->far_time += 300;
        if (s->far_time > 15000 && chance(30))
          start_flee(s);
      } else {
        s->far_time = 0;
      }
      break;

    case SUS_CUFFED:
      if (due(&s->retask_time, 10000))
        cmd(OP_TASK_HANDS_UP, "ii", s->ped, 12000);
      break;

    case SUS_ESCORTED:
      if (!car_alive(s->custody_car)) {
        suspect_set_state(s, SUS_CUFFED);
        break;
      }
      if (cmd(OP_IS_CHAR_SITTING_IN_CAR, "ii", s->ped, s->custody_car)) {
        ui_subtitle(3500, "Suspect is in the car. ~y~Drive to a police station~w~ to book them.");
        suspect_set_state(s, SUS_IN_CUSTODY);
      } else if (in_state > 20000) {
        // Stuck walking around: put them in directly.
        cmd(OP_WARP_CHAR_INTO_CAR_AS_PASSENGER, "iii", s->ped, s->custody_car, SEAT_REAR_LEFT);
      } else if (due(&s->retask_time, 6000)) {
        cmd(OP_TASK_ENTER_CAR_AS_PASSENGER, "iiii", s->ped, s->custody_car, 20000, SEAT_REAR_LEFT);
      }
      break;

    case SUS_IN_CUSTODY:
      if (!car_alive(s->custody_car)) {
        suspect_set_state(s, SUS_CUFFED);
        break;
      }
      if (cmd(OP_IS_CHAR_SITTING_IN_CAR, "ii", player, s->custody_car) &&
          near_police_station(pp, 45.0f)) {
        ui_subtitle(4000, "~g~Suspect booked into custody.");
        finish(s, SUS_BOOKED);
      }
      break;

    default:
      break;
  }

  // Getting far away from a fleeing suspect for too long = they escaped.
  if (s->state == SUS_FLEE_CAR || s->state == SUS_FLEE_FOOT) {
    float limit = (s->state == SUS_FLEE_CAR) ? 350.0f : 250.0f;
    if (d > limit) {
      s->far_time += 300;
      if (s->far_time > 20000)
        finish(s, SUS_ESCAPED);
    } else {
      s->far_time = 0;
    }
  }
}

void suspects_update(void) {
  unsigned int now = game_time();
  int player = player_ped();
  Vec3 pp = ped_pos(player);
  for (int i = 0; i < MAX_SUSPECTS; i++) {
    Suspect *s = &suspects[i];
    if (!s->used || suspect_finished(s) || s->state == SUS_TRANSPORT)
      continue;
    if (now < s->think_time)
      continue;
    s->think_time = now + 300;
    think(s, player, pp, now);
  }
}

int suspects_all_finished(int from_callout_only) {
  for (int i = 0; i < MAX_SUSPECTS; i++) {
    Suspect *s = &suspects[i];
    if (!s->used || suspect_finished(s))
      continue;
    if (from_callout_only && !s->from_callout)
      continue;
    return 0;
  }
  return 1;
}

void suspects_clear(void) {
  for (int i = 0; i < MAX_SUSPECTS; i++) {
    Suspect *s = &suspects[i];
    if (s->used) {
      blip_remove(&s->blip);
      if (!suspect_finished(s))
        release_ped(s->ped);
    }
    memset(s, 0, sizeof(*s));
  }
}
