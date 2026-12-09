/* people.c -- SAPDFR: made-up identities for the MDT (police computer)
 *
 * Every suspect and driver gets a random name, birthday, licence status,
 * maybe a warrant, and a licence plate. Running an ID check shows this.
 */

#include <stdio.h>
#include <string.h>

#include "sapdfr_internal.h"

static const char *first_names[] = {
  "Marcus", "Tyrone", "Jesse", "Carlos", "Darnell", "Mike", "Kevin", "Luis",
  "Andre", "Ricky", "Tony", "Sean", "Victor", "Omar", "Travis", "Dwayne",
  "Maria", "Keisha", "Tanya", "Rosa", "Jenny", "Brandy", "Lisa", "Monique",
  "Hector", "Jamal", "Eddie", "Frank", "Ray", "Wesley", "Nina", "Carla",
};

static const char *last_names[] = {
  "Johnson", "Williams", "Garcia", "Martinez", "Brown", "Jones", "Davis",
  "Lopez", "Wilson", "Moore", "Taylor", "Jackson", "White", "Harris",
  "Clark", "Lewis", "Robinson", "Walker", "Young", "Hernandez", "King",
  "Wright", "Scott", "Torres", "Hill", "Green", "Adams", "Baker", "Rivera",
};

static const char *crimes[] = {
  "Grand theft auto", "Armed robbery", "Assault", "Failure to appear",
  "Drug possession", "Burglary", "Parole violation", "Hit and run",
  "Vandalism", "Unpaid fines",
};

#define COUNT(a) ((int)(sizeof(a) / sizeof((a)[0])))

void person_generate(Person *p, int risky) {
  memset(p, 0, sizeof(*p));
  snprintf(p->name, sizeof(p->name), "%s %s",
           first_names[rnd(0, COUNT(first_names) - 1)],
           last_names[rnd(0, COUNT(last_names) - 1)]);
  snprintf(p->dob, sizeof(p->dob), "%02d/%02d/%d", rnd(1, 12), rnd(1, 28), rnd(1950, 1974));
  snprintf(p->plate, sizeof(p->plate), "%d%c%c%c%03d", rnd(1, 9),
           'A' + rnd(0, 25), 'A' + rnd(0, 25), 'A' + rnd(0, 25), rnd(0, 999));

  // "risky" people (suspects from callouts) are more likely to have problems.
  int r = rnd(1, 100);
  if (r <= (risky ? 15 : 6))
    p->license = LICENSE_SUSPENDED;
  else if (r <= (risky ? 22 : 10))
    p->license = LICENSE_EXPIRED;
  else if (r <= (risky ? 30 : 13))
    p->license = LICENSE_NONE;
  else
    p->license = LICENSE_VALID;

  if (chance(risky ? 45 : 8)) {
    p->warrant = 1;
    snprintf(p->warrant_for, sizeof(p->warrant_for), "%s", crimes[rnd(0, COUNT(crimes) - 1)]);
  }
  p->drunk = chance(risky ? 15 : 8);
  p->stolen_car = chance(risky ? 10 : 4);
}

static const char *license_text(int l) {
  switch (l) {
    case LICENSE_SUSPENDED: return "~r~SUSPENDED~w~";
    case LICENSE_EXPIRED:   return "~y~EXPIRED~w~";
    case LICENSE_NONE:      return "~r~NONE~w~";
    default:                return "~g~Valid~w~";
  }
}

void person_describe(const Person *p, char *out, int out_size) {
  snprintf(out, out_size,
           "Name: %s~n~DOB: %s~n~Licence: %s~n~Warrant: %s%s~w~~n~Plate: %s %s",
           p->name, p->dob, license_text(p->license),
           p->warrant ? "~r~YES - " : "~g~None",
           p->warrant ? p->warrant_for : "",
           p->plate, p->stolen_car ? "~r~(STOLEN)~w~" : "");
}

/* ---------- MDT history: the last few people you checked ---------- */

#define MAX_RECORDS 6
static Person records[MAX_RECORDS];
static int num_records = 0;
static int newest = -1;

void records_add(const Person *p) {
  // Do not add the same person twice in a row.
  if (num_records > 0 && strcmp(records[newest].name, p->name) == 0 &&
      strcmp(records[newest].dob, p->dob) == 0)
    return;
  newest = (newest + 1) % MAX_RECORDS;
  records[newest] = *p;
  if (num_records < MAX_RECORDS)
    num_records++;
}

int records_count(void) {
  return num_records;
}

const Person *records_get(int i) {
  if (i < 0 || i >= num_records)
    return NULL;
  return &records[(newest - i + MAX_RECORDS) % MAX_RECORDS];
}

void records_set_result(const Person *p, const char *result) {
  for (int i = 0; i < num_records; i++) {
    if (strcmp(records[i].name, p->name) == 0 && strcmp(records[i].dob, p->dob) == 0) {
      snprintf(records[i].result, sizeof(records[i].result), "%s", result);
      return;
    }
  }
}
