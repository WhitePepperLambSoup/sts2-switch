#!/bin/bash
# The name of the release that holds the engine library for this source: it changes
# whenever the engine edits or the way it is built change.
set -euo pipefail
cd "$(dirname "$0")/.."
echo "ios-engine-$(cat tools/apply_engine_patches.py ios/build-engine.sh | tr -d '\r' | shasum -a 256 | cut -c1-12)"
