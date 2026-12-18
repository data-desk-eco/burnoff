#include "s3.h"

size_t ZSTD_decompress(void *, size_t, const void *, size_t);
unsigned ZSTD_isError(size_t);

enum { B = 8, HDR = 65536, CAL = 49152 };

typedef struct {
  int orbit, date, W, H, tw, th, gl, gp, nt, ok;
  int t0[2], t1[2];
  uint32_t *off[2], *len[2];
  double *tie, *gx, *gy, *tl, *tp;
  float *L, *P, *ig, *tn;
  rd *q;
} scene;

static int epsg, x0, ytop, w, h;
static double DR = .19, DA = 0;
static float *hell;

static int tiff(scene *s, int k) {
  uint8_t *p = s->q[k].p;
  size_t n = s->q[k].n;
  if (!s3ok(&s->q[k]) || n < 4096 || memcmp(p, "II*\0", 4)) return 0;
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
  double *v = malloc(1024 * sizeof *v);
  for (*n = 0, a++; *n < 1024 && *a && *a != '<'; (*n)++)
    v[*n] = strtod(a, &a);
  return v;
}

static int calib(scene *s) {
  int np, ng, nb;
  char *x = (char *)s->q[2].p;
  if (!s3ok(&s->q[2])) return 0;
  double *cp = nums(x, "<pixel count", &np), *cg = nums(x, "<gamma", &ng),
         *cb = nums(x, "<betaNought", &nb);
  if (!cp || !cg || !cb || np != ng || np < 2) return 0;
  s->ig = malloc(s->W * sizeof(float)), s->tn = malloc(s->W * sizeof(float));
  for (int p = 0, k = 0; p < s->W; p++) {
    for (; k < np - 2 && cp[k + 1] <= p; k++);
    double u = (p - cp[k]) / (cp[k + 1] - cp[k]),
           g = cg[k] + u * (cg[k + 1] - cg[k]);
    s->ig[p] = 1 / (g * g), s->tn[p] = cb[0] * cb[0] / (g * g);
  }
  free(cp), free(cg), free(cb);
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

static int geom(scene *s) {
  double *t = s->tie, f[6], l, p, m[4] = {1e9, -1e9, 1e9, -1e9};
  for (s->gp = 1; s->gp < s->nt && t[6 * s->gp + 1] == t[1]; s->gp++);
  s->gl = s->nt / s->gp;
  if (s->gl < 4 || s->gp < 4) return 0;
  s->gx = malloc(s->nt * 8), s->gy = malloc(s->nt * 8);
  s->tl = malloc(s->gl * 8), s->tp = malloc(s->gp * 8);
  for (int i = 0; i < s->gl; i++) s->tl[i] = t[6 * s->gp * i + 1];
  for (int j = 0; j < s->gp; j++) s->tp[j] = t[6 * j];
  for (int i = 0; i < s->nt; i++)
    utm(epsg, t[6 * i + 3], t[6 * i + 4], s->gx + i, s->gy + i);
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
  double *n = malloc(gw * gh * 16);
  s->L = malloc(w * h * sizeof(float)), s->P = malloc(w * h * sizeof(float));
  l = s->H / 2, p = s->W / 2;
  for (int r = 0; r < gh; r++)
    for (int c = 0; c < gw; c++) {
      int i = r * gw + (r & 1 ? gw - 1 - c : c);
      double x = x0 + 10 * (i % gw * G + .5), y = ytop - 10 * (r * G + .5);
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
    double u = (double)(i / w) / G, v = (double)(i % w) / G, *a, t;
    int r = u, c = v;
    u -= r, v -= c, a = n + 2 * (r * gw + c);
    l = (1 - u) * ((1 - v) * a[0] + v * a[2]) +
        u * ((1 - v) * a[2 * gw] + v * a[2 * gw + 2]) + DA;
    p = (1 - u) * ((1 - v) * a[1] + v * a[3]) +
        u * ((1 - v) * a[2 * gw + 1] + v * a[2 * gw + 3]);
    t = s->tn[MIN(MAX((int)p, 0), s->W - 1)];
    p += DR * (1 + t * t) / t - (hell ? hell[i] : 0) / (10 * t);
    s->L[i] = l, s->P[i] = p;
    m[0] = MIN(m[0], l), m[1] = MAX(m[1], l);
    m[2] = MIN(m[2], p), m[3] = MAX(m[3], p);
  }
  free(n);
  if (m[1] < 0 || m[3] < 0 || m[0] > s->H - 1 || m[2] > s->W - 1) return 0;
  s->t0[0] = MAX(m[0], 0) / s->th, s->t1[0] = MIN(m[1] + 1, s->H - 1) / s->th;
  s->t0[1] = MAX(m[2], 0) / s->tw, s->t1[1] = MIN(m[3] + 1, s->W - 1) / s->tw;
  return 1;
}

static void plan(scene *s, rd *t, int *n) {
  int nx = (s->W + s->tw - 1) / s->tw;
  for (int k = 0; k < 2; k++)
    for (int y = s->t0[0]; y <= s->t1[0]; y++) {
      uint32_t *o = s->off[k] + y * nx, *l = s->len[k] + y * nx;
      for (int x = s->t0[1]; x <= s->t1[1]; x++) {
        rd *r = &t[*n - 1];
        if (x > s->t0[1] && o[x] - r->hi < 65536) r->hi = o[x] + l[x];
        else {
          r = &t[(*n)++];
          *r = (rd){.lo = o[x], .hi = o[x] + l[x]};
          strcpy(r->url, s->q[k].url);
        }
      }
    }
}

static int paint(scene *s, rd **t, uint8_t *out) {
  int nx = (s->W + s->tw - 1) / s->tw, mw = (s->t1[1] - s->t0[1] + 1) * s->tw,
      mh = (s->t1[0] - s->t0[0] + 1) * s->th, ol = s->t0[0] * s->th,
      op = s->t0[1] * s->tw;
  uint16_t *m = malloc((size_t)mw * mh * 2), *b = malloc(s->tw * s->th * 2);
  for (int k = 0; k < 2; k++) {
    memset(m, 0, (size_t)mw * mh * 2);
    for (int y = s->t0[0]; y <= s->t1[0]; y++)
      for (int x = s->t0[1]; x <= s->t1[1]; x++) {
        uint32_t o = s->off[k][y * nx + x], l = s->len[k][y * nx + x];
        if (x == s->t0[1] || o >= (*t)->hi || o < (*t)->lo) ++*t;
        if (!s3ok(*t) || o + l > (*t)->lo + (*t)->n ||
            ZSTD_isError(ZSTD_decompress(b, s->tw * s->th * 2,
                                         (*t)->p + o - (*t)->lo, l)))
          continue;
        for (int r = 0; r < s->th; r++)
          memcpy(m + (size_t)((y - s->t0[0]) * s->th + r) * mw +
                     (x - s->t0[1]) * s->tw,
                 b + r * s->tw, s->tw * 2);
      }
    for (int i = 0; i < w * h; i++) {
      double l = s->L[i], p = s->P[i];
      if (out[k * w * h + i] || l < 0 || p < 0 || l > s->H - 1 ||
          p > s->W - 1)
        continue;
      int il = MIN((int)l, s->H - 2), ip = MIN((int)p, s->W - 2);
      double u = l - il, v = p - ip;
      uint16_t *a = m + (size_t)(il - ol) * mw + ip - op;
      if (!a[0] || !a[1] || !a[mw] || !a[mw + 1]) continue;
      double z = (1 - u) * ((1 - v) * a[0] * a[0] + v * a[1] * a[1]) +
                 u * ((1 - v) * a[mw] * a[mw] + v * a[mw + 1] * a[mw + 1]);
      z = (10 * log10(z * ((1 - v) * s->ig[ip] + v * s->ig[ip + 1])) + 35) * 5;
      out[k * w * h + i] = z < 1 ? 1 : z > 255 ? 255 : z;
    }
  }
  free(m), free(b);
  return 1;
}

static void flush(int32_t *hd, uint8_t *out) {
  int n = 0;
  if (!hd[3]) return;
  for (int i = 0; i < w * h; i++) n += out[i] > 0;
  memcpy(hd + 2, &(float){(float)n / (w * h)}, 4);
  fwrite(hd, 4, 4, stdout), fwrite(out, 1, 2 * w * h, stdout);
  memset(out, 0, 2 * w * h), hd[3] = 0;
}

int main(int c, char **v) {
  if (c < 6) return 2;
  epsg = atoi(v[1]), x0 = atoi(v[2]), ytop = atoi(v[3]), w = atoi(v[4]);
  h = atoi(v[5]);
  if (getenv("DR")) DR = atof(getenv("DR"));
  if (getenv("DA")) DA = atof(getenv("DA"));
  FILE *g = c > 6 ? fopen(v[6], "rb") : 0;
  if (g && (hell = malloc(w * h * 4)) && !fread(hell, 4, w * h, g)) return 1;
  scene *s = 0;
  uint8_t *out = calloc(2, w * h);
  int32_t hd[4] = {0};
  int n = 0, ns = 0, bad = 0;
  rd *q = 0;
  double t0 = now();
  for (char u[3][640]; scanf("%d %d %639s %639s %639s", &hd[0], &hd[1], u[0],
                             u[1], u[2]) == 5; n++) {
    if (!(n & (n - 1)))
      s = realloc(s, 2 * (n + 1) * sizeof *s),
      q = realloc(q, 6 * (n + 1) * sizeof *q);
    s[n] = (scene){.orbit = hd[0], .date = hd[1]};
    for (int k = 0; k < 3; k++)
      q[3 * n + k] = (rd){.hi = k < 2 ? HDR : CAL}, strcpy(q[3 * n + k].url,
                                                            u[k]);
  }
  for (int i = 0; i < n; i++) s[i].q = q + 3 * i;
  s3get(q, 3 * n);
  hd[0] = hd[1] = 0;
  for (int b = 0; b < n; b += B) {
    int m = MIN(B, n - b), nt = 1;
    rd *t = calloc(m * 64, sizeof *t), *u = t;
    for (int i = b; i < b + m; i++) {
      s[i].ok = tiff(s + i, 0) && tiff(s + i, 1) && calib(s + i);
      bad += !s[i].ok;
      if (s[i].ok && (s[i].ok = geom(s + i))) plan(s + i, t, &nt);
    }
    s3get(t + 1, nt - 1);
    for (int i = b; i < b + m; i++) {
      if (hd[0] != s[i].orbit || hd[1] != s[i].date) flush(hd, out);
      hd[0] = s[i].orbit, hd[1] = s[i].date;
      if (s[i].ok) hd[3] += paint(s + i, &u, out), ns++;
      for (int k = 0; k < 3; k++) free(s[i].q[k].p);
      free(s[i].gx), free(s[i].gy), free(s[i].L), free(s[i].P);
      free(s[i].tl), free(s[i].tp);
      free(s[i].ig), free(s[i].tn);
    }
    for (int i = 1; i < nt; i++) free(t[i].p);
    free(t);
  }
  flush(hd, out);
  fprintf(stderr, "scenes,%d,bad,%d,requests,%lld,mb,%.1f,seconds,%.1f\n", ns,
          bad, nreq, nbyte / 1e6, now() - t0);
  return !ns;
}
