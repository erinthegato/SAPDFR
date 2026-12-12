/* sapdfr.c -- SAPDFR (San Andreas Police Department First Response)
 *
 * The main file of the police mod:
 *   - going on and off duty (uniform, weapons, police stop chasing you)
 *   - filling in the MDT overlay every frame and running what you tap
 *   - shift and career statistics
 *
 * sapdfr_update() is called once per frame from ProcessEvents() in main.c,
 * on the game's own thread, before the game updates the world.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <psp2/io/fcntl.h>

#include "../config.h"
#include "sapdfr.h"
#include "sapdfr_internal.h"
#include "log.h"

#define CAREER_FILE DATA_PATH "/sapdfr_career.txt"

/* ---------- MDT button ids ---------- */
enum {
  ACT_NONE = 0,
  ACT_DUTY_ON, ACT_DUTY_OFF, ACT_TOGGLE_UNIFORM, ACT_TOGGLE_CALLOUTS, ACT_CYCLE_FREQUENCY,
  ACT_CALL_ACCEPT, ACT_CALL_DECLINE, ACT_CALL_END,
  ACT_SUS_STOP, ACT_SUS_CUFF, ACT_SUS_FRISK, ACT_SUS_ID, ACT_SUS_TO_CAR, ACT_SUS_TRANSPORT, ACT_SUS_RELEASE,
  ACT_TS_START, ACT_TS_ID, ACT_TS_TICKET, ACT_TS_WARNING, ACT_TS_OUT, ACT_TS_END,
  ACT_BACKUP_PATROL, ACT_BACKUP_TRANSPORT, ACT_BACKUP_DISMISS,
  ACT_CLOSE,
};

Stats shift_stats;
Stats career_stats;
int on_duty = 0;
char callsign[16] = "1-ADAM-12";

static int uniform_enabled = 1;
static int uniform_on = 0;         // the player is wearing the uniform now
static int duty_loading = 0;       // waiting for uniform/weapon models
static int duty_model = 0;
static unsigned int shift_start = 0;
static int last_police_car = NO_HANDLE;
static unsigned int last_time = 0;
static int player_was_alive = 1;
static int career_loaded = 0;

/* ---------- stats and pay ---------- */

void stats_add(int *shift_field) {
  // Career stats mirror the shift stats field by field.
  int offset = (int)((char *)shift_field - (char *)&shift_stats);
  (*shift_field)++;
  (*(int *)((char *)&career_stats + offset))++;
}

void pay(int amount, const char *reason) {
  give_money(amount);
  shift_stats.earnings += amount;
  career_stats.earnings += amount;
  ui_help("~g~+$%d~w~  %s", amount, reason);
}

int player_last_police_car(void) {
  return last_police_car;
}

void career_save(void) {
  char buf[512];
  int len = snprintf(buf, sizeof(buf),
    "callouts=%d\narrests=%d\ntickets=%d\nwarnings=%d\npursuits=%d\nkilled=%d\nescaped=%d\n"
    "stops=%d\nearnings=%d\nuniform=%d\ncallouts_enabled=%d\nfrequency=%d\n",
    career_stats.callouts, career_stats.arrests, career_stats.tickets, career_stats.warnings,
    career_stats.pursuits, career_stats.suspects_killed, career_stats.suspects_escaped,
    career_stats.traffic_stops, career_stats.earnings, uniform_enabled, callouts_enabled,
    callout_frequency);
  SceUID fd = sceIoOpen(CAREER_FILE, SCE_O_WRONLY | SCE_O_CREAT | SCE_O_TRUNC, 0777);
  if (fd >= 0) {
    sceIoWrite(fd, buf, len);
    sceIoClose(fd);
  }
}

