#!/usr/bin/env sh
# Fetch libcvc's nav city example documents, at a libcvc release tag or commit.
#
#   shim/tools/fetch-nav-documents.sh [REF] [DIR]
#
# REF defaults to the libcvc the shim is built against: until 4.0.25 is released (tag v4.0.25), the
# commit of transfix/libcvc#2128 (the SceneMirror). DIR defaults to AriadneNavCity/Documents (ignored by git:
# the documents are libcvc's, fetched, never committed here).
set -eu
ref=${1:-8991f5a63e2529013bd7ad5383553f00aeb1bc08}
root=$(cd "$(dirname "$0")/../.." && pwd)
dir=${2:-$root/AriadneNavCity/Documents}
mkdir -p "$dir"
for doc in nav_city_drive nav_fleet_swarm nav_city_swarm; do
  curl -fsSL --retry 4 --retry-all-errors -o "$dir/$doc.ari" \
    "https://raw.githubusercontent.com/transfix/libcvc/$ref/examples/ariadne/documents/$doc.ari"
  echo "$dir/$doc.ari"
done
