/* sapdfr_internal.h -- SAPDFR: things the mod's files share with each other */

#ifndef __SAPDFR_INTERNAL_H__
#define __SAPDFR_INTERNAL_H__

#include "game.h"
#include "ui.h"

/* ---------- people records (people.c) ---------- */

enum { LICENSE_VALID, LICENSE_SUSPENDED, LICENSE_EXPIRED, LICENSE_NONE };

typedef struct {
  char name[32];
  char dob[12];
  int license;
  int warrant;              // 1 = wanted
  char warrant_for[32];
  int drunk;
  int stolen_car;
  char plate[10];
  char result[24];          // what happened, for the MDT history
} Person;

void person_generate(Person *p, int risky);
void person_describe(const Person *p, char *out, int out_size);
void records_add(const Person *p);          // MDT history
int records_count(void);
const Person *records_get(int i);           // 0 = newest
void records_set_result(const Person *p, const char *result);

/* ---------- the world (world.c) ---------- */

const char *area_name(Vec3 pos);
void direction_text(Vec3 from, Vec3 to, char *out, int out_size);
int near_police_station(Vec3 pos, float radius);
int region_cop_model(Vec3 pos);
int region_cop_car_model(Vec3 pos);

/* ---------- shift statistics (sapdfr.c) ---------- */

typedef struct {
  int callouts;
  int arrests;
  int tickets;
  int warnings;
  int pursuits;
  int suspects_killed;
  int suspects_escaped;
  int traffic_stops;
  int earnings;
} Stats;

extern Stats shift_stats;
extern Stats career_stats;
extern int on_duty;
extern char callsign[16];
void stats_add(int *shift_field);           // pass &shift_stats.xxx
void pay(int amount, const char *reason);
void career_save(void);

/* ---------- suspects (suspects.c) ---------- */

typedef enum {
  SUS_NONE = 0,
  SUS_CALM,          // not aware of the police yet
  SUS_FLEE_CAR,
  SUS_FLEE_FOOT,
  SUS_FIGHT,
  SUS_SURRENDER,     // hands up
  SUS_CUFFED,
  SUS_ESCORTED,      // walking to a police car
  SUS_IN_CUSTODY,    // sitting in the player's car
  SUS_TRANSPORT,     // handed to a transport unit
  // finished states:
  SUS_BOOKED,
  SUS_RELEASED,
  SUS_DEAD,
  SUS_ESCAPED,
} SuspectState;

#define MAX_SUSPECTS 6

typedef struct {
  int used;
  int ped;
  int car;               // car the suspect drives, if any
  int blip;
  SuspectState state;
  int armed;
  int compliance;        // % chance to obey "stop"
  int aggression;        // % chance to fight instead of run
  int from_callout;
  int checked;           // ID has been run
  int frisked;
  int exiting_car;
  int transport_called;  // a transport unit is coming for them
  int custody_car;       // car the suspect was put in
  unsigned int state_time;
  unsigned int think_time;
  unsigned int retask_time;
  unsigned int aim_time;
  unsigned int far_time;
  Person person;
  char frisk_result[40];
} Suspect;

extern Suspect suspects[MAX_SUSPECTS];

Suspect *suspect_add(int ped, int car, int from_callout);
void suspect_set_state(Suspect *s, SuspectState st);
int suspect_finished(const Suspect *s);
Suspect *suspect_nearest(Vec3 pos, float max_dist);
Suspect *suspect_fleeing_in_car(void);
Suspect *suspect_needing_transport(void);
void suspect_order_stop(Suspect *s);
void suspect_force_flee(Suspect *s);
void suspect_force_surrender(Suspect *s);
void suspect_react_to_police(Suspect *s);   // first time they see you
void suspect_cuff(Suspect *s);
void suspect_frisk(Suspect *s);
void suspect_check_id(Suspect *s);
void suspect_escort_to_car(Suspect *s, int car);
void suspect_release(Suspect *s);
void suspect_book(Suspect *s);
void suspects_update(void);
int suspects_all_finished(int from_callout_only);
void suspects_clear(void);
int player_last_police_car(void);

/* ---------- backup units (backup.c) ---------- */

enum { JOB_PATROL, JOB_TRANSPORT };
void backup_request(int job);
void backup_dismiss_all(void);
int backup_count(void);
void backup_update(void);
void backup_clear(void);
void backup_forget(void);

/* ---------- callouts (callouts.c) ---------- */

typedef enum { CALL_NONE, CALL_OFFERED, CALL_EN_ROUTE, CALL_ON_SCENE, CALL_FINISHED } CallStage;

extern int callouts_enabled;
extern int callout_frequency;   // 0 quiet, 1 normal, 2 busy
CallStage callout_stage(void);
const char *callout_title(void);
void callout_accept(void);
void callout_decline(void);
void callout_end(int code4);
void callout_describe(char *out, int out_size);
void callouts_update(void);
void callouts_clear(void);
void callouts_reset_timer(void);

/* ---------- traffic stops (traffic.c) ---------- */

int traffic_can_start(void);          // a car is in front of the player
void traffic_start(void);
int traffic_active(void);
int traffic_driver_near_player(void);
int traffic_driver_in_car(void);
void traffic_check_id(void);
void traffic_ticket(void);
void traffic_warning(void);
void traffic_order_out(void);
void traffic_end(void);
void traffic_update(void);
void traffic_clear(void);
const Person *traffic_person(void);

#endif
