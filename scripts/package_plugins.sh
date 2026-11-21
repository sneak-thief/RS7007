#!/usr/bin/env bash
# Packs the plug-ins of one build into a release zip with their licences (used by .github/workflows/plugins.yml):
#   bash scripts/package_plugins.sh <Windows-x64|Linux-x64|macOS> <build dir> [out dir]
# -> <out dir>/RS7007-<version>-<platform>.zip (and the folder it was made from).  The version is RS7007_VERSION in
# plugin/CMakeLists.txt; README.txt and SOURCE.txt come from plugin/dist/.  Run from the repository's top folder.
set -euo pipefail
platform=$1; build=$2; out=${3:-out}
version=$(sed -n 's/^set(RS7007_VERSION \([0-9.]*\)).*/\1/p' plugin/CMakeLists.txt)
name=RS7007-$version-$platform
art=$build/plugin/RS7007_artefacts/Release
dir=$out/$name
[ -e "$dir" ] && { echo "$dir exists already" >&2; exit 1; }
mkdir -p "$dir/licenses"

case $platform in
  Windows-x64) p=windows; bundles=(VST3/RS7007.vst3 CLAP/RS7007.clap) ;;
  Linux-x64)   p=linux;   bundles=(VST3/RS7007.vst3 CLAP/RS7007.clap) ;;
  macOS)       p=macos;   bundles=(VST3/RS7007.vst3 AU/RS7007.component CLAP/RS7007.clap) ;;
  *) echo "unknown platform $platform" >&2; exit 1 ;;
esac
for b in "${bundles[@]}"; do cp -R "$art/$b" "$dir/"; done

cp LICENSE "$dir/LICENSE.txt"                     # (the GNU GPLv3: RS7007 and the plug-ins)
cp THIRD_PARTY_NOTICES.md README_VST3.md "$dir/"
clap=$build/_deps/clap_juce_extensions-src
cp "$clap/LICENSE.md" "$dir/licenses/clap-juce-extensions.txt"
cp "$clap/clap-libs/clap/LICENSE" "$dir/licenses/CLAP.txt"
cp "$clap/clap-libs/clap-helpers/LICENSE" "$dir/licenses/clap-helpers.txt"
if [ $platform = Windows-x64 ]; then
  cp /usr/share/doc/mingw-w64-common/copyright "$dir/licenses/MinGW-w64.txt"
fi

if [ -n "${GITHUB_SHA:-}" ]; then ref="${GITHUB_REF_NAME} (commit ${GITHUB_SHA:0:7})"
else ref="commit $(git rev-parse --short HEAD 2>/dev/null || echo unknown)"; fi
for f in README SOURCE; do
  sed -e "s/@VERSION@/$version/g" -e "s|@REF@|$ref|g" "plugin/dist/$f-$p.txt" > "$dir/$f.txt"
done

if [ $platform = macOS ]; then
  (cd "$out" && ditto -c -k --keepParent "$name" "$name.zip")
else
  (cd "$out" && zip -qry "$name.zip" "$name")
fi
echo "$out/$name.zip"
