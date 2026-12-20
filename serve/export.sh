#!/bin/sh
# the store merged into the archive, hourly (export.sql), through the
# service (q) with the archive's key, which the unit hands this as AWS_*
# and printf, a builtin, hands q on stdin, dropped after: the store's
# rows, once they pass its checks; an empty store seeded from
# it. and the gate's tables pruned (prune.sql). then the rasters of each
# whole facility view (views.csv, vv.f32, lights.f32), to the raw run the
# facilities page's chips are drawn from: data-desk-raw's
# data-desk/burnoff-views/run=mirror. a view built is kept, so the run
# only gains objects
d=$(dirname "$0")
{ cat "$d/prune.sql"
  printf "CREATE OR REPLACE SECRET archive (TYPE s3, KEY_ID '%s', \
SECRET '%s', ENDPOINT 's3.WAW3-2.cloudferro.com', REGION 'WAW3-2', \
URL_STYLE 'path', SCOPE 's3://data-desk-archive');\n" \
    "$AWS_ACCESS_KEY_ID" "$AWS_SECRET_ACCESS_KEY"
  echo "SET VARIABLE arc = '$ARC';"
  cat "$d/export.sql"; echo "DROP SECRET archive; SELECT 1;"
} | "$d/q" >/dev/null

v=${FACILITY_VIEWS:-/var/lib/data-desk/burnoff/views}
bv=s3://data-desk-raw/data-desk/burnoff-views/run=mirror
for f in "$v"/*/; do
    [ -s "$f/process.geojson" ] || continue
    n=$(basename "$f")
    aws s3 sync --only-show-errors "$f" "$bv/$n/" \
      --exclude '*' --include views.csv --include vv.f32 \
      --include lights.f32 || exit 1
done
