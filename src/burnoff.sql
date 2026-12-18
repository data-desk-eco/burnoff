-- burnoff's macros, defined on load; spatial must be loaded to use them.

-- every L1C scene over a lon/lat geometry's bounds from t0 to t1 (today) at
-- most max_cloud % cloudy, newest first, with the box to read in the
-- scene's UTM metres: its MGRS 100 km square (west and north edges sx, sy),
-- widened by 2 km and rounded out to the tile's 6.4 km background cells, so
-- no hotspot of a pass is found twice. a pass processed twice is its newest
-- baseline alone (google's mirror can lack a newer processing of one
-- baseline). a date with a TLM, first, teaches the older dates of its tile
-- where their tile-parts are. each search spans the days that should half
-- fill a 1000-scene page; a full page fails the query rather than lose
-- scenes
create or replace macro s2_days(g) as
greatest(1, floor(830 / ((ST_XMax(g) - ST_XMin(g)) * 1.11
                         * cos(radians((ST_YMin(g) + ST_YMax(g)) / 2)) + 2)
                       / ((ST_YMax(g) - ST_YMin(g)) * 1.11 + 2)))::int;

create or replace macro s2_scenes(g, t0, t1 := current_date,
                                  max_cloud := 100, source := 'auto')
as table
select id, datetime, cloud,
       if(coalesce(nullif(source, 'auto'), s2_source()) = 'gcp',
          'https://storage.googleapis.com/gcp-public-data-sentinel-2/tiles/'
          || t[1:2] || '/' || t[3] || '/' || t[4:5] || '/' || safe, b12) b12,
       crs, sx, sy,
       greatest(ST_XMin(x), pb[1] + floor((sx - 2e3 - pb[1]) / 6400) * 6400)
         xmin,
       greatest(ST_YMin(x), pb[4] - ceil((pb[4] - sy + 1.02e5) / 6400) * 6400)
         ymin,
       least(ST_XMax(x), pb[1] + ceil((sx + 1.02e5 - pb[1]) / 6400) * 6400)
         xmax,
       least(ST_YMax(x), pb[4] - floor((pb[4] - sy - 2e3) / 6400) * 6400) ymax
from (
-- eodata's href is L1C/yyyy/mm/dd/<safe>/..., gcp's tiles/zz/b/sq/<safe>/...
select *, round(pb[1], -5) sx, round(pb[4], -5) sy,
       string_split(id, '_')[6][2:] t,
       array_to_string(string_split(b12, '/')[10:], '/') safe
from (
  select f ->> '$.id' id,
         (f ->> '$.properties.datetime')::timestamp datetime,
         (f ->> '$.properties.eo:cloud_cover')::double cloud,
         f ->> '$.assets.B12.href' b12,
         f ->> '$.assets.B12.proj:code' crs,
         (f -> '$.assets.B12.proj:bbox')::double[] pb,
         ST_Extent(ST_Transform(ST_Envelope(g), 'EPSG:4326',
                                f ->> '$.assets.B12.proj:code',
                                always_xy := true)) x
  from (select unnest((j -> '$.features')::json[]) f, j from (
    select s2_get(unnest(list_transform(
      generate_series(t0::date, t1::date, to_days(s2_days(g))),
      lambda m: 'https://stac.dataspace.copernicus.eu/v1/search'
        || '?collections=sentinel-2-l1c&limit=1000'
        || '&bbox=' || ST_XMin(g) || ',' || ST_YMin(g) || ','
        || ST_XMax(g) || ',' || ST_YMax(g)
        || '&datetime=' || strftime(m, '%Y-%m-%d') || 'T00:00:00Z/'
        || strftime(least(m + to_days(s2_days(g) - 1), t1::date),
                    '%Y-%m-%d') || 'T23:59:59Z'
        || if(max_cloud < 100, '&filter-lang=cql2-text&filter=eo%3Acloud_cover'
              || '%3C%3D' || max_cloud, '')
        || '&fields=id,properties.datetime,properties.eo:cloud_cover,'
        || 'assets.B12.href,assets.B12.proj:code,assets.B12.proj:bbox')))::json
      j))
  where if(list_contains(list_transform((j -> '$.links')::json[],
                                        lambda l: l ->> 'rel'), 'next'),
           error('a catalogue search came back full: ask for less'), true)))
