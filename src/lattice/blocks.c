#define _XOPEN_SOURCE 700
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define MIN(a, b) ((a) < (b) ? (a) : (b))
#define MAX(a, b) ((a) > (b) ? (a) : (b))
#define NEW(type, n) ((type *)calloc((size_t)(n) + 1, sizeof(type)))

enum { SCALE = 4, PLANT = 0, RECT = 2 };

typedef struct {
  int x0, y0, x1, y1, n, angle, grid;
  double cx, cy, strength;
} region;

typedef struct {
  int kind, id, plant, angle, tag;
  double ha;
  char *ring;
} feature;

typedef struct {
  double cos, sin, u0, v0, x0, y0, cell;
} frame;

static struct {
  char name[99], dir[400];
  int crs, cols, rows;
  double x0, y0;
} view;

static int fine_cols, fine_rows;
static feature *features;
static int nfeatures;

static double param(const char *name, double fallback) {
  const char *s = getenv(name);
  return s ? atof(s) : fallback;
}

static float *read_layer(const char *layer) {
  char path[512];
  snprintf(path, sizeof path, "%s/%s.f32", view.dir, layer);
  FILE *f = fopen(path, "rb");
  if (!f) return NULL;
  size_t n = (size_t)view.cols * view.rows;
  float *a = NEW(float, n);
  if (fread(a, 4, n, f) != n) free(a), a = NULL;
  fclose(f);
  return a;
}

static void write_layer(const char *layer, const float *a) {
  char path[512];
  snprintf(path, sizeof path, "%s/%s.f32", view.dir, layer);
  FILE *f = fopen(path, "wb");
  fwrite(a, 4, (size_t)view.cols * view.rows, f);
  fclose(f);
}

static float unit(float x, float lo, float hi) {
  x = (x - lo) / (hi - lo);
  return x < 0 ? 0 : x > 1 ? 1 : x;
}

static float radar_score(float vv, float vh) {
  return fmin(unit(vv, -20, 2), unit(vh, -27, -5));
}

static int compare_floats(const void *a, const void *b) {
  float x = *(const float *)a, y = *(const float *)b;
  return (x > y) - (x < y);
}

static int compare_ints(const void *a, const void *b) {
  return *(const int *)a - *(const int *)b;
}

static int reflect(int i, int n) {
  return i < 0 ? MIN(-i - 1, n - 1) : i >= n ? MAX(2 * n - i - 1, 0) : i;
}

static void blur(float *a, int w, int h, double sigma, int derivative) {
  int r = 4 * sigma + .5, taps = 2 * r + 1;
  float kernel[2][taps], total = 0;
  for (int i = -r; i <= r; i++)
    total += kernel[0][i + r] = exp(-i * i / (2 * sigma * sigma));
  for (int i = -r; i <= r; i++) {
    kernel[0][i + r] /= total;
    kernel[1][i + r] = -i / (sigma * sigma) * kernel[0][i + r];
  }
  float *tmp = NEW(float, (size_t)w * h), *row = NEW(float, w + 2 * r);
  const float *kx = kernel[derivative == 1], *ky = kernel[derivative == 2];
  for (int y = 0; y < h; y++) {
    float *src = a + (size_t)y * w, *dst = tmp + (size_t)y * w;
    for (int x = 0; x < w + 2 * r; x++) row[x] = src[reflect(x - r, w)];
    for (int x = 0; x < w; x++) {
      float v = 0;
      for (int i = 0; i < taps; i++) v += kx[i] * row[x + i];
      dst[x] = v;
    }
  }
  for (int y = 0; y < h; y++) {
    float *dst = a + (size_t)y * w;
    memset(dst, 0, 4 * w);
    for (int i = 0; i < taps; i++) {
      const float *src = tmp + (size_t)reflect(y + i - r, h) * w;
      for (int x = 0; x < w; x++) dst[x] += ky[i] * src[x];
    }
  }
  free(tmp);
  free(row);
}

static void taps4(int i, int n, int cubic, int *at, float *k) {
  double s = (i + .5) / SCALE - .5, f = floor(s), u = s - f;
  for (int j = 0; j < 4; j++) at[j] = MIN(MAX((int)f - 1 + j, 0), n - 1);
  if (cubic) {
    k[0] = (-u * u * u + 2 * u * u - u) / 2;
    k[1] = (3 * u * u * u - 5 * u * u + 2) / 2;
    k[2] = (-3 * u * u * u + 4 * u * u + u) / 2;
    k[3] = (u * u * u - u * u) / 2;
  } else {
    k[0] = k[3] = 0, k[1] = 1 - u, k[2] = u;
  }
}

static float *upsample(const float *a, int cubic) {
  int W = view.cols, H = view.rows, w = fine_cols, h = fine_rows, at[4];
  float *tmp = NEW(float, (size_t)w * H), *out = NEW(float, (size_t)w * h);
  float k[4];
  for (int x = 0; x < w; x++) {
    taps4(x, W, cubic, at, k);
    for (int y = 0; y < H; y++) {
      const float *p = a + y * W;
      tmp[(size_t)y * w + x] =
          k[0] * p[at[0]] + k[1] * p[at[1]] + k[2] * p[at[2]] + k[3] * p[at[3]];
    }
  }
  for (int y = 0; y < h; y++) {
    taps4(y, H, cubic, at, k);
    float *dst = out + (size_t)y * w;
    for (int j = 0; j < 4; j++) {
      const float *src = tmp + (size_t)at[j] * w;
      for (int x = 0; x < w; x++) dst[x] += k[j] * src[x];
    }
  }
  free(tmp);
  return out;
}

static void morph(uint8_t *m, int w, int h, int r, int erode) {
  uint8_t *dist = NEW(uint8_t, (size_t)w * h);
  int half[r + 1];
  for (int i = 0; i <= r; i++) half[i] = sqrt(r * r - i * i);
  for (int y = 0; y < h; y++)
    for (int x = 0; x < w; x++) {
      size_t i = (size_t)y * w + x;
      dist[i] = m[i] != erode ? 0 : y ? MIN(dist[i - w] + 1, r + 1) : r + 1;
    }
  for (int y = h - 2; y >= 0; y--)
    for (int x = 0; x < w; x++) {
      size_t i = (size_t)y * w + x;
      dist[i] = MIN(dist[i], dist[i + w] + 1);
    }
  for (int y = 0; y < h; y++) {
    const uint8_t *d = dist + (size_t)y * w;
    uint8_t *out = m + (size_t)y * w;
    for (int x = 0; x < w; x++) {
      int hit = 0;
      for (int j = MAX(x - r, 0); j <= MIN(x + r, w - 1) && !hit; j++)
        hit = d[j] <= half[abs(j - x)];
      out[x] = hit != erode;
    }
  }
  free(dist);
}

static void dilate(uint8_t *m, int w, int h, int r) { morph(m, w, h, r, 0); }
static void erode(uint8_t *m, int w, int h, int r) { morph(m, w, h, r, 1); }

static void close_mask(uint8_t *m, int w, int h, int r) {
  dilate(m, w, h, r);
  erode(m, w, h, r);
}

static void open_mask(uint8_t *m, int w, int h, int r) {
  erode(m, w, h, r);
  dilate(m, w, h, r);
}

static int label(const uint8_t *m, int *labels, int w, int h, int diagonal) {
  size_t n = (size_t)w * h;
  int count = 0, *stack = NEW(int, n);
  memset(labels, 0, n * sizeof *labels);
  for (size_t i = 0; i < n; i++) {
    if (!m[i] || labels[i]) continue;
    int top = 0;
    stack[top++] = i;
    labels[i] = ++count;
    while (top) {
      int p = stack[--top], x = p % w, y = p / w;
      for (int dy = -1; dy <= 1; dy++)
        for (int dx = -1; dx <= 1; dx++) {
          int X = x + dx, Y = y + dy, q = Y * w + X;
          if ((diagonal || !dx || !dy) && X >= 0 && Y >= 0 && X < w &&
              Y < h && m[q] && !labels[q])
            labels[q] = count, stack[top++] = q;
        }
    }
  }
  free(stack);
  return count;
}

static region *regions(const int *labels, int count) {
  region *r = NEW(region, count);
  for (int i = 0; i < count; i++) r[i].x0 = fine_cols, r[i].y0 = fine_rows;
  for (int y = 0; y < fine_rows; y++)
    for (int x = 0; x < fine_cols; x++) {
      int j = labels[(size_t)y * fine_cols + x];
      if (!j--) continue;
      region *p = r + j;
      p->n++, p->cx += x, p->cy += y;
      p->x0 = MIN(p->x0, x), p->y0 = MIN(p->y0, y);
      p->x1 = MAX(p->x1, x + 1), p->y1 = MAX(p->y1, y + 1);
    }
  for (int i = 0; i < count; i++) r[i].cx /= r[i].n, r[i].cy /= r[i].n;
  return r;
}

static int root(int *parent, int a) {
  while (parent[a] != a) a = parent[a] = parent[parent[a]];
  return a;
}

static void unite(int *parent, int a, int b) {
  a = root(parent, a), b = root(parent, b);
  parent[MAX(a, b)] = MIN(a, b);
}

static int histogram_peak(const double *hist, double *strength) {
  double smooth[90], best = 0, total = 0;
  int at = 0;
  for (int i = 0; i < 90; i++) {
    smooth[i] = 0;
    for (int j = -8; j <= 8; j++)
      smooth[i] += hist[(i + j + 90) % 90] * exp(-j * j / 8.);
  }
  for (int i = 0; i < 90; i++) {
    total += smooth[i];
    if (smooth[i] > best) best = smooth[i], at = i;
  }
  *strength = best / MAX(total / 90, 1e-9);
  return at;
}

static float median(float *a, int n) {
  qsort(a, n, 4, compare_floats);
  return a[n / 2];
}

static double veto_cut(const float *sd, const float *land, double k) {
  int n = view.cols * view.rows, m = 0;
  float *v = NEW(float, n);
  for (int i = 0; i < n; i++)
    if (land[i] && sd[i] == sd[i]) v[m++] = sd[i];
  double cut = m ? k * median(v, m) : 9;
  free(v);
  return cut;
}

static int *lit_regions(float *lights, const float *land, double cut,
                        double sigmas) {
  int n = view.cols * view.rows, W = view.cols, H = view.rows, m = 0;
  for (int i = 0; i < n; i++)
    if (lights[i] != lights[i]) lights[i] = 0;
  blur(lights, W, H, 6, 0);
  float *v = NEW(float, n);
  for (int i = 0; i < n; i++)
    if (land[i]) v[m++] = lights[i];
  double mid = m ? median(v, m) : 0, var = 0;
  for (int i = 0; i < m / 2; i++) var += (v[i] - mid) * (v[i] - mid);
  free(v);
  if (sigmas > 0) cut = mid + sigmas * sqrt(var / MAX(m / 2, 1));
  uint8_t *lit = NEW(uint8_t, n);
  int *labels = NEW(int, n);
  for (int i = 0; i < n; i++) lit[i] = lights[i] > cut && land[i];
  close_mask(lit, W, H, 3);
  int count = label(lit, labels, W, H, 0), *size = NEW(int, count + 1);
  for (int i = 0; i < n; i++) size[labels[i]]++;
  for (int i = 0; i < n; i++)
    if (size[labels[i]] < 300) labels[i] = 0;
  free(lit);
  free(size);
  return labels;
}

