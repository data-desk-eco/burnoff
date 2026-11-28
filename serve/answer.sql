-- the answer (out: geojson.sql's, sites.sql's or their s3 forms'), kept
-- for the gate (api.sql's fresh), and given from the store
INSERT INTO db.answers
SELECT getvariable('k'), getvariable('began'), getvariable('failed'), geojson
FROM out;
-- drops
SELECT geojson FROM db.answers WHERE k = getvariable('k')
  AND made = getvariable('began') AND geojson IS NOT NULL LIMIT 1;
