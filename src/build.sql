INSTALL httpfs; LOAD httpfs; INSTALL spatial; LOAD spatial;
INSTALL h3 FROM community; LOAD h3;
SET TimeZone = 'UTC';
CREATE OR REPLACE SECRET lattice_archive (TYPE s3, PROVIDER config,
  KEY_ID '', SECRET '', REGION 'WAW3-2', ENDPOINT 's3.WAW3-2.cloudferro.com',
  URL_STYLE 'path', SCOPE 's3://data-desk-archive');
CREATE OR REPLACE TEMP MACRO lattice_box(lon, lat, w, k) AS printf(
  '%f,%f,%f,%f',
  lon - w * k / 111320 / cos(radians(lat)), lat - w * k / 111320,
  lon + w * k / 111320 / cos(radians(lat)), lat + w * k / 111320);
CREATE OR REPLACE TEMP MACRO lattice_stac(c, box, y0, y1, fields) AS TABLE
  SELECT unnest(features) f FROM read_json(list_transform(range(y0, y1 + 1),
    lambda y: 'https://stac.dataspace.copernicus.eu/v1/search?collections=' || c
      || '&bbox=' || box || '&datetime=' || y || '-01-01T00:00:00Z/' || y
      || '-12-31T23:59:59Z&limit=1000&fields=' || fields),
    union_by_name := true, maximum_object_size := 268435456);

CREATE OR REPLACE TEMP MACRO lattice_s1(lon, lat, w) AS TABLE
  WITH s AS (
    SELECT DISTINCT p['sat:relative_orbit'] o, p.datetime t,
      strftime(p.datetime, '%Y%m%d') d, a.vv.href vv, a.vh.href vh,
      a['schema-calibration-vv'].href cal
    FROM (SELECT f.id, f.properties p, f.assets a FROM lattice_stac(
      'sentinel-1-grd', lattice_box(lon, lat, w, 5), year(current_date) - 3,
      year(current_date),
      'id,properties.sat:relative_orbit,properties.datetime,assets.vv.href,'
      || 'assets.vh.href,assets.schema-calibration-vv.href'))
    WHERE regexp_matches(id, 'IW_GRDH_1SDV.*_COG')
      AND p.datetime::DATE >= current_date - INTERVAL 3 YEAR),
  r AS (SELECT *, dense_rank() OVER (PARTITION BY o ORDER BY d) i FROM s)
  SELECT concat_ws(chr(9), o, d, vv, vh, cal) line FROM (
    SELECT *, max(i) OVER (PARTITION BY o) n FROM r)
  WHERE (i - 1) % greatest(n // 50, 1) = 0 ORDER BY o, t;

CREATE OR REPLACE TEMP MACRO lattice_nl(lon, lat, w) AS TABLE
  SELECT DISTINCT f.id || chr(9) || regexp_replace(f.assets.B8.href,
    '_B8[.]TIF$', '') line
  FROM lattice_stac('landsat-c2-l1-oli-tirs', lattice_box(lon, lat, w, 5),
    2013, year(current_date), 'id,properties.view:sun_elevation,assets.B8.href')
  WHERE f.properties['view:sun_elevation'] < 0
    AND regexp_matches(f.id, '^LC0[89]')
  ORDER BY line;

CREATE OR REPLACE TEMP MACRO lattice_bands() AS ['B02_10m', 'B03_10m',
  'B04_10m', 'B08_10m', 'B05_20m', 'B06_20m', 'B07_20m', 'B8A_20m',
  'B11_20m', 'B12_20m', 'SCL_20m'];
CREATE OR REPLACE TEMP MACRO lattice_s2(lon, lat, w, crs, n) AS TABLE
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
      || '], "href": {' || array_to_string(list_transform(lattice_bands(),
        lambda b: '"' || b || '": "' || (to_json(f.assets)->b->>'href')
        || '"'), ', ') || '}}' p
    FROM lattice_stac('sentinel-2-l2a', lattice_box(lon, lat, w, 4.9),
      year(current_date) - 1, year(current_date),
      'id,geometry,properties.datetime,properties.eo:cloud_cover,'
      || 'properties.eo:snow_cover,assets.B02_10m.proj:bbox,'
      || 'assets.B02_10m.proj:code,' || array_to_string(list_transform(
        lattice_bands(), lambda b: 'assets.' || b || '.href'), ','))
    WHERE f.assets.B02_10m['proj:code'] = crs),
  g AS (
    SELECT d, avg(c) c, string_agg(p, ',' ORDER BY id) p,
      bit_count(bit_or(k)) a
    FROM f GROUP BY d)
  SELECT '[' || string_agg('{"parts": [' || p || ']}', e',\n' ORDER BY c, d)
    || ']' line
  FROM (FROM g WHERE a = (SELECT max(a) FROM g) ORDER BY c, d LIMIT n);

