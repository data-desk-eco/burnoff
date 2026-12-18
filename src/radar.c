#include "burnoff.h"
#include "lattice/utm.h"
#include <dlfcn.h>

enum { HDR = 65536, CAL = 49152, TRY = 3 };

static const char GAVE[] = "gave up";
static size_t (*unz)(void *, size_t, const void *, size_t);
static unsigned (*zerr)(size_t);

typedef struct {
  int epsg, x0, ytop, w, h;
  double DR, DA;
  float *hell;
} sar;

typedef struct {
  int W, H, tw, th, gl, gp, nt, t0[2], t1[2];
  uint32_t *off[2], *len[2];
  double *tie, *gx, *gy, *tl, *tp;
  float *L, *P, *ig, *tn;
} scene;

typedef struct {
  const sar *v;
  char (*u)[3][640];
  int n, date, ok, bad, fail;
  long long req, bytes;
  uint8_t *f;
} pass;

static uint32_t u16(const uint8_t *p) { return p[0] | p[1] << 8; }
static uint32_t u32(const uint8_t *p) { return u16(p) | u16(p + 2) << 16; }

static rd *head(job *j, const char *u) {
  for (rd *r = j->rq; r < j->rq + j->nr; r++)
    if (r->ok && !r->lo && !strcmp(r->url, u)) return r;
  return NULL;
}

static int tiff(scene *s, int k, rd *r) {
  uint8_t *p = r ? r->b.p : 0;
  size_t n = r ? r->b.n : 0;
  if (n < 4096 || memcmp(p, "II*\0", 4)) return 0;
  uint32_t o = u32(p + 4), ne = u16(p + o);
  for (uint8_t *e = p + o + 2; ne--; e += 12) {
    uint32_t tag = u16(e), c = u32(e + 4),
             v = u16(e + 2) == 3 ? u16(e + 8) : u32(e + 8);
    if (tag == 256) s->W = v;
    if (tag == 257) s->H = v;
    if (tag == 322) s->tw = v;
    if (tag == 323) s->th = v;
    if (tag == 259 && v != 50000) return 0;
    if (tag > 323 && (tag < 326 || tag == 33922) &&
        v + c * (tag < 326 ? 4 : 8) > n)
      return 0;
    if (tag == 324) s->off[k] = (uint32_t *)(p + v);
    if (tag == 325) s->len[k] = (uint32_t *)(p + v);
    if (tag == 33922) s->tie = (double *)(p + v), s->nt = c / 6;
  }
  return s->off[k] && s->len[k] && s->tie && s->tw;
}

static double *nums(char *p, const char *tag, int *n) {
  char *a = strstr(p, tag);
  if (!a || !(a = strchr(a, '>'))) return 0;
  double *v = mem(1024 * sizeof *v);
  for (*n = 0, a++; *n < 1024 && *a && *a != '<'; (*n)++)
    v[*n] = strtod(a, &a);
  return v;
}

static int calib(scene *s, rd *r) {
  int np, ng, nb;
  if (!r) return 0;
  char *x = memcpy(mem(r->b.n + 1), r->b.p, r->b.n);
  double *cp = nums(x, "<pixel count", &np), *cg = nums(x, "<gamma", &ng),
         *cb = nums(x, "<betaNought", &nb);
  if (!cp || !cg || !cb || np != ng || np < 2) return 0;
  s->ig = mem(s->W * sizeof(float)), s->tn = mem(s->W * sizeof(float));
  for (int p = 0, k = 0; p < s->W; p++) {
    for (; k < np - 2 && cp[k + 1] <= p; k++);
    double u = (p - cp[k]) / (cp[k + 1] - cp[k]),
           g = cg[k] + u * (cg[k + 1] - cg[k]);
    s->ig[p] = 1 / (g * g), s->tn[p] = cb[0] * cb[0] / (g * g);
  }
  return 1;
}

static void lag(double *t, int n, double x, int *k, double *w, double *d) {
  int i = 0;
  for (; i < n - 2 && t[i + 1] <= x; i++);
  *k = i = MIN(MAX(i - 1, 0), n - 4);
  for (int a = 0; a < 4; a++) {
    w[a] = 1, d[a] = 0;
    for (int b = 0; b < 4; b++) {
      double e = 1 / (t[i + a] - t[i + b]);
      if (b == a) continue;
      w[a] *= (x - t[i + b]) * e;
      for (int c = 0; c < 4; c++)
        if (c != a && c != b) e *= (x - t[i + c]) / (t[i + a] - t[i + c]);
      d[a] += e;
    }
  }
}

