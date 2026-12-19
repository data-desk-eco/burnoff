#include "burnoff.h"
#include "facility/utm.h"
#include <zlib.h>

enum { HDR = 49152, G = 16, BATCH = 32 };

static uint32_t u16(const uint8_t *p) { return p[0] | p[1] << 8; }
static uint32_t u32(const uint8_t *p) { return u16(p) | u16(p + 2) << 16; }

typedef struct {
  const int *g;
  char url[640];
  float *o;
} band;

typedef struct {
  int W, H, tw, th, e, t0[2], t1[2];
  double ox, oy, px;
  uint32_t *off, *len;
  float *C, *R;
} tif;

static int head(tif *b, uint8_t *p, size_t n) {
  if (n < 4096 || memcmp(p, "II*\0", 4)) return 0;
  uint32_t o = u32(p + 4), ne = u16(p + o);
  for (uint8_t *e = p + o + 2; ne--; e += 12) {
    uint32_t tag = u16(e), c = u32(e + 4),
             v = u16(e + 2) == 3 ? u16(e + 8) : u32(e + 8);
    if (tag == 256) b->W = v;
    if (tag == 257) b->H = v;
    if (tag == 322) b->tw = v;
    if (tag == 323) b->th = v;
    if ((tag == 259 && v != 8) || (tag == 317 && v != 1)) return 0;
    if ((tag == 324 || tag == 325) && v + 4 * c > n) return 0;
    if (tag == 324) b->off = (uint32_t *)(p + v);
    if (tag == 325) b->len = (uint32_t *)(p + v);
    if (tag == 33550) memcpy(&b->px, p + v, 8);
    if (tag == 33922)
      memcpy(&b->ox, p + v + 24, 8), memcpy(&b->oy, p + v + 32, 8);
    if (tag == 34735)
      for (uint32_t k = 4; k < c; k += 4)
        if (u16(p + v + 2 * k) == 3072) b->e = u16(p + v + 2 * k + 6);
  }
  return b->off && b->len && b->px && b->e && b->tw;
}

static int map(tif *b, const int *g) {
  int epsg = g[0], x0 = g[1], ytop = g[2], w = g[3], h = g[4],
      gw = w / G + 2, gh = h / G + 2;
  double *n = mem(gw * gh * 16), m[4] = {1e9, -1e9, 1e9, -1e9};
  for (int i = 0; i < gw * gh; i++) {
    double x = x0 + 10 * (i % gw * G + .5), y = ytop - 10 * (i / gw * G + .5),
           lo, la;
    if (b->e != epsg) lonlat(epsg, x, y, &lo, &la), utm(b->e, lo, la, &x, &y);
    n[2 * i] = (x - b->ox) / b->px - .5;
    n[2 * i + 1] = (b->oy - y) / b->px - .5;
  }
  b->C = mem(w * h * sizeof(float)), b->R = mem(w * h * sizeof(float));
  for (int i = 0; i < w * h; i++) {
    double u = (double)(i / w) / G, v = (double)(i % w) / G, *a;
    int r = u, c = v;
    u -= r, v -= c, a = n + 2 * (r * gw + c);
    for (int k = 0; k < 2; k++) {
      double z = (1 - u) * ((1 - v) * a[k] + v * a[2 + k]) +
                 u * ((1 - v) * a[2 * gw + k] + v * a[2 * gw + 2 + k]);
      (k ? b->R : b->C)[i] = z;
      m[2 * k] = MIN(m[2 * k], z), m[2 * k + 1] = MAX(m[2 * k + 1], z);
    }
  }
  if (m[1] < 0 || m[3] < 0 || m[0] > b->W - 1 || m[2] > b->H - 1) return 0;
  b->t0[1] = MAX(m[0], 0) / b->tw, b->t1[1] = MIN(m[1] + 1, b->W - 1) / b->tw;
  b->t0[0] = MAX(m[2], 0) / b->th, b->t1[0] = MIN(m[3] + 1, b->H - 1) / b->th;
  return 1;
}

