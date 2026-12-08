#!/bin/sh
#
# Assembles the GitHub Pages site: the documentation from docs/ plus the
# firmware binaries and manifests of the latest release. Both must live on the
# same origin, because GitHub release assets are served without CORS headers
# and the browser cannot download them for the web installer.
#
# Requires: gh (with a token in GH_TOKEN) and python3.
set -eu

# gh needs to know the repository when there is no checkout around (local runs).
if [ -n "${GITHUB_REPOSITORY:-}" ]; then
    export GH_REPO="$GITHUB_REPOSITORY"
fi

site="_site"

rm -rf "$site"
mkdir -p "$site/firmware"
cp -r docs/. "$site/"

tag=$(gh release view --json tagName -q .tagName)
version=${tag#v}
echo "Latest release: $tag ($version)"

gh release download "$tag" --pattern "EvLamp-*-esp32.bin" --dir "$site/firmware"
gh release download "$tag" --pattern "EvLamp-*-esp32s3.bin" --dir "$site/firmware"

python3 - "$site" "$version" <<'PY'
import json
import pathlib
import sys

site = pathlib.Path(sys.argv[1])
version = sys.argv[2]

for target, family, title in (("esp32", "ESP32", "ESP32"),
                              ("esp32s3", "ESP32-S3", "ESP32-S3")):
    manifest = {
        "name": f"EvLamp ({title})",
        "version": version,
        "new_install_prompt_erase": True,
        "builds": [{
            "chipFamily": family,
            "parts": [{
                # Relative to the manifest itself, so the site works from any
                # origin, not just the project pages one.
                "path": f"EvLamp-{version}-{target}.bin",
                "offset": 0,
            }],
        }],
    }
    path = site / "firmware" / f"manifest-{target}.json"
    path.write_text(json.dumps(manifest, indent=2) + "\n")
PY

(cd "$site/firmware" && sha256sum *.bin > SHA256SUMS && cat SHA256SUMS)
