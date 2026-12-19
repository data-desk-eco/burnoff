-- facilities.sh's views: each 0.045° cell of facilities()' grid in an area
-- of areas.csv with an oil and gas flare or plume of the archive within
-- 2 km (a viirs site, steel, coke, cement, coal, landfill and like classes
-- left out; an s2 flare; a carbon mapper, imeo or google plume), as
-- `lon lat` lines
.output /dev/null
LOAD spatial; INSTALL h3 FROM community; LOAD h3;
CREATE SECRET (TYPE s3, PROVIDER config, KEY_ID '', SECRET '',
  REGION 'WAW3-2', ENDPOINT 's3.WAW3-2.cloudferro.com', URL_STYLE 'path',
  SCOPE 's3://data-desk-archive');
CREATE TEMP TABLE b AS
SELECT *, h3_polygon_wkt_to_cells_experimental_string(ST_AsText(
  ST_MakeEnvelope(w - k, s - .018, e + k, n + .018)), 'overlap', 1) cells
FROM read_csv('areas.csv', header := true, columns := {'name': 'VARCHAR',
       'w': 'DOUBLE', 's': 'DOUBLE', 'e': 'DOUBLE', 'n': 'DOUBLE'}),
     LATERAL (SELECT .018 / cos(radians(greatest(abs(s), abs(n)))) k);
CREATE TEMP TABLE seeds AS
SELECT b.*, f.lon, f.lat
FROM 's3://data-desk-archive/eog/flares/data.parquet' f, b
WHERE f.lon BETWEEN w - k AND e + k AND f.lat BETWEEN s - .018 AND n + .018
  AND NOT regexp_matches(coalesce(detail, ''), '(metal|steel|coke|slag|'
    || 'cement|sawmill|coal|landfill|greenhouse|unique|waste|brick|'
    || 'biomass|food|copper|gold|lead|uranium)')
UNION ALL SELECT b.*, f.lon, f.lat
FROM 's3://data-desk-archive/data-desk/flares/data.parquet' f, b
WHERE f.lon BETWEEN w - k AND e + k AND f.lat BETWEEN s - .018 AND n + .018
UNION ALL SELECT b.*, d.lon, d.lat
FROM read_parquet(list_transform(['carbon-mapper', 'imeo', 'google'],
  lambda p: 's3://data-desk-archive/' || p || '/detections/**/data.parquet'),
  union_by_name := true) d, b
WHERE list_contains(cells, d.cell) AND d.lon BETWEEN w - k AND e + k
  AND d.lat BETWEEN s - .018 AND n + .018 AND coalesce(valid, true)
  AND coalesce(sector, 'og') = 'og';
.output
COPY (SELECT DISTINCT round((j + .5) * dx, 6), round((i + .5) * .045, 6)
      FROM seeds,
        LATERAL (SELECT unnest(range(floor(lat / .045)::INT - 1,
          floor(lat / .045)::INT + 2)) i),
        LATERAL (SELECT .045 / cos(radians((i + .5) * .045)) dx),
        LATERAL (SELECT unnest(range(floor(lon / dx)::INT - 1,
          floor(lon / dx)::INT + 2)) j)
      WHERE sqrt(pow(greatest(j * dx - lon, lon - (j + 1) * dx, 0)
              * cos(radians(lat)), 2) + pow(greatest(i * .045 - lat,
              lat - (i + 1) * .045, 0), 2)) * 111320 <= 2000
        AND (j + 1) * dx > w AND j * dx < e
        AND (i + 1) * .045 > s AND i * .045 < n
      ORDER BY 2, 1)
TO '/dev/stdout' (FORMAT csv, HEADER false, DELIMITER ' ');
