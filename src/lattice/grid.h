#include "utm.h"

static int grid(double lon, double lat, double km, char *name, char *line) {
  if (!(fabs(lon) <= 180 && lat >= -80 && lat <= 84 && km >= 1 && km <= 16))
    return 0;
  int zone = lon == 180 ? 60 : 1 + (int)floor((lon + 180) / 6);
  if (lat >= 56 && lat < 64 && lon >= 3 && lon < 12)
    zone = 32;
  if (lat >= 72 && lon >= 0 && lon < 42)
    zone = lon < 9 ? 31 : lon < 21 ? 33 : lon < 33 ? 35 : 37;
  int e = (lat < 0 ? 32700 : 32600) + zone, w = 2 * lround(km * 50);
  double x, y;
  utm(e, lon, lat, &x, &y);
  if (x - w * 5 < 199980 && zone > 1)
    utm(--e, lon, lat, &x, &y);
  int x0 = 20 * lround((x - w * 5) / 20), top = 20 * lround((y + w * 5) / 20);
  snprintf(name, 90, "p%d_%d_%d_%d", e, x0, top, w);
  snprintf(line, 256, "%s,EPSG:%d,%d,%d,%d,%d,%.8f,%.8f,point", name, e, x0,
           top, w, w, lon, lat);
  return 1;
}