static void career_load(void) {
  char buf[512];
  SceUID fd = sceIoOpen(CAREER_FILE, SCE_O_RDONLY, 0);
  if (fd < 0)
    return;
  int len = sceIoRead(fd, buf, sizeof(buf) - 1);
  sceIoClose(fd);
  if (len <= 0)
    return;
  buf[len] = 0;
  struct { const char *key; int *value; } fields[] = {
    { "callouts", &career_stats.callouts }, { "arrests", &career_stats.arrests },
    { "tickets", &career_stats.tickets }, { "warnings", &career_stats.warnings },
    { "pursuits", &career_stats.pursuits }, { "killed", &career_stats.suspects_killed },
    { "escaped", &career_stats.suspects_escaped }, { "stops", &career_stats.traffic_stops },
    { "earnings", &career_stats.earnings }, { "uniform", &uniform_enabled },
    { "callouts_enabled", &callouts_enabled }, { "frequency", &callout_frequency },
  };
  for (char *line = strtok(buf, "\n"); line; line = strtok(NULL, "\n")) {
    char *eq = strchr(line, '=');
    if (!eq)
      continue;
    *eq = 0;
    for (int i = 0; i < (int)(sizeof(fields) / sizeof(fields[0])); i++)
      if (strcmp(line, fields[i].key) == 0)
        *fields[i].value = atoi(eq + 1);
  }
}

/* ---------- duty ---------- */

static int can_go_on_duty(void) {
  int player = player_ped();
  return near_police_station(ped_pos(player), 40.0f) || ped_in_police_car(player);
}

static void make_callsign(void) {
  static const char *words[] = { "ADAM", "LINCOLN", "BRAVO", "CHARLIE", "DAVID", "EDWARD", "KING", "TOM" };
  snprintf(callsign, sizeof(callsign), "%d-%s-%d", rnd(1, 9), words[rnd(0, 7)], rnd(10, 40));
}

/* Swapping the player's model while he is still getting in or out of a car
 * crashes the game (the car and the getting-out animation still point at the
 * old model). "Sitting in a car" turns false as soon as he starts climbing
 * out, so we wait until he is fully on foot, outside any car, for a moment. */
#define ON_FOOT_SETTLE_MS 1500
static unsigned int on_foot_since = 0;

static int player_settled_on_foot(int player) {
  int on_foot = ped_alive(player) && !cmd(OP_IS_CHAR_IN_ANY_CAR, "i", player) &&
                cmd(OP_IS_CHAR_ON_FOOT, "i", player);
  if (!on_foot) {
    on_foot_since = 0;
    return 0;
  }
  if (on_foot_since == 0)
    on_foot_since = game_time() ? game_time() : 1;
  return game_time() - on_foot_since >= ON_FOOT_SETTLE_MS;
}

static void put_on_uniform(void) {
  int player = player_ped();
  if (uniform_on || !uniform_enabled || !player_settled_on_foot(player))
    return;
  // The model may have been unloaded since the shift started (backup units
  // release the same cop model). Ask for it again and wait until it's in.
  int models[1] = { duty_model };
  if (!models_ready(models, 1))
    return;
  sapdfr_log("uniform: on (model %d)", duty_model);
  cmd(OP_SET_PLAYER_MODEL, "ii", 0, duty_model);
  uniform_on = 1;
}

static void take_off_uniform(void) {
  if (!uniform_on || !player_settled_on_foot(player_ped()))
    return;
  sapdfr_log("uniform: off");
  cmd(OP_SET_PLAYER_MODEL, "ii", 0, 0);   // back to CJ
  cmd(OP_BUILD_PLAYER_MODEL, "i", 0);     // put his clothes back on
  uniform_on = 0;
}

static void duty_begin(void) {
  if (!can_go_on_duty()) {
    ui_subtitle(4000, "Go to a ~b~police station~w~ or get in a ~b~police car~w~ to go on duty.");
    return;
  }
  srand(game_time());
  duty_model = region_cop_model(ped_pos(player_ped()));
  duty_loading = 1;
}

