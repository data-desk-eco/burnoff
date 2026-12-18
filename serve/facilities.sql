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
            'candidate_id', candidate_id, 'name', name,
            'facility_kind', kind, 'operator', operator,
            'match', match_status, 'plant', plant, 'hectares', hectares,
            'edge', edge, 'distance_m', distance_m, 'sources', sources,
            'nearby', nearby, 'overlap_ids', overlap_ids))::VARCHAR, ','
            ORDER BY id), '')
       || ']}' AS geojson
FROM facilities(getvariable('w'), getvariable('s'), getvariable('e'),
                getvariable('n'));
