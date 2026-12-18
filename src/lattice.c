#include "burnoff.h"
#include "lattice/grid.h"
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <glob.h>
#include <spawn.h>
#include <sys/stat.h>
#include <sys/wait.h>
#ifdef __APPLE__
#include <crt_externs.h>
#define environ (*_NSGetEnviron())
#else
extern char **environ;
#endif

float *dem_read(int epsg, int x0, int ytop, int w, int h, const char **e);
int night_read(const char *dir, const int *g);
duckdb_state dem_register(duckdb_connection con);

static const char *plan =
#include "build.sql.h"
    ;

typedef struct {
  char bin[4096], dir[4096], err[512], env[3][4200], *grid[7], cell[5][16];
  duckdb_connection con;
} view;

static const char *root(void) {
  const char *r = getenv("LATTICE_VIEWS");
  return r && *r ? r : "views";
}

static char *at(view *j, const char *f) {
  static __thread char p[4][4400];
  static __thread int k;
  k = (k + 1) % 4;
  snprintf(p[k], sizeof p[k], "%s/%s", j->dir, f);
  return p[k];
}

static pid_t spawn(view *j, char **argv, const char *in, const char *out,
                   int fd, const char *log) {
  static __thread char *env[4096];
  char tool[4200];
  int n = 0;
  for (int i = 0; i < 3; i++) env[n++] = j->env[i];
  for (char **e = environ; *e && n < 4095; e++) env[n++] = *e;
  env[n] = 0;
  snprintf(tool, sizeof tool, "%s/%s", j->bin, argv[0]);
  posix_spawn_file_actions_t io;
  posix_spawn_file_actions_init(&io);
  if (in) posix_spawn_file_actions_addopen(&io, 0, at(j, in), O_RDONLY, 0);
  if (out)
    posix_spawn_file_actions_addopen(&io, 1, at(j, out),
                                     O_WRONLY | O_CREAT | O_TRUNC, 0644);
  if (fd >= 0) posix_spawn_file_actions_adddup2(&io, fd, in ? 1 : 0);
  posix_spawn_file_actions_addopen(&io, 2, at(j, log),
                                   O_WRONLY | O_CREAT | O_APPEND, 0644);
  pid_t pid;
  if (posix_spawn(&pid, tool, &io, 0, argv, env)) pid = -1;
  posix_spawn_file_actions_destroy(&io);
  return pid;
}

static int done(pid_t pid) {
  int st;
  if (pid < 0) return 0;
  while (waitpid(pid, &st, 0) < 0)
    if (errno != EINTR) return 0;
  return WIFEXITED(st) && !WEXITSTATUS(st);
}

static int tool(view *j, char **argv, const char *in, const char *out,
                const char *log) {
  return done(spawn(j, argv, in, out, -1, log));
}

static long size(view *j, const char *f) {
  struct stat s;
  return stat(at(j, f), &s) ? 0 : s.st_size;
}

static void clear(view *j, const char *pattern) {
  glob_t g;
  if (!glob(at(j, pattern), 0, 0, &g))
    for (size_t i = 0; i < g.gl_pathc; i++) unlink(g.gl_pathv[i]);
  globfree(&g);
}

static int fail(view *j, const char *what) {
  snprintf(j->err, sizeof j->err, "%s failed, see %s", what, j->dir);
  return 0;
}

static int sql(view *j, const char *q, char **text) {
  duckdb_result r;
  int ok = duckdb_query(j->con, q, &r) == DuckDBSuccess;
  if (!ok) snprintf(j->err, sizeof j->err, "%s", duckdb_result_error(&r));
  if (ok && text) *text = duckdb_value_varchar(&r, 0, 0);
  duckdb_destroy_result(&r);
  return ok;
}

static int put(view *j, const char *f, const void *p, size_t n) {
  char tmp[4400];
  snprintf(tmp, sizeof tmp, "%s.tmp", at(j, f));
  FILE *o = fopen(tmp, "wb");
  int ok = o && fwrite(p, 1, n, o) == n;
  if (o) ok &= !fclose(o);
  return ok && !rename(tmp, at(j, f));
}

