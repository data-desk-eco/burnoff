# DuckDB's stable C API (1.2+), libcurl and zlib. The detectors compile
# separately, each with what it alone reads through: S2 the JPEG 2000
# decoder (src/j2k.c) and band files (src/band.c), S3 HDF5 (src/h5.c).
# The facility build (src/facility.c) starts the tools in src/facility/,
# built beside the extension.
PKGS = libcurl
CFLAGS ?= -O2 -Wall -Wextra -Wno-unused-parameter
CFLAGS += $(shell pkg-config --cflags $(PKGS))
LDLIBS = $(shell pkg-config --libs $(PKGS)) -lz -lpthread -lm
SRC = src/burnoff.c src/mem.c src/s2.c src/s3.c src/facility.c src/dem.c \
      src/night.c src/optical.c src/radar.c
PLATFORM ?= $(shell uname -sm | awk '{ \
	os = $$1 == "Darwin" ? "osx" : tolower($$1); \
	arch = $$2 ~ /^(x86_64|amd64)$$/ ? "amd64" : "arm64"; \
	print os "_" arch }')
VERSION ?= $(shell git describe --tags --always 2>/dev/null || echo dev)
E = ext/burnoff.duckdb_extension
HOST = src/burnoff.h src/burnoff.c src/mem.c
S2 = $(HOST) src/s2.c src/band.c src/j2k.c
S3 = $(HOST) src/s3.c src/h5.c
L = src/facility.c src/dem.c src/night.c src/optical.c src/radar.c \
    src/facility/grid.h \
    src/facility/utm.h src/facility/s2/j2k.c src/facility/s2/band.c
T = $(patsubst %,ext/%,blocks nlwin s2cube)

all: $(E) $(T)

