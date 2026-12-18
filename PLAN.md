# Plan: lattice outlines in the archive

Put the boundaries that `lattice_build` draws into the Data Desk archive as
facilities. Aerial shows them as highlights inside the OSM and SAM
outlines.

## Flow

```
flares, plumes ─▶ fetch/lattice ─▶ data-desk-raw/data-desk/lattice/run=…
  ─▶ outlines (set lattice) ─▶ facilities
```

The flare and plume tables do not read `facilities`. Thus this flow has no
cycle and needs no staging table.

## 1. Burnoff: a build from a position only

- `lattice_build(lon, lat, km)` reads no seeds. Remove `lattice_seeds`,
  `seeds.csv` and the rule that a view with no seed reads no imagery.
- Remove the catalogue match from the build: `lattice_points`,
  `points.csv`, and the `match`, `candidate_id`, `name`, `kind`,
  `operator`, `sources` and `nearby` properties of `lattice_assemble`.
  The `facilities` model makes this match.
- Give each polygon its provenance: the method version
  (`lattice-<version>`), the radar window (first and last date), the
  Sentinel-2 dates and the build date.
- Write the result as one table: geometry (WGS 84), `hectares`, `lat`,
  `lon`, `edge`, `overlap_ids`, the view and the provenance.
- Update `METHOD.md`, `README.md` and `AGENTS.md`.

## 2. `fetch/lattice` in data-desk

- Copy the pattern of `fetch/burnoff`. Start it by hand
  (`systemctl start fetch@lattice`). It has no timer.
- Read the seeds from the published tables: `eog/flares` (with the same
  classes left out as now), `data-desk/flares`, and the oil and gas
  plumes of Carbon Mapper, IMEO and Google.
- Choose the view centres from the seeds, on the fixed grid of
  `facilities()` (0.045°, 8 km views). Keep each polygon in the view whose
  cell holds its centroid.
- Build each view in a bounded unit. Publish one raw run, `outlines.parquet`
  and `seeds.parquet`, to
  `s3://data-desk-raw/data-desk/lattice/run=<UTC>-<random>/`.
- Delete the view folders after the run is published. Keep nothing on the
  box.
- Take the area to run from an argument or a file in `fetch/lattice.d/`,
  as `fetch/burnoff.d/runs` does.

## 3. Ids

- An id is `LAT:` and the 9-character geohash of the centroid when the
  outline is first drawn (about 5 m), for example `LAT:ts7c4m2kq`.
- An id does not change after it is made. A manual edit of the shape keeps
  the id, so joins stay correct.
- When a later run draws the same plant again, the new outline takes the
  id of the old outline that it overlaps most, if the overlap is more than
  half of the smaller of the two. Otherwise it gets a new id.
- On a geohash collision, add `:2`, `:3` and so on.

## 4. `outlines` and `facilities`

- Add the set `lattice` to `models/data_desk/source/outlines.sql`. It reads
  the newest raw run and keeps the ids of the earlier runs (section 3).
- No judge examines a lattice outline. An outline that passes the tests
  has the outcome `published`.
- In `facilities`, a lattice outline has the `method` `model` and the
  `model` `lattice-<version>`. `drawn` is the build date.
- `kind` is the kind of the catalogue point that names the outline, as for
  the other methods. Without a catalogue point, `kind` is
  `oil_gas_facility`.
- `parent` gives the OSM or SAM facility that holds a lattice outline.
  Aerial uses it to show the lattice outline as a highlight inside its
  parent.

## 5. Tests and documentation

- `tests/data_desk/source/outlines.sql` and the `facilities` test: unique
  ids, `LAT:` ids that match the geohash rule, valid geometry, no null
  geometry for a published outline, a row floor for the set, and the
  shared checks of `macros/facilities.sql`.
- Add the set `lattice` to `docs/archive/outlines.md` and the method
  `lattice` to `docs/archive/facilities.md`. Link to `METHOD.md`.

## 6. First run

- Do a cold run over one region, for example the Permian or the Gulf.
  Record the requests, bytes, time and disk use of each view in lattice's
  `status/build.csv`.
- Use these numbers to set the size of a bulk run.

## Open

- Hotspot attribution: `source/facility_detections` gives one facility to
  each detection. When a lattice outline is inside an OSM or SAM outline,
  give the detection to the smaller facility (the lattice outline), unless
  a decision is made otherwise.
- The radar rebuild with the single-orbit stability rule
  (`46cce2b`) is tested at Corpus, Calcasieu and Barrow only. Rebuild the
  other review views with no twelve-month layers before a bulk run:
  Sabine Pass, Bintulu, Cameron, Onslow, Lumut, Das Island, Bioko, Baytown,
  Rabigh, Jamnagar and Shah.
