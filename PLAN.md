# Plan: lattice outlines in the archive

Put the boundaries that `lattice_build` draws into the Data Desk archive:
one clean table of every lattice outline, and in `facilities` either the
process outline of an existing site or a new facility. Aerial shows a
process outline as a highlight inside its site.

## Flow

```
flares, plumes ─▶ fetch/lattice ─▶ data-desk-raw/data-desk/lattice/run=…
  ─▶ data-desk/source/lattice ─▶ facilities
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

## 3. `data-desk/source/lattice`

- `models/data_desk/source/lattice.sql` makes
  `s3://data-desk-archive/data-desk/source/lattice.parquet`. It reads the
  raw runs of `fetch/lattice`. One row is one lattice outline.
- Columns: `id`, `facility_id`, `geometry` (GeoParquet), `outline`
  (GeoJSON), `hectares`, `lat`, `lon`, `cell`, `xmin`, `ymin`, `xmax`,
  `ymax`, `model` (`lattice-<version>`), `radar_from`, `radar_to`,
  `optical_dates`, `drawn`, `view`, `edge`.
- Rows are in `cell, hilbert(geometry)` order, with unique ids and no null
  geometry.
- No judge examines a lattice outline. The `outlines` table and its judges
  do not take part.

### Ids

- An id is `LAT:` and the 9-character geohash of the centroid when the
  outline is first drawn (about 5 m), for example `LAT:ts7c4m2kq`.
- An id does not change after it is made. A manual edit of the shape keeps
  the id, so joins stay correct. Edits go into this table and reach
  `facilities` on its next build.
- When a later run draws the same plant again, the new outline takes the
  id of the old outline that it overlaps most, if the overlap is more than
  half of the smaller of the two. Otherwise it gets a new id.
- On a geohash collision, add `:2`, `:3` and so on.

## 4. `facilities`

- A lattice outline that is nine tenths or more inside an existing
  facility (the test that `parent` uses) belongs to that facility. Its
  `facility_id` is that facility's `id`.
- Two new columns: `process`, the union of the lattice outlines that
  belong to the facility (GeoParquet, null when there are none), and
  `process_ids`, their `LAT:` ids. The facility keeps its `id`, `geometry`
  and `method`.
- A lattice outline inside no facility is a new facility with the same
  `LAT:` id. Its `geometry` and `process` are the lattice outline, its
  `method` is `model`, its `model` is `lattice-<version>` and `drawn` is
  the build date. Its `facility_id` is its own `id`.
- `kind` of a new facility is the kind of the catalogue point that names
  the outline, as for the other methods. Without a catalogue point, `kind`
  is `oil_gas_facility`.
- Aerial draws `geometry` as now and highlights `process` inside it.

## 5. Tests and documentation

- `tests/data_desk/source/lattice.sql`: unique ids, ids that match
  `^LAT:[0-9b-hjkmnp-z]{9}(:[0-9]+)?$`, valid geometry, no null geometry,
  a `facility_id` that `facilities` holds, and a row floor.
- The `facilities` test: `process` inside or near `geometry`, each
  `process_ids` id in `source/lattice`, and the shared checks of
  `macros/facilities.sql`.
- Add `docs/archive/lattice.md`, and the columns `process` and
  `process_ids` and the `lattice-` models to `docs/archive/facilities.md`.
  Link to `METHOD.md`.

## 6. First run

Done on 18 December 2026, before a cold run: the 55 review views of
`~/lattice/w` and `w3` were built again from their cached rasters with
`v0.4.1-116-g0decc46` (blocks and assemble only), and their 359 outlines
published as one raw run (`run=20261218T214735Z-k6Q450`, with
`review.csv`; views of 6 km at the site, so `views.parquet` has no cell).
`source/lattice` holds them: 83 are new facilities, 276 the process of 90
existing ones. `fetch/lattice` itself has not run yet.

- Do a cold run over one region, for example the Permian or the Gulf.
  Record the requests, bytes, time and disk use of each view in lattice's
  `status/build.csv`.
- Use these numbers to set the size of a bulk run.

## Hotspot attribution

No change. `source/facility_detections` matches each detection to
`geometry` by the current rule. A plant is one facility, so its flares do
not split between a process outline and its site.

## Before a bulk run

The single-orbit stability rule (`46cce2b`) is tested at Corpus,
Calcasieu and Barrow. On 18 December 2026 a radar-only rebuild of the
other review views with no twelve-month layers started on the host
(`lattice-late11.service`, views in `~/lattice/w3`, log `w3/run11.log`):
Sabine Pass, Bintulu, Cameron, Onslow, Lumut, Das Island, Bioko, Baytown,
Rabigh, Jamnagar and Shah. Review these by eye before a bulk run, and
delete `w3` after the review.
