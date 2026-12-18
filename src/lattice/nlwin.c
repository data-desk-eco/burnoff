#include "s3.h"
#include <zlib.h>

enum { B = 8, HDR = 49152, G = 16 };

typedef struct {
  rd q;
  int W, H, tw, th, e, t0[2], t1[2];
  double ox, oy, px;
  uint32_t *off, *len;
  float *C, *R;
} band;

static int epsg, x0, ytop, w, h;

static int head(band *b) {
  uint8_t *p = b->q.p;
  if (!s3ok(&b->q) || b->q.n < 4096 || memcmp(p, "II*\0", 4)) return 0;
  uint32_t o = u32(p + 4), ne = u16(p + o);
  for (uint8_t *e = p + o + 2; ne--; e += 12) {
    uint32_t tag = u16(e), c = u32(e + 4),
             v = u16(e + 2) == 3 ? u16(e + 8) : u32(e + 8);
    if (tag == 256) b->W = v;
    if (tag == 257) b->H = v;
    if (tag == 322) b->tw = v;
    if (tag == 323) b->th = v;
    if ((tag == 259 && v != 8) || (tag == 317 && v != 1)) return 0;
    if ((tag == 324 || tag == 325) && v + 4 * c > b->q.n) return 0;
    if (tag == 324) b->off = (uint32_t *)(p + v);
    if (tag == 325) b->len = (uint32_t *)(p + v);
    if (tag == 33550) memcpy(&b->px, p + v, 8);
    if (tag == 33922) memcpy(&b->ox, p + v + 24, 8), memcpy(&b->oy, p + v + 32, 8);
    if (tag == 34735)
      for (uint32_t k = 4; k < c; k += 4)
        if (u16(p + v + 2 * k) == 3072) b->e = u16(p + v + 2 * k + 6);
  }
  return b->off && b->len && b->px && b->e && b->tw;
}

static int map(band *b) {
  int gw = w / G + 2, gh = h / G + 2;
  double *n = malloc(gw * gh * 16), m[4] = {1e9, -1e9, 1e9, -1e9};
  for (int i = 0; i < gw * gh; i++) {
    double x = x0 + 10 * (i % gw * G + .5), y = ytop - 10 * (i / gw * G + .5),
           lo, la;
    if (b->e != epsg) lonlat(epsg, x, y, &lo, &la), utm(b->e, lo, la, &x, &y);
    n[2 * i] = (x - b->ox) / b->px - .5, n[2 * i + 1] = (b->oy - y) / b->px - .5;
  }
  b->C = malloc(w * h * sizeof(float)), b->R = malloc(w * h * sizeof(float));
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
  free(n);
  if (m[1] < 0 || m[3] < 0 || m[0] > b->W - 1 || m[2] > b->H - 1) return 0;
  b->t0[1] = MAX(m[0], 0) / b->tw, b->t1[1] = MIN(m[1] + 1, b->W - 1) / b->tw;
  b->t0[0] = MAX(m[2], 0) / b->th, b->t1[0] = MIN(m[3] + 1, b->H - 1) / b->th;
  return 1;
}

static void plan(band *b, rd *t, int *n) {
  int nx = (b->W + b->tw - 1) / b->tw;
  for (int y = b->t0[0]; y <= b->t1[0]; y++) {
    uint32_t *o = b->off + y * nx, *l = b->len + y * nx;
    for (int x = b->t0[1]; x <= b->t1[1]; x++) {
      rd *r = &t[*n - 1];
      if (x > b->t0[1] && o[x] - r->hi < 16384) r->hi = o[x] + l[x];
      else {
        r = &t[(*n)++];
        *r = (rd){.lo = o[x], .hi = o[x] + l[x]};
        strcpy(r->url, b->q.url);
      }
    }
  }
}

