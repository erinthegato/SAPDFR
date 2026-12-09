/* world.c -- SAPDFR: places in San Andreas
 *
 * Area names, police station locations, and which police uniform/car each
 * part of the map uses. Coordinates are approximate; the radius checks are
 * generous to make up for that.
 */

#include <math.h>
#include <stdio.h>

#include "sapdfr_internal.h"

typedef enum { REGION_LS, REGION_SF, REGION_LV, REGION_COUNTRY } Region;

static Region region_of(Vec3 p) {
  if (p.x > 44.0f && p.y < -768.0f)
    return REGION_LS;
  if (p.x < -1351.0f && p.y > -1100.0f && p.y < 1500.0f)
    return REGION_SF;
  if (p.x > 869.0f && p.y > 596.0f)
    return REGION_LV;
  return REGION_COUNTRY;
}

const char *area_name(Vec3 p) {
  if (p.x > 44.0f && p.y < -768.0f)
    return "Los Santos";
  if (p.x < -1351.0f && p.y > -1100.0f && p.y < 1500.0f)
    return "San Fierro";
  if (p.x > 869.0f && p.y > 596.0f)
    return "Las Venturas";
  if (p.x < -1351.0f && p.y <= -1100.0f)
    return "Whetstone";
  if (p.x <= 44.0f && p.y < -768.0f)
    return "Flint County";
  if (p.y > 596.0f && p.x < -480.0f)
    return "Tierra Robada";
  if (p.y > 596.0f)
    return "Bone County";
  return "Red County";
}

void direction_text(Vec3 from, Vec3 to, char *out, int out_size) {
  static const char *names[] = {
    "north", "north-east", "east", "south-east",
    "south", "south-west", "west", "north-west",
  };
  float dx = to.x - from.x, dy = to.y - from.y;
  float meters = sqrtf(dx * dx + dy * dy);
  // atan2 with x/y swapped gives 0 degrees = north, clockwise.
  float deg = atan2f(dx, dy) * 180.0f / 3.14159265f;
  if (deg < 0.0f)
    deg += 360.0f;
  int sector = (int)((deg + 22.5f) / 45.0f) % 8;
  if (meters >= 1000.0f)
    snprintf(out, out_size, "%.1f km %s", meters / 1000.0f, names[sector]);
  else
    snprintf(out, out_size, "%d m %s", (int)meters, names[sector]);
}

static const Vec3 stations[] = {
  {  1554.6f, -1675.6f, 16.2f },  // Los Santos (Pershing Square)
  { -1605.5f,   710.5f, 13.9f },  // San Fierro (Downtown)
  {  2287.0f,  2431.0f, 10.8f },  // Las Venturas
  {   626.6f,  -571.7f, 17.9f },  // Dillimore
  {  -217.8f,   979.2f, 19.5f },  // Fort Carson
  { -2161.4f, -2384.6f, 30.6f },  // Angel Pine
  { -1389.9f,  2638.6f, 55.9f },  // El Quebrados
};

int near_police_station(Vec3 pos, float radius) {
  for (int i = 0; i < (int)(sizeof(stations) / sizeof(stations[0])); i++)
    if (dist2d(pos, stations[i]) < radius)
      return 1;
  return 0;
}

int region_cop_model(Vec3 pos) {
  switch (region_of(pos)) {
    case REGION_LS: return MODEL_LAPD1;
    case REGION_SF: return MODEL_SFPD1;
    case REGION_LV: return MODEL_LVPD1;
    default:        return MODEL_CSHER;
  }
}

int region_cop_car_model(Vec3 pos) {
  switch (region_of(pos)) {
    case REGION_LS: return MODEL_COPCARLA;
    case REGION_SF: return MODEL_COPCARSF;
    case REGION_LV: return MODEL_COPCARVG;
    default:        return MODEL_COPCARRU;
  }
}
