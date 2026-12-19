-- the store's cells and hotspots merged into the archive (arc), one file a
-- partition, each its rows in order: observations, a scene's cell with its
-- 640 m squares, and detections, a hotspot with its pixels as a
-- multipolygon (geometry). the archive is the record: a partition is
-- rewritten as its rows with the store's in place of the archive's for each
-- scene's cell the store holds, so a run again changes nothing and a store
-- lost and begun again takes nothing away. an empty store is seeded from it
SET VARIABLE seed = (SELECT count(scene) = 0 FROM db.cells);
CREATE OR REPLACE MACRO sensed(scene) AS
  strptime(split_part(scene, '_', 3), '%Y%m%dT%H%M%S');
CREATE OR REPLACE MACRO arc(t) AS TABLE
FROM read_parquet(getvariable('arc') || '/' || t || '/*/*.parquet',
                  union_by_name := true, hive_partitioning := true);
-- of each tile and sensing time its newest processing (n: a reprocessing
-- read after the first is kept, as a request reads the newest). the
-- partitions (d) where the store holds one's cell the archive lacks under
-- its v, found by keys alone, so a run holds the cells of those (c) and no
-- more, the rest left unread and unwritten; and nothing written unless
-- every cell is one of its square's 16 × 16. the hotspots are those of the
-- cells read: a request (hotspots.sql) commits a cell with its hotspots, so
-- a hotspot read after c whose cell is not in it came with a newer cell,
-- left to the next run
CREATE OR REPLACE TEMP TABLE n AS
SELECT max(scene) AS scene FROM db.cells
GROUP BY split_part(scene, '_', 6), split_part(scene, '_', 3);
SET VARIABLE d = (SELECT coalesce(list(DISTINCT cell), [])
  FROM (SELECT scene, i, j, v, cell FROM db.cells SEMI JOIN n USING (scene))
  ANTI JOIN (SELECT scene, i, j, v FROM arc('observations'))
  USING (scene, i, j, v));
CREATE OR REPLACE TEMP TABLE c AS
SELECT DISTINCT * EXCLUDE (tile, t) FROM db.cells SEMI JOIN n USING (scene)
WHERE list_contains(getvariable('d'), cell);
CREATE OR REPLACE TEMP TABLE h AS
SELECT DISTINCT * FROM db.hotspots SEMI JOIN c USING (scene, i, j);
SELECT error('export: ' || count(*) || ' cells off their square')
FROM c WHERE i NOT BETWEEN 0 AND 15 OR j NOT BETWEEN 0 AND 15
HAVING count(*) > 0;
SELECT error('export: ' || count(*) || ' hotspots off their cell')
FROM h JOIN c USING (scene, i, j)
WHERE floor((h.x - c.sx) / 6400) <> i OR ceil((c.sy - h.y) / 6400) - 1 <> j
   OR h.x < c.sx OR h.x >= c.sx + 1e5 OR h.y <= c.sy - 1e5 OR h.y > c.sy
HAVING count(*) > 0;
-- the archive's rows of those, bar the scenes' cells the store holds
CREATE OR REPLACE MACRO kept(t) AS TABLE
FROM arc(t) ANTI JOIN c USING (scene, i, j)
  WHERE list_contains(getvariable('d'), cell);
-- squares stay packed, as the store keeps them, until the rows are in order:
-- unpacked, a partition's cells take gigabytes to sort
CREATE OR REPLACE TEMP TABLE o AS
FROM (SELECT scene, sensed(scene) AS datetime, sensed(scene)::DATE AS date,
             split_part(scene, '_', 6)[2:] AS tile, i, j, sx, sy, ox, oy, crs,
             clear, cloud, squares, lon, lat, cell, v
      FROM c
      UNION ALL BY NAME
      SELECT * REPLACE (packed(squares, ox, oy, sx, sy, i, j) AS squares)
      FROM kept('observations'))
QUALIFY scene = max(scene) OVER (PARTITION BY split_part(scene, '_', 6),
                                              split_part(scene, '_', 3));
COPY (SELECT * REPLACE (unpacked(squares, ox, oy, sx, sy, i, j, cloud)
                        AS squares)
      FROM (FROM o ORDER BY cell, scene, i, j))
TO (getvariable('arc') || '/observations') (FORMAT parquet,
  COMPRESSION zstd, PARTITION_BY (cell), WRITE_PARTITION_COLUMNS true,
  FILENAME_PATTERN 'data', OVERWRITE_OR_IGNORE);
COPY (FROM (SELECT h.scene, sensed(h.scene) AS datetime,
                   sensed(h.scene)::DATE AS date,
                   split_part(h.scene, '_', 6)[2:] AS tile, h.* EXCLUDE (scene,
                     px, saturated), h.saturated::BOOLEAN AS saturated, p.px,
                   ST_Transform(ST_Collect(list_transform(p.px, lambda q:
                     ST_MakeEnvelope(q.x - 10, q.y - 10, q.x + 10, q.y + 10))),
                     c.crs, 'EPSG:4326', always_xy := true) AS geometry
            FROM h JOIN c USING (scene, i, j),
                 LATERAL (SELECT from_json(h.px, '[{"x": "DOUBLE",
                   "y": "DOUBLE", "b12": "DOUBLE"}]') AS px) p
            UNION ALL BY NAME FROM kept('detections'))
      WHERE scene IN (SELECT scene FROM o) ORDER BY cell, scene, x, y)
