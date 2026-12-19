#!/bin/sh
# the facility view of each cell of facility-seeds.sql into the store's
# views (FACILITY_VIEWS), a view at a time through the service (q); a view
# built is kept, so a run again builds only what is new. export.sh takes
# their outlines to the archive. run by hand
d=$(dirname "$0")
while read -r lon lat; do
  e=$(echo "SELECT coalesce(facility_build($lon, $lat, 8).error, '');" |
      "$d/q") || e='failed'
  [ -z "$e" ] || echo "facilities: $lon $lat $e"
done < "$d/../ext/facilities.txt"