static void duty_finish_loading(void) {
  int models[4] = { duty_model, MODEL_NITESTICK, MODEL_COLT45, MODEL_CHROMEGUN };
  if (!models_ready(models, 4))
    return;
  duty_loading = 0;

  int player = player_ped();
  put_on_uniform();
  if (uniform_enabled && !uniform_on && ped_in_any_car(player))
    ui_help("Your uniform goes on when you step out of the car.");
  cmd(OP_GIVE_WEAPON_TO_CHAR, "iii", player, WEAPON_NIGHTSTICK, 1);
  cmd(OP_GIVE_WEAPON_TO_CHAR, "iii", player, WEAPON_SHOTGUN, 50);
  cmd(OP_GIVE_WEAPON_TO_CHAR, "iii", player, WEAPON_PISTOL, 200);
  cmd(OP_ADD_ARMOUR_TO_CHAR, "ii", player, 100);
  cmd(OP_CLEAR_WANTED_LEVEL, "i", 0);
  cmd(OP_SET_MAX_WANTED_LEVEL, "i", 0);
  cmd(OP_SET_POLICE_IGNORE_PLAYER, "ii", 0, 1);

  make_callsign();
  memset(&shift_stats, 0, sizeof(shift_stats));
  shift_start = game_time();
  on_duty = 1;
  callouts_reset_timer();
  ui_subtitle(5000, "~b~Dispatch:~w~ %s, you are 10-8, in service. Stay safe out there.", callsign);
}

static void cleanup_incidents(void) {
  callout_end(0);
  traffic_end();
  backup_clear();
  suspects_clear();
  release_everything();
}

static void duty_end(void) {
  cleanup_incidents();
  take_off_uniform();
  cmd(OP_SET_MAX_WANTED_LEVEL, "i", 6);
  cmd(OP_SET_POLICE_IGNORE_PLAYER, "ii", 0, 0);
  on_duty = 0;
  duty_loading = 0;
  career_save();
  ui_subtitle(6000, "~b~Shift over.~w~ Calls %d, arrests %d, tickets %d, earned ~g~$%d",
              shift_stats.callouts, shift_stats.arrests, shift_stats.tickets, shift_stats.earnings);
}

/* ---------- filling in the MDT ---------- */

static const char *state_text(SuspectState st) {
  switch (st) {
    case SUS_CALM:       return "~w~Calm";
    case SUS_FLEE_CAR:   return "~r~Fleeing in vehicle";
    case SUS_FLEE_FOOT:  return "~r~Fleeing on foot";
    case SUS_FIGHT:      return "~r~Hostile";
    case SUS_SURRENDER:  return "~y~Hands up";
    case SUS_CUFFED:     return "~g~Handcuffed";
    case SUS_ESCORTED:   return "~g~Being escorted";
    case SUS_IN_CUSTODY: return "~g~In your car";
    case SUS_TRANSPORT:  return "~g~With transport";
    default:             return "~w~-";
  }
}