TO (getvariable('arc') || '/detections') (FORMAT parquet, COMPRESSION zstd,
  PARTITION_BY (cell), WRITE_PARTITION_COLUMNS true,
  FILENAME_PATTERN 'data', OVERWRITE_OR_IGNORE);

-- the seed: the archive's rows as the store keeps them
BEGIN;
INSERT INTO db.cells BY NAME
SELECT tile, split_part(scene, '_', 3) AS t, scene, i, j, v, sx, sy, ox, oy,
       crs, clear, cloud, cell, lon, lat,
       packed(squares, ox, oy, sx, sy, i, j) AS squares
FROM arc('observations') WHERE getvariable('seed');
INSERT INTO db.hotspots BY NAME
SELECT * EXCLUDE (datetime, date, tile, px, saturated, geometry),
       saturated::INTEGER AS saturated, to_json(px)::VARCHAR AS px
FROM arc('detections') WHERE getvariable('seed');
COMMIT;

-- the facility outlines of the store's 8 km views (fv, each at its 0.045°
-- cell k, an outline kept by the view whose cell holds its centroid) merged
-- into the archive's (arc/facilities), the record, as the cells are: the
-- archive's outlines less those of the views' cells and those an outline
-- of the views overlaps by over half of the smaller, whose id it takes;
-- else its id is FAC: and the geohash of its centroid. the first rows are
-- data-desk/source/lattice's, the review views of 18 december 2026
CREATE OR REPLACE MACRO cellof(lat, lon) AS [floor(lat / .045)::INT,
  floor(lon / (.045 / cos(radians((floor(lat / .045) + .5) * .045))))::INT];
CREATE OR REPLACE MACRO geohash(lat, lon) AS array_to_string(
  list_transform(range(9), lambda c: substr(
    '0123456789bcdefghjkmnpqrstuvwxyz', 1 + list_sum(list_transform(range(5),
      lambda b: if((5 * c + b) % 2 = 0,
        floor((lon + 180) / 360 * 8388608)::BIGINT >> (22 - (5 * c + b) // 2),
        floor((lat + 90) / 180 * 4194304)::BIGINT >> (21 - (5 * c + b) // 2))
      & 1 << (4 - b)))::INT, 1)), '');
CREATE OR REPLACE TEMP TABLE fv AS
SELECT view, cellof(ST_Y(c), ST_X(c)) AS k
FROM (SELECT parse_filename(parse_dirpath(file)) AS view
      FROM glob(coalesce(nullif(getenv('FACILITY_VIEWS'), ''), 'views')
                || '/*/process.geojson')),
     LATERAL (SELECT string_split(view[2:], '_') AS p),
     LATERAL (SELECT ST_Transform(ST_Point(p[2]::INT + 5 * p[4]::INT,
       p[3]::INT - 5 * p[4]::INT), 'EPSG:' || p[1], 'EPSG:4326',
       always_xy := true) AS c)
WHERE p[4] = '800';
CREATE OR REPLACE TEMP TABLE fs AS
SELECT view || '#' || f.id AS key, view, unnest(f) FROM
  (SELECT view, k, unnest(facility_parts(facility_read(view,
     'process.geojson'))) AS f FROM fv)
WHERE cellof(f.lat, f.lon) = k;
SET VARIABLE fa = coalesce((SELECT list(file) FROM glob(getvariable('arc')
  || '/facilities/*.parquet')),
  ['s3://data-desk-archive/data-desk/source/lattice.parquet']);
CREATE OR REPLACE TEMP TABLE fa AS
SELECT replace(id, 'LAT:', 'FAC:') AS id, view, hectares, lat, lon, edge,
       replace(model, 'lattice-', 'facilities-') AS model, radar_from,
       radar_to, optical_dates, drawn, geometry
FROM read_parquet(getvariable('fa'));
CREATE OR REPLACE TEMP TABLE fm AS
SELECT s.key, arg_max(a.id, x) AS aid, max(x) AS o
FROM fs s JOIN fa a ON ST_Intersects(s.geometry, a.geometry),
     LATERAL (SELECT ST_Area(ST_Intersection(s.geometry, a.geometry)) AS x)
WHERE x > .5 * least(ST_Area(s.geometry), ST_Area(a.geometry))
GROUP BY s.key
QUALIFY row_number() OVER (PARTITION BY aid ORDER BY o DESC, s.key) = 1;
CREATE OR REPLACE TEMP TABLE fo AS
FROM fa WHERE cellof(lat, lon) NOT IN (SELECT k FROM fv)
  AND id NOT IN (SELECT aid FROM fm)
UNION ALL BY NAME
SELECT coalesce(aid, 'FAC:' || g || if(n > 1, ':' || n, '')) AS id,
       * EXCLUDE (key, id, overlap_ids, aid, o, g, n)
FROM (SELECT *, geohash(lat, lon) AS g, row_number() OVER (PARTITION BY
        aid IS NULL, geohash(lat, lon) ORDER BY key) AS n
      FROM fs LEFT JOIN fm USING (key));
SELECT error('export: ' || count(*) || ' facility ids twice')
FROM (SELECT id FROM fo GROUP BY id HAVING count(*) > 1) HAVING count(*) > 0;
COPY (SELECT *, h3_latlng_to_cell_string(lat, lon, 1) AS cell FROM fo
      ORDER BY cell, id)
TO (getvariable('arc') || '/facilities/data.parquet') (FORMAT parquet,
  COMPRESSION zstd);