CREATE OR REPLACE TEMP MACRO lattice_archive(t) AS
  'https://s3.WAW3-2.cloudferro.com/data-desk-archive/' || t
  || '/data.parquet';
CREATE OR REPLACE TEMP MACRO lattice_area(crs, x0, ytop, w, m) AS ST_Transform(
  ST_MakeEnvelope(x0 - m, ytop - 10 * w - m, x0 + 10 * w + m, ytop + m), crs,
  'EPSG:4326', always_xy := true);
CREATE OR REPLACE TEMP MACRO lattice_cells(g) AS
  h3_polygon_wkt_to_cells_experimental_string(ST_AsText(g), 'overlap', 1);

CREATE OR REPLACE TEMP MACRO lattice_seeds(crs, x0, ytop, w) AS TABLE
  WITH b AS (
    SELECT ST_XMin(g) w0, ST_XMax(g) e0, ST_YMin(g) s0, ST_YMax(g) n0,
      lattice_cells(g) cells
    FROM (SELECT lattice_area(crs, x0, ytop, w, 2000) g)),
  s AS (
    SELECT 'viirs' src, coalesce(detail, '') detail, active_days n, lon, lat
    FROM read_parquet(lattice_archive('eog/flares')), b
    WHERE lon BETWEEN w0 AND e0 AND lat BETWEEN s0 AND n0
      AND NOT regexp_matches(coalesce(detail, ''), '(metal|steel|coke|slag|'
        || 'cement|sawmill|coal|landfill|greenhouse|unique|waste|brick|'
        || 'biomass|food|copper|gold|lead|uranium)')
    UNION ALL SELECT 's2', '', active_days, lon, lat
    FROM read_parquet(lattice_archive('data-desk/flares')), b
    WHERE lon BETWEEN w0 AND e0 AND lat BETWEEN s0 AND n0
    UNION ALL SELECT 'plume', provider, count(*), avg(lon), avg(lat)
    FROM read_parquet(list_transform(['carbon-mapper', 'imeo', 'google'],
      lambda p: 's3://data-desk-archive/' || p
        || '/detections/**/data.parquet'), union_by_name := true) d, b
    WHERE list_contains(cells, d.cell)
      AND lon BETWEEN w0 AND e0 AND lat BETWEEN s0 AND n0
      AND coalesce(valid, true) AND coalesce(sector, 'og') = 'og'
    GROUP BY provider, round(lon, 3), round(lat, 3))
  SELECT s.*, round((ST_X(p) - x0) / 10, 1) col,
    round((ytop - ST_Y(p)) / 10, 1) row
  FROM s, LATERAL (SELECT ST_Transform(ST_Point(s.lon, s.lat), 'EPSG:4326',
    crs, always_xy := true) p)
  ORDER BY src, s.lon, s.lat;

CREATE OR REPLACE TEMP MACRO lattice_points(crs, x0, ytop, w) AS TABLE
  WITH b AS (SELECT g, lattice_cells(g) cells
    FROM (SELECT lattice_area(crs, x0, ytop, w, 1500) g)),
  p AS (
    SELECT id, name, kind, lon, lat, operator, status
    FROM read_parquet('s3://data-desk-archive/gem/infrastructure/**/'
      || 'data.parquet'), b
    WHERE list_contains(cells, cell) AND lon BETWEEN ST_XMin(g) AND ST_XMax(g)
      AND lat BETWEEN ST_YMin(g) AND ST_YMax(g)),
  ids AS (
    SELECT id facility_id, unnest(sources) source_id
    FROM read_parquet(lattice_archive('data-desk/facilities'))
    WHERE sector = 'oil_gas')
  SELECT p.*, facility_id FROM p LEFT JOIN ids ON p.id = source_id
  ORDER BY p.id;