static float *paint(band *b, rd **t) {
  int nx = (b->W + b->tw - 1) / b->tw, mw = (b->t1[1] - b->t0[1] + 1) * b->tw,
      mh = (b->t1[0] - b->t0[0] + 1) * b->th, or = b->t0[0] * b->th,
      oc = b->t0[1] * b->tw;
  uint16_t *m = calloc((size_t)mw * mh, 2), *u = malloc(b->tw * b->th * 2);
  float *o = malloc(w * h * sizeof *o);
  for (int y = b->t0[0]; y <= b->t1[0]; y++)
    for (int x = b->t0[1]; x <= b->t1[1]; x++) {
      uint32_t f = b->off[y * nx + x], l = b->len[y * nx + x];
      uLongf ul = b->tw * b->th * 2;
      if (x == b->t0[1] || f >= (*t)->hi || f < (*t)->lo) ++*t;
      if (!s3ok(*t) || f + l > (*t)->lo + (*t)->n ||
          uncompress((void *)u, &ul, (*t)->p + f - (*t)->lo, l))
        continue;
      for (int r = 0; r < b->th; r++)
        memcpy(m + (size_t)((y - b->t0[0]) * b->th + r) * mw +
                   (x - b->t0[1]) * b->tw,
               u + r * b->tw, b->tw * 2);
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
  free(m), free(u);
  return o;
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

static void run(char (*u)[640], int n, void (*f)(int, float *)) {
  for (int i = 0; i < n; i += B) {
    band b[B] = {0};
    rd q[B], *t = malloc(B * 64 * sizeof *t), *p = t;
    int m = MIN(B, n - i), nt = 1, ok[B];
    for (int k = 0; k < m; k++)
      q[k] = (rd){.hi = HDR}, strcpy(q[k].url, u[i + k]);
    s3get(q, m);
    memset(t, 0, sizeof *t);
    for (int k = 0; k < m; k++) {
      b[k].q = q[k];
      if ((ok[k] = head(b + k) && map(b + k))) plan(b + k, t, &nt);
    }
    s3get(t + 1, nt - 1);
    for (int k = 0; k < m; k++) {
      float *o = ok[k] ? paint(b + k, &p) : 0;
      f(i + k, o);
      free(o), free(b[k].C), free(b[k].R), free(q[k].p);
    }
    for (int k = 1; k < nt; k++) free(t[k].p);
    free(t);
  }
}

static double *tm, *S, *Q, *S2;
static float *N, *N2;
static int used;

static void therm(int k, float *o) { tm[k] = o ? median(o, w * h, 7, 0) : NAN; }

static void acc(int k, float *o) {
  static int ok;
  double cover, md = o ? median(o, w * h, 3, &cover) : 0;
  if (k % 2 == 0) used += ok = o && cover > .2;
  if (!ok || !o) return;
  for (int i = 0; i < w * h; i++)
    if (isfinite(o[i])) {
      double v = o[i] - md;
      if (k % 2) S2[i] += v, N2[i]++;
      else S[i] += v, Q[i] += v * v, N[i]++;
    }
}

static void put(const char *d, const char *n, float *x) {
  char f[512];
  snprintf(f, 512, "%s/%s.f32", d, n);
  FILE *o = fopen(f, "wb");
  fwrite(x, 4, w * h, o), fclose(o);
}

static uint16_t *mask;
static int last;
static char (*ids)[128];
static double (*cal)[4];
static const char *keys[] = {"RADIANCE_MULT_BAND_10", "RADIANCE_ADD_BAND_10",
                             "K1_CONSTANT_BAND_10", "K2_CONSTANT_BAND_10"};

static void series(int k, float *o) {
  if (!o) return;
  int j = k / 3, b = k % 3;
  double *c = cal[j];
  const char *src[] = {"ls_night_k","ls_night_swir","ls_night_pan"};
  if (!b) {
    if (!(c[0] > 0 && c[2] > 0 && c[3] > 0 && isfinite(c[1]))) return;
    for (int i = 0; i < w*h; i++)
      if (isfinite(o[i])) o[i] = c[3]/log1p(c[2]/(o[i]*c[0]+c[1]));
  }
  double cover, ref = median(o,w*h,7,&cover);
  double *sum = calloc(last+1,sizeof(double));
  int *n = calloc(last+1,sizeof(int));
  for (int i = 0; i < w*h; i++)
    if (mask[i] && isfinite(o[i])) sum[mask[i]] += o[i], n[mask[i]]++;
  for (int i = 1; i <= last; i++)
    if (n[i]) printf("%d,%.4s-%.2s-%.2s,%s,%.5f,%d,%.5f,%.4f,%s\n",
      i,ids[j]+17,ids[j]+21,ids[j]+23,src[b],sum[i]/n[i],n[i],ref,cover,ids[j]);
  free(sum), free(n);
}

static int history(char *path, char (*u)[640], int n) {
  FILE *f = fopen(path,"rb");
  mask = calloc(w*h,2);
  if (!f || fread(mask,2,w*h,f)!=(size_t)w*h || fgetc(f)!=EOF) return 2;
  fclose(f);
  for (int i = 0; i < w*h; i++) last = MAX(last,mask[i]);
  if (!last || !n) return 2;
  cal = calloc(n,sizeof *cal);
  char (*a)[640] = malloc(3*n*sizeof *a);
  double start = now();
  puts("unit,date,source,value,n,scene_median,coverage,scene");
  int good = 0;
  for (int i = 0; i < n; i += B) {
    rd q[B] = {0};
    int m = MIN(n-i,B);
    for (int j = 0; j < m; j++)
      snprintf(q[j].url,640,"%.600s_MTL.txt",u[i+j]);
    s3get(q,m);
    for (int j = 0; j < m; j++) {
      for (int l = 0; l < 4; l++) {
        char *p = s3ok(q+j) ? strstr((char *)q[j].p,keys[l]) : NULL;
        cal[i+j][l] = NAN;
        if (p) sscanf(p+strlen(keys[l])," = %lf",&cal[i+j][l]);
      }
      good += isfinite(cal[i+j][0]);
      free(q[j].p);
      for (int l = 0; l < 3; l++)
        snprintf(a[3*(i+j)+l],640,"%.600s_B%d.TIF",u[i+j],(int[]){10,6,8}[l]);
    }
  }
  fprintf(stderr,"calibration %d/%d\n",good,n);
  if (!good) return 1;
  run(a,3*n,series);
  fprintf(stderr,"history,%d,requests,%lld,mb,%.1f,seconds,%.1f\n",
          n,nreq,nbyte/1e6,now()-start);
  return ferror(stdout) || good != n;
}

int main(int c, char **v) {
  if (c < 7) return 2;
  epsg = atoi(v[1]), x0 = atoi(v[2]), ytop = atoi(v[3]), w = atoi(v[4]);
  h = atoi(v[5]);
  int n = 0, cap = 4096, m = 0, nk = 0;
  char (*u)[640] = malloc(cap * 640), (*a)[640] = malloc(cap * 640),
       (*p)[640] = malloc(cap * 1280);
  ids = calloc(cap,sizeof *ids);
  double t0 = now(), *s, cut = -1e9;
  float *o = malloc(w * h * 4);
  for (; n < cap && scanf("%127s %600s", ids[n], u[n]) == 2; n++)
    snprintf(a[n], 640, "%s_B10.TIF", u[n]);
  if (c == 8) return history(v[7],u,n);
  tm = malloc(cap * 8), s = malloc(cap * 8);
  S = calloc(w * h, 8), Q = calloc(w * h, 8), S2 = calloc(w * h, 8);
  N = calloc(w * h, 4), N2 = calloc(w * h, 4);
  run(a, n, therm);
  for (int k = 0; k < n; k++)
    if (isfinite(tm[k])) s[m++] = tm[k];
  for (int i = 1; i < m; i++)
    for (int j = i; j && s[j] < s[j - 1]; j--) {
      double z = s[j];
      s[j] = s[j - 1], s[j - 1] = z;
    }
  if (m > 1) {
    double q = .4 * (m - 1);
    cut = s[(int)q] + (q - (int)q) * (s[(int)q + 1] - s[(int)q]);
  }
  for (int k = 0; k < n; k++)
    if (tm[k] > cut)
      snprintf(p[2 * nk], 640, "%s_B8.TIF", u[k]),
      snprintf(p[2 * nk++ + 1], 640, "%s_B6.TIF", u[k]);
  run(p, 2 * nk, acc);
  for (int i = 0; i < w * h; i++) o[i] = N[i] ? S[i] / N[i] : NAN;
  put(v[6], "lights", o), put(v[6], "lights_n", N);
  for (int i = 0; i < w * h; i++) {
    double mu = S[i] / N[i];
    o[i] = N[i] > 1 ? sqrt(fmax(Q[i] / N[i] - mu * mu, 0) / (N[i] - 1)) : NAN;
  }
  put(v[6], "lights_se", o);
  for (int i = 0; i < w * h; i++) o[i] = N2[i] ? S2[i] / N2[i] : NAN;
  put(v[6], "swir_n", o);
  fprintf(stderr, "nl,%d,all,%d,clear,%d,requests,%lld,mb,%.1f,seconds,%.1f\n",
          used, n, nk, nreq, nbyte / 1e6, now() - t0);
}
