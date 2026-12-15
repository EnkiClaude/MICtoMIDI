#!/bin/bash
# Builds a macOS installer package (.pkg) for MICtoMIDI from the CMake build
# output. Runs on macOS only (uses pkgbuild / productbuild).
#
# Usage: packaging/macos/build-pkg.sh <artefacts-dir> <version> <output.pkg>
#   <artefacts-dir>  e.g. build/plugin/MICtoMIDI_artefacts/Release
#                    (must contain VST3/, AU/ and Standalone/)
#
# The package installs, as three separately selectable components:
#   VST3        -> /Library/Audio/Plug-Ins/VST3/MICtoMIDI.vst3
#   AU          -> /Library/Audio/Plug-Ins/Components/MICtoMIDI.component
#   Standalone  -> /Applications/MICtoMIDI.app
#
# Unsigned for now: the user opens it with right-click -> Open the first time.
# Files installed by Installer.app are not quarantined, so no xattr step is
# needed afterwards.

set -euo pipefail

ARTEFACTS="${1:?artefacts dir}"
VERSION="${2:?version}"
OUTPUT="${3:?output .pkg path}"

HERE="$(cd "$(dirname "$0")" && pwd)"
ID="com.mictomidi.mictomidi"

WORK="$(mktemp -d)"
trap 'rm -rf "$WORK"' EXIT

# One payload root per component, laid out as it lands on disk.
mkdir -p "$WORK/root-vst3/Library/Audio/Plug-Ins/VST3" \
         "$WORK/root-au/Library/Audio/Plug-Ins/Components" \
         "$WORK/root-app/Applications" \
         "$WORK/pkgs" "$WORK/resources"

ditto "$ARTEFACTS/VST3/MICtoMIDI.vst3"           "$WORK/root-vst3/Library/Audio/Plug-Ins/VST3/MICtoMIDI.vst3"
ditto "$ARTEFACTS/AU/MICtoMIDI.component"        "$WORK/root-au/Library/Audio/Plug-Ins/Components/MICtoMIDI.component"
ditto "$ARTEFACTS/Standalone/MICtoMIDI.app"      "$WORK/root-app/Applications/MICtoMIDI.app"

# Never let Installer "relocate" a bundle to some other copy it finds on disk
# (e.g. an older app in ~/Downloads): always install to the paths above.
make_component_plist () {
    local root="$1" plist="$2"
    pkgbuild --analyze --root "$root" "$plist"
    local i=0
    # Set a bool key, adding it when pkgbuild --analyze didn't write it
    # (it omits some keys for non-app bundles such as .vst3).
    set_bool () {
        /usr/libexec/PlistBuddy -c "Set :$1 $2" "$plist" 2>/dev/null \
            || /usr/libexec/PlistBuddy -c "Add :$1 bool $2" "$plist"
    }
    while /usr/libexec/PlistBuddy -c "Print :$i" "$plist" >/dev/null 2>&1; do
        set_bool "$i:BundleIsRelocatable" false
        set_bool "$i:BundleIsVersionChecked" false
        i=$((i + 1))
    done
    echo "--- $plist"
    /usr/libexec/PlistBuddy -c "Print" "$plist"
}

build_component () {
    local name="$1" root="$2" scripts="${3:-}"
    local plist="$WORK/$name-components.plist"
    make_component_plist "$root" "$plist"
    local args=(--root "$root" --component-plist "$plist"
                --identifier "$ID.$name" --version "$VERSION"
                --install-location /)
    if [[ -n "$scripts" ]]; then
        args+=(--scripts "$scripts")
    fi
    pkgbuild "${args[@]}" "$WORK/pkgs/$name.pkg"
}

build_component vst3 "$WORK/root-vst3" "$HERE/scripts/vst3"
build_component au   "$WORK/root-au"   "$HERE/scripts/au"
build_component app  "$WORK/root-app"

# Distribution: welcome text + licence + component choices.
sed "s/@VERSION@/$VERSION/g" "$HERE/distribution.xml" > "$WORK/distribution.xml"
cp "$HERE/welcome.html" "$WORK/resources/welcome.html"
cp "$HERE/../../LICENSE" "$WORK/resources/LICENSE.txt"

mkdir -p "$(dirname "$OUTPUT")"
productbuild --distribution "$WORK/distribution.xml" \
             --resources "$WORK/resources" \
             --package-path "$WORK/pkgs" \
             "$OUTPUT"

echo "Built $OUTPUT"