where least(xmax, sx + 1e5) > greatest(xmin, sx)
  and least(ymax, sy) > greatest(ymin, sy - 1e5) and cloud <= max_cloud
qualify row_number() over (partition by t, datetime
                           order by id[29:32] desc, id[-15:] desc) = 1
order by datetime desc;

-- the hotspots in a lon/lat geometry from t0 to t1 (today), one row each
create or replace macro s2_hotspots(g, t0, t1 := current_date, max_cloud := 100,
                                  source := 'auto', thresholds := '')
as table
select id scene, datetime, ST_X(p) lon, ST_Y(p) lat, clear, max_b12,
       avg_b12, peak_b11, ratio, peakedness, pixels, radiance, saturated
from (
  select *, ST_Transform(ST_Point(x, y), crs, 'EPSG:4326',
                         always_xy := true) p
  from (select id, datetime, crs, sx, sy, r.clear,
               unnest(r.hotspots, recursive := true)
        from (select *, s2_detect(b12, xmin, ymin, xmax, ymax, thresholds) r
              from s2_scenes(g, t0, t1 := t1, max_cloud := max_cloud,
                             source := source))))
where x >= sx and x < sx + 1e5 and y > sy - 1e5 and y <= sy
  and ST_Intersects(g, p);

-- every SLSTR L1B (RBT) granule over a lon/lat geometry's bounds from t0 to
-- t1 (today), newest first, by night (an ascending pass, about 22:00 local)
-- unless night := false, from eodata alone: dir is the granule's .SEN3. an
-- orbit (platform, cycle, relative orbit) processed twice is its newest
-- baseline's granules alone, which can start at other times (2017's
-- reprocessing cut new frames), and a granule processed twice its newest
-- processing. each search spans the
-- days that should half fill a 1000-granule page; a full page fails the
-- query rather than lose granules
create or replace macro s3_days(g) as
greatest(1, floor(80 / (1 + (ST_XMax(g) - ST_XMin(g))
                            * (ST_YMax(g) - ST_YMin(g)) / 50)))::int;

create or replace macro s3_scenes(g, t0, t1 := current_date, night := true)
as table
select id, datetime, orbit, dir
from (
  select f ->> '$.id' id,
         (f ->> '$.properties.datetime')::timestamp datetime,
         f ->> '$.properties.sat:orbit_state' orbit,
         regexp_replace(f ->> '$.assets.S5_radiance_an.href',
                        '/S5_radiance_an.nc$', '') dir
  from (select unnest((j -> '$.features')::json[]) f, j from (
    select s2_get(unnest(list_transform(
      generate_series(t0::date, t1::date, to_days(s3_days(g))),
      lambda m: 'https://stac.dataspace.copernicus.eu/v1/search'
        || '?collections=sentinel-3-sl-1-rbt-ntc&limit=1000'
        || '&bbox=' || ST_XMin(g) || ',' || ST_YMin(g) || ','
        || ST_XMax(g) || ',' || ST_YMax(g)
        || '&datetime=' || strftime(m, '%Y-%m-%d') || 'T00:00:00Z/'
        || strftime(least(m + to_days(s3_days(g) - 1), t1::date),
                    '%Y-%m-%d') || 'T23:59:59Z'
        || '&fields=id,properties.datetime,properties.sat:orbit_state,'
        || 'assets.S5_radiance_an.href')))::json j))
  where if(list_contains(list_transform((j -> '$.links')::json[],
                                        lambda l: l ->> 'rel'), 'next'),
           error('a catalogue search came back full: ask for less'), true))
where not night or orbit = 'ascending'
qualify id[-3:] = max(id[-3:]) over (partition by id[1:3], id[70:76])
    and row_number() over (partition by id[1:3], id[17:31]
                           order by id[49:63] desc) = 1