static void orientation(float *field, float *score, uint8_t *bin,
                        float *weight, double sigma) {
  int n = view.cols * view.rows, W = view.cols, H = view.rows, missing = 0;
  uint8_t *gap = NEW(uint8_t, n);
  float *dx = NEW(float, n);
  for (int i = 0; i < n; i++) missing += gap[i] = !field || !isfinite(field[i]);
  if (missing) dilate(gap, W, H, ceil(4 * sigma));
  for (int pass = 0; pass < 2; pass++) {
    if ((!pass && !field) || (pass && !missing)) continue;
    float *dy = pass ? score : field;
    for (int i = 0; i < n; i++) dx[i] = dy[i] = isfinite(dy[i]) ? dy[i] : 0;
    blur(dx, W, H, sigma, 1);
    blur(dy, W, H, sigma, 2);
    for (int i = 0; i < n; i++) {
      if (gap[i] != pass) continue;
      double a = fmod(atan2(dy[i], dx[i]) * 180 / M_PI + 360, 90);
      bin[i] = (int)(a + .5) % 90;
      weight[i] = hypot(dx[i], dy[i]);
    }
  }
  free(gap);
  free(dx);
}

static void local_angle(region *p, int id, const int *owner,
                        const uint8_t *bin, const float *weight) {
  int W = view.cols, H = view.rows;
  int x0 = MAX(p->x0 / SCALE - 20, 0), y0 = MAX(p->y0 / SCALE - 20, 0);
  int x1 = MIN(p->x1 / SCALE + 20, W), y1 = MIN(p->y1 / SCALE + 20, H);
  int cw = x1 - x0, ch = y1 - y0;
  short *d = NEW(short, cw * ch);
  double hist[90] = {0};
  for (int y = 0; y < ch; y++)
    for (int x = 0; x < cw; x++) {
      int i = y * cw + x, a = owner[(y + y0) * W + x + x0] == id ? 0 : 999;
      if (x) a = MIN(a, d[i - 1] + 1);
      if (y) a = MIN(a, d[i - cw] + 1);
      d[i] = a;
    }
  for (int y = ch - 1; y >= 0; y--)
    for (int x = cw - 1; x >= 0; x--) {
      int i = y * cw + x, a = d[i];
      if (x < cw - 1) a = MIN(a, d[i + 1] + 1);
      if (y < ch - 1) a = MIN(a, d[i + cw] + 1);
      d[i] = a;
      int j = (y + y0) * W + x + x0;
      if (a <= 15) hist[bin[j]] += weight[j];
    }
  free(d);
  p->angle = histogram_peak(hist, &p->strength);
}

static int pooled_angles(region *rg, int count, int *owner, const int *lit,
                         const uint8_t *bin, const float *weight) {
  int n = view.cols * view.rows, W = view.cols, tail = 0, strong = 0;
  int *queue = NEW(int, n), *parent = NEW(int, count + 1);
  int *first = NEW(int, n + 1);
  uint8_t *dist = NEW(uint8_t, n);
  for (int i = 0; i <= count; i++) parent[i] = i;
  for (int i = 0; i < n; i++) {
    if (!owner[i]) continue;
    queue[tail++] = i;
    if (lit && lit[i]) {
      int *a = first + lit[i];
      if (*a) unite(parent, *a, owner[i]);
      else *a = owner[i];
    }
  }
  for (int p = 0; p < tail; p++) {
    int i = queue[p], x = i % W;
    int next[] = {x ? i - 1 : -1, x + 1 < W ? i + 1 : -1, i - W, i + W};
    for (int j = 0; j < 4; j++) {
      int a = next[j];
      if (a < 0 || a >= n) continue;
      if (!owner[a]) {
        if (dist[i] == 15) continue;
        owner[a] = owner[i], dist[a] = dist[i] + 1, queue[tail++] = a;
      } else if (owner[i] != owner[a] && dist[i] + dist[a] < 30) {
        unite(parent, owner[i], owner[a]);
      }
    }
  }
  double(*hist)[90] = calloc(count + 1, sizeof *hist);
  for (int p = 0; p < tail; p++) {
    int i = queue[p];
    hist[root(parent, owner[i])][bin[i]] += weight[i];
  }
  for (int r = 0; r < count; r++) {
    region *p = rg + r;
    double strength;
    int angle = histogram_peak(hist[root(parent, r + 1)], &strength);
    int local = p->n >= 15 * 1600 && p->strength >= 1.3;
    int delta = abs(p->angle - angle);
    strong += local;
    p->grid = p->angle;
    if (strength >= 1.3 && (!local || MIN(delta, 90 - delta) <= 3))
      p->grid = angle;
  }
  free(hist);
  free(queue);
  free(parent);
  free(first);
  free(dist);
  return strong;
}

static void utm_to_lonlat(double east, double north, double *lon,
                          double *lat) {
  double f = 1 / 298.257223563, n = f / (2 - f);
  double A = 6378137 / (1 + n) * (1 + n * n / 4 + n * n * n * n / 64) * .9996;
  double b[] = {n / 2 - 2 * n * n / 3 + 37 * n * n * n / 96,
                n * n / 48 + n * n * n / 15, 17 * n * n * n / 480};
  double d[] = {2 * n - 2 * n * n / 3 - 2 * n * n * n,
                7 * n * n / 3 - 8 * n * n * n / 5, 56 * n * n * n / 15};
  double x = (north - (view.crs / 100 == 327) * 1e7) / A, y = (east - 5e5) / A;
  double X = x, Y = y;
  for (int j = 0; j < 3; j++) {
    X -= b[j] * sin(2 * (j + 1) * x) * cosh(2 * (j + 1) * y);
    Y -= b[j] * cos(2 * (j + 1) * x) * sinh(2 * (j + 1) * y);
  }
  double c = asin(sin(X) / cosh(Y)), p = c;
  for (int j = 0; j < 3; j++) p += d[j] * sin(2 * (j + 1) * c);
  *lat = p * 180 / M_PI;
  *lon = view.crs % 100 * 6 - 183 + atan2(sinh(Y), cos(X)) * 180 / M_PI;
}

