static inline void utm(int epsg, double lon, double lat, double *E, double *N) {
  double D = M_PI / 180, f = 1 / 298.257223563, n = f / (2 - f), n2 = n * n,
         A = 6378137 / (1 + n) * (1 + n2 / 4 + n2 * n2 / 64),
         a[] = {n / 2 - 2 * n2 / 3 + 5 * n2 * n / 16,
                13 * n2 / 48 - 3 * n2 * n / 5, 61 * n2 * n / 240},
         e = 2 * sqrt(n) / (1 + n), s = sin(lat * D),
         t = sinh(atanh(s) - e * atanh(e * s)),
         l = (lon - (epsg % 100 * 6 - 183)) * D, xi = atan2(t, cos(l)),
         eta = atanh(sin(l) / sqrt(1 + t * t)), x = xi, y = eta;
  for (int j = 1; j < 4; j++)
    x += a[j - 1] * sin(2 * j * xi) * cosh(2 * j * eta),
    y += a[j - 1] * cos(2 * j * xi) * sinh(2 * j * eta);
  *E = 5e5 + .9996 * A * y;
  *N = (epsg / 100 % 10 == 7) * 1e7 + .9996 * A * x;
}

static inline void lonlat(int epsg, double E, double N, double *lon, double *lat) {
  double f = 1 / 298.257223563, n = f / (2 - f), n2 = n * n, n3 = n2 * n,
         A = 6378137 / (1 + n) * (1 + n2 / 4 + n2 * n2 / 64),
         b[] = {n / 2 - 2 * n2 / 3 + 37 * n3 / 96, n2 / 48 + n3 / 15,
                17 * n3 / 480},
         d[] = {2 * n - 2 * n2 / 3 - 2 * n3, 7 * n2 / 3 - 8 * n3 / 5,
                56 * n3 / 15},
         xi = (N - (epsg / 100 % 10 == 7) * 1e7) / (.9996 * A),
         eta = (E - 5e5) / (.9996 * A), x = xi, y = eta;
  for (int j = 1; j < 4; j++)
    x -= b[j - 1] * sin(2 * j * xi) * cosh(2 * j * eta),
    y -= b[j - 1] * cos(2 * j * xi) * sinh(2 * j * eta);
  double c = asin(sin(x) / cosh(y)), l = c;
  for (int j = 1; j < 4; j++) l += d[j - 1] * sin(2 * j * c);
  *lat = l * 180 / M_PI;
  *lon = epsg % 100 * 6 - 183 + atan2(sinh(y), cos(x)) * 180 / M_PI;
}
