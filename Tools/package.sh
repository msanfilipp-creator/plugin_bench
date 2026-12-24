#!/bin/zsh
# Signs the built app for local use and zips it into dist/.
set -e
cd "$(dirname "$0")/.."
src="build/PluginBench_artefacts/Release/Plugin Bench.app"
mkdir -p dist
rm -rf "dist/Plugin Bench.app" "dist/Plugin Bench.zip"
ditto "$src" "dist/Plugin Bench.app"
codesign --force --deep -s - "dist/Plugin Bench.app"
codesign --verify --deep --strict "dist/Plugin Bench.app"
ditto -c -k --keepParent "dist/Plugin Bench.app" "dist/Plugin Bench.zip"
echo "Made dist/Plugin Bench.zip"