static int largest_rectangle(const uint8_t *cells, int rows, int cols,
                             int *out) {
  int height[cols + 1], stack[2 * cols + 2], best = 0;
  memset(height, 0, sizeof height);
  for (int r = 0; r < rows; r++) {
    int top = 0;
    for (int c = 0; c < cols; c++)
      height[c] = cells[r * cols + c] ? height[c] + 1 : 0;
    for (int c = 0; c <= cols; c++) {
      int cur = c < cols ? height[c] : 0, start = c;
      while (top && stack[2 * top - 1] >= cur) {
        top--;
        int s = stack[2 * top], tall = stack[2 * top + 1];
        int area = tall * (c - s);
        if (area > best)
          best = area, out[0] = r - tall + 1, out[1] = s, out[2] = r + 1,
          out[3] = c;
        start = s;
      }
      stack[2 * top] = start, stack[2 * top + 1] = cur, top++;
    }
  }
  return best;
}

static void put_point(FILE *o, const frame *g, double u, double v, int comma) {
  double a = u + g->u0, b = v + g->v0, lon, lat;
  double x = g->cell * (a * g->cos - b * g->sin) + g->x0;
  double y = g->cell * (a * g->sin + b * g->cos) + g->y0;
  utm_to_lonlat(view.x0 + (x + .5) * 2.5, view.y0 - (y + .5) * 2.5, &lon, &lat);
  fprintf(o, "%s[%.7f,%.7f]", comma ? "," : "", lon, lat);
}

static int cell_on(const uint8_t *m, int nu, int nv, int u, int v) {
  return u >= 0 && v >= 0 && u < nu && v < nv && m[u * nv + v];
}

static char *trace(const uint8_t *m, int nu, int nv, const frame *g) {
  int vw = nv + 1, du[] = {1, 0, -1, 0}, dv[] = {0, 1, 0, -1};
  int nedges = (nu + 1) * vw * 4, nrings = 0, npoints = 0, outer = 0;
  uint8_t *edge = NEW(uint8_t, nedges);
  int *points = NEW(int, nedges + 4), *start = NEW(int, (nu + 1) * vw * 2);
  for (int u = 0; u < nu; u++)
    for (int v = 0; v < nv; v++) {
      if (!m[u * nv + v]) continue;
      if (!cell_on(m, nu, nv, u, v - 1)) edge[(u * vw + v) * 4] = 1;
      if (!cell_on(m, nu, nv, u + 1, v)) edge[((u + 1) * vw + v) * 4 + 1] = 1;
      if (!cell_on(m, nu, nv, u, v + 1))
        edge[((u + 1) * vw + v + 1) * 4 + 2] = 1;
      if (!cell_on(m, nu, nv, u - 1, v)) edge[(u * vw + v + 1) * 4 + 3] = 1;
    }
  for (int e = 0; e < nedges; e++) {
    if (!edge[e]) continue;
    int p = e / 4, d = e % 4;
    double area = 0;
    start[nrings] = npoints;
    for (;;) {
      int q = p + du[d] * vw + dv[d], nd = -1;
      area += (double)(p / vw) * (q % vw) - (double)(q / vw) * (p % vw);
      edge[p * 4 + d] = p * 4 + d == e;
      p = q;
      for (int t = 0; t < 3; t++) {
        int c = (d + 3 + t) % 4;
        if (nd < 0 && edge[p * 4 + c]) nd = c;
      }
      if (nd != d) points[npoints++] = p;
      d = nd;
      if (p * 4 + d == e) break;
    }
    edge[e] = 0;
    if (area > 0) outer = nrings;
    nrings++;
  }
  start[nrings] = npoints;
  char *buf;
  size_t len;
  FILE *o = open_memstream(&buf, &len);
  for (int i = 0; i < nrings; i++) {
    int r = i ? i == outer ? 0 : i : outer, a = start[r], b = start[r + 1];
    fprintf(o, "%s[", i ? "," : "");
    for (int j = b - 1; j >= a; j--)
      put_point(o, g, points[j] / vw, points[j] % vw, j < b - 1);
    put_point(o, g, points[b - 1] / vw, points[b - 1] % vw, 1);
    fputc(']', o);
  }
  fclose(o);
  free(edge);
  free(points);
  free(start);
  return buf;
}

static void add_feature(int kind, int id, int plant, int angle, double ha,
                        int tag, char *ring) {
  features = realloc(features, (nfeatures + 1) * sizeof *features);
  features[nfeatures++] = (feature){kind, id, plant, angle, tag, ha, ring};
}

static void write_rects(const char *path) {
  FILE *f = fopen(path, "w");
  fprintf(f, "{\"type\":\"FeatureCollection\",\"features\":[\n");
  for (int i = 0, n = 0; i < nfeatures; i++) {
    feature *p = features + i;
    if (p->kind != RECT) continue;
    fprintf(f,
            "%s{\"type\":\"Feature\",\"properties\":{\"id\":%d,\"body\":%d,"
            "\"plant\":%d,\"ha\":%.2f},\"geometry\":{\"type\":\"Polygon\","
            "\"coordinates\":[%s]}}\n",
            n++ ? "," : "", p->id, p->tag, p->plant, p->ha, p->ring);
  }
  fprintf(f, "]}\n");
  fclose(f);
}

static void write_plants(const char *path) {
  FILE *f = fopen(path, "w");
  int last = nfeatures - 1;
  while (last >= 0 && features[last].kind == RECT) last--;
  fprintf(f, "{\"type\":\"FeatureCollection\",\"features\":[\n");
  for (int i = 0; i < nfeatures; i++) {
    feature *p = features + i;
    if (p->kind == RECT) continue;
    fprintf(f,
            "{\"type\":\"Feature\",\"properties\":{\"kind\":\"plant\","
            "\"id\":%d,\"plant\":%d,\"ha\":%.2f,\"angle\":%d},\"geometry\":"
            "{\"type\":\"Polygon\",\"coordinates\":[%s]}}%s\n",
            p->id, p->plant, p->ha, (90 - p->angle) % 90, p->ring,
            i < last ? "," : "");
  }
  fprintf(f, "]}\n");
  fclose(f);
}

