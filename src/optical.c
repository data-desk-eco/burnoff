#include "burnoff.h"
#define j2k_main l2a_main
#define j2k_need l2a_need
#define j2k_part l2a_part
#define j2k_t1 l2a_t1
#define j2k_samples l2a_samples
#define j2k_spread l2a_spread
#define j2k_tile l2a_tile
#define j2k_window l2a_window
#include "facility/s2/j2k.c"
#include "facility/s2/band.c"

#define FD(a, r) ((a) / (r) - ((a) % (r) < 0))

typedef struct { int x, y, off; char d[11], *u[11]; } part;
typedef struct {
  part *p;
  int n, X, Y, W, H;
  uint16_t *c1;
  uint8_t *cs;
} scene;

static int win(const scene *s, const part *p, const band *f, int b, int *v) {
  int r = b < 4 ? 10 : 20, c = FD(s->X - p->x, r), l = FD(p->y - s->Y, r);
  v[0] = MAX(c, 0), v[1] = MAX(l, 0), v[2] = MIN(c + 10 * s->W / r, f->j.w);
  v[3] = MIN(l + 10 * s->H / r, f->j.h), v[4] = c, v[5] = l;
  return v[0] < v[2] && v[1] < v[3];
}

#define TILES(f, v, k)                                              \
  for (int y_ = v[1] / f->j.th; y_ <= (v[3] - 1) / f->j.th; y_++)   \
    for (int k = y_ * f->j.nx + v[0] / f->j.tw;                     \
         k <= y_ * f->j.nx + (v[2] - 1) / f->j.tw; k++)

static const int BANDS[] = {0, 1, 2, 3, 10};

static const char *get(job *io, const scene *s, const part *p, band *g,
                       uint16_t *o) {
  const char *e = NULL, *x;
  int v[6];
  size_t N1 = (size_t)s->W * s->H, N2 = N1 / 4;
  for (int i = 0; i < 5; i++) {
    int b = BANDS[i];
    band *f = g + b, *z = g + (b < 4 ? 0 : 4);
    uint8_t m[256] = {0};
    if (!(x = header(io, p->u[b], f)) && win(s, p, f, b, v)) {
      TILES(f, v, k) m[k] = 1;
      x = b < 10 && z != f && !z->all ? LACK
        : parts(io, p->u[b], f, m, b < 10 && z != f ? &z->l : &f->r, b > 9);
    }
    if (x && (!e || e == LACK)) e = x;
  }
  for (int i = 0; i < 5 && !e; i++) {
    int b = BANDS[i];
    uint16_t *a = o + (b < 4 ? b * N1 : 4 * N1 + 6 * N2);
    if (win(s, p, g + b, b, v))
      TILES((g + b), v, k) {
        int w = 10 * s->W / (b < 4 ? 10 : 20);
        x = dec(io, p->u[b], g + b, k, v,
                a + (size_t)(v[1] - v[5]) * w + v[0] - v[4], w);
        if (x) return x;
      }
  }
  return e;
}

static void date(row *r, job *io) {
  scene *s = r->data;
  size_t N1 = (size_t)s->W * s->H, N2 = N1 / 4;
  io->gap = 4 << 20;
  for (part *p = s->p; p < s->p + s->n; p++) {
    band *g = mem(11 * sizeof *g);
    uint16_t *o = mem(8 * N1 + 14 * N2), *q = o + 4 * N1;
    const char *e;
    while ((e = get(io, s, p, g, o)) == LACK) read_round(io);
    if (e) {
      r->e = e;
      return;
    }
    for (size_t j = 0; j < 4 * N1; j++)
      if (!s->c1[j] && o[j]) s->c1[j] = MAX(o[j] - p->off, 1);
    for (size_t j = 0; j < N2; j++)
      if (!s->cs[j]) s->cs[j] = q[6 * N2 + j];
    for (rd *x = io->rq; x < io->rq + io->nr; x++) unmem(x->b.p);
    unmem(o), io->nr = 0;
  }
}

static char *slurp(const char *p) {
  FILE *f = fopen(p, "rb");
  long n = f && !fseek(f, 0, SEEK_END) ? ftell(f) : -1;
  char *s = n < 0 ? NULL : calloc(n + 1, 1);
  if (s && (rewind(f), fread(s, 1, n, f) != (size_t)n)) free(s), s = NULL;
  if (f) fclose(f);
  return s;
}