order by datetime desc;

-- the night-time hotspots in a lon/lat geometry from t0 to t1 (today), one
-- row each, with the granule's sun and clear share of the box
create or replace macro s3_hotspots(g, t0, t1 := current_date,
                                    thresholds := '')
as table
select id scene, datetime, sza, clear, lon, lat, pixels, s5, s6,
       temperature, rh, confirmed, saturated
from (select id, datetime, r.sza, r.clear, unnest(r.hotspots, recursive := true)
      from (select *, s3_detect(dir, ST_XMin(g), ST_YMin(g), ST_XMax(g),
                                ST_YMax(g), thresholds) r
            from s3_scenes(g, t0, t1 := t1)))
where ST_Intersects(g, ST_Point(lon, lat));

-- caseiro et al.'s flares (essd 2020): the 0.025° cells (by their centres)
-- where hotspots from t0 to t1 reach over t_min K and are confirmed on more
-- than min_passes passes (a platform's orbit). a year's is their test;
-- biomass fires are cooler and seldom last
create or replace macro s3_flares(g, t0, t1 := current_date, t_min := 1500,
                                  min_passes := 5)
as table
select round((floor(lon / .025) + .5) * .025, 4) lon,
       round((floor(lat / .025) + .5) * .025, 4) lat,
       count(distinct scene[1:3] || scene[70:76]) filter (confirmed) passes,
       count(*) hotspots, max(temperature) max_temperature,
       median(rh) median_rh
from s3_hotspots(g, t0, t1 := t1)
group by all
having max_temperature > t_min and passes > min_passes
order by passes desc;

create or replace macro lattice_path(x, y, km) as
coalesce(nullif(getenv('LATTICE_VIEWS'), ''), 'views') || '/'
  || lattice_grid(x, y, km) || '/';

create or replace macro lattice_parts(t) as list_transform(
  (t::json -> 'features')::json[], lambda f: {
    id: f -> 'properties' ->> 'id',
    candidate_id: f -> 'properties' ->> 'candidate_id',
    name: f -> 'properties' ->> 'name', kind: f -> 'properties' ->> 'kind',
    operator: f -> 'properties' ->> 'operator',
    method: f -> 'properties' ->> 'method',
    match_status: f -> 'properties' ->> 'match',
    plant: (f -> 'properties' -> 'plant')::int,
    body: (f -> 'properties' -> 'body')::int,
    unit: (f -> 'properties' -> 'unit')::int,
    angle: (f -> 'properties' -> 'angle')::double,
    hectares: (f -> 'properties' -> 'ha')::double,
    edge: (f -> 'properties' -> 'edge')::boolean,
    distance_m: (f -> 'properties' -> 'distance_m')::double,
    nearby: (f -> 'properties' -> 'nearby')::varchar[],
    sources: (f -> 'properties' -> 'sources')::varchar[],
    overlap_ids: (f -> 'properties' -> 'overlap_ids')::varchar[],
    geometry: ST_GeomFromGeoJSON(f -> 'geometry')});

create or replace macro lattice_process(x, y, km := 8) as table
from (select unnest(lattice_parts(lattice_read(lattice_grid(x, y, km),
                                               'process.geojson')),
                    recursive := true))
order by id;

create or replace macro lattice_plants(x, y, km := 8) as table
select (p ->> 'plant')::int plant, (p ->> 'id')::int body, p ->> 'kind' kind,
       (p ->> 'ha')::double ha, (p ->> 'angle')::double angle,
       ST_GeomFromGeoJSON(f -> 'geometry') geometry
from (select f, f -> 'properties' p
      from (select unnest((lattice_read(lattice_grid(x, y, km),
                                        'plants.geojson')::json
                           -> 'features')::json[]) f));

create or replace macro lattice_log(t, a, b) as
coalesce(nullif(regexp_extract(t, a, 1), ''), regexp_extract(t, b, 1));

create or replace macro lattice_cost(x, y, km := 8) as table
select parse_filename(filename, true) source,
       lattice_log(content, '([0-9]+) requests', 'requests,([0-9]+)')::bigint
         as requests,
       lattice_log(content, '([0-9.]+) MB', 'mb,([0-9.]+)')::double as mb,
       lattice_log(content, '([0-9.]+) s,', 'seconds,([0-9.]+)')::double
         as seconds,
       regexp_extract(content, '^[a-z]*,?([0-9]+)', 1)::bigint scenes
from read_text(lattice_path(x, y, km) || '*.log')
where regexp_matches(filename, '/(s1|nl|s2|night|swir)[.]log$');

create or replace macro lattice_units(x, y, km := 8) as table
select unit, plant, kind, ha, geom geometry
from ST_Read(lattice_path(x, y, km) || 'units.geojson');

create or replace macro lattice_flares(x, y, km := 8) as table
select * exclude (geom), geom geometry
from ST_Read(lattice_path(x, y, km) || 'flares.geojson');

create or replace macro lattice_series(x, y, km := 8) as table
from read_csv(lattice_path(x, y, km) || 'series.csv', header = true,
  columns = {'unit': 'INTEGER', 'date': 'DATE', 'source': 'VARCHAR',
             'value': 'DOUBLE', 'n': 'INTEGER'});

create or replace macro lattice_states(x, y, km := 8) as table
from read_csv(lattice_path(x, y, km) || 'states.csv', header = true,
  columns = {'unit': 'INTEGER', 'from': 'DATE', 'to': 'DATE',
             'state': 'VARCHAR', 'prior_hot': 'INTEGER', 'prior_n': 'INTEGER',
             'hot': 'INTEGER', 'n': 'INTEGER', 'matches': 'INTEGER',
             'windows': 'INTEGER', 'null_rate': 'DOUBLE'});

create or replace macro lattice_tiles(w, s, e, n) as table
select i, j, (j + .5) * dx lon, ((i + .5) * .045)::double lat
from (select unnest(range(floor(s / .045)::int, ceil(n / .045)::int)) i),
     lateral (select .045 / cos(radians((i + .5) * .045)) dx),
     lateral (select unnest(range(floor(w / dx)::int, ceil(e / dx)::int)) j);

create or replace macro facilities(w, s, e, n, km := 8) as table
with t as materialized (
  select *, lattice_build(lon, lat, km) b from lattice_tiles(w, s, e, n)),
p as (
  select b.view, i, j, unnest(lattice_parts(lattice_read(b.view,
                                                       'process.geojson'))) f
  from t where b.error is null or error(b.view || ': ' || b.error))
select view, unnest(f)
from p, lateral (select ST_Centroid(f.geometry) c)
where floor(ST_Y(c) / .045) = i
  and floor(ST_X(c) / (.045 / cos(radians((i + .5) * .045)))) = j
  and ST_Intersects(f.geometry, ST_MakeEnvelope(w, s, e, n))
order by view, f.id;

create or replace macro facility_join(points, polygons, d := 500) as table
with p as (select row_number() over () i_, * from query_table(points)),
m as (
  select i_, arg_min({id: f.id, candidate_id: f.candidate_id, name: f.name,
                      kind: f.kind, distance_m: round(x, 1)}, x) facility
  from p join query_table(polygons) f
    on ST_Intersects(f.geometry, ST_MakeEnvelope(
         p.lon - 1.1 * d / 111320 / cos(radians(p.lat)),
         p.lat - 1.1 * d / 110540,
         p.lon + 1.1 * d / 111320 / cos(radians(p.lat)),
         p.lat + 1.1 * d / 110540)),
  lateral (select 'EPSG:' || (if(p.lat < 0, 32700, 32600)
                              + floor((p.lon + 180) / 6)::int % 60 + 1) z),
  lateral (select ST_Distance(
    ST_Transform(f.geometry, 'EPSG:4326', z, always_xy := true),
    ST_Transform(ST_Point(p.lon, p.lat), 'EPSG:4326', z, always_xy := true)) x)
  where x <= d group by i_)
select p.* exclude (i_), m.facility from p left join m using (i_) order by i_;