static struct {
  double lo, hi, ndvi, min_ha, min_score, lit, sigma, veto, fill, yard, hole;
  double cell, gap, lit_sigmas;
  int min_width, min_area, min_group, reach, close, open;
} set;

static void settings(void) {
  set.lo = param("LO", .45), set.hi = param("HI", .8);
  set.ndvi = param("NDVI", .4), set.min_ha = param("AMIN", 1.5);
  set.min_score = param("SMIN", .5), set.lit = param("LIT", .2);
  set.sigma = param("GS", .75), set.veto = param("SDK", 1.45);
  set.fill = param("FR", .5), set.yard = param("YARD", .5);
  set.hole = param("HOLE", .3), set.cell = param("CELL", 50) / 2.5;
  set.gap = param("GAP", 50), set.lit_sigmas = param("LK", 4);
  set.min_width = param("BW", 1), set.min_area = param("BA", 2);
  set.min_group = param("BG", 4), set.reach = param("RE", 10);
  set.close = param("CL", 5), set.open = param("OP", 6);
}

static int find_view(const char *name) {
  const char *csv = getenv("CSV") ? getenv("CSV") : "views.csv";
  FILE *f = fopen(csv, "r");
  char line[999];
  if (!f) return -1;
  view.crs = 0;
  while (fgets(line, sizeof line, f)) {
    if (sscanf(line, "%98[^,],EPSG:%d,%lf,%lf,%d,%d", view.name, &view.crs,
               &view.x0, &view.y0, &view.cols, &view.rows) == 6 &&
        !strcmp(view.name, name))
      break;
    view.crs = 0;
  }
  fclose(f);
  return view.crs;
}

typedef struct {
  int count, *labels;
  double dropped[4];
} areas;

static float *veto_score(const float *vv, const float *vh, const float *sd,
                         const float *land, double cut, float **yard) {
  int n = view.cols * view.rows, W = view.cols, H = view.rows;
  float *score = NEW(float, n), *bright = NEW(float, n);
  float *lvv = read_layer("lvv"), *lvh = read_layer("lvh");
  float *lsd = read_layer("lsd");
  *yard = NEW(float, n);
  for (int i = 0; i < n; i++) {
    float a = radar_score(vv[i], vh[i]);
    score[i] = a == a ? a : 0;
    bright[i] = score[i] > set.hi && land[i];
    (*yard)[i] = bright[i] && sd[i] >= cut;
    score[i] *= sd[i] < cut;
    if (lvv && lvh && lsd && lsd[i] < cut && lvv[i] > vv[i] &&
        lvh[i] > vh[i] && sd[i] >= cut)
      score[i] = radar_score(lvv[i], lvh[i]), (*yard)[i] = 0;
  }
  blur(bright, W, H, 25, 0);
  blur(*yard, W, H, 25, 0);
  for (int i = 0; i < n; i++) (*yard)[i] /= fmax(bright[i], 1e-3);
  free(bright);
  free(lvv);
  free(lvh);
  free(lsd);
  blur(score, W, H, .9, 0);
  return score;
}

static areas process_areas(const float *score, float *ndvi, const float *land,
                           const float *yard) {
  size_t nn = (size_t)fine_cols * fine_rows;
  int w = fine_cols, h = fine_rows, W = view.cols;
  float *fine = upsample(score, 1), *t;
  uint8_t *m = NEW(uint8_t, nn), *core = NEW(uint8_t, nn), *keep;
  int *labels = NEW(int, nn), count;
  blur(ndvi, view.cols, view.rows, 1, 0);
  t = upsample(ndvi, 0);
  for (size_t i = 0; i < nn; i++) m[i] = t[i] <= set.ndvi && fine[i] > set.lo;
  free(t);
  t = upsample(land, 0);
  count = label(m, labels, w, h, 0);
  keep = NEW(uint8_t, count + 1);
  for (size_t i = 0; i < nn; i++)
    if (m[i] && fine[i] > set.hi) keep[labels[i]] = 1;
  for (size_t i = 0; i < nn; i++) {
    m[i] = m[i] && keep[labels[i]] && t[i] > .5;
    core[i] = m[i] && fine[i] > set.hi;
  }
  free(t);
  free(keep);
  if (set.reach) {
    dilate(core, w, h, set.reach);
    for (size_t i = 0; i < nn; i++) m[i] &= core[i];
  }
  close_mask(m, w, h, set.close);
  for (size_t i = 0; i < nn; i++) core[i] = !m[i];
  count = label(core, labels, w, h, 0);
  int *size = NEW(int, count + 1);
  for (size_t i = 0; i < nn; i++) size[labels[i]]++;
  for (size_t i = 0; i < nn; i++)
    if (core[i] && size[labels[i]] < set.hole * 1600) m[i] = 1;
  free(size);
  free(core);
  open_mask(m, w, h, set.open);
  open_mask(m, w, h, 2);
  count = label(m, labels, w, h, 1);

  region *rg = regions(labels, count);
  float *peak = NEW(float, count), *vetoed = NEW(float, count);
  areas a = {0};
  keep = NEW(uint8_t, count + 1);
  for (int y = 0; y < h; y++)
    for (int x = 0; x < w; x++) {
      int j = labels[(size_t)y * w + x];
      if (!j--) continue;
      peak[j] = fmax(peak[j], fine[(size_t)y * w + x]);
      vetoed[j] += yard[(y / SCALE) * W + x / SCALE];
    }
  for (int i = 0; i < count; i++) {
    double ha = rg[i].n / 1600.;
    int why = ha < set.min_ha               ? 1
              : peak[i] < set.min_score     ? 2
              : vetoed[i] > set.yard * rg[i].n ? 3
                                            : 0;
    a.dropped[why] += ha;
    keep[i + 1] = !why;
  }
  free(rg);
  free(peak);
  free(vetoed);
  free(fine);
  float *g = NEW(float, nn);
  for (size_t i = 0; i < nn; i++) g[i] = keep[labels[i]];
  free(keep);
  blur(g, w, h, 2, 0);
  for (size_t i = 0; i < nn; i++) m[i] = g[i] > .5;
  free(g);
  a.count = label(m, labels, w, h, 1);
  a.labels = labels;
  free(m);
  return a;
}