static void build_actions_tab(int player, Vec3 pp) {
  mdt_tab_begin(TAB_ACTIONS);

  if (!on_duty) {
    mdt_text(TAB_ACTIONS,
             "~b~You are OFF DUTY.~w~~n~~n~Go to a police station or sit in a police~n~"
             "car, then tap ~g~Go on duty~w~.~n~~n~Open/close this screen: SELECT+R1 or tap ^MDT.");
    if (duty_loading)
      mdt_button(TAB_ACTIONS, ACT_NONE, BTN_DISABLED, "Getting ready...");
    else
      mdt_button(TAB_ACTIONS, ACT_DUTY_ON, can_go_on_duty() ? BTN_PRIMARY : BTN_DISABLED, "Go on duty");
    mdt_button(TAB_ACTIONS, ACT_TOGGLE_UNIFORM, BTN_NORMAL, "Uniform: %s", uniform_enabled ? "ON" : "OFF");
    return;
  }

  int in_police_car = ped_in_police_car(player);
  int any = 0;

  // A new call waiting for an answer
  if (callout_stage() == CALL_OFFERED) {
    mdt_text(TAB_ACTIONS, "~y~New callout: %s~w~~n~", callout_title());
    mdt_button(TAB_ACTIONS, ACT_CALL_ACCEPT, BTN_PRIMARY, "Accept callout");
    mdt_button(TAB_ACTIONS, ACT_CALL_DECLINE, BTN_NORMAL, "Decline callout");
    any = 1;
  }

  // The closest suspect
  float reach = in_police_car ? 40.0f : 15.0f;
  Suspect *s = suspect_nearest(pp, reach);
  if (s) {
    float d = dist3d(pp, ped_pos(s->ped));
    mdt_text(TAB_ACTIONS, "~b~Suspect~w~ (%d m): %s~w~~n~", (int)d, state_text(s->state));
    if (s->checked)
      mdt_text(TAB_ACTIONS, "%s%s~w~~n~", s->person.name, s->person.warrant ? "  ~r~WARRANT" : "");
    switch (s->state) {
      case SUS_CALM:
      case SUS_FLEE_CAR:
      case SUS_FLEE_FOOT:
      case SUS_FIGHT:
        mdt_button(TAB_ACTIONS, ACT_SUS_STOP, BTN_PRIMARY, "Order suspect to stop");
        if (s->state == SUS_CALM && !ped_in_any_car(s->ped))
          mdt_button(TAB_ACTIONS, ACT_SUS_ID, BTN_NORMAL, "Ask for ID");
        break;
      case SUS_SURRENDER:
        mdt_button(TAB_ACTIONS, ACT_SUS_CUFF, (d < 4.0f && !s->exiting_car) ? BTN_PRIMARY : BTN_DISABLED,
                   d < 4.0f ? "Handcuff suspect" : "Handcuff (get closer)");
        mdt_button(TAB_ACTIONS, ACT_SUS_ID, BTN_NORMAL, "Run ID");
        mdt_button(TAB_ACTIONS, ACT_SUS_RELEASE, BTN_NORMAL, "Let them go");
        break;
      case SUS_CUFFED: {
        int car_ok = car_alive(last_police_car) && dist3d(pp, car_pos(last_police_car)) < 25.0f;
        mdt_button(TAB_ACTIONS, ACT_SUS_TO_CAR, car_ok ? BTN_PRIMARY : BTN_DISABLED,
                   car_ok ? "Put in my car" : "Put in car (no car near)");
        mdt_button(TAB_ACTIONS, ACT_SUS_TRANSPORT, s->transport_called ? BTN_DISABLED : BTN_NORMAL,
                   s->transport_called ? "Transport on the way" : "Call transport");
        mdt_button(TAB_ACTIONS, ACT_SUS_FRISK, BTN_NORMAL, s->frisked ? "Frisked" : "Frisk");
        mdt_button(TAB_ACTIONS, ACT_SUS_ID, BTN_NORMAL, "Run ID");
        mdt_button(TAB_ACTIONS, ACT_SUS_RELEASE, BTN_NORMAL, "Release");
        if (s->frisked)
          mdt_text(TAB_ACTIONS, "Frisk: %s~n~", s->frisk_result);
        break;
      }
      case SUS_IN_CUSTODY:
        mdt_text(TAB_ACTIONS, "Drive to a ~y~police station~w~ to book them.~n~");
        break;
      default:
        break;
    }
    any = 1;
  }

  // Traffic stops
  if (traffic_active()) {
    mdt_text(TAB_ACTIONS, "~b~Traffic stop~w~ - %s~n~",
             traffic_driver_near_player() ? "talking to the driver" : "walk up to the driver window");
    if (traffic_driver_near_player()) {
      mdt_button(TAB_ACTIONS, ACT_TS_ID, BTN_PRIMARY, "Licence & registration");
      mdt_button(TAB_ACTIONS, ACT_TS_TICKET, BTN_NORMAL, "Issue ticket");
      mdt_button(TAB_ACTIONS, ACT_TS_WARNING, BTN_NORMAL, "Give warning");
      mdt_button(TAB_ACTIONS, ACT_TS_OUT, BTN_NORMAL, "Order driver out");
    }
    mdt_button(TAB_ACTIONS, ACT_TS_END, BTN_DANGER, "End traffic stop");
    const Person *p = traffic_person();
    if (p) {
      char desc[300];
      person_describe(p, desc, sizeof(desc));
      mdt_text(TAB_ACTIONS, "%s~n~", desc);
    }
    any = 1;
  } else if (in_police_car && traffic_can_start()) {
    mdt_button(TAB_ACTIONS, ACT_TS_START, BTN_PRIMARY, "Pull over vehicle ahead");
    any = 1;
  }

  if (callout_stage() == CALL_EN_ROUTE || callout_stage() == CALL_ON_SCENE)
    mdt_button(TAB_ACTIONS, ACT_CALL_END, BTN_DANGER, "End callout");

  if (!any)
    mdt_text(TAB_ACTIONS,
             "~g~Available.~w~ Waiting for dispatch...~n~~n~"
             "Tips:~n~ - Drive behind a car in a police car to~n~   pull it over.~n~"
             " - Get close to a suspect for more options.");
}

