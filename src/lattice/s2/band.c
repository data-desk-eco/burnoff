#define NP 64

typedef struct { long long size, at[256], len[256]; } lay;
typedef struct {
  j2k j;
  lay l, r;
  int ok, sure, round, all;
} band;

static struct { char key[32]; band f; } hc[4096];
static int nh;
static pthread_mutex_t hk = PTHREAD_MUTEX_INITIALIZER;

static void name(const char *url, char *key) {
  const char *f = strrchr(url, '/'), *n = strstr(url, "_MSI");
  f = f ? f + 1 : url, n = n ? strstr(n, "_N") : NULL;
  snprintf(key, 32, "%.6s%.6s%s", f, n ? n : "",
           f + MAX((int)strlen(f) - 12, 0));
}

static band *held(const char *key) {
  for (int i = 0; i < nh; i++)
    if (!strcmp(hc[i].key, key)) return &hc[i].f;
  return NULL;
}

static const char *header(job *io, const char *url, band *f) {
  char key[32];
  band *h;
  if (f->ok) return NULL;
  name(url, key);
  pthread_mutex_lock(&hk);
  if ((h = held(key))) *f = *h;
  pthread_mutex_unlock(&hk);
  if (!h) {
    rd *r = got(io, url, 0, 16384), *z = r && r->b.size < 0
                                       ? got(io, url, 0, -2) : r;
    if (!r) return want(io, url, 0, 16384);
    if (!z) return want(io, url, 0, -2);
    unsigned char *s = memmem(r->b.p, r->b.n, "\xff\x4f\xff\x51", 4);
    const char *e = s ? j2k_main(&f->j, s, r->b.p + r->b.n - s)
                      : "no jpeg 2000 codestream";
    if (e) return e;
    j2k *j = &f->j;
    int ten = j->tw == 1024 && j->cbw == 6 && j->ppx[4] == 8 && j->prec == 15,
        twenty = ((j->tw == 640 && j->cbw == 3) ||
                  (j->tw == 512 && j->cbw == 5)) && j->ppx[4] == 7 &&
                 (j->prec == 15 || j->prec == 8);
    if (j->nc != 1 || j->nl != 4 || j->th != j->tw || j->cbh != j->cbw ||
        j->ppy[4] != j->ppx[4] || !(ten || twenty) || j->mp > NP ||
        j->nt > 256)
      return "unverified codestream shape";
    if (r->b.n < s - r->b.p + f->j.hlen + 2) return "long main header";
    f->l.size = z->b.size, f->ok = 1;
    pthread_mutex_lock(&hk);
    if (!held(key) && nh < 4096) strcpy(hc[nh].key, key), hc[nh++].f = *f;
    pthread_mutex_unlock(&hk);
    f->sure = 1;
  }
  f->r = f->l, memset(f->l.at, 0, sizeof f->l.at);
  return NULL;
}

static const char *scan(job *io, const char *url, band *f) {
  for (rd *r = io->rq; r < io->rq + io->nr; r++) {
    if (r->sc || !(r->ok || r->e == PAST) || strcmp(r->url, url)) continue;
    r->sc = 1;
    if (r->b.size > 0) f->l.size = r->b.size, f->sure = 1;
    if (r->e) return want(io, url, 0, 1);
    for (const unsigned char *p = r->b.p, *z = p + r->b.n;
         (p = memchr(p, 0xff, z - p)) && z - p >= 12; p++) {
      long long at = r->lo + (p - r->b.p), len = u32(p + 6);
      int k = u16(p + 4);
      if (p[1] == 0x90 && u16(p + 2) == 10 && k < f->j.nt && !p[10] &&
          p[11] <= 1 && len >= 14 && at + len <= f->l.size)
        f->l.at[k] = at, f->l.len[k] = len;
    }
  }
  return NULL;
}

static void seek(const band *f, const lay *R, int k, long long *q) {
  const lay *l = &f->l;
  int a = k, b = k, nt = f->j.nt;
  while (--a >= 0 && !l->at[a]);
  while (++b < nt && !l->at[b]);
  int fix = b < nt || f->sure, n = b - a - 1;
  long long A = a < 0 ? 0 : l->at[a] + l->len[a], B = b < nt ? l->at[b]
                                                             : l->size;
  long long c = a < 0 ? 0 : R->at[a + 1], d = b < nt ? R->at[b] : R->size;
  long long p = A + (B - A) * (k - a - 1) / n, L = (B - A) / n, u;
  if ((c || a < 0) && R->at[k] && R->at[k] >= c && R->at[k] < d) {
    double s = fix ? (double)(B - A) / (d - c) : 1;
    p = A + (R->at[k] - c) * s, L = R->len[k] * s;
  }
  u = ((fix ? MIN(p - A, B - p) / 8 : (p - A) / (R == &f->r ? 3 : 6)) +
       (64 << 10)) << f->round;
  q[0] = MAX(p - u, A), q[1] = p + L + L / 4 + u;
  if (fix) q[1] = MIN(q[1], B);
  if (fix && B - A <= 2 << 20) q[0] = A, q[1] = B;
  q[1] = MAX(q[1], q[0] + 1);
}

static const char *parts(job *io, const char *url, band *f,
                         const uint8_t *m, const lay *R, int whole) {
  long long q[512];
  int n = 0, look = 0;
  const char *e = scan(io, url, f);
  if (e) return e;
  for (int k = 0; k < f->j.nt; k++) {
    long long a = f->l.at[k];
    if (!m[k] || (a && got(io, url, a, a + f->l.len[k]))) continue;
    if (a) q[2 * n] = a, q[2 * n++ + 1] = a + f->l.len[k];
    else look = 1, seek(f, R, k, q + 2 * n++);
  }
  if (!n) {
    char key[32];
    band *h;
    name(url, key);
    pthread_mutex_lock(&hk);
    if ((h = held(key))) h->l = f->l;
    pthread_mutex_unlock(&hk);
    return f->all = 1, NULL;
  }
  if (look && f->round++ > 12) return "tile-part not found";
  if (whole && look) n = 1, q[0] = 0, q[1] = -1;
  else n = merge(q, n, io->gap, 0);
  for (int i = 0; i < n && (!e || e == LACK); i++)
    e = want(io, url, q[2 * i], q[2 * i + 1]);
  return e;
}

static const char *dec(job *io, const char *url, const band *f, int k,
                       const int *v, uint16_t *o, int os) {
  long long a = f->l.at[k], n = f->l.len[k];
  rd *r = got(io, url, a, a + n);
  const uint8_t *s = r->b.p + (a - r->lo), *pk[NP];
  uint32_t off[NP], pn[NP];
  size_t len;
  int t, c = j2k_need(&f->j, k, 0, 0, 0, 0, NULL);
  const char *e = j2k_part(&f->j, s, n, &t, &len, off, pn);
  if (e) return e;
  if (t != k || (long long)len != n || off[c - 1] + pn[c - 1] != len)
    return "malformed tile-part";
  for (int i = 0; i < c; i++) pk[i] = s + off[i];
  return j2k_tile(&f->j, k, pk, pn, v[0], v[1], v[2], v[3], 1, o, os, 0);
}
