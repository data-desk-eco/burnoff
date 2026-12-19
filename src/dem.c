#include "burnoff.h"
#include "facility/utm.h"
#include <zlib.h>

static uint32_t u16(const uint8_t *p) { return p[0] | p[1] << 8; }
static uint32_t u32(const uint8_t *p) { return u16(p) | u16(p + 2) << 16; }

typedef struct {
  int epsg, x0, ytop, w, h;
  float *o;
} dem;

typedef struct {
  char url[640];
  int lv, wrap, tx, ty;
  uint8_t *use;
  uint32_t W, H, W0, tw, th, nx, ny, *off, *len;
  uint8_t *need;
} cog;

static void at(cog *c, double *lo, double *la, int i, double *x, double *y) {
  if (c->wrap) {
    *x = fmod((lo[i] + 180) * c->W / 360 + c->W, c->W);
    *y = (90 - la[i]) * (c->H - 1) / 180;
    return;
  }
  double f = (double)(c->W0 / c->W), fy = 3600. / c->H;
  *x = (lo[i] - c->tx) * c->W - (f - 1) / (2 * f);
  *y = (c->ty + 1 - la[i]) * c->H - (fy - 1) / (2 * fy);
}

static const char *head(job *j, cog *c, double *lo, double *la, int n) {
  rd *q = got(j, c->url, 0, 65536);
  if (!q) return want(j, c->url, 0, 65536);
  uint8_t *p = q->b.p;
  if (q->b.n < 4096 || memcmp(p, "II*\0", 4)) return "not a tiff";
  uint32_t e = u32(p + 4);
  c->off = c->len = 0;
  for (int l = 0; l <= c->lv && e; l++) {
    if (e + 2 > q->b.n) return "tiff header past its read";
    uint32_t ne = u16(p + e);
    uint8_t *t = p + e + 2;
    if (e + 6 + 12 * ne > q->b.n) return "tiff header past its read";
    for (e = u32(t + 12 * ne); ne--; t += 12) {
      uint32_t tag = u16(t), x = u16(t + 2) == 3 ? u16(t + 8) : u32(t + 8);
      uint8_t *a = u32(t + 4) == 1 ? t + 8 : p + x;
      if (tag == 256) c->W = x;
      if (tag == 257) c->H = x;
      if (tag == 322) c->tw = x;
      if (tag == 323) c->th = x;
      if (tag == 324) c->off = (uint32_t *)a;
      if (tag == 325) c->len = (uint32_t *)a;
    }
    if (!l) c->W0 = c->W;
  }
  if (!c->off || !c->len || !c->tw || !c->th) return "not a tiled tiff";
  c->nx = (c->W + c->tw - 1) / c->tw, c->ny = (c->H + c->th - 1) / c->th;
  if ((uint8_t *)(c->len + c->nx * c->ny) > p + q->b.n ||
      (uint8_t *)(c->off + c->nx * c->ny) > p + q->b.n)
    return "tiff header past its read";
  c->need = mem(c->nx * c->ny);
  for (int i = 0; i < n; i++)
    if (c->use[i]) {
      double x, y;
      at(c, lo, la, i, &x, &y);
      int W = c->W, px = MIN(MAX((int)x, 0), W - 1),
          py = MIN(MAX((int)y, 0), (int)c->H - 2),
          qx = c->wrap ? (px + 1) % W : MIN(px + 1, W - 1);
      for (int k = 0; k < 4; k++)
        c->need[(py + k / 2) / c->th * c->nx + (k % 2 ? qx : px) / c->tw] = 1;
    }
  const char *r = NULL;
  for (uint32_t k = 0; k < c->nx * c->ny; k++)
    if (c->need[k] && !got(j, c->url, c->off[k], c->off[k] + c->len[k]) &&
        want(j, c->url, c->off[k], c->off[k] + c->len[k]) == LACK)
      r = LACK;
  return r;
}

static void paint(job *j, cog *c, double *lo, double *la, int n, float *o) {
  uint32_t W = c->W, H = c->H, tw = c->tw, th = c->th;
  float *z = mem((size_t)W * H * 4);
  uint8_t *u = mem(tw * th * 4);
  for (uint32_t k = 0; k < c->nx * c->ny; k++) {
    uLongf ul = tw * th * 4;
    rd *r = c->need[k] ? got(j, c->url, c->off[k], c->off[k] + c->len[k]) : 0;
    if (!r || uncompress(u, &ul, r->b.p + c->off[k] - r->lo, c->len[k]))
      continue;
    for (uint32_t y = 0; y < th && k / c->nx * th + y < H; y++) {
      uint8_t *a = u + y * tw * 4;
      for (uint32_t i = 1; i < tw * 4; i++) a[i] += a[i - 1];
      for (uint32_t i = 0; i < tw && k % c->nx * tw + i < W; i++) {
        uint32_t x = a[3 * tw + i] | a[2 * tw + i] << 8 | a[tw + i] << 16 |
                     (uint32_t)a[i] << 24;
        memcpy(z + (size_t)(k / c->nx * th + y) * W + k % c->nx * tw + i, &x,
               4);
      }
    }
  }
  for (int i = 0; i < n; i++)
    if (c->use[i]) {
      double x, y;
      at(c, lo, la, i, &x, &y);
      x = MIN(MAX(x, 0), W - (c->wrap ? 1e-9 : 1.001));
      y = MIN(MAX(y, 0), H - 1.001);
      int ix = x, iy = y, jx = c->wrap ? (ix + 1) % W : ix + 1;
      float *a = z + (size_t)iy * W, *b = a + W;
      x -= ix, y -= iy;
      o[i] += (1 - y) * ((1 - x) * a[ix] + x * a[jx]) +
              y * ((1 - x) * b[ix] + x * b[jx]);
    }
}