static int list(view *j, const char *f, const char *q, const char *opt) {
  char c[2048];
  snprintf(c, sizeof c, "COPY (FROM %s) TO '%s' (%s)", q, at(j, f), opt);
  return size(j, f) || sql(j, c, 0);
}

static int lists(view *j, double lon, double lat, int n) {
  char box[64], area[64], q[5][128], **g = j->grid + 1;
  const char *f[] = {"seeds.csv", "points.csv", "s1.tsv", "nl.tsv",
                     "scenes.json"},
             *raw = "FORMAT csv, HEADER false, QUOTE '', DELIMITER '|'";
  snprintf(box, 64, "%.8f, %.8f, %s", lon, lat, g[3]);
  snprintf(area, 64, "'EPSG:%s', %s, %s, %s", g[0], g[1], g[2], g[3]);
  snprintf(q[0], 128, "lattice_seeds(%s)", area);
  snprintf(q[1], 128, "lattice_points(%s)", area);
  snprintf(q[2], 128, "lattice_s1(%s)", box);
  snprintf(q[3], 128, "lattice_nl(%s)", box);
  snprintf(q[4], 128, "lattice_s2(%s, 'EPSG:%s', 8)", box, g[0]);
  for (int i = 0; i < n; i++)
    if (!list(j, f[i], q[i], i < 2 ? "HEADER" : raw)) return 0;
  return 1;
}

static int elevation(view *j) {
  const char *e = NULL;
  int v[5];
  for (int i = 0; i < 5; i++) v[i] = atoi(j->grid[i + 1]);
  float *o = dem_read(v[0], v[1], v[2], v[3], v[4], &e);
  int ok = o && put(j, "hell.f32", o, (size_t)v[3] * v[4] * 4);
  if (!ok) snprintf(j->err, sizeof j->err, "elevation: %s",
                    e ? e : "cannot write hell.f32");
  return free(o), ok;
}

static int radar(view *j) {
  char **g = j->grid + 1, *a[] = {"s1win", g[0], g[1], g[2], g[3], g[4],
      at(j, "hell.f32"), 0}, *b[] = {"s1stat", g[3], g[4], j->dir, 0};
  int p[2];
  if (!size(j, "s1.tsv") || pipe(p)) return 0;
  pid_t pa = spawn(j, a, "s1.tsv", 0, p[1], "s1.log");
  close(p[1]);
  pid_t pb = spawn(j, b, 0, 0, p[0], "s1.log");
  close(p[0]);
  int ok = done(pa) & done(pb);
  clear(j, "*_[0-9]*.f32");
  return ok && size(j, "vv.f32");
}

static int optical(view *j, char *name) {
  char **g = j->grid + 1, *a[] = {"s2cube", name, j->dir, 0},
       *b[] = {"s2stat", g[3], g[4], j->dir, 0};
  int ok = size(j, "scenes.json") && tool(j, a, 0, "s2.out", "s2.log") &&
           tool(j, b, 0, 0, "s2.log");
  clear(j, "*.npy");
  return ok && size(j, "ndvi.f32");
}

static int assemble(view *j, char *name) {
  char q[4600], *t = NULL;
  snprintf(q, sizeof q, "FROM lattice_assemble('%s', '%s/')", name, j->dir);
  int ok = sql(j, q, &t) && t && put(j, "process.geojson", t, strlen(t));
  duckdb_free(t);
  return ok;
}

