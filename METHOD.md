# Method

## Sentinel-2 (day)

**Data:** Sentinel-2 L1C (baseline N0400 or later)

**Clouds:**

- Use the L1C product's own cloud mask (opaque cloud and cirrus)
- Skip any 6.4 km cell that is more than 75% cloudy

**Background:**

- The median B12 of the cell's pixels below 0.30, no lower than 0.15

**Pixel:**

- B12 > 0.30 and B12 > 3× the background
- B11 > 0.20
- B11 > B8A, or the pixel is saturated

**Group of touching pixels:**

- Must be 80 px or smaller
- Peak B12 must be ≥ 0.50
- If > 30 px, peak must be ≥ 0.70
- If 1 px only, peak must be ≥ 0.65
- Peak must be ≥ 1.15× the group mean (unless the mean is saturated)
- Sunlight test: the peak's rise in B8A over its surroundings must be less
  than 0.1× its rise in B12
- Hot core (pixels joined to the peak and above half the peak or 0.50,
  whichever is higher) must be 100 px or smaller

**Site:**

- Detections within 40 m are merged, closest first
- Two detections from the same date more than 30 m apart are never merged
  (two flares lit at once)
- No minimum number of dates

## Sentinel-3 (night)

**Data:** Sentinel-3 SLSTR L1B (RBT), night passes only (sun zenith ≥ 90°).
Method follows Caseiro et al. (2018, 2020)

**Clouds:**

- Clouds do not remove detections; the clear share is only recorded

**Threshold for each band:**

- Start at the most common value in the image
- Count up to the first gap with no pixels; above that is "hot"

**Pixel:**

- S5 (1.61 µm) above its threshold

**Hotspot (touching pixels, diagonals included):**

- Confirmed if S6 (2.25 µm) is hot under it, or failing that, S7 or F1
  (3.7 µm) within 2 pixels

**Temperature and heat:**

- Background is the median of a 2-pixel ring around the hotspot
- Temperature comes from the ratio of S5 to S6 above the background
  (Planck's law), with no atmospheric correction
- Dropped if outside 500–5000 K (saturated hotspots are kept, with no
  temperature)
- Radiant heat (MW) is derived from the temperature and S6

**Location:**

- The mean of the pixel positions, weighted by heat
- The server corrects a known geolocation offset for each satellite and
  swath position (median error ~200 m)

**Site:**

- Hotspots within 750 m are merged, closest first
- Two hotspots from the same pass are never merged
- No minimum number of nights

## Facilities (lattice)

**Data:** Sentinel-1 GRD, Sentinel-2 L2A (eight clear dates), Landsat 8
and 9 night scenes and the Copernicus DEM, on a 10 m UTM grid for each
square view. A view west of easting 199,980 m takes the zone to the
west, where its Sentinel-2 tiles are (Balhaf). One set of settings for
every view, all in `src/lattice/blocks.c`; only the deviation veto and
the lights cut follow from the view's own rasters.

**Views:**

- A build takes a position and a width and reads no seeds. The archive
  run (data-desk's `fetch/lattice`) builds only the 0.045° cells with a
  seed within 2 km: a VIIRS Nightfire site (steel, coke, slag, cement,
  coal, landfill and like classes left out), a Sentinel-2 flare or an oil
  and gas methane plume (Carbon Mapper, IMEO, Google). This rule keeps
  steel works, cities and ports out

**Radar score:**

- All relative orbits of the three years to the run date, 50 passes an
  orbit, gamma0: mean VV and VH in dB, lowest over orbits; deviation of
  VV, highest over orbits
- Score = min(n(VV, −20, 2), n(VH, −27, −5)), Gaussian 0.9 px
- Zero where the deviation is over 1.45× its land median (yards, ports,
  snow), unless both channels rise and the last twelve months are
  stable on every orbit, each of 20 looks

**Process areas (2.5 m):**

- Not vegetation (NDVI 0.4) or water; score > 0.45 joined to and within
  25 m of score > 0.8; closed 12.5 m, holes under 0.3 ha filled, opened
  15 m (links narrower than 30 m, such as pipe racks, are cut)
- Kept if at least 1.5 ha and mean score 0.5. Seeds
  choose the view, not the areas inside it; a hotspot joins a polygon
  afterwards
- Dropped where over half the bright ground under a 250 m Gaussian is
  vetoed (container yards, quays, laydown)

**Grid and rectangles:**

- Grid angle: the peak of Sentinel-2 B08 gradient directions within
  150 m, folded to 0–90°, pooled over areas within 300 m or sharing
  lights; a pooled peak at least 1.3× the mean, unless a local peak as
  strong on 15 ha or more differs by over 3°
- Cells of 50 m at that angle, on when half full, at the offset with
  fewest half cells; largest filled rectangle first, repeated
- A body is a rectangle of 2 cells or more in a group of 4 or more

**Plants:**

- Bodies within 50 m join, as do bodies in one lit region; a body over
  two lit regions is split
- Lit: Landsat night pan mean (each scene less its median, coldest 40%
  dropped), 60 m Gaussian, over the land median plus 4σ of its lower
  half. No night scene (Balhaf), no lit regions
- Catalogue outlines and points never enter the build. data-desk's
  `facilities` model matches a polygon to a facility or makes it one
- Each polygon has its provenance: `model` (`lattice-` and the
  extension's version), `radar_from` and `radar_to` (the first and last
  Sentinel-1 dates), `optical_dates` (the Sentinel-2 dates) and `drawn`
  (the build date)

**Facility of a hotspot:**

- The nearest polygon within 500 m (`facility_join`), or none

**Known limits:** plants with no seed in the archive (new trains) are
lost; one orbit lets town blocks in; snow and tundra give little; plants
under about 5 ha are outlined in part or not at all, and the 1.5 ha
floor drops most single tanks; steel roofs and
tank walls near a plant can be outlined.
