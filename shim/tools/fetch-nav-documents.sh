#!/usr/bin/env sh
# Fetch libcvc's nav city example documents at a libcvc release tag.
#
#   shim/tools/fetch-nav-documents.sh [TAG] [DIR]
#
# TAG defaults to v4.0.23, the libcvc the shim is built against; DIR to AriadneNavCity/Documents
# (ignored by git: the documents are libcvc's, fetched, never committed here).
set -eu
tag=${1:-v4.0.23}
root=$(cd "$(dirname "$0")/../.." && pwd)
dir=${2:-$root/AriadneNavCity/Documents}
mkdir -p "$dir"
for doc in nav_city_drive nav_fleet_swarm nav_city_swarm; do
  curl -fsSL --retry 4 --retry-all-errors -o "$dir/$doc.ari" \
    "https://raw.githubusercontent.com/transfix/libcvc/$tag/examples/ariadne/documents/$doc.ari"
  echo "$dir/$doc.ari"
done