static void fwd(scene *s, double l, double p, double *f) {
  double wl[4], dl[4], wp[4], dp[4], *g[] = {s->gx, s->gy};
  int i, j;
  lag(s->tl, s->gl, l, &i, wl, dl), lag(s->tp, s->gp, p, &j, wp, dp);
  memset(f, 0, 6 * sizeof *f);
  for (int k = 0; k < 2; k++)
    for (int a = 0; a < 4; a++)
      for (int b = 0; b < 4; b++) {
        double z = g[k][(i + a) * s->gp + j + b];
        f[k] += wl[a] * wp[b] * z, f[2 + 2 * k] += dl[a] * wp[b] * z;
        f[3 + 2 * k] += wl[a] * dp[b] * z;
      }
}

static int geom(const sar *v, scene *s) {
  double *t = s->tie, f[6], l, p, m[4] = {1e9, -1e9, 1e9, -1e9};
  int w = v->w, h = v->h;
  for (s->gp = 1; s->gp < s->nt && t[6 * s->gp + 1] == t[1]; s->gp++);
  s->gl = s->nt / s->gp;
  if (s->gl < 4 || s->gp < 4) return 0;
  s->gx = mem(s->nt * 8), s->gy = mem(s->nt * 8);
  s->tl = mem(s->gl * 8), s->tp = mem(s->gp * 8);
  for (int i = 0; i < s->gl; i++) s->tl[i] = t[6 * s->gp * i + 1];
  for (int j = 0; j < s->gp; j++) s->tp[j] = t[6 * j];
  for (int i = 0; i < s->nt; i++)
    utm(v->epsg, t[6 * i + 3], t[6 * i + 4], s->gx + i, s->gy + i);
  for (int i = 0; i < s->gl; i++) {
    double *x = s->gx + i * s->gp, *y = s->gy + i * s->gp, ux[64], uy[64];
    for (int j = 0; j < s->gp; j++) {
      int a = MAX(j - 1, 0), b = MIN(j + 1, s->gp - 1);
      double d = hypot(x[b] - x[a], y[b] - y[a]) *
                 s->tn[MIN((int)s->tp[j], s->W - 1)] /
                 t[6 * (i * s->gp + j) + 5];
      ux[j] = (x[b] - x[a]) / d, uy[j] = (y[b] - y[a]) / d;
    }
    for (int j = 0; j < s->gp; j++) x[j] -= ux[j], y[j] -= uy[j];
  }
  int G = 16, gw = w / G + 2, gh = h / G + 2;
  double *n = mem(gw * gh * 16);
  s->L = mem(w * h * sizeof(float)), s->P = mem(w * h * sizeof(float));
  l = s->H / 2, p = s->W / 2;
  for (int r = 0; r < gh; r++)
    for (int c = 0; c < gw; c++) {
      int i = r * gw + (r & 1 ? gw - 1 - c : c);
      double x = v->x0 + 10 * (i % gw * G + .5),
             y = v->ytop - 10 * (r * G + .5);
      for (int k = 0; k < 8; k++) {
        fwd(s, l, p, f);
        double det = f[2] * f[5] - f[3] * f[4], dx = x - f[0], dy = y - f[1],
               dl = (dx * f[5] - dy * f[3]) / det,
               dp = (dy * f[2] - dx * f[4]) / det;
        l += dl, p += dp;
        if (fabs(dl) + fabs(dp) < 1e-4) break;
      }
      n[2 * i] = l, n[2 * i + 1] = p;
    }
  for (int i = 0; i < w * h; i++) {
    double u = (double)(i / w) / G, c = (double)(i % w) / G, *a, z;
    int r = u, q = c;
    u -= r, c -= q, a = n + 2 * (r * gw + q);
    l = (1 - u) * ((1 - c) * a[0] + c * a[2]) +
        u * ((1 - c) * a[2 * gw] + c * a[2 * gw + 2]) + v->DA;
    p = (1 - u) * ((1 - c) * a[1] + c * a[3]) +
        u * ((1 - c) * a[2 * gw + 1] + c * a[2 * gw + 3]);
    z = s->tn[MIN(MAX((int)p, 0), s->W - 1)];
    p += v->DR * (1 + z * z) / z - (v->hell ? v->hell[i] : 0) / (10 * z);
    s->L[i] = l, s->P[i] = p;
    m[0] = MIN(m[0], l), m[1] = MAX(m[1], l);
    m[2] = MIN(m[2], p), m[3] = MAX(m[3], p);
  }
  if (m[1] < 0 || m[3] < 0 || m[0] > s->H - 1 || m[2] > s->W - 1) return 0;
  s->t0[0] = MAX(m[0], 0) / s->th, s->t1[0] = MIN(m[1] + 1, s->H - 1) / s->th;
  s->t0[1] = MAX(m[2], 0) / s->tw, s->t1[1] = MIN(m[3] + 1, s->W - 1) / s->tw;
  return 1;
}