static void build_callout_tab(void) {
  mdt_tab_begin(TAB_CALLOUT);
  if (!on_duty) {
    mdt_text(TAB_CALLOUT, "Go on duty to receive calls.");
    return;
  }
  char text[600];
  callout_describe(text, sizeof(text));
  mdt_text(TAB_CALLOUT, "%s", text);
  if (callout_stage() == CALL_OFFERED) {
    mdt_button(TAB_CALLOUT, ACT_CALL_ACCEPT, BTN_PRIMARY, "Accept (Code 3)");
    mdt_button(TAB_CALLOUT, ACT_CALL_DECLINE, BTN_NORMAL, "Decline");
  } else if (callout_stage() == CALL_EN_ROUTE || callout_stage() == CALL_ON_SCENE) {
    mdt_button(TAB_CALLOUT, ACT_BACKUP_PATROL, BTN_NORMAL, "Request backup");
    mdt_button(TAB_CALLOUT, ACT_CALL_END, BTN_DANGER, "End callout");
  }
}

static void build_backup_tab(void) {
  mdt_tab_begin(TAB_BACKUP);
  if (!on_duty) {
    mdt_text(TAB_BACKUP, "Go on duty to request backup.");
    return;
  }
  mdt_text(TAB_BACKUP, "Units assisting you: ~b~%d~w~~n~~n~"
           "~b~Patrol unit~w~: two officers come to you or chase~n~a fleeing vehicle.~n~"
           "~b~Transport~w~: picks up a handcuffed suspect~n~and books them for you.", backup_count());
  mdt_button(TAB_BACKUP, ACT_BACKUP_PATROL, BTN_PRIMARY, "Request patrol unit");
  mdt_button(TAB_BACKUP, ACT_BACKUP_TRANSPORT, suspect_needing_transport() ? BTN_NORMAL : BTN_DISABLED,
             "Request transport");
  mdt_button(TAB_BACKUP, ACT_BACKUP_DISMISS, backup_count() ? BTN_DANGER : BTN_DISABLED, "Dismiss backup");
}

static void build_records_tab(void) {
  mdt_tab_begin(TAB_RECORDS);
  if (records_count() == 0) {
    mdt_text(TAB_RECORDS, "No ID checks yet this session.~n~~n~Run an ID on a suspect or a driver~n~and it will show up here.");
    return;
  }
  char desc[300];
  const Person *p = records_get(0);
  person_describe(p, desc, sizeof(desc));
  mdt_text(TAB_RECORDS, "~b~LAST CHECK~w~~n~%s~n~~n~~b~HISTORY~w~~n~", desc);
  for (int i = 1; i < records_count(); i++) {
    const Person *r = records_get(i);
    mdt_text(TAB_RECORDS, "%s  %s%s~w~  %s~n~", r->name, r->warrant ? "~r~" : "~g~",
             r->warrant ? "WANTED" : "clear", r->result);
  }
}

static void build_shift_tab(void) {
  mdt_tab_begin(TAB_SHIFT);
  if (on_duty) {
    unsigned int mins = (game_time() - shift_start) / 60000;
    mdt_text(TAB_SHIFT, "~b~THIS SHIFT~w~ (%u min)~n~", mins);
    mdt_text(TAB_SHIFT, "Callouts %d   Arrests %d   Pursuits %d~n~", shift_stats.callouts,
             shift_stats.arrests, shift_stats.pursuits);
    mdt_text(TAB_SHIFT, "Stops %d   Tickets %d   Warnings %d~n~", shift_stats.traffic_stops,
             shift_stats.tickets, shift_stats.warnings);
    mdt_text(TAB_SHIFT, "Killed %d   Escaped %d   Earned ~g~$%d~w~~n~~n~", shift_stats.suspects_killed,
             shift_stats.suspects_escaped, shift_stats.earnings);
  }
  mdt_text(TAB_SHIFT, "~b~CAREER~w~~n~Callouts %d   Arrests %d   Tickets %d~n~Earned ~g~$%d~w~",
           career_stats.callouts, career_stats.arrests, career_stats.tickets, career_stats.earnings);

  static const char *freq[] = { "Quiet", "Normal", "Busy" };
  mdt_button(TAB_SHIFT, ACT_TOGGLE_CALLOUTS, BTN_NORMAL, "Callouts: %s", callouts_enabled ? "ON" : "OFF");
  mdt_button(TAB_SHIFT, ACT_CYCLE_FREQUENCY, BTN_NORMAL, "Call rate: %s", freq[callout_frequency % 3]);
  mdt_button(TAB_SHIFT, ACT_TOGGLE_UNIFORM, BTN_NORMAL, "Uniform: %s", uniform_enabled ? "ON" : "OFF");
  if (on_duty)
    mdt_button(TAB_SHIFT, ACT_DUTY_OFF, BTN_DANGER, "Go off duty");
}

