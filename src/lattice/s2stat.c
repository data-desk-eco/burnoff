#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

static void *slurp(const char *d, const char *n, long *z) {
  char f[512];
  snprintf(f, 512, "%s/%s", d, n);
  FILE *o = fopen(f, "rb");
  if (!o) exit(1);
  fseek(o, 0, SEEK_END), *z = ftell(o) - 128, fseek(o, 128, SEEK_SET);
  void *p = malloc(*z);
  if (fread(p, 1, *z, o) != (size_t)*z) exit(1);
  return fclose(o), p;
}

int main(int c, char **v) {
  if (c < 4) return 2;
  int w = atoi(v[1]), h = atoi(v[2]), N = w * h;
  long z, T;
  uint16_t *b = slurp(v[3], "b10.npy", &z);
  uint8_t *s = slurp(v[3], "scl.npy", &T);
  float *o = malloc(7 * N * sizeof *o);
  const char *nm[] = {"b02", "b03", "b04", "b08", "ndvi", "water", "s2"};
  T /= (w / 2) * (h / 2);
  for (int i = 0; i < N; i++) {
    int q = i / w / 2 * (w / 2) + i % w / 2;
    for (int k = 0; k < 4; k++) {
      uint16_t a[64];
      int n = 0, m = 0;
      for (int pass = 0; pass < 2 && !n; pass++)
        for (int t = 0; t < T && t < 64; t++) {
          uint16_t x = b[((size_t)t * 4 + k) * N + i];
          int l = s[(size_t)t * (N / 4) + q],
              bad = l < 2 || l == 3 || (l > 7 && l < 11);
          if (x && (pass || !bad)) a[n++] = x;
        }
      for (int x = 1; x < n; x++)
        for (int y = x; y && a[y] < a[y - 1]; y--)
          m = a[y], a[y] = a[y - 1], a[y - 1] = m;
      o[k * N + i] = n ? (a[n / 2] + a[(n - 1) / 2]) / 2e4 : NAN;
    }
    float *x = o + i;
    x[4 * N] = (x[3 * N] - x[2 * N]) / (x[3 * N] + x[2 * N] + 1e-6);
    x[5 * N] = x[3 * N] <= .15 && x[N] >= x[3 * N];
    x[6 * N] = (x[0] + x[N] + x[2 * N] + x[3 * N]) / 4;
    if (isnan(x[0])) x[5 * N] = NAN;
  }
  for (int k = 0; k < 7; k++) {
    char f[512];
    snprintf(f, 512, "%s/%s.f32", v[3], nm[k]);
    FILE *g = fopen(f, "wb");
    fwrite(o + k * N, 4, N, g), fclose(g);
  }
}
