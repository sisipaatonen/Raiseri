#!/usr/bin/env bash
# Builds the Raiseri installer from a finished CMake build.
#
#   installer/build_pkg.sh <build folder> <output folder>
#
# The plugin is signed without an Apple certificate, which is enough for your own
# Mac. macOS asks you to approve the installer once in System Settings.
set -euo pipefail

HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
BUILD="$1" OUT="$2"
VERSION="$(head -1 "${HERE}/../VERSION")"
WORK="$(mktemp -d)"
trap 'rm -rf "${WORK}"' EXIT

mkdir -p "${WORK}/root/Library/Audio/Plug-Ins/Components" "${WORK}/pkgs" "${OUT}"
PLUGIN="${WORK}/root/Library/Audio/Plug-Ins/Components/Raiseri.component"
ditto "${BUILD}/Raiseri_artefacts/Release/AU/Raiseri.component" "${PLUGIN}"
codesign --force --sign - "${PLUGIN}"
codesign --verify --strict "${PLUGIN}"

pkgbuild --quiet --root "${WORK}/root" --scripts "${HERE}/scripts" \
  --identifier com.raiseri.plugin --version "${VERSION}" --install-location / "${WORK}/pkgs/raiseri.pkg"
sed "s/@VERSION@/${VERSION}/g" "${HERE}/distribution.xml" > "${WORK}/distribution.xml"
productbuild --distribution "${WORK}/distribution.xml" --package-path "${WORK}/pkgs" \
  --resources "${HERE}/resources" "${OUT}/Raiseri-${VERSION}.pkg"
ls -lh "${OUT}/Raiseri-${VERSION}.pkg"
