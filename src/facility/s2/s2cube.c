#include "host.c"
#include "j2k.c"
#include "band.c"
#include <sys/stat.h>

#define FD(a, r) ((a) / (r) - ((a) % (r) < 0))

typedef struct { int x, y, off; char d[11], *u[11]; } part;
typedef struct { part *p; int n; } scene;

static const char *K[] = {"B02_10m", "B03_10m", "B04_10m", "B08_10m",
  "B05_20m", "B06_20m", "B07_20m", "B8A_20m", "B11_20m", "B12_20m",
  "SCL_20m"};
static scene *S;
static int T, X, Y, W, H, at, fail;
static size_t N1, N2;
static uint16_t *C1, *C2;
static uint8_t *CS, *CD, *pick;
static double t0;
static pthread_mutex_t pm = PTHREAD_MUTEX_INITIALIZER;

static uint8_t *mask;
static size_t count;
static int out;

static int compare(const void *a,const void *b) {
  float x=*(const float *)a,y=*(const float *)b;
  return (x>y)-(x<y);
}

static const char *save(int i,uint16_t *c,uint8_t *s) {
  float *x=mem(N2*sizeof *x),*v=mem(N2*sizeof *v);
  int16_t *r=mem(count*sizeof *r);
  size_t n=0,k=0;
  for (size_t j=0;j<N2;j++) {
    int a=c[4*N2+j],b=c[5*N2+j];
    x[j]=NAN;
    if (a && b && ((s[j] && s[j]!=3 && s[j]<8) || s[j]==11))
      v[n++]=x[j]=logf((float)b/a);
  }
  float m=NAN;
  if (n>=.7*N2) {
    qsort(v,n,sizeof *v,compare);
    m=(v[n/2]+v[(n-1)/2])*.5f;
  }
  for (size_t j=0;j<N2;j++) if (mask[j]) {
    float a=x[j]-m;
    r[k++]=isfinite(a)?lrintf(fminf(32767,fmaxf(-32767,1e4f*a))):-32768;
  }
  return pwrite(out,r,2*count,i*2*count)==(ssize_t)(2*count)?NULL:"write failed";
}

static int win(const part *p, const band *f, int b, int *v) {
  int r = b < 4 ? 10 : 20, c = FD(X - p->x, r), l = FD(p->y - Y, r);
  v[0] = MAX(c, 0), v[1] = MAX(l, 0), v[2] = MIN(c + 10 * W / r, f->j.w);
  v[3] = MIN(l + 10 * H / r, f->j.h), v[4] = c, v[5] = l;
  return v[0] < v[2] && v[1] < v[3];
}

#define TILES(f, v, k)                                              \
  for (int y_ = v[1] / f->j.th; y_ <= (v[3] - 1) / f->j.th; y_++)   \
    for (int k = y_ * f->j.nx + v[0] / f->j.tw;                     \
         k <= y_ * f->j.nx + (v[2] - 1) / f->j.tw; k++)

static const char *get(job *io, const part *p, band *g, uint16_t *o) {
  const char *e = NULL, *x;
  int v[6];
  for (int b = mask ? 8 : 0; b < 11; b++) {
    band *f = g + b, *s = g + (mask ? 8 : b < 4 ? 0 : 4);
    uint8_t m[256] = {0};
    if (!(x = header(io, p->u[b], f)) && win(p, f, b, v)) {
      TILES(f, v, k) m[k] = 1;
      x = b < 10 && s != f && !s->all ? LACK
        : parts(io, p->u[b], f, m, b < 10 && s != f ? &s->l : &f->r, b > 9);
    }
    if (x && (!e || e == LACK)) e = x;
  }
  for (int b = 0; b < 11 && !e; b++, o += b > 4 ? N2 : N1)
    if ((!mask || b >= 8) && win(p, g + b, b, v))
      TILES((g + b), v, k) {
        int w = 10 * W / (b < 4 ? 10 : 20);
        x = dec(io, p->u[b], g + b, k, v,
                o + (size_t)(v[1] - v[5]) * w + v[0] - v[4], w);
        if (x) return x;
      }
  return e;
}

static const char *date(job *io, int i) {
  uint16_t *c1 = mask ? NULL : C1 + i * 4 * N1, *c2 = mask ? NULL : C2 + i * 6 * N2;
  uint8_t *cs = mask ? NULL : CS + i * N2;
  if (mask) c1=mem(8*N1),c2=mem(12*N2),cs=mem(N2);
  memset(c1, 0, 8 * N1), memset(c2, 0, 12 * N2), memset(cs, 0, N2);
  for (part *p = S[i].p; p < S[i].p + S[i].n; p++) {
    band *g = mem(11 * sizeof *g);
    uint16_t *o = mem(8 * N1 + 14 * N2), *q = o + 4 * N1;
    const char *e;
    while ((e = get(io, p, g, o)) == LACK) read_round(io);
    if (e) return e;
    for (size_t j = 0; j < 4 * N1; j++)
      if (!c1[j] && o[j]) c1[j] = MAX(o[j] - p->off, 1);
    for (size_t j = 0; j < 6 * N2; j++)
      if (!c2[j] && q[j]) c2[j] = MAX(q[j] - p->off, 1);
    for (size_t j = 0; j < N2; j++)
      if (!cs[j]) cs[j] = q[6 * N2 + j];
    for (rd *r = io->rq; r < io->rq + io->nr; r++) unmem(r->b.p);
    unmem(o), io->nr = 0;
  }
  return mask ? save(i,c2,cs) : NULL;
}