static void build_mdt(int player, Vec3 pp) {
  if (on_duty) {
    unsigned int mins = (game_time() - shift_start) / 60000;
    snprintf(mdt.header, sizeof(mdt.header), "%s  |  ON DUTY  |  %s  |  %u min",
             callsign, area_name(pp), mins);
  } else {
    snprintf(mdt.header, sizeof(mdt.header), "OFF DUTY  |  %s", area_name(pp));
  }
  build_actions_tab(player, pp);
  build_callout_tab();
  build_backup_tab();
  build_records_tab();
  build_shift_tab();
}

/* ---------- running a tapped button ---------- */

static void run_action(int action, Vec3 pp) {
  Suspect *s = suspect_nearest(pp, ped_in_police_car(player_ped()) ? 40.0f : 15.0f);
  int close_after = 1;

  switch (action) {
    case ACT_DUTY_ON:          duty_begin(); break;
    case ACT_DUTY_OFF:         duty_end(); break;
    case ACT_TOGGLE_UNIFORM:   uniform_enabled = !uniform_enabled; close_after = 0; career_save(); break;
    case ACT_TOGGLE_CALLOUTS:  callouts_enabled = !callouts_enabled; close_after = 0; career_save(); break;
    case ACT_CYCLE_FREQUENCY:
      callout_frequency = (callout_frequency + 1) % 3;
      callouts_reset_timer();
      close_after = 0;
      career_save();
      break;
    case ACT_CALL_ACCEPT:      callout_accept(); break;
    case ACT_CALL_DECLINE:     callout_decline(); close_after = 0; break;
    case ACT_CALL_END:         callout_end(0); break;
    case ACT_SUS_STOP:         if (s) suspect_order_stop(s); break;
    case ACT_SUS_CUFF:         if (s) suspect_cuff(s); close_after = 0; break;
    case ACT_SUS_FRISK:        if (s) suspect_frisk(s); close_after = 0; break;
    case ACT_SUS_ID:           if (s) suspect_check_id(s); close_after = 0; break;
    case ACT_SUS_TO_CAR:       if (s) suspect_escort_to_car(s, last_police_car); break;
    case ACT_SUS_TRANSPORT:    backup_request(JOB_TRANSPORT); break;
    case ACT_SUS_RELEASE:      if (s) suspect_release(s); break;
    case ACT_TS_START:         traffic_start(); break;
    case ACT_TS_ID:            traffic_check_id(); close_after = 0; break;
    case ACT_TS_TICKET:        traffic_ticket(); break;
    case ACT_TS_WARNING:       traffic_warning(); break;
    case ACT_TS_OUT:           traffic_order_out(); break;
    case ACT_TS_END:           traffic_end(); break;
    case ACT_BACKUP_PATROL:    backup_request(JOB_PATROL); break;
    case ACT_BACKUP_TRANSPORT: backup_request(JOB_TRANSPORT); break;
    case ACT_BACKUP_DISMISS:   backup_dismiss_all(); break;
    default:                   close_after = 0; break;
  }
  if (close_after) {
    mdt_lock();
    mdt_close();
    mdt_unlock();
  }
}

/* ---------- all islands unlocked ----------
 * Does the same as Rockstar's developer start in main.scm: stat 181 ("cities
 * unlocked") = 3 and the bridge barricades removed. Checked every few seconds
 * because some story missions set the stat back. */
