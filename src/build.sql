INSTALL httpfs; LOAD httpfs; INSTALL spatial; LOAD spatial;
SET TimeZone = 'UTC';
CREATE OR REPLACE TEMP MACRO facility_box(lon, lat, w, k) AS printf(
  '%f,%f,%f,%f',
  lon - w * k / 111320 / cos(radians(lat)), lat - w * k / 111320,
  lon + w * k / 111320 / cos(radians(lat)), lat + w * k / 111320);
CREATE OR REPLACE TEMP MACRO facility_stac(c, box, y0, y1, fields) AS TABLE
  SELECT unnest(features) f FROM read_json(list_transform(range(y0, y1 + 1),
    lambda y: 'https://stac.dataspace.copernicus.eu/v1/search?collections=' || c
      || '&bbox=' || box || '&datetime=' || y || '-01-01T00:00:00Z/' || y
      || '-12-31T23:59:59Z&limit=1000&fields=' || fields),
    union_by_name := true, maximum_object_size := 33554432);

CREATE OR REPLACE TEMP MACRO facility_s1(lon, lat, w) AS TABLE
  WITH s AS (
    SELECT DISTINCT p['sat:relative_orbit'] o, p.datetime t,
      strftime(p.datetime, '%Y%m%d') d, a.vv.href vv, a.vh.href vh,
      a['schema-calibration-vv'].href cal
    FROM (SELECT f.id, f.properties p, f.assets a FROM facility_stac(
      'sentinel-1-grd', facility_box(lon, lat, w, 5), year(current_date) - 3,
      year(current_date),
      'id,properties.sat:relative_orbit,properties.datetime,assets.vv.href,'
      || 'assets.vh.href,assets.schema-calibration-vv.href'))
    WHERE regexp_matches(id, 'IW_GRDH_1SDV.*_COG')
      AND p.datetime::DATE >= current_date - INTERVAL 3 YEAR),
  r AS (SELECT *, dense_rank() OVER (PARTITION BY o ORDER BY d) i FROM s)
  SELECT concat_ws(chr(9), o, d, vv, vh, cal) line FROM (
    SELECT *, max(i) OVER (PARTITION BY o) n FROM r)
  WHERE (i - 1) % greatest(n // 50, 1) = 0 ORDER BY o, t;

CREATE OR REPLACE TEMP MACRO facility_nl(lon, lat, w) AS TABLE
  SELECT DISTINCT f.id || chr(9) || regexp_replace(f.assets.B8.href,
    '_B8[.]TIF$', '') line
  FROM facility_stac('landsat-c2-l1-oli-tirs', facility_box(lon, lat, w, 5),
    2013, year(current_date), 'id,properties.view:sun_elevation,assets.B8.href')
  WHERE f.properties['view:sun_elevation'] < 0
    AND regexp_matches(f.id, '^LC0[89]')
  ORDER BY line;

CREATE OR REPLACE TEMP MACRO facility_bands() AS ['B02_10m', 'B03_10m',
  'B04_10m', 'B08_10m', 'B05_20m', 'B06_20m', 'B07_20m', 'B8A_20m',
  'B11_20m', 'B12_20m', 'SCL_20m'];
CREATE OR REPLACE TEMP MACRO facility_s2(lon, lat, w, crs, n) AS TABLE
  WITH f AS (
    SELECT f.id, strftime(f.properties.datetime, '%Y-%m-%d') d,
      f.properties['eo:cloud_cover']
        + coalesce(f.properties['eo:snow_cover'], 0) c,
      list_sum(list_transform(range(4), lambda i: ST_Intersects(
        ST_GeomFromGeoJSON(to_json(f.geometry)), ST_Point(
          lon + (i % 2 * 2 - 1) * w * 4.9 / 111320 / cos(radians(lat)),
          lat + (i // 2 * 2 - 1) * w * 4.9 / 111320))::INT << i)) k,
      '{"date": "' || d || '", "baseline": "'
      || regexp_replace(f.id, '.*_N(..)(..)_.*', '\1.\2') || '", "bbox": ['
      || array_to_string(f.assets.B02_10m['proj:bbox'], ', ')
      || '], "href": {' || array_to_string(list_transform(facility_bands(),
        lambda b: '"' || b || '": "' || (to_json(f.assets)->b->>'href')
        || '"'), ', ') || '}}' p
    FROM facility_stac('sentinel-2-l2a', facility_box(lon, lat, w, 4.9),
      year(current_date) - 1, year(current_date),
      'id,geometry,properties.datetime,properties.eo:cloud_cover,'
      || 'properties.eo:snow_cover,assets.B02_10m.proj:bbox,'
      || 'assets.B02_10m.proj:code,' || array_to_string(list_transform(
        facility_bands(), lambda b: 'assets.' || b || '.href'), ','))
    WHERE f.assets.B02_10m['proj:code'] = crs),
  g AS (
    SELECT d, avg(c) c, string_agg(p, ',' ORDER BY id) p,
      bit_count(bit_or(k)) a
    FROM f GROUP BY d)
  SELECT '[' || string_agg('{"parts": [' || p || ']}', e',\n' ORDER BY c, d)
    || ']' line
  FROM (FROM g WHERE a = (SELECT max(a) FROM g) ORDER BY c, d LIMIT n);

CREATE OR REPLACE TEMP MACRO facility_assemble(vn, d) AS TABLE
  WITH v AS (
    SELECT crs, x0, ytop, w, h FROM read_csv(d || 'views.csv', header := true)
    WHERE name = vn),
  b AS (
    SELECT (p->'id')::INT id, (p->'plant')::INT plant, (p->'angle')::INT angle,
      if(ST_IsValid(g), g, ST_MakeValid(g)) g
    FROM (SELECT f->'properties' p, ST_Transform(ST_GeomFromGeoJSON(
        f->'geometry'), 'EPSG:4326', crs, always_xy := true) g
      FROM (SELECT unnest((content::JSON->'features')::JSON[]) f
        FROM read_text(d || 'plants.geojson')), v)
    WHERE p->>'kind' = 'plant'),
  c AS (FROM read_csv(d || 'grid.csv', header := true, columns := {
    'body': 'INT', 'u': 'INT', 'v': 'INT', 'east': 'DOUBLE',
    'north': 'DOUBLE', 'angle': 'DOUBLE', 'step': 'DOUBLE'})),
  u AS (
    SELECT body, unnest(ST_Dump(ST_Union_Agg(ST_MakeEnvelope(u, v, u + 1,
        v + 1)))).geom g,
      arg_min([east, north, cos(radians(angle)) * step,
        sin(radians(angle)) * step], [u, v]) t
    FROM c GROUP BY body),
  p AS (
    SELECT b.id body, b.plant, b.angle, row_number() OVER (PARTITION BY b.id
        ORDER BY ST_YMin(u.g), ST_XMin(u.g)) k,
      ST_Affine(u.g, t[3], -t[4], -t[4], -t[3], t[1], t[2]) g
    FROM u JOIN b ON b.id = u.body),
  o AS (
    SELECT a.body, a.k, list_sort(list(vn || '/' || x.body || '/' || x.k))
      overlap_ids
    FROM p a JOIN p x ON (a.body, a.k) <> (x.body, x.k)
      AND ST_Area(ST_Intersection(a.g, x.g)) > 1e-5
    GROUP BY ALL),
  z AS (
    SELECT bool_and(ST_Area(ST_SymDifference(j, b.g))
        <= ST_Perimeter(b.g) * .02) ok
    FROM (SELECT body, ST_Union_Agg(g) j FROM p GROUP BY body)
      JOIN b ON b.id = body),
  r AS (
    SELECT min(t) radar_from, max(t) radar_to
    FROM (SELECT strptime(column1::VARCHAR, '%Y%m%d')::DATE t
      FROM read_csv(d || 's1.tsv', delim := '\t', header := false))),
  s AS (
    SELECT list_sort(list_distinct(flatten(list(list_transform(
      (x->'parts')::JSON[], lambda q: (q->>'date')::DATE))))) optical_dates
    FROM (SELECT unnest(content::JSON::JSON[]) x
      FROM read_text(d || 'scenes.json'))),
  e AS (
    SELECT 'facilities-' || extension_version model FROM duckdb_extensions()
    WHERE extension_name = 'burnoff')
  SELECT '{"type":"FeatureCollection","features":[' || coalesce(string_agg(
      json_object('type', 'Feature', 'properties', json_object(
        'id', vn || '/' || p.body || '/' || p.k, 'body', p.body,
        'plant', plant, 'angle', angle,
        'ha', round(ST_Area(g) / 10) / 1000, 'model', model,
        'edge', ST_XMin(g) < x0 + 25 OR ST_YMin(g) < ytop - h * 10 + 25
          OR ST_XMax(g) > x0 + w * 10 - 25 OR ST_YMax(g) > ytop - 25,
        'overlap_ids', coalesce(overlap_ids, []),
        'radar_from', radar_from, 'radar_to', radar_to,
        'optical_dates', optical_dates, 'drawn', current_date),
      'geometry', ST_AsGeoJSON(ST_Transform(g, crs, 'EPSG:4326',
        always_xy := true)))::VARCHAR, ',' ORDER BY p.body, p.k), '')
    || ']}' geojson
  FROM p LEFT JOIN o USING (body, k), v, r, s, e
  WHERE (SELECT coalesce(bool_and(ok), true) FROM z)
    OR error('process parts do not cover their plant');