CREATE OR REPLACE TEMP MACRO lattice_assemble(vn, d) AS TABLE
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
  q AS (
    SELECT row_number() OVER () i, q.*, coalesce(facility_id, '') key,
      kind IN ('lng_terminal', 'gas_terminal', 'processing_plant', 'refinery')
        target,
      ST_Transform(ST_Point(lon, lat), 'EPSG:4326', crs, always_xy := true) g
    FROM read_csv(d || 'points.csv', header := true, all_varchar := true,
      columns := {'id': 'VARCHAR', 'name': 'VARCHAR', 'kind': 'VARCHAR',
        'lon': 'DOUBLE', 'lat': 'DOUBLE', 'operator': 'VARCHAR',
        'status': 'VARCHAR', 'facility_id': 'VARCHAR'}) q, v
    WHERE kind IN ('lng_terminal', 'gas_terminal', 'processing_plant',
        'refinery', 'power_plant', 'steel_plant', 'cement_plant',
        'chemical_plant', 'fertiliser_plant', 'smelter')
      AND coalesce(status, '') NOT IN ('cancelled', 'proposed', 'retired')),
  pt AS (
    SELECT q.i, any_value(q.id) id, any_value(q.name) name,
      any_value(q.kind) kind, any_value(q.operator) operator,
      any_value(q.key) key, any_value(q.target) target, any_value(q.g) g,
      arg_min(b.plant, [ST_Distance(q.g, b.g), b.id]) plant
    FROM q, b GROUP BY q.i HAVING min(ST_Distance(q.g, b.g)) <= 300),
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
  m AS (
    SELECT p.body, p.k, any_value(p.plant) plant, any_value(p.angle) angle,
      any_value(p.g) g,
      list_sort(list_distinct(list(pt.id))) sources,
      list_sort(list_distinct(list(pt.name) FILTER (NOT pt.target))) nearby,
      min(ST_Distance(p.g, pt.g)) FILTER (pt.target) best,
      count(DISTINCT if(pt.key = '', pt.id, pt.key)) FILTER (pt.target) > 1
        multiple,
      arg_max(pt, pt.i) FILTER (pt.target) one
    FROM p LEFT JOIN pt ON pt.plant = p.plant GROUP BY p.body, p.k),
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
      JOIN b ON b.id = body)
  SELECT '{"type":"FeatureCollection","features":[' || coalesce(string_agg(
      json_object('type', 'Feature', 'properties', json_object(
        'id', vn || '/' || m.body || '/' || m.k, 'body', m.body,
        'plant', plant, 'unit', NULL, 'angle', angle,
        'ha', round(ST_Area(g) / 10) / 1000, 'method', 'lattice',
        'edge', ST_XMin(g) < x0 + 25 OR ST_YMin(g) < ytop - h * 10 + 25
          OR ST_XMax(g) > x0 + w * 10 - 25 OR ST_YMax(g) > ytop - 25,
        'match', CASE WHEN len(nearby) > 0 THEN if(one IS NULL, 'other',
            'mixed') WHEN multiple THEN 'ambiguous' WHEN one IS NOT NULL
            THEN 'candidate' ELSE 'unmatched' END,
        'distance_m', if(one IS NULL, NULL, round(best * 10) / 10),
        'candidate_id', if(multiple, NULL, nullif(one.key, '')),
        'name', if(multiple, NULL, one.name),
        'kind', if(multiple, NULL, one.kind),
        'operator', if(multiple, NULL, one.operator),
        'sources', coalesce(sources, []), 'nearby', coalesce(nearby, []),
        'overlap_ids', coalesce(overlap_ids, [])),
      'geometry', ST_AsGeoJSON(ST_Transform(g, crs, 'EPSG:4326',
        always_xy := true)))::VARCHAR, ',' ORDER BY m.body, m.k), '')
    || ']}' geojson
  FROM m LEFT JOIN o USING (body, k), v
  WHERE (SELECT coalesce(bool_and(ok), true) FROM z)
    OR error('process parts do not cover their plant');