static void *work(void *u) {
  ctx x;
  const char *g = getenv("GAP");
  open_(&x);
  for (int i; (i = __atomic_fetch_add(&at, 1, __ATOMIC_RELAXED)) < T;) {
    job io = {.gap = g ? atoll(g) : 4 << 20, .connection = &x};
    const char *e = CD[i] || (pick && !pick[i]) ? FIN : date(&io, i);
    if (e && e != FIN && mask) {
      int16_t *r=mem(count*sizeof *r);
      for (size_t j=0;j<count;j++) r[j]=-32768;
      if (pwrite(out,r,2*count,i*2*count)!=(ssize_t)(2*count)) exit(1);
    }
    if (e != FIN) {
      pthread_mutex_lock(&pm);
      CD[i] = !e, fail += !!e;
      printf("%d %d %s%s%s\n", i, T, S[i].p->d, e ? " " : "", e ? e : "");
      fflush(stdout);
      pthread_mutex_unlock(&pm);
    }
    let();
  }
  return NULL;
}

static void *cube(const char *dir, const char *f, const char *t, int d,
                  size_t n) {
  char p[4096], s[64], a[118], h[128] = "\x93NUMPY\1\0v";
  struct stat st;
  int fd = (snprintf(p, sizeof p, "%s/%s.npy", dir, f),
            open(p, O_RDWR | O_CREAT, 0644));
  void *m;
  n = 128 + n * T;
  snprintf(s, sizeof s, d ? d > 1 ? "%d, %d, %d, %d" : "%d, %d, %d" : "%d,",
           T, d > 1 ? d : H / 2, d > 1 ? H / (d > 4 ? 2 : 1) : W / 2,
           W / (d > 4 ? 2 : 1));
  memset(h + 10, ' ', 117), h[127] = '\n';
  memcpy(h + 10, a, snprintf(a, sizeof a, "{'descr': '%s', 'fortran_order': "
                             "False, 'shape': (%s), }", t, s));
  if (fd < 0 || fstat(fd, &st) || (st.st_size && st.st_size != (off_t)n) ||
      (!st.st_size && (write(fd, h, 128) != 128 || ftruncate(fd, n))) ||
      (m = mmap(NULL, n, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0)) ==
      MAP_FAILED)
    perror(p), exit(1);
  return (char *)m + 128;
}

static char *slurp(const char *p) {
  FILE *f = fopen(p, "rb");
  long n = f && !fseek(f, 0, SEEK_END) ? ftell(f) : -1;
  char *s = n < 0 ? NULL : calloc(n + 1, 1);
  if (!s || (rewind(f), fread(s, 1, n, f) != (size_t)n)) perror(p), exit(1);
  return fclose(f), s;
}

int main(int argc, char **argv) {
  char dir[4096], p[4200], key[16], *s, *c, *q;
  const char *th = getenv("THREADS");
  int nt = th ? atoi(th) : sysconf(_SC_NPROCESSORS_ONLN), n;
  pthread_t t[64];
  if (argc < 2) return fprintf(stderr, "s2cube AREA [DIR [DATE...]]\n"), 2;
  snprintf(dir, sizeof dir, argc > 2 ? "%s" : "area/%s",
           argv[argc > 2 ? 2 : 1]);
  snprintf(p, sizeof p, "\n%s,", argv[1]);
  if (!(c = strstr(slurp(getenv("CSV") ? getenv("CSV") : "areas.csv"), p)) ||
      sscanf(c + strlen(p), "%*[^,],%d,%d,%d,%d", &X, &Y, &W, &H) != 4)
    return fprintf(stderr, "no area %s\n", argv[1]), 1;
  snprintf(p, sizeof p, "%s/scenes.json", dir);
  for (c = s = slurp(p); (c = strstr(c, "\"parts\": [")); T++) {
    scene *e = (S = realloc(S, (T + 1) * sizeof *S)) + T;
    *e = (scene){0};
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
  N1 = (size_t)W * H, N2 = (size_t)(W / 2) * (H / 2);
  if (!T || W%2 || H%2) return 2;
  if (getenv("SWIR")) {
    snprintf(p,sizeof p,"%s/pixels.u8",dir);
    FILE *f=fopen(p,"rb");
    mask=calloc(N2,1);
    if (!f || fread(mask,1,N2,f)!=N2 || fgetc(f)!=EOF) return 2;
    fclose(f);
    for (size_t j=0;j<N2;j++) count+=!!mask[j];
    snprintf(p,sizeof p,"%s/swir.i16",dir);
    if (!count || argc>3 || (out=open(p,O_WRONLY|O_CREAT|O_TRUNC,0644))<0)
      return 2;
    CD=calloc(T,1);
  } else {
    C1 = cube(dir, "b10", "<u2", 4, 8 * N1);
    C2 = cube(dir, "b20", "<u2", 6, 12 * N2);
    CS = cube(dir, "scl", "|u1", 1, N2), CD = cube(dir, "done", "|b1", 0, 1);
  }
  if (argc > 3) pick = calloc(T, 1);
  for (int i = 3; i < argc; i++)
    if (atoi(argv[i]) < T) pick[atoi(argv[i])] = 1;
  curl_global_init(CURL_GLOBAL_DEFAULT);
  t0 = now(), nt = MAX(1, MIN(nt, 64));
  for (int i = 0; i < nt; i++) pthread_create(t + i, NULL, work, NULL);
  for (int i = 0; i < nt; i++) pthread_join(t[i], NULL);
  for (n = 0, nt = 0; nt < T; nt++) n += CD[nt];
  fprintf(stderr, "%d of %d dates, %d failed, %lld requests, %.1f MB, "
          "%.1f s, %.1f cpu s\n", n, T, fail, nreq, nbyte / 1e6, now() - t0,
          (double)clock() / CLOCKS_PER_SEC);
  return !!fail;
}