typedef struct {
  int bodies, rects, cuts, nrect;
  double ha;
  int *body_at;
  FILE *grid;
} tally;

typedef struct {
  int x0, y0, cw, ch, nu, nv, u0, v0;
  double cos, sin, du, dv;
  int *count, *inside;
  double *sx, *sy;
} lattice;

static void place_grid(lattice *L, const region *p, const int *labels,
                       int id) {
  int pad = 2 * set.cell, w = fine_cols, h = fine_rows;
  double cell = set.cell, a = p->grid * M_PI / 180;
  L->x0 = MAX(p->x0 - pad, 0), L->y0 = MAX(p->y0 - pad, 0);
  L->cw = MIN(p->x1 + pad, w) - L->x0, L->ch = MIN(p->y1 + pad, h) - L->y0;
  L->cos = cos(a), L->sin = sin(a);
  double cw1 = L->cw - 1, ch1 = L->ch - 1;
  double us[4] = {0, cw1 * L->cos, ch1 * L->sin, cw1 * L->cos + ch1 * L->sin};
  double vs[4] = {0, -cw1 * L->sin, ch1 * L->cos, ch1 * L->cos - cw1 * L->sin};
  double umin = 0, umax = 0, vmin = 0, vmax = 0, best = 1e300;
  for (int i = 0; i < 4; i++) {
    umin = fmin(umin, us[i]), umax = fmax(umax, us[i]);
    vmin = fmin(vmin, vs[i]), vmax = fmax(vmax, vs[i]);
  }
  L->u0 = floor(umin / cell), L->v0 = floor(vmin / cell);
  L->nu = floor(umax / cell) - L->u0 + 2;
  L->nv = floor(vmax / cell) - L->v0 + 2;
  int nc = L->nu * L->nv, best_offset = 0;
  L->count = NEW(int, nc), L->inside = NEW(int, nc);
  L->sx = NEW(double, nc), L->sy = NEW(double, nc);
  for (int o = 0; o <= 16; o++) {
    int offset = o < 16 ? o : best_offset;
    L->du = (offset / 4) / 4., L->dv = (offset % 4) / 4.;
    memset(L->count, 0, nc * sizeof *L->count);
    memset(L->inside, 0, nc * sizeof *L->inside);
    for (int y = 0; y < L->ch; y++)
      for (int x = 0; x < L->cw; x++) {
        int u = (int)floor((x * L->cos + y * L->sin) / cell + L->du) - L->u0;
        int v = (int)floor((y * L->cos - x * L->sin) / cell + L->dv) - L->v0;
        int j = u * L->nv + v;
        L->count[j]++;
        L->inside[j] += labels[(size_t)(y + L->y0) * w + x + L->x0] == id;
        if (o == 16) L->sx[j] += x, L->sy[j] += y;
      }
    double halves = 0;
    for (int j = 0; j < nc; j++)
      if (L->count[j])
        halves += L->inside[j] * (double)(L->count[j] - L->inside[j]) /
                  L->count[j];
    if (o < 16 && halves < best) best = halves, best_offset = o;
  }
}

static int lattice_cell(const lattice *L, int x, int y) {
  int u = (int)floor((x * L->cos + y * L->sin) / set.cell + L->du) - L->u0;
  int v = (int)floor((y * L->cos - x * L->sin) / set.cell + L->dv) - L->v0;
  return u * L->nv + v;
}

static int split_by_lights(const lattice *L, const uint8_t *group_mask,
                           const int *lit, int *piece, int *lit_of, int *cuts) {
  int nu = L->nu, nv = L->nv, nc = nu * nv, npieces = 0, W = view.cols;
  int *group = NEW(int, nc), *next = NEW(int, nc);
  int *seen = NEW(int, view.cols * view.rows + 1);
  int ngroups = label(group_mask, group, nv, nu, 0);
  for (int g = 1; g <= ngroups; g++) {
    int ids[64], nids = 0;
    if (lit) {
      for (int j = 0; j < nc; j++) {
        if (group[j] != g) continue;
        int X = MIN(MAX((int)(L->sx[j] / L->count[j]), 0), L->cw - 1) + L->x0;
        int Y = MIN(MAX((int)(L->sy[j] / L->count[j]), 0), L->ch - 1) + L->y0;
        seen[lit_of[j] = lit[Y / SCALE * W + X / SCALE]]++;
      }
      for (int j = 0; j < nc; j++) {
        if (group[j] != g || !lit_of[j] || seen[lit_of[j]] < 8 || nids >= 64)
          continue;
        int dup = 0;
        for (int k = 0; k < nids; k++) dup |= ids[k] == lit_of[j];
        if (!dup) ids[nids++] = lit_of[j];
      }
      for (int j = 0; j < nc; j++)
        if (group[j] == g) seen[lit_of[j]] = 0;
    }
    if (nids < 2) {
      for (int j = 0; j < nc; j++)
        if (group[j] == g) piece[j] = npieces + 1;
      npieces++;
      continue;
    }
    qsort(ids, nids, sizeof *ids, compare_ints);
    for (int j = 0; j < nc; j++) {
      if (group[j] != g) continue;
      piece[j] = 0;
      for (int k = 0; k < nids; k++)
        if (lit_of[j] == ids[k]) piece[j] = npieces + 1 + k;
    }
    for (int changed = 1; changed;) {
      changed = 0;
      memcpy(next, piece, nc * sizeof *piece);
      for (int u = 0; u < nu; u++)
        for (int v = 0; v < nv; v++) {
          int j = u * nv + v, best = 0;
          if (group[j] != g || piece[j]) continue;
          if (u && group[j - nv] == g) best = MAX(best, piece[j - nv]);
          if (u < nu - 1 && group[j + nv] == g) best = MAX(best, piece[j + nv]);
          if (v && group[j - 1] == g) best = MAX(best, piece[j - 1]);
          if (v < nv - 1 && group[j + 1] == g) best = MAX(best, piece[j + 1]);
          if (best) next[j] = best, changed = 1;
        }
      memcpy(piece, next, nc * sizeof *piece);
    }
    for (int j = 0; j < nc; j++)
      if (group[j] == g && !piece[j]) piece[j] = npieces + 1;
    npieces += nids;
    *cuts += nids - 1;
  }
  free(group);
  free(next);
  free(seen);
  return npieces;
}