static void dem_work(row *r, job *j) {
  dem *d = r->data;
  if (r->e) return;
  int n = d->w * d->h, nc = 1;
  const char *base = getenv("DEM"), *geoid = getenv("GEOID");
  double *lo = mem(n * 8), *la = mem(n * 8), b[4] = {1e9, -1e9, 1e9, -1e9};
  for (int i = 0; i < n; i++) {
    lonlat(d->epsg, d->x0 + 10 * (i % d->w + .5),
           d->ytop - 10 * (i / d->w + .5), lo + i, la + i);
    b[0] = MIN(b[0], lo[i]), b[1] = MAX(b[1], lo[i]);
    b[2] = MIN(b[2], la[i]), b[3] = MAX(b[3], la[i]);
  }
  int ny = ceil(b[3]) - floor(b[2]), nx = floor(b[1]) - floor(b[0]) + 1;
  cog *c = mem((nx * ny + 1) * sizeof *c);
  for (int ty = floor(b[2]); ty <= ceil(b[3]) - 1; ty++)
    for (int tx = floor(b[0]); tx <= floor(b[1]); tx++, nc++) {
      char s[64];
      cog *k = c + nc;
      snprintf(s, 64, "Copernicus_DSM_COG_10_%c%02d_00_%c%03d_00_DEM",
               ty < 0 ? 'S' : 'N', abs(ty), tx < 0 ? 'W' : 'E', abs(tx));
      snprintf(k->url, 640, "%s/%s/%s.tif",
               base ? base : "https://copernicus-dem-30m.s3.amazonaws.com", s,
               s);
      k->lv = 1, k->tx = tx, k->ty = ty, k->use = mem(n);
      for (int i = 0; i < n; i++)
        k->use[i] = floor(lo[i]) == tx && ceil(la[i]) - 1 == ty;
    }
  snprintf(c->url, 640, "%s",
           geoid ? geoid : "https://cdn.proj.org/us_nga_egm96_15.tif");
  c->wrap = 1, c->use = mem(n), memset(c->use, 1, n);
  const char **e = mem(nc * sizeof *e);
  for (int lack = 1; lack;) {
    lack = 0;
    for (int k = 0; k < nc; k++)
      if (!e[k] && (e[k] = head(j, c + k, lo, la, n)) == LACK)
        lack = 1, e[k] = NULL;
    if (lack) read_round(j);
  }
  if (e[0]) {
    r->e = "no geoid";
    return;
  }
  d->o = calloc(n, 4);
  for (int k = 1; k <= nc; k++)
    if (!e[k % nc]) paint(j, c + k % nc, lo, la, n, d->o);
}

float *dem_read(int epsg, int x0, int ytop, int w, int h, const char **e) {
  dem d = {epsg, x0, ytop, w, h, NULL};
  row r = {.url = "dem", .data = &d, .work = dem_work};
  run(&r, 1);
  *e = r.e;
  return d.o;
}

static void dem_window(duckdb_function_info f, duckdb_data_chunk in,
                       duckdb_vector out) {
  idx_t n = duckdb_data_chunk_get_size(in);
  row *rs = calloc(n ? n : 1, sizeof *rs);
  dem *ds = calloc(n ? n : 1, sizeof *ds);
  duckdb_vector_ensure_validity_writable(out);
  for (idx_t i = 0; i < n; i++) {
    int k[5], ok = 1;
    for (int c = 0; c < 5; c++) {
      duckdb_vector v = duckdb_data_chunk_get_vector(in, c);
      ok &= valid(v, i), k[c] = ((int32_t *)duckdb_vector_get_data(v))[i];
    }
    ds[i] = (dem){k[0], k[1], k[2], k[3], k[4], NULL};
    rs[i] = (row){.url = ok ? "dem" : NULL, .data = ds + i, .work = dem_work};
    if (ok && (k[3] < 1 || k[4] < 1 || k[3] > 4000 || k[4] > 4000))
      rs[i].e = "width and height must be 1 to 4000";
  }
  run(rs, n);
  for (idx_t i = 0; i < n; i++) {
    if (rs[i].e) duckdb_scalar_function_set_error(f, rs[i].e);
    if (!ds[i].o)
      duckdb_validity_set_row_invalid(duckdb_vector_get_validity(out), i);
    else duckdb_vector_assign_string_element_len(out, i, (char *)ds[i].o,
                                                 (idx_t)ds[i].w * ds[i].h * 4);
    free(ds[i].o);
  }
  free(rs), free(ds);
}

duckdb_state dem_register(duckdb_connection con) {
  duckdb_logical_type t = type(DUCKDB_TYPE_INTEGER),
                      b = type(DUCKDB_TYPE_BLOB);
  duckdb_scalar_function f = duckdb_create_scalar_function();
  duckdb_scalar_function_set_name(f, "dem_window");
  for (int i = 0; i < 5; i++) duckdb_scalar_function_add_parameter(f, t);
  duckdb_scalar_function_set_return_type(f, b);
  duckdb_scalar_function_set_function(f, dem_window);
  duckdb_state ok = duckdb_register_scalar_function(con, f);
  duckdb_destroy_scalar_function(&f);
  duckdb_destroy_logical_type(&t), duckdb_destroy_logical_type(&b);
  return ok;
}
