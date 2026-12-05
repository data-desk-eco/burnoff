-- the archive's service (data-desk's archive.service): a second duckdb,
-- which answers any query that only reads, over the public data desk
-- archive. it has a view for each table, over every provider that publishes
-- it, as the index lists them, and notes for a model that asks (gall reads
-- prompt). it serves quack on localhost:9496 alone: the detector service's
-- gate (api.sql) passes it each query that is not its own, so a heavy
-- question takes this process's memory and not the store's. run it in a
-- directory it can write views.sql to
INSTALL httpfs; LOAD httpfs; INSTALL spatial; LOAD spatial;
CREATE OR REPLACE SECRET dd (TYPE s3, PROVIDER config, KEY_ID '', SECRET '',
  REGION 'WAW3-2', ENDPOINT 's3.WAW3-2.cloudferro.com', URL_STYLE 'path');
.mode list
.headers off
.output views.sql
SELECT format('CREATE OR REPLACE VIEW {} AS FROM read_parquet([{}], union_by_name := true);',
  replace(t.key, '-', '_'), string_agg(format('''s3://data-desk-archive/{}/{}/**/data.parquet''',
  p.key, t.key), ', ' ORDER BY p.key))
FROM read_text('https://s3.WAW3-2.cloudferro.com/data-desk-archive/index.json') r,
  json_each(r.content) t, json_each(t.value) p
WHERE t.key != 'sizes' AND p.value::VARCHAR != '"*"' GROUP BY t.key ORDER BY 1;
.output
.read views.sql
-- what a model that queries the session is told of it (gall reads prompt)
CREATE OR REPLACE TABLE prompt AS SELECT unnest([
  'These are the tables of the Data Desk archive. Every table has provider, the organization that supplied the row.',
  'detections: one row is one detection, of kind flare or plume. rh_mw is a flare''s radiant heat in megawatts: its flared gas in million cubic metres a day is rh_mw * 0.0315. rate_kg_h is a methane plume''s emission rate. Leave provider jpl out of a methane query.',
  'flares: one row is one flare site, with its country. detections.site_id is flares.id.',
  'observations: the looks of an instrument at a site, with or without a detection.',
  'detections and observations are large: give a year, a date range or a site_id where the question allows.']) note;

-- a query reads the archive and nothing else: no other file or address, no
-- setting, and no statement but a select (the gate: only a select has a
-- json form)
LOAD quack;
SET memory_limit = '2GB';
SET threads = 2;
CREATE MACRO gate(sid, q) AS
  if(json_serialize_sql(q)::JSON->>'error' = 'false', q, NULL);
SET quack_authorization_function = 'gate';
SET allowed_directories = ['s3://data-desk-archive/'];
SET enable_external_access = false;
SET lock_configuration = true;
FROM quack_serve('quack:localhost:9496', token := 'archive');
