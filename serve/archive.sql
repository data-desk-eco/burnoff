-- a session over the public data desk archive, for gall's chat (its app's
-- Ask a database window, or gall sql): a view for each table, over every
-- provider that publishes it, as the index lists them, and notes for the
-- model in prompt. not part of the service: server.sql does not read it,
-- and the gate refuses its queries. to serve it from any machine:
--   duckdb -cmd '.read serve/archive.sql' \
--     -cmd "from quack_serve('quack:localhost:9500', token := '...')"
INSTALL httpfs; LOAD httpfs; INSTALL spatial; LOAD spatial;
CREATE OR REPLACE SECRET dd (TYPE s3, PROVIDER config, KEY_ID '', SECRET '',
  REGION 'WAW3-2', ENDPOINT 's3.WAW3-2.cloudferro.com', URL_STYLE 'path');
.mode list
.headers off
.output /tmp/archive-views.sql
SELECT format('CREATE OR REPLACE VIEW {} AS FROM read_parquet([{}], union_by_name := true);',
  replace(t.key, '-', '_'), string_agg(format('''s3://data-desk-archive/{}/{}/**/data.parquet''',
  p.key, t.key), ', ' ORDER BY p.key))
FROM read_text('https://s3.WAW3-2.cloudferro.com/data-desk-archive/index.json') r,
  json_each(r.content) t, json_each(t.value) p
WHERE t.key != 'sizes' AND p.value::VARCHAR != '"*"' GROUP BY t.key ORDER BY 1;
.output
.read /tmp/archive-views.sql
-- what a model that queries the session is told of it (gall reads prompt)
CREATE OR REPLACE TABLE prompt AS SELECT unnest([
  'These are the tables of the Data Desk archive. Every table has provider, the organization that supplied the row.',
  'detections: one row is one detection, of kind flare or plume. rh_mw is a flare''s radiant heat in megawatts: its flared gas in million cubic metres a day is rh_mw * 0.0315. rate_kg_h is a methane plume''s emission rate. Leave provider jpl out of a methane query.',
  'flares: one row is one flare site, with its country. detections.site_id is flares.id.',
  'observations: the looks of an instrument at a site, with or without a detection.',
  'detections and observations are large: give a year, a date range or a site_id where the question allows.']) note;
