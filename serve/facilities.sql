SET VARIABLE ok = CASE WHEN getvariable('e') > getvariable('w')
  AND getvariable('n') > getvariable('s')
  AND getvariable('e') - getvariable('w') <= .1
  AND getvariable('n') - getvariable('s') <= .1 THEN 0
  ELSE error('bbox w, s, e, n, at most 0.1 by 0.1 degrees') END;
SET VARIABLE failed = false;
CREATE OR REPLACE TEMP TABLE out AS
SELECT '{"type":"FeatureCollection","features":['
       || coalesce(string_agg(json_object('type', 'Feature',
            'geometry', ST_AsGeoJSON(geometry), 'properties', json_object(
            'kind', 'facility', 'id', id, 'view', view,
            'hectares', hectares, 'edge', edge, 'overlap_ids', overlap_ids,
            'model', model, 'radar_from', radar_from, 'radar_to', radar_to,
            'optical_dates', optical_dates, 'drawn', drawn))::VARCHAR, ','
            ORDER BY id), '')
       || ']}' AS geojson
FROM facilities(getvariable('w'), getvariable('s'), getvariable('e'),
                getvariable('n'));
