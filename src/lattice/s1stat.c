#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int w, h, N, min;
static char *dir;
static float *o, *t, *late;

static void put(const char *name, int orb, float *x) {
  char f[512];
  if (orb) snprintf(f, 512, "%s/%s_%03d.f32", dir, name, orb);
  else snprintf(f, 512, "%s/%s.f32", dir, name);
  FILE *g = fopen(f, "wb");
  fwrite(x, 4, N, g), fclose(g);
}

static void orbit(int orb, uint8_t *F, int nf, int first) {
  if (late && nf-first >= min) {
    for (int i = 0; i < N; i++) {
      double a = 0, b = 0, q = 0;
      int n = 0;
      for (int k = first; k < nf; k++) {
        uint8_t *f = F + (size_t)k * 2 * N + i;
        if (!f[0] || !f[N]) continue;
        double x = f[0]/5. - 35;
        n++, a += x, b += f[N]/5. - 35, q += x*x;
      }
      if (n < min) continue;
      a /= n;
      late[i] = fminf(late[i],a);
      late[N+i] = fminf(late[N+i],b/n);
      late[2*N+i] = fmaxf(late[2*N+i],sqrt(fmax(0,q/n-a*a)));
      late[3*N+i]++;
    }
  }
  double *s = calloc(4 * N, 8);
  for (int k = 0; k < nf; k++)
    for (int i = 0; i < N; i++) {
      uint8_t *f = F + (size_t)k * 2 * N + i;
      double a = f[0] / 5. - 35, *q = s + 4 * i;
      if (f[0] && f[N]) q[0]++, q[1] += a, q[3] += f[N] / 5. - 35;
    }
  for (int i = 0; i < N; i++) {
    int g[256] = {0}, n = 0;
    double *q = s + 4 * i, m = q[1] / q[0], p[2] = {0};
    for (int k = 0; k < nf; k++) {
      uint8_t *f = F + (size_t)k * 2 * N + i;
      double d = f[0] / 5. - 35 - m;
      if (f[0] && f[N]) g[f[0]]++, n++, q[2] += d * d;
    }
    for (int j = 0; j < 2 && n; j++) {
      double r = (j ? .84 : .16) * (n - 1), x[2] = {0};
      for (int k = 1, e = 0, u = 0; k < 256 && u < 2; e += g[k++])
        for (; u < 2 && e + g[k] > (int)r + u; u++) x[u] = k;
      p[j] = x[0] + (r - (int)r) * (x[1] - x[0]);
    }
    t[3 * N + i] = (p[1] - p[0]) / 10;
  }
  for (int i = 0; i < N; i++) {
    double *a = s + 4 * i, n = a[0];
    int ok = n >= min;
    t[i] = ok ? a[1] / n : NAN, t[N + i] = ok ? a[3] / n : NAN;
    t[2 * N + i] = ok ? sqrt(a[2] / n) : NAN;
    if (!ok) t[3 * N + i] = NAN;
    if (!ok) continue;
    o[i] = fminf(o[i], t[i]), o[N + i] = fminf(o[N + i], t[N + i]);
    o[2 * N + i] = fmaxf(o[2 * N + i], t[2 * N + i]);
    o[3 * N + i] = fmaxf(o[3 * N + i], t[3 * N + i]), o[4 * N + i]++;
  }
  put("vv", orb, t), put("vh", orb, t + N), put("sd", orb, t + 2 * N);
  put("sdr", orb, t + 3 * N);
  fprintf(stderr, "orbit,%d,passes,%d\n", orb, nf);
  free(s);
}

int main(int c, char **a) {
  if (c < 4) return 2;
  w = atoi(a[1]), h = atoi(a[2]), dir = a[3], N = w * h;
  min = c > 4 ? atoi(a[4]) : 20;
  int from = c > 5 ? atoi(a[5]) : 0, to = c > 6 ? atoi(a[6]) : 99999999,
      step = c > 7 ? atoi(a[7]) : 1, cur = 0, k = 0, nf = 0, cap = 0, more;
  char *only = c > 8 ? a[8] : 0, tag[16];
  int32_t hd[4];
  uint8_t *f = malloc(2 * N), *F = 0;
  o = malloc(5 * N * sizeof *o), t = malloc(4 * N * sizeof *t);
  for (int i = 0; i < N; i++)
    o[i] = o[N + i] = 1e9, o[2 * N + i] = o[3 * N + i] = o[4 * N + i] = 0;
  int first = 0, since = getenv("SINCE") ? atoi(getenv("SINCE")) : 0;
  if (since) {
    late = malloc(4*N*sizeof *late);
    memcpy(late,o,4*N*sizeof *late);
  }
  do {
    size_t len = fread(hd,1,sizeof hd,stdin);
    more = len != 0;
    if (ferror(stdin) || (more && (len != sizeof hd ||
        fread(f,2,N,stdin) != (size_t)N))) return 1;
    if (cur && (!more || hd[0] != cur)) orbit(cur,F,nf,first), k = nf = first = 0;
    cur = more ? hd[0] : 0;
    snprintf(tag, 16, ",%d,", cur);
    if (!more || hd[1] < from || hd[1] > to || (only && !strstr(only, tag)) ||
        k++ % step)
      continue;
    if (hd[1] < since) {
      if (first != nf) return 1;
      first++;
    }
    if (nf == cap) F = realloc(F, (size_t)(cap = 2 * cap + 8) * 2 * N);
    memcpy(F + (size_t)nf++ * 2 * N, f, 2 * N);
  } while (more);
  for (int i = 0; i < N; i++)
    if (!o[4 * N + i]) o[i] = o[N + i] = o[2 * N + i] = o[3 * N + i] = NAN;
  if (late) {
    for (int i = 0; i < N; i++)
      if (late[3*N+i] < 2 || late[3*N+i] != o[4*N+i])
        late[i] = late[N+i] = late[2*N+i] = NAN;
    put("lvv",0,late), put("lvh",0,late+N), put("lsd",0,late+2*N);
  }
  put("vv", 0, o), put("vh", 0, o + N), put("sd", 0, o + 2 * N);
  put("sdr", 0, o + 3 * N), put("norb", 0, o + 4 * N);
}