static void build_bodies(const region *p, int id, const int *labels,
                         const int *lit, tally *t) {
  lattice L;
  place_grid(&L, p, labels, id);
  int nu = L.nu, nv = L.nv, nc = nu * nv, nrects = 0, box[4];
  double cell = set.cell;
  uint8_t *on = NEW(uint8_t, nc), *free_cell = NEW(uint8_t, nc);
  uint8_t *body = NEW(uint8_t, nc), *one = NEW(uint8_t, nc);
  int *body_id = NEW(int, nc), *piece = NEW(int, nc), *parts = NEW(int, nc);
  int *lit_of = NEW(int, nc), *size, (*rects)[4] = NULL;
  for (int j = 0; j < nc; j++)
    on[j] = L.inside[j] >= set.fill * L.count[j] &&
            L.count[j] > .5 * cell * cell;
  memset(free_cell, 1, nc);
  for (int u = -1; u < nu; u++)
    for (int v = -1; v < nv; v++) {
      if (cell_on(on, nu, nv, u, v) || cell_on(on, nu, nv, u + 1, v) ||
          cell_on(on, nu, nv, u, v + 1) || cell_on(on, nu, nv, u + 1, v + 1))
        continue;
      for (int i = 0; i < 4; i++) {
        int U = u + i / 2, V = v + i % 2;
        if (U >= 0 && V >= 0 && U < nu && V < nv) free_cell[U * nv + V] = 0;
      }
    }
  for (int it = 0; it < 400; it++) {
    if (largest_rectangle(free_cell, nu, nv, box) < 1) break;
    int rows = box[2] - box[0], cols = box[3] - box[1];
    int is_body = MIN(rows, cols) >= set.min_width &&
                  MIN(rows, cols) * MAX(rows, cols) >= set.min_area;
    if (is_body) {
      rects = realloc(rects, (nrects + 1) * sizeof *rects);
      memcpy(rects[nrects++], box, sizeof box);
    }
    t->nrect += is_body;
    for (int u = box[0]; u < box[2]; u++)
      for (int v = box[1]; v < box[3]; v++)
        free_cell[u * nv + v] = 0, body[u * nv + v] = is_body;
  }
  int ngroups = label(body, parts, nv, nu, 0);
  size = NEW(int, ngroups + 1);
  for (int j = 0; j < nc; j++) size[parts[j]]++;
  for (int j = 0; j < nc; j++)
    body[j] = body[j] && size[parts[j]] >= set.min_group;
  free(size);
  int npieces = split_by_lights(&L, body, lit, piece, lit_of, &t->cuts);

  frame g = {L.cos, L.sin, L.u0 - L.du, L.v0 - L.dv, L.x0, L.y0, cell};
  for (int i = 1; i <= npieces; i++) {
    for (int j = 0; j < nc; j++) one[j] = piece[j] == i;
    int n = label(one, parts, nv, nu, 0);
    for (int q = 1; q <= n; q++) {
      int m = 0, tag = 0;
      for (int j = 0; j < nc; j++)
        if ((free_cell[j] = parts[j] == q))
          m++, body_id[j] = t->bodies + 1, tag = tag ? tag : lit_of[j];
      t->bodies++;
      double ha = m * cell * cell / 1600;
      t->ha += ha;
      add_feature(PLANT, t->bodies, t->bodies, p->grid, ha, tag,
                  trace(free_cell, nu, nv, &g));
    }
  }
  for (int i = 0; i < nrects; i++) {
    int *r = rects[i], m = 0, b = 0;
    memset(free_cell, 0, nc);
    for (int u = r[0]; u < r[2]; u++)
      for (int v = r[1]; v < r[3]; v++)
        if (body_id[u * nv + v]) free_cell[u * nv + v] = 1, m++,
                                 b = body_id[u * nv + v];
    if (!m) continue;
    t->rects++;
    add_feature(RECT, t->rects, b, p->grid, m * cell * cell / 1600, b,
                trace(free_cell, nu, nv, &g));
  }
  free(rects);
  double step = 2.5 * cell;
  double east = view.x0 + (L.x0 + .5) * 2.5 +
                step * (g.u0 * L.cos - g.v0 * L.sin);
  double north = view.y0 - (L.y0 + .5) * 2.5 -
                 step * (g.u0 * L.sin + g.v0 * L.cos);
  for (int j = 0; j < nc; j++)
    if (body_id[j])
      fprintf(t->grid, "%d,%d,%d,%.6f,%.6f,%d,%.3f\n", body_id[j], j / nv,
              j % nv, east, north, p->grid, step);
  for (int y = 0; y < L.ch; y++)
    for (int x = 0; x < L.cw; x++) {
      int j = body_id[lattice_cell(&L, x, y)];
      int at = (y + L.y0) / SCALE * view.cols + (x + L.x0) / SCALE;
      if (j) t->body_at[at] = j;
    }
  free(L.count), free(L.inside), free(L.sx), free(L.sy);
  free(on), free(free_cell), free(body), free(one);
  free(body_id), free(piece), free(parts), free(lit_of);
}