static int stages(view *j, char *name, double lon, double lat) {
  static const char none[] = "{\"type\":\"FeatureCollection\",\"features\":[]}";
  char *bl[] = {"blocks", name, 0};
  int g[5];
  for (int i = 0; i < 5; i++) g[i] = atoi(j->grid[i + 1]);
  if (!lists(j, lon, lat, 2)) return 0;
  FILE *s = fopen(at(j, "seeds.csv"), "r");
  int seeds = 0;
  for (int c; s && (c = fgetc(s)) != EOF && seeds < 2;) seeds += c == '\n';
  if (s) fclose(s);
  if (seeds < 2)
    return put(j, "plants.geojson", none, sizeof none - 1) &&
           put(j, "process.geojson", none, sizeof none - 1);
  if (!lists(j, lon, lat, 5)) return 0;
  if (!size(j, "hell.f32") && !elevation(j)) return 0;
  if (!size(j, "vv.f32") && !radar(j)) return fail(j, "radar");
  if (!size(j, "lights_n.f32") && size(j, "nl.tsv")) night_read(j->dir, g);
  if (!size(j, "ndvi.f32") && !optical(j, name)) return fail(j, "optical");
  if (!tool(j, bl, 0, 0, "blocks.log")) return fail(j, "blocks");
  return assemble(j, name);
}

static void setup(view *j, char *name) {
  const char *bin = getenv("LATTICE_BIN");
  int v[5];
  Dl_info d;
  dladdr((void *)setup, &d);
  bin = bin && *bin ? bin : 0;
  snprintf(j->bin, sizeof j->bin, "%s", bin ? bin : d.dli_fname);
  char *s = strrchr(j->bin, '/');
  if (!bin) s ? (void)(*s = 0) : (void)strcpy(j->bin, ".");
  snprintf(j->dir, sizeof j->dir, "%s/%s", root(), name);
  sscanf(name, "p%d_%d_%d_%d", v, v + 1, v + 2, v + 3), v[4] = v[3];
  for (int i = 0; i < 5; i++)
    snprintf(j->grid[i + 1] = j->cell[i], 16, "%d", v[i]);
  time_t now = time(0);
  struct tm t = *gmtime(&now);
  snprintf(j->env[0], 4200, "CSV=%s", at(j, "views.csv"));
  snprintf(j->env[1], 4200, "SINCE=%d%02d%02d", t.tm_year + 1899,
           t.tm_mon + 1, t.tm_mday);
  snprintf(j->env[2], 4200, "VIEWS=%s", root());
  mkdir(root(), 0755), mkdir(j->dir, 0755);
}

static int build(duckdb_connection con, char *name, char *line, double lon,
                 double lat, char *err) {
  static pthread_mutex_t one = PTHREAD_MUTEX_INITIALIZER;
  view j = {.con = con};
  setup(&j, name);
  FILE *f = fopen(at(&j, "views.csv"), "w");
  if (!f) return snprintf(err, 512, "cannot write %s", j.dir), 0;
  fprintf(f, "name,crs,x0,ytop,w,h,lon,lat,note\n%s\n", line), fclose(f);
  pthread_mutex_lock(&one);
  int ok = sql(&j, plan, 0) && stages(&j, name, lon, lat);
  pthread_mutex_unlock(&one);
  if (!ok) snprintf(err, 512, "%s", *j.err ? j.err : "lattice build failed");
  return ok;
}

static void cells(duckdb_function_info f, duckdb_data_chunk in,
                  duckdb_vector out) {
  duckdb_connection *link = duckdb_scalar_function_get_extra_info(f);
  char name[90], line[256], err[512];
  duckdb_vector v[3];
  for (int i = 0; i < 3; i++) v[i] = duckdb_data_chunk_get_vector(in, i);
  duckdb_vector a = link ? duckdb_struct_vector_get_child(out, 0) : out,
                why = link ? duckdb_struct_vector_get_child(out, 1) : 0;
  duckdb_vector_ensure_validity_writable(out);
  if (why) duckdb_vector_ensure_validity_writable(why);
  for (idx_t r = 0, n = duckdb_data_chunk_get_size(in); r < n; r++) {
    double p[3];
    int ok = 1;
    for (int i = 0; i < 3; i++)
      ok &= valid(v[i], r), p[i] = ((double *)duckdb_vector_get_data(v[i]))[r];
    if (!ok)
      duckdb_validity_set_row_invalid(duckdb_vector_get_validity(out), r);
    else if (!grid(p[0], p[1], p[2], name, line))
      return duckdb_scalar_function_set_error(
          f, "Invalid lattice point or width (1-16 km)");
    else {
      duckdb_vector_assign_string_element(a, r, name);
      if (why && !build(*link, name, line, p[0], p[1], err))
        duckdb_vector_assign_string_element(why, r, err);
      else if (why)
        duckdb_validity_set_row_invalid(duckdb_vector_get_validity(why), r);
    }
  }
}