static int scenes(const char *json, scene **out, const int *g) {
  static const char *K[] = {"B02_10m", "B03_10m", "B04_10m", "B08_10m",
    "B05_20m", "B06_20m", "B07_20m", "B8A_20m", "B11_20m", "B12_20m",
    "SCL_20m"};
  char key[16];
  const char *c = json, *q;
  int T = 0;
  for (scene *S = NULL; (c = strstr(c, "\"parts\": [")); T++) {
    scene *e = (S = *out = realloc(S, (T + 1) * sizeof *S)) + T;
    *e = (scene){.X = g[1], .Y = g[2], .W = g[3], .H = g[4]};
    do {
      part *a = e->p = realloc(e->p, (e->n + 1) * sizeof *a);
      double x, y;
      a += e->n++;
      sscanf(strstr(c, "\"date\": \"") + 9, "%10s", a->d);
      a->off = 1000 * (strncmp(strstr(c, "\"baseline\": \"") + 13, "04", 2)
                       >= 0);
      sscanf(strstr(c, "\"bbox\": [") + 9, "%lf, %*f, %*f, %lf", &x, &y);
      a->x = x, a->y = y, c = strstr(c, "\"href\": {");
      for (int b = 0; b < 11; b++)
        snprintf(key, sizeof key, "\"%s\": \"", K[b]),
        q = strstr(c, key) + strlen(key),
        a->u[b] = strndup(q, strcspn(q, "\""));
      c = strstr(c, "}}") + 2;
    } while (*c == ',');
  }
  return T;
}

static void composite(const scene *S, int T, int w, int h, float *o) {
  int N = w * h;
  for (int i = 0; i < N; i++) {
    int q = i / w / 2 * (w / 2) + i % w / 2;
    for (int k = 0; k < 4; k++) {
      uint16_t a[64];
      int n = 0, m = 0;
      for (int pass = 0; pass < 2 && !n; pass++)
        for (int t = 0; t < T && t < 64; t++) {
          uint16_t x = S[t].c1[(size_t)k * N + i];
          int l = S[t].cs[q], bad = l < 2 || l == 3 || (l > 7 && l < 11);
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
}

int optical_read(const char *dir, const int *g) {
  static const char *nm[] = {"b02", "b03", "b04", "b08", "ndvi", "water",
                             "s2"};
  char f[4400];
  scene *S = NULL;
  int w = g[3], h = g[4], N = w * h, fail = 0, ok = 1;
  time_t t0 = time(0);
  snprintf(f, sizeof f, "%s/scenes.json", dir);
  char *json = slurp(f);
  int T = json && w % 2 == 0 && h % 2 == 0 ? scenes(json, &S, g) : 0;
  row *rs = calloc(T + 1, sizeof *rs);
  for (int t = 0; t < T; t++) {
    S[t].c1 = calloc(4 * (size_t)N, 2), S[t].cs = calloc(N / 4, 1);
    rs[t] = (row){.url = S[t].p->u[0], .data = S + t, .work = date};
  }
  run(rs, T);
  for (int t = 0; t < T; t++) fail += !!rs[t].e;
  if (T && !fail) {
    float *o = malloc(7 * (size_t)N * sizeof *o);
    composite(S, T, w, h, o);
    for (int k = 0; k < 7; k++) {
      snprintf(f, sizeof f, "%s/%s.f32", dir, nm[k]);
      FILE *x = fopen(f, "wb");
      ok &= x && fwrite(o + (size_t)k * N, 4, N, x) == (size_t)N;
      ok &= x && !fclose(x);
    }
    free(o);
  }
  snprintf(f, sizeof f, "%s/s2.log", dir);
  FILE *l = fopen(f, "a");
  if (l) {
    fprintf(l, "%d of %d dates, %d failed, %.0f s\n", T - fail, T, fail,
            difftime(time(0), t0));
    for (int t = 0; t < T; t++)
      if (rs[t].e) fprintf(l, "%s %s\n", S[t].p->d, rs[t].e);
    fclose(l);
  }
  for (int t = 0; t < T; t++) {
    for (int p = 0; p < S[t].n; p++)
      for (int b = 0; b < 11; b++) free(S[t].p[p].u[b]);
    free(S[t].p), free(S[t].c1), free(S[t].cs);
  }
  free(S), free(rs), free(json);
  return T && !fail && ok;
}
