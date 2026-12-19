# Boundary review

The state of the visual review of the facility process outlines, for a
reviewer with fresh eyes. The method is in `METHOD.md`.

## Results

Views built on 18 December 2026 on the data desk host
(`eouser@dev.datadesk.eco`), each 6 km, from the lists in `review/`:

- `lng20.csv`: 20 LNG terminals.
- `plants20.csv`: 10 Permian gas plants and 10 refineries.
- `gas16.csv`: 16 large gas processing plants.

On the host, `~/lattice/w/NAME/` holds each view: `plants.geojson`,
`process.geojson`, `blocks.log`, `s1.log`, `seeds.csv` and `views.csv`.
`~/lattice/w/{lng20,plants20,gas16}.out.csv` give each site's view and
error. Read only; do not touch `/srv` or the host's services.

On the laptop, `~/Desktop/lattice-review/*.jpg` holds 55 rendered pairs
named by site: plain Esri imagery on the left, outlines on the right.
Copies of the views, with the Esri image, are in
`/private/tmp/claude-501/s/706628352098/scratchpad/r/NAME/` (scratch; it
may be cleared).

## Render again

```sh
n=p32750_335600_7703420_600
rsync -az --include '*.csv' --include '*.geojson' --include '*.log' \
  --exclude '*' eouser@dev.datadesk.eco:lattice/w/$n/ views/$n/
uv run --with numpy,pillow,pyproj python3 review/pair.py views/$n out.jpg
```

`pair.py` reads `views.csv` and `plants.geojson`, fetches Esri World
Imagery at 2.5 m into `esri.jpg` once, and draws each plant as a
translucent cyan fill (alpha 90 of 255) with a 4 px outline. The title
is the site's `note` from the lists. Without an output path it writes
`pair.jpg` in the view.

## Rules

- Judge by eye first: plain imagery beside the result, fills at 40%
  opacity at most. Numbers second.
- Call a site missed only if process equipment is clearly left
  uncovered. Tanks, yards, roofs, houses and trees should stay out.
- Barrow's long block north-west of the plant is a ground flare field: a
  true positive.
- Sakhalin is complete.
- Record each finding, confirmed or refuted, in the research repository's
  `status/build.csv` (`time,item,state,note`).

## Known issues to verify or refute

- Shah: gas trains dropped by the solidity filter (`ragged`, SOL 0.35).
- Jamnagar, Mailiao: tank exclusion fails where tanks are packed between
  units.
- Al-Zour: dropped by the 2 km seed rule; only one seed in the view.
- Melchorita: empty with the 2023–2026 radar window; the area fails the
  steel-nearby probability cut.
- Astrakhan: no Sentinel-2 scenes listed.
- Permian cryogenic plants (Arrowhead, Goldsmith, Red Hills, Edward,
  Midkiff, Orla, Mentone): small, partial or no outlines.
- Roberts Ranch, MidMar West, Waha: the catalogue point may not sit on a
  plant.
- Damietta: one container block remains.
- Imagery, not the method: Mina al-Ahmadi's Esri imagery is pixelated;
  Soyo and Bioko are hazy.

## Host limits

- The burnoff service spends most of eodata's 5000 requests a minute,
  and builds share that budget, so a cold build can wait on 429s.
- `facilities()` once ran out of memory in its Sentinel-2 listing.
  Commits `ec81aae` (fewer STAC fields) and `bbe3a14` (responses capped
  at 32 MB) fix the cause; no cold run on the host is recorded since.