static void group_plants(int *body_at, int nbodies) {
  int W = view.cols, H = view.rows, n = W * H, reach = set.gap / 5;
  int *parent = NEW(int, nbodies + 1), *dist = NEW(int, n);
  for (int i = 0; i <= nbodies; i++) parent[i] = i;
  for (int i = 0; i < n; i++) dist[i] = body_at[i] ? 0 : 9999;
  for (int pass = 0; pass < 2; pass++)
    for (int k = 0; k < n; k++) {
      int i = pass ? n - 1 - k : k, x = i % W, y = i / W, s = pass ? -1 : 1;
      for (int q = 0; q < 4; q++) {
        int X = x - s * (q < 3 ? q - 1 : 1), Y = y - s * (q < 3), j = Y * W + X;
        if (X < 0 || X >= W || Y < 0 || Y >= H || !body_at[j]) continue;
        int d = dist[j] + (q == 1 || q == 3 ? 2 : 3);
        if (d < dist[i]) dist[i] = d, body_at[i] = body_at[j];
        if (body_at[i] != body_at[j] && dist[i] + dist[j] + 2 <= reach)
          unite(parent, body_at[i], body_at[j]);
      }
    }
  for (int i = 0; i < nfeatures; i++)
    for (int j = 0; j < i; j++) {
      feature *a = features + i, *b = features + j;
      if (a->kind == PLANT && b->kind == PLANT && a->tag && a->tag == b->tag)
        unite(parent, a->id, b->id);
    }
  for (int i = 0; i < nfeatures; i++)
    features[i].plant = root(parent, features[i].plant);
  free(parent);
  free(dist);
}

int main(int argc, char **argv) {
  clock_t t0 = clock();
  int found = argc < 2 ? -1 : find_view(argv[1]);
  if (found < 0) return fprintf(stderr, "blocks NAME, with views.csv\n"), 1;
  if (!found) return fprintf(stderr, "no view %s\n", argv[1]), 1;
  snprintf(view.dir, sizeof view.dir, "%s/%s",
           getenv("VIEWS") ? getenv("VIEWS") : "views", view.name);
  settings();
  int W = view.cols, H = view.rows, n = W * H;
  fine_cols = SCALE * W, fine_rows = SCALE * H;
  const char *field_layer = getenv("FIELD") ? getenv("FIELD") : "b08";
  float *vv = read_layer("vv"), *vh = read_layer("vh"), *sd = read_layer("sd");
  float *ndvi = read_layer("ndvi"), *water = read_layer("water");
  float *lights = read_layer("lights"), *field = read_layer(field_layer);
  if (!vv || !vh || !sd) return fprintf(stderr, "%s: no radar\n", view.dir), 1;
  if (!ndvi) ndvi = NEW(float, n);
  float *land = NEW(float, n), *yard;
  for (int i = 0; i < n; i++) {
    land[i] = !(water && water[i] > .5);
    ndvi[i] = ndvi[i] == ndvi[i] ? ndvi[i] : 0;
  }
  double cut = veto_cut(sd, land, set.veto);
  float *score = veto_score(vv, vh, sd, land, cut, &yard);
  write_layer("score", score);
  int *lit = lights ? lit_regions(lights, land, set.lit, set.lit_sigmas) : NULL;

  areas a = process_areas(score, ndvi, land, yard);
  free(yard);
  region *rg = regions(a.labels, a.count);
  int *owner = NEW(int, n);
  for (int y = 0; y < H; y++)
    for (int x = 0; x < W; x++) {
      owner[y * W + x] =
          a.labels[(size_t)(SCALE * y + 2) * fine_cols + SCALE * x + 2];
      land[y * W + x] = owner[y * W + x];
    }
  if (getenv("DBG")) write_layer("areas", land);
  uint8_t *bin = NEW(uint8_t, n);
  float *weight = NEW(float, n);
  orientation(field, score, bin, weight, set.sigma);
  for (int r = 0; r < a.count; r++)
    local_angle(rg + r, r + 1, owner, bin, weight);
  int strong = pooled_angles(rg, a.count, owner, lit, bin, weight);
  free(owner);
  free(bin);
  free(weight);

  char path[999];
  snprintf(path, sizeof path, "%s/grid.csv", view.dir);
  tally t = {.body_at = NEW(int, n), .grid = fopen(path, "w")};
  if (!t.grid) return perror(path), 1;
  fprintf(t.grid, "body,u,v,east,north,angle,step\n");
  for (int r = 0; r < a.count; r++) {
    region *p = rg + r;
    if (getenv("DBG"))
      printf("%s,%d,%.0f,%.0f,%.1f,%d,%.2f,%d\n", view.name, r, p->cx, p->cy,
             p->n / 1600., p->angle, p->strength, p->grid);
    build_bodies(p, r + 1, a.labels, lit, &t);
  }
  if (fclose(t.grid)) return 1;
  group_plants(t.body_at, t.bodies);

  snprintf(path, sizeof path, "%s/rects.geojson", view.dir);
  write_rects(path);
  snprintf(path, sizeof path, "%s/plants.geojson", view.dir);
  write_plants(getenv("OUT") ? getenv("OUT") : path);
  fprintf(stderr,
          "%s: areas %d, bodies %d from %d rectangles, %.0f ha, light cuts %d, "
          "strong angles %d, dropped ha small %.0f weak %.0f yard %.0f, "
          "sd cut %.2f, %.1f s\n",
          view.name, a.count, t.bodies, t.nrect, t.ha, t.cuts, strong,
          a.dropped[1], a.dropped[2], a.dropped[3], cut,
          (double)(clock() - t0) / CLOCKS_PER_SEC);
  return 0;
}