static void reads(duckdb_function_info f, duckdb_data_chunk in,
                  duckdb_vector out) {
  duckdb_vector v = duckdb_data_chunk_get_vector(in, 0),
                w = duckdb_data_chunk_get_vector(in, 1);
  duckdb_vector_ensure_validity_writable(out);
  for (idx_t r = 0, n = duckdb_data_chunk_get_size(in); r < n; r++) {
    char *a = valid(v, r) ? str(v, r) : 0, *b = valid(w, r) ? str(w, r) : 0,
         p[4400], *t = 0;
    FILE *o = 0;
    long z = 0;
    if (a && b && *a && *b && !strchr(a, '/') && !strchr(b, '/') &&
        *a != '.' && *b != '.') {
      snprintf(p, sizeof p, "%s/%s/%s", root(), a, b);
      if ((o = fopen(p, "rb")) && !fseek(o, 0, SEEK_END) && (z = ftell(o)) >= 0
          && (t = malloc(z + 1)) && !fseek(o, 0, SEEK_SET) &&
          fread(t, 1, z, o) == (size_t)z)
        duckdb_vector_assign_string_element_len(out, r, t, z);
      else free(t), t = 0;
      if (o) fclose(o);
    }
    if (!t) duckdb_validity_set_row_invalid(duckdb_vector_get_validity(out), r);
    free(t), free(a), free(b);
  }
}

static int add_fn(duckdb_connection con, const char *name, int args,
                  duckdb_type in, duckdb_logical_type out,
                  duckdb_scalar_function_t fn, duckdb_connection *link) {
  duckdb_scalar_function f = duckdb_create_scalar_function();
  duckdb_logical_type t = type(in);
  duckdb_scalar_function_set_name(f, name);
  for (int i = 0; i < args; i++) duckdb_scalar_function_add_parameter(f, t);
  duckdb_scalar_function_set_return_type(f, out);
  duckdb_scalar_function_set_function(f, fn);
  if (link) {
    duckdb_scalar_function_set_volatile(f);
    duckdb_scalar_function_set_extra_info(f, link, 0);
  }
  int ok = duckdb_register_scalar_function(con, f) == DuckDBSuccess;
  duckdb_destroy_scalar_function(&f);
  duckdb_destroy_logical_type(&t), duckdb_destroy_logical_type(&out);
  return ok;
}

duckdb_state lattice_register(duckdb_connection con, duckdb_database db) {
  static duckdb_connection link;
  duckdb_logical_type s[] = {type(DUCKDB_TYPE_VARCHAR),
                             type(DUCKDB_TYPE_VARCHAR)};
  duckdb_logical_type both = duckdb_create_struct_type(
      s, (const char *[]){"view", "error"}, 2);
  duckdb_destroy_logical_type(&s[0]), duckdb_destroy_logical_type(&s[1]);
  int ok = duckdb_connect(db, &link) == DuckDBSuccess &&
           add_fn(con, "lattice_grid", 3, DUCKDB_TYPE_DOUBLE,
                  type(DUCKDB_TYPE_VARCHAR), cells, 0) &&
           add_fn(con, "lattice_build", 3, DUCKDB_TYPE_DOUBLE, both, cells,
                  &link) &&
           add_fn(con, "lattice_read", 2, DUCKDB_TYPE_VARCHAR,
                  type(DUCKDB_TYPE_VARCHAR), reads, &link) &&
           dem_register(con) == DuckDBSuccess;
  return ok ? DuckDBSuccess : DuckDBError;
}