static const char *plan(job *j, tif *b, const char *url) {
  int nx = (b->W + b->tw - 1) / b->tw;
  const char *e = NULL;
  for (int y = b->t0[0]; y <= b->t1[0]; y++) {
    uint32_t *o = b->off + y * nx, *l = b->len + y * nx;
    long long lo = 0, hi = 0;
    for (int x = b->t0[1]; x <= b->t1[1] + 1; x++) {
      if (x <= b->t1[1] && x > b->t0[1] && o[x] - hi < 16384) {
        hi = o[x] + l[x];
        continue;
      }
      if (x > b->t0[1] && !got(j, url, lo, hi) && want(j, url, lo, hi) == LACK)
        e = LACK;
      if (x <= b->t1[1]) lo = o[x], hi = o[x] + l[x];
    }
  }
  return e;
}

static float *paint(job *j, tif *b, const int *g, const char *url) {
  int w = g[3], h = g[4], nx = (b->W + b->tw - 1) / b->tw,
      mw = (b->t1[1] - b->t0[1] + 1) * b->tw,
      mh = (b->t1[0] - b->t0[0] + 1) * b->th, or = b->t0[0] * b->th,
      oc = b->t0[1] * b->tw;
  uint16_t *m = mem((size_t)mw * mh * 2), *u = mem(b->tw * b->th * 2);
  float *o = malloc(w * h * sizeof *o);
  for (int y = b->t0[0]; y <= b->t1[0]; y++)
    for (int x = b->t0[1]; x <= b->t1[1]; x++) {
      uint32_t f = b->off[y * nx + x], l = b->len[y * nx + x];
      uLongf ul = b->tw * b->th * 2;
      rd *r = got(j, url, f, (long long)f + l);
      if (!r || uncompress((void *)u, &ul, r->b.p + f - r->lo, l)) continue;
      for (int k = 0; k < b->th; k++)
        memcpy(m + (size_t)((y - b->t0[0]) * b->th + k) * mw +
                   (x - b->t0[1]) * b->tw,
               u + k * b->tw, b->tw * 2);
    }
  for (int i = 0; i < w * h; i++) {
    double c = b->C[i], r = b->R[i];
    o[i] = NAN;
    if (c < 0 || r < 0 || c > b->W - 1 || r > b->H - 1) continue;
    int ic = MIN((int)c, b->W - 2), ir = MIN((int)r, b->H - 2);
    uint16_t *a = m + (size_t)(ir - or) * mw + ic - oc;
    c -= ic, r -= ir;
    if (a[0] && a[1] && a[mw] && a[mw + 1])
      o[i] = (1 - r) * ((1 - c) * a[0] + c * a[1]) +
             r * ((1 - c) * a[mw] + c * a[mw + 1]);
  }
  return o;
}

static void band_work(row *r, job *j) {
  band *s = r->data;
  tif b = {0};
  rd *q;
  while (!(q = got(j, s->url, 0, HDR)))
    if (want(j, s->url, 0, HDR) == LACK) read_round(j);
    else return;
  if (!head(&b, q->b.p, q->b.n) || !map(&b, s->g)) return;
  while (plan(j, &b, s->url) == LACK) read_round(j);
  s->o = paint(j, &b, s->g, s->url);
}

static void bands(char (*u)[640], int n, const int *g,
                  void (*f)(int, float *, void *), void *a) {
  for (int i = 0; i < n; i += BATCH) {
    int m = MIN(BATCH, n - i);
    row rs[BATCH] = {{0}};
    band b[BATCH];
    for (int k = 0; k < m; k++) {
      b[k] = (band){g, "", NULL};
      snprintf(b[k].url, 640, "%s", u[i + k]);
      rs[k] = (row){.url = b[k].url, .data = b + k, .work = band_work};
    }
    run(rs, m);
    for (int k = 0; k < m; k++) f(i + k, b[k].o, a), free(b[k].o);
  }
}

static int cmp(const void *a, const void *b) {
  return (*(float *)a > *(float *)b) - (*(float *)a < *(float *)b);
}

static double median(float *x, int n, int st, double *cover) {
  float *v = malloc((n / st + 1) * sizeof *v);
  int m = 0, c = 0;
  for (int i = 0; i < n; i++)
    if (isfinite(x[i]) && (c++, i % st == 0)) v[m++] = x[i];
  qsort(v, m, sizeof *v, cmp);
  double r = m ? (v[m / 2] + v[(m - 1) / 2]) / 2. : NAN;
  if (cover) *cover = (double)c / n;
  free(v);
  return r;
}