#define STAT_CITIES_UNLOCKED 181
static int barriers_removed = 0;
static unsigned int unlock_check_time = 0;

static void keep_islands_unlocked(void) {
  if (game_time() < unlock_check_time)
    return;
  unlock_check_time = game_time() + 5000;
  int cities = 0;
  cmd(OP_GET_INT_STAT, "iI", STAT_CITIES_UNLOCKED, &cities);
  if (cities < 3)
    cmd(OP_SET_INT_STAT, "ii", STAT_CITIES_UNLOCKED, 3);
  if (!barriers_removed) {
    cmd(OP_REMOVE_IPL, "s", "BARRIERS1");
    cmd(OP_REMOVE_IPL, "s", "BARRIERS2");
    barriers_removed = 1;
  }
}

/* ---------- entry points ---------- */

void sapdfr_init(void) {
  game_init();
  ui_init();
  mdt_draw_init();
  game_init_log();
}

static int ready_message_shown = 0;

/* After loading a save every handle we hold is stale: forget, don't touch. */
static void forget_everything(void) {
  on_duty = 0;
  duty_loading = 0;
  uniform_on = 0;
  on_foot_since = 0;
  barriers_removed = 0;
  unlock_check_time = 0;
  ready_message_shown = 0;
  last_police_car = NO_HANDLE;
  callouts_clear();
  traffic_clear();
  memset(suspects, 0, sizeof(suspects));
  game_forget_tracked();
  backup_forget();
  mdt_lock();
  mdt_close();
  mdt_unlock();
}

void sapdfr_update(void) {
  static int first_call = 1;
  if (first_call) {
    first_call = 0;
    sapdfr_log("sapdfr_update first call");
  }
  if (!game_is_running()) {
    mdt_lock();
    if (mdt.open)
      mdt_close();
    mdt_unlock();
    return;
  }

  unsigned int now = game_time();
  if (last_time != 0 && now + 2000 < last_time)
    forget_everything();  // the clock went backwards: a save was loaded
  last_time = now;

  if (!career_loaded) {
    career_load();
    career_loaded = 1;
  }

  ui_read_buttons();
  keep_islands_unlocked();

  if (!ready_message_shown) {
    ready_message_shown = 1;
    sapdfr_log("SAPDFR update running, player=%d", player_ped());
    ui_help("~b~SAPDFR~w~ ready. ~y~SELECT + R1~w~ opens the MDT.");
  }

  int player = player_ped();
  if (!ped_exists(player))
    return;
  Vec3 pp = ped_pos(player);
  int alive = ped_alive(player);

  // Died or got busted: drop the current situation but stay on duty.
  if (!alive && player_was_alive && on_duty) {
    cleanup_incidents();
    mdt_close();
    ui_subtitle(5000, "~b~Dispatch:~w~ Officer down! All units respond!");
  }
  player_was_alive = alive;
  if (!alive)
    return;

  if (ped_in_police_car(player))
    last_police_car = ped_car(player);

  if (duty_loading)
    duty_finish_loading();
  if (on_duty && uniform_enabled && !uniform_on)
    put_on_uniform();          // was in a car when going on duty, or turned on
  if (uniform_on && (!on_duty || !uniform_enabled))
    take_off_uniform();        // was in a car when going off duty, or turned off

  // Open / close the MDT. The overlay reads `mdt` from the render thread,
  // so hold the lock while we change it.
  int show_handle = on_duty || can_go_on_duty();
  mdt_lock();
  mdt.show_tab_handle = show_handle;
  if (ui_menu_combo_pressed() || ui_tab_tapped()) {
    if (mdt.open)
      mdt_close();
    else
      mdt_open();
  } else if (mdt.open && ui_pressed(SCE_CTRL_CIRCLE)) {
    mdt_close();
  } else {
    mdt_ui_input();  // taps on tabs/buttons, D-pad and Cross
  }
  int action = mdt.open ? mdt_take_action() : 0;
  mdt_unlock();

  if (action)
    run_action(action, pp);  // may call game commands, so run it unlocked

  if (mdt.open) {
    mdt_lock();
    build_mdt(player, pp);
    mdt_unlock();
  }

  if (on_duty) {
    suspects_update();
    traffic_update();
    backup_update();
    callouts_update();
  }
}