static void plan(job *j, scene *s, char (*u)[640]) {
  int nx = (s->W + s->tw - 1) / s->tw;
  for (int k = 0; k < 2; k++)
    for (int y = s->t0[0]; y <= s->t1[0]; y++) {
      uint32_t *o = s->off[k] + y * nx, *l = s->len[k] + y * nx;
      long long lo = 0, hi = 0;
      for (int x = s->t0[1]; x <= s->t1[1] + 1; x++) {
        if (x > s->t0[1] && x <= s->t1[1] && o[x] - hi < 65536) {
          hi = o[x] + l[x];
          continue;
        }
        if (x > s->t0[1]) want(j, u[k], lo, hi);
        if (x <= s->t1[1]) lo = o[x], hi = o[x] + l[x];
      }
    }
}

static void paint(job *j, const sar *v, scene *s, char (*u)[640],
                  uint8_t *out) {
  int w = v->w, h = v->h, nx = (s->W + s->tw - 1) / s->tw,
      mw = (s->t1[1] - s->t0[1] + 1) * s->tw,
      mh = (s->t1[0] - s->t0[0] + 1) * s->th, ol = s->t0[0] * s->th,
      op = s->t0[1] * s->tw;
  uint16_t *m = mem((size_t)mw * mh * 2), *b = mem(s->tw * s->th * 2);
  for (int k = 0; k < 2; k++) {
    memset(m, 0, (size_t)mw * mh * 2);
    for (int y = s->t0[0]; y <= s->t1[0]; y++)
      for (int x = s->t0[1]; x <= s->t1[1]; x++) {
        uint32_t o = s->off[k][y * nx + x], l = s->len[k][y * nx + x];
        rd *r = got(j, u[k], o, (long long)o + l);
        if (!r || zerr(unz(b, s->tw * s->th * 2, r->b.p + o - r->lo, l)))
          continue;
        for (int i = 0; i < s->th; i++)
          memcpy(m + (size_t)((y - s->t0[0]) * s->th + i) * mw +
                     (x - s->t0[1]) * s->tw,
                 b + i * s->tw, s->tw * 2);
      }
    for (int i = 0; i < w * h; i++) {
      double l = s->L[i], p = s->P[i];
      if (out[k * w * h + i] || l < 0 || p < 0 || l > s->H - 1 ||
          p > s->W - 1)
        continue;
      int il = MIN((int)l, s->H - 2), ip = MIN((int)p, s->W - 2);
      double c = l - il, d = p - ip;
      uint16_t *a = m + (size_t)(il - ol) * mw + ip - op;
      if (!a[0] || !a[1] || !a[mw] || !a[mw + 1]) continue;
      double z = (1 - c) * ((1 - d) * a[0] * a[0] + d * a[1] * a[1]) +
                 c * ((1 - d) * a[mw] * a[mw] + d * a[mw + 1] * a[mw + 1]);
      z = (10 * log10(z * ((1 - d) * s->ig[ip] + d * s->ig[ip + 1])) + 35) * 5;
      out[k * w * h + i] = z < 1 ? 1 : z > 255 ? 255 : z;
    }
  }
}

static void rounds(job *j) {
  for (int more = 1; more;) {
    read_round(j);
    more = 0;
    for (rd *r = j->rq; r < j->rq + j->nr; r++)
      if (!r->ok && !r->e && r->tries >= TRY && !r->b.wait) r->e = GAVE;
      else more |= !r->ok && !r->e;
  }
}