typedef struct {
  int n, used, ok;
  double *tm, *S, *Q, *S2;
  float *N, *N2;
} stack;

static void therm(int k, float *o, void *a) {
  stack *s = a;
  s->tm[k] = o ? median(o, s->n, 7, 0) : NAN;
}

static void acc(int k, float *o, void *a) {
  stack *s = a;
  double cover, md = o ? median(o, s->n, 3, &cover) : 0;
  if (k % 2 == 0) s->used += s->ok = o && cover > .2;
  if (!s->ok || !o) return;
  for (int i = 0; i < s->n; i++)
    if (isfinite(o[i])) {
      double v = o[i] - md;
      if (k % 2) s->S2[i] += v, s->N2[i]++;
      else s->S[i] += v, s->Q[i] += v * v, s->N[i]++;
    }
}

static int save(const char *d, const char *name, const float *x, int n) {
  char f[4400];
  snprintf(f, sizeof f, "%s/%s.f32", d, name);
  FILE *o = fopen(f, "wb");
  int ok = o && fwrite(x, 4, n, o) == (size_t)n;
  return o && !fclose(o) && ok;
}

int night_read(const char *dir, const int *g) {
  char f[4400], id[128], p[601];
  snprintf(f, sizeof f, "%s/nl.tsv", dir);
  FILE *in = fopen(f, "r");
  if (!in) return 0;
  int n = 0, cap = 4096, nk = 0, m = 0, N = g[3] * g[4], ok = 1;
  char (*a)[640] = malloc(cap * 640), (*u)[640] = malloc(cap * 640),
       (*q)[640] = malloc(2 * cap * 640);
  for (; n < cap && fscanf(in, "%127s %600s", id, p) == 2; n++)
    snprintf(u[n], 640, "%s", p), snprintf(a[n], 640, "%s_B10.TIF", p);
  fclose(in);
  stack s = {N, 0, 0, malloc(n * 8 + 8), calloc(N, 8), calloc(N, 8),
             calloc(N, 8), calloc(N, 4), calloc(N, 4)};
  double *t = malloc(n * 8 + 8), cut = -1e9, t0 = time(0);
  float *o = malloc(N * 4);
  bands(a, n, g, therm, &s);
  for (int k = 0; k < n; k++)
    if (isfinite(s.tm[k])) t[m++] = s.tm[k];
  for (int i = 1; i < m; i++)
    for (int j = i; j && t[j] < t[j - 1]; j--) {
      double z = t[j];
      t[j] = t[j - 1], t[j - 1] = z;
    }
  if (m > 1) {
    double x = .4 * (m - 1);
    cut = t[(int)x] + (x - (int)x) * (t[(int)x + 1] - t[(int)x]);
  }
  for (int k = 0; k < n; k++)
    if (s.tm[k] > cut)
      snprintf(q[2 * nk], 640, "%s_B8.TIF", u[k]),
      snprintf(q[2 * nk++ + 1], 640, "%s_B6.TIF", u[k]);
  bands(q, 2 * nk, g, acc, &s);
  for (int i = 0; i < N; i++) o[i] = s.N[i] ? s.S[i] / s.N[i] : NAN;
  ok &= save(dir, "lights", o, N) && save(dir, "lights_n", s.N, N);
  for (int i = 0; i < N; i++) {
    double mu = s.S[i] / s.N[i];
    o[i] = s.N[i] > 1
             ? sqrt(fmax(s.Q[i] / s.N[i] - mu * mu, 0) / (s.N[i] - 1)) : NAN;
  }
  ok &= save(dir, "lights_se", o, N);
  for (int i = 0; i < N; i++) o[i] = s.N2[i] ? s.S2[i] / s.N2[i] : NAN;
  ok &= save(dir, "swir_n", o, N);
  snprintf(f, sizeof f, "%s/nl.log", dir);
  FILE *l = fopen(f, "a");
  if (l) fprintf(l, "nl,%d,all,%d,clear,%d,seconds,%.0f\n", s.used, n, nk,
                 difftime(time(0), t0)), fclose(l);
  free(a), free(u), free(q), free(t), free(o), free(s.tm), free(s.S);
  free(s.Q), free(s.S2), free(s.N), free(s.N2);
  return ok;
}
