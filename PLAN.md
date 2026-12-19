# Plan: facility outlines from the service

The burnoff service builds, keeps and exports the facility outlines, as it
does the Sentinel-2 cells. data-desk only reads them.

```text
areas.csv ─▶ facilities.sh ─▶ the store's views ─▶ export.sh
  ─▶ data-desk/burnoff/facilities ─▶ data-desk/facilities
```

## 1. Build

- `serve/areas.csv` declares the areas, one a line: a name and its box.
- `make serve` writes `ext/facilities.txt` (`facility-seeds.sql`): each
  0.045° cell of an area with an oil and gas flare or plume within 2 km.
- `systemctl start burnoff@facilities` builds the view of each cell through
  the service, one at a time, in `FACILITY_VIEWS`. A view built is kept.

## 2. Export

- `export.sql` (hourly) writes `data-desk/burnoff/facilities/data.parquet`:
  the archive's outlines, with those of the store's 8 km views in their
  cells in place.
- An outline takes the id of the archive's outline that it overlaps by
  over half of the smaller, else `FAC:` and the geohash of its centroid.
- The first export takes the 359 review outlines of
  `data-desk/source/lattice` (18 December 2026), `LAT:` ids as `FAC:`.

## 3. data-desk

- `stage/burnoff_outlines` reads the export. `stage/facility_burnoff` makes
  a facility of each outline that no facility holds half of.
- `facilities` gives each outline to its facility (`process`,
  `process_ids`).
- Remove `fetch/lattice`, `fetch@lattice`, `stage/lattice_outlines` and
  `source/lattice`. Delete the old key `source/lattice.parquet` once
  aerial and the first export no longer read it.

## 4. Deploy

1. burnoff: pull on the host and restart, with `FACILITY_VIEWS` set in
   data-desk's `burnoff.service`. Check that the first export wrote
   `data-desk/burnoff/facilities`.
2. data-desk: `make publish/facilities`.

## Before a bulk run

The single-orbit stability rule (`46cce2b`) is tested at Corpus,
Calcasieu and Barrow. On 18 December 2026 a radar-only rebuild of the
other review views with no twelve-month layers started on the host
(`lattice-late11.service`, views in `~/lattice/w3`, log `w3/run11.log`):
Sabine Pass, Bintulu, Cameron, Onslow, Lumut, Das Island, Bioko, Baytown,
Rabigh, Jamnagar and Shah. Review these by eye before a bulk run, and
delete `w3` after the review.

- Do a cold run over one area, for example the Permian or the Gulf, and
  record the requests, bytes, time and disk use of each view
  (`facility_cost`).
- Use these numbers to set the size of a bulk run.