static void look(row *w, job *j) {
  pass *d = w->data;
  scene *s = mem(d->n * sizeof *s);
  int *ok = mem(d->n * sizeof *ok);
  for (int i = 0; i < d->n; i++)
    for (int k = 0; k < 3; k++) want(j, d->u[i][k], 0, k < 2 ? HDR : CAL);
  rounds(j);
  for (int i = 0; i < d->n; i++) {
    ok[i] = tiff(s + i, 0, head(j, d->u[i][0])) &&
            tiff(s + i, 1, head(j, d->u[i][1])) &&
            calib(s + i, head(j, d->u[i][2]));
    d->bad += !ok[i];
    if ((ok[i] = ok[i] && geom(d->v, s + i))) plan(j, s + i, d->u[i]);
  }
  rounds(j);
  for (int i = 0; i < d->n; i++)
    if (ok[i]) paint(j, d->v, s + i, d->u[i], d->f), d->ok++;
  for (rd *r = j->rq; r < j->rq + j->nr; r++)
    d->fail |= r->e == GAVE, d->req += r->tries + (r->e != GAVE),
    d->bytes += r->b.n;
}

typedef struct {
  int N, min;
  float *o, *t, *late;
} sums;

static void orbit(sums *S, uint8_t **F, int nf, int first) {
  int N = S->N, min = S->min;
  float *o = S->o, *t = S->t, *late = S->late;
  if (nf - first >= min) {
    for (int i = 0; i < N; i++) {
      double a = 0, b = 0, q = 0;
      int n = 0;
      for (int k = first; k < nf; k++) {
        uint8_t *f = F[k] + i;
        if (!f[0] || !f[N]) continue;
        double x = f[0] / 5. - 35;
        n++, a += x, b += f[N] / 5. - 35, q += x * x;
      }
      if (n < min) continue;
      a /= n;
      late[i] = fminf(late[i], a);
      late[N + i] = fminf(late[N + i], b / n);
      late[2 * N + i] = fmaxf(late[2 * N + i], sqrt(fmax(0, q / n - a * a)));
      late[3 * N + i]++;
    }
  }
  double *s = calloc(4 * (size_t)N, 8);
  for (int k = 0; k < nf; k++)
    for (int i = 0; i < N; i++) {
      uint8_t *f = F[k] + i;
      double a = f[0] / 5. - 35, *q = s + 4 * i;
      if (f[0] && f[N]) q[0]++, q[1] += a, q[3] += f[N] / 5. - 35;
    }
  for (int i = 0; i < N; i++) {
    int g[256] = {0}, n = 0;
    double *q = s + 4 * i, m = q[1] / q[0], p[2] = {0};
    for (int k = 0; k < nf; k++) {
      uint8_t *f = F[k] + i;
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
  free(s);
}

static int save(const char *d, const char *name, const float *x, int n) {
  char f[4400];
  snprintf(f, sizeof f, "%s/%s.f32", d, name);
  FILE *o = fopen(f, "wb");
  int ok = o && fwrite(x, 4, n, o) == (size_t)n;
  return o && !fclose(o) && ok;
}

static int zstd(void) {
  const char *lib[] = {"libzstd.so.1", "libzstd.1.dylib",
                       "/opt/homebrew/lib/libzstd.1.dylib"};
  void *z = NULL;
  for (int i = 0; i < 3 && !z && !unz; i++) z = dlopen(lib[i], RTLD_NOW);
  if (z)
    unz = dlsym(z, "ZSTD_decompress"), zerr = dlsym(z, "ZSTD_isError");
  return unz && zerr;
}

int radar_read(const char *dir, const int *g) {
  char f[4400], (*u)[3][640] = NULL;
  int n = 0, *orb = NULL, *day = NULL, N = g[3] * g[4], ns = 0, nb = 0,
      ok = 1;
  long long req = 0, bytes = 0;
  time_t t0 = time(0), now = t0;
  struct tm tm = *gmtime(&now);
  int since = (tm.tm_year + 1899) * 10000 + (tm.tm_mon + 1) * 100 + tm.tm_mday;
  sar v = {g[0], g[1], g[2], g[3], g[4], .19, 0, NULL};
  if (getenv("DR")) v.DR = atof(getenv("DR"));
  if (getenv("DA")) v.DA = atof(getenv("DA"));
  snprintf(f, sizeof f, "%s/s1.tsv", dir);
  FILE *in = fopen(f, "r"), *l;
  for (int a, b; in && fscanf(in, "%d %d", &a, &b) == 2; n++) {
    if (!(n & (n - 1)))
      u = realloc(u, 2 * (n + 1) * sizeof *u),
      orb = realloc(orb, 2 * (n + 1) * sizeof *orb),
      day = realloc(day, 2 * (n + 1) * sizeof *day);
    orb[n] = a, day[n] = b;
    if (fscanf(in, "%639s %639s %639s", u[n][0], u[n][1], u[n][2]) != 3)
      break;
  }
  if (in) fclose(in);
  if (!n || !zstd()) return free(u), free(orb), free(day), 0;
  snprintf(f, sizeof f, "%s/hell.f32", dir);
  if ((in = fopen(f, "rb"))) {
    v.hell = malloc(N * 4);
    if (fread(v.hell, 4, N, in) != (size_t)N) free(v.hell), v.hell = NULL;
    fclose(in);
  }
  sums S = {N, 20, malloc(5 * N * 4), malloc(4 * N * 4), malloc(4 * N * 4)};
  for (int i = 0; i < N; i++)
    S.o[i] = S.o[N + i] = 1e9, S.o[2 * N + i] = S.o[3 * N + i] = 0,
    S.o[4 * N + i] = 0;
  memcpy(S.late, S.o, 4 * N * 4);
  snprintf(f, sizeof f, "%s/s1.log", dir);
  l = fopen(f, "a");
  pass *p = calloc(n, sizeof *p);
  row *rs = calloc(n, sizeof *rs);
  uint8_t **F = calloc(n, sizeof *F);
  for (int a = 0, b; a < n; a = b) {
    int m = 0, nf = 0, first = 0;
    for (b = a; b < n && orb[b] == orb[a]; m++) {
      int c = b;
      for (; b < n && orb[b] == orb[c] && day[b] == day[c]; b++);
      p[m] = (pass){.v = &v, .u = u + c, .n = b - c, .date = day[c]};
    }
    for (int r = 0; r < 2; r++) {
      for (int i = 0; i < m; i++) {
        pass *d = p + i;
        if (r && !d->fail) continue;
        if (!d->f) d->f = malloc(2 * (size_t)N);
        memset(d->f, 0, 2 * (size_t)N), d->ok = d->bad = d->fail = 0;
        rs[i] = (row){.url = d->u[0][0], .data = d, .work = look};
      }
      run(rs, m);
      memset(rs, 0, m * sizeof *rs);
    }
    for (int i = 0; i < m; i++) {
      ns += p[i].ok, nb += p[i].bad, req += p[i].req, bytes += p[i].bytes;
      if (p[i].ok) F[nf++] = p[i].f, first += p[i].date < since;
    }
    orbit(&S, F, nf, first);
    if (l) fprintf(l, "orbit,%d,passes,%d\n", orb[a], nf);
    for (int i = 0; i < m; i++) free(p[i].f), p[i] = (pass){0};
  }
  float *o = S.o, *late = S.late;
  for (int i = 0; i < N; i++) {
    if (!o[4 * N + i]) o[i] = o[N + i] = o[2 * N + i] = o[3 * N + i] = NAN;
    if (late[3 * N + i] < 2 || late[3 * N + i] != o[4 * N + i])
      late[i] = late[N + i] = late[2 * N + i] = NAN;
  }
  if (ns) {
    const char *nm[] = {"vv", "vh", "sd", "sdr", "norb", "lvv", "lvh", "lsd"};
    for (int k = 0; k < 8; k++)
      ok &= save(dir, nm[k], k < 5 ? o + k * N : late + (k - 5) * N, N);
  }
  if (l) fprintf(l, "scenes,%d,bad,%d,requests,%lld,mb,%.1f,seconds,%.0f\n",
                 ns, nb, req, bytes / 1e6, difftime(time(0), t0)), fclose(l);
  free(u), free(orb), free(day), free(v.hell), free(S.o), free(S.t);
  free(S.late), free(p), free(rs), free(F);
  return ns && ok;
}