# the shared library plus duckdb's metadata footer: a wasm-style custom
# section header, eight 32-byte fields (last first) and 256 bytes left for a
# signature. it is renamed into place, as a duckdb running the last one (the
# etl's fetch, a unit) would fault on it rewritten
$(E): $(S2) $(S3) $(L) src/duckdb.h src/duckdb_extension.h ext/burnoff.sql.h \
     ext/build.sql.h
	$(CC) $(CFLAGS) -Iext -shared -fPIC -fvisibility=hidden $(SRC) $(LDLIBS) \
	  -o ext/burnoff.so
	{ cat ext/burnoff.so; printf '\000\223\004\020duckdb_signature\200\004'; \
	  for f in "" "" "" C_STRUCT $(VERSION) v1.2.0 $(PLATFORM) 4; do \
	    printf '%s' "$$f"; head -c $$((32 - $${#f})) /dev/zero; done; \
	  head -c 256 /dev/zero; } > $@+
	rm ext/burnoff.so && mv $@+ $@

# the macros, run on load, and the facility build plan: each line a c string
ext/%.sql.h: src/%.sql
	@mkdir -p ext
	sed 's/\\/\\\\/g; s/"/\\"/g; s/.*/"&\\n"/' $< > $@

ext/%: src/facility/%.c src/facility/s3.h src/facility/utm.h
	@mkdir -p ext
	$(CC) $(CFLAGS) -std=c11 $< -o $@ $(LDLIBS)
ext/s2cube: src/facility/s2/s2cube.c $(wildcard src/facility/s2/*.c)
	@mkdir -p ext
	$(CC) $(CFLAGS) -std=gnu11 -O3 -w $< -o $@ $(LDLIBS)

# loads, defines its macros and gives a failed row its error, offline; and
# a day granule is read not at all; and a granule's boxes in one chunk
# each get their own answer
test: $(E)
	duckdb -unsigned -c "install spatial; load spatial; \
	  load '$(CURDIR)/$(E)'; select \
	  coalesce(s2_detect('file:///none', 0, 0, 1, 1).error, error('no error')), \
	  if((select count(s2_detect(d, 0, 0, 1, 1).error) from (values (null)) \
	    t(d)) = 0, 'null', error('a null row has an error')), \
	  coalesce(s3_detect('file:///none', 0, 0, 1, 1).error, error('no error')), \
	  if(s3_detect('file:///S3A_SL_1_RBT____20250115T090000_x.SEN3', 0, 0, \
	    1, 1).error is null, 'day', error('read by day'))"
	duckdb -unsigned -c "install spatial; load spatial; load '$(CURDIR)/$(E)'; \
	  select if(count(r.error) = 3 and count(r.sza) = 3 and count(*) = 4, \
	    'one granule, three boxes, and a null row null field by field', \
	    error('boxes of a granule')) from (select s3_detect(d, 0, 0, 1, 1) r \
	    from (values ('file:///S3A_SL_1_RBT____20250115T210000_x.SEN3'), \
	    ('file:///S3A_SL_1_RBT____20250115T210000_x.SEN3'), (null), \
	    ('file:///S3A_SL_1_RBT____20250115T210000_x.SEN3')) t(d))"
	duckdb -unsigned -c "load spatial; load '$(CURDIR)/$(E)'; select \
	  if(s2_detect('file:///none', 0, 0, 1, 1, 'b12_min=oops').error \
	    = 'invalid threshold value', 'numeric thresholds', error('bad number')), \
	  if(s3_detect('file:///none', 0, 0, 1, 1, 'exact=2').error \
	    = 'exact must be 0 or 1', 'threshold bounds', error('bad flag'))"
	d=$$(mktemp -d) && v=p32640_745660_2509340_400 && mkdir $$d/$$v && \
	printf '{"features":[{"properties":{"id":"%s/1/1","ha":1.2},%s}]}' $$v \
	  '"geometry":{"type":"Polygon","coordinates":[[[59.41,22.655],[59.411,'\
	'22.655],[59.411,22.656],[59.41,22.656],[59.41,22.655]]]}' \
	  > $$d/$$v/process.geojson && FACILITY_VIEWS=$$d duckdb -unsigned -c \
	  "load spatial; load '$(CURDIR)/$(E)'; \
	  create table f as from facility_process(59.41, 22.655, 4); \
	  create table p as from (values (59.4105, 22.6555), (59.4105, 22.6585), \
	    (59.43, 22.66)) t(lon, lat); select \
	  if(facility_grid(59.41, 22.655, 4) = '$$v' and facility_grid(null, 0, 4) \
	    is null and facility_read('..', 'x') is null, 'views', error('grid')), \
	  if((select count(*) from facility_tiles(18, 34, 18.1, 34.05)) = 6, \
	    'tiles', error('tiles')), \
	  if((select list(facility.distance_m) from facility_join('p', 'f')) \
	    = [0, 276.9, null] and (select hectares from f) = 1.2, \
	    'nearest facility', error('facility_join'))"; s=$$?; rm -r $$d; exit $$s

# into ~/.duckdb/extensions, so `load burnoff` works from any directory
install: $(E) $(T)
	duckdb -unsigned -c "force install '$(CURDIR)/$(E)'"
	cp $(T) "$$(dirname "$$(duckdb -noheader -list -c "select install_path \
	  from duckdb_extensions() where extension_name = 'burnoff'")")"

# what the service runs from this checkout (data-desk's burnoff.service, at
# each start): the extension; the detectors' digests, which mark what made
# a cell (schema.sql's v): s2's of its sources, s3's of its own; bulk.sh's
# seeds and facilities.sh's views; and the box's duckdb, which must be 2.0,
# for quack, with the extensions server.sql loads. a second run builds
# nothing
serve: $(E) $(T) ext/env ext/seeds.txt ext/facilities.txt
	@[ "$$(duckdb --version | cut -d' ' -f1)" = v2.0.0 ] || \
	  { echo "burnoff serves on duckdb v2.0.0, not $$(duckdb --version)"; \
	    exit 1; } >&2
	@duckdb -c "INSTALL spatial; INSTALL h3 FROM community; INSTALL quack"

ext/env: $(S2) $(S3)
	@mkdir -p ext
	printf 'V=%s\nV3=%s\n' $$(cat $(S2) | sha1sum | cut -c1-12) \
	  $$(cat $(S3) | sha1sum | cut -c1-12) > $@

ext/seeds.txt: serve/seeds.sql
	@mkdir -p ext
	duckdb < $< > $@

ext/facilities.txt: serve/facility-seeds.sql serve/areas.csv
	@mkdir -p ext
	cd serve && duckdb < facility-seeds.sql > ../$@

clean:
	rm -rf ext

.PHONY: test install serve clean
.DELETE_ON_ERROR:
