#!/usr/bin/env bash
# Fetch and SHA-256 verify bundled release instruments for OpenLoops Studio (Linux x86_64):
#   - Dexed v1.1.1 (CLAP, GPL-3.0)
#   - OB-Xf v1.0.3 (CLAP + factory patches/themes, GPL-3.0)
#   - FluidR3Mono_GM.sf3 (General MIDI SoundFont, MIT)
#
# Usage: scripts/fetch-bundled-content.sh <output-dir>

set -euo pipefail

OUT_DIR="${1:-build-bundled-content}"
mkdir -p "${OUT_DIR}/clap" "${OUT_DIR}/bundled-share" "${OUT_DIR}/soundfonts" "${OUT_DIR}/licenses"

TMP_DIR="$(mktemp -d)"
trap 'rm -rf "${TMP_DIR}"' EXIT

download_and_verify() {
	local url="$1"
	local dest="$2"
	local expected_sha="$3"
	echo "Fetching ${url} ..."
	curl -fL --retry 3 --retry-delay 2 -o "${dest}" "${url}"
	local actual_sha
	actual_sha="$(sha256sum "${dest}" | awk '{print $1}')"
	if [ "${actual_sha}" != "${expected_sha}" ]; then
		echo "ERROR: SHA-256 mismatch for ${url}" >&2
		echo "  expected: ${expected_sha}" >&2
		echo "  actual:   ${actual_sha}" >&2
		exit 1
	fi
}

# 1. FluidR3Mono_GM.sf3 (MIT, MuseScore 3.x)
download_and_verify \
	"https://raw.githubusercontent.com/musescore/MuseScore/3.x/share/sound/FluidR3Mono_GM.sf3" \
	"${OUT_DIR}/soundfonts/FluidR3Mono_GM.sf3" \
	"2aacd036d7058d40a371846ef2f5dc5f130d648ab3837fe2626591ba49a71254"

# 2. Dexed v1.1.1 (GPL-3.0, CLAP binary + LICENSE)
download_and_verify \
	"https://github.com/asb2m10/dexed/releases/download/v1.1.1/Dexed-1.1.1-lnx.zip" \
	"${TMP_DIR}/dexed.zip" \
	"54127bb66a88e5dff23001d2c4141b47da233f71290b02be070e3f7326cb7ba6"
unzip -q -j "${TMP_DIR}/dexed.zip" "Dexed.clap" -d "${OUT_DIR}/clap"
chmod 755 "${OUT_DIR}/clap/Dexed.clap"
unzip -q -p "${TMP_DIR}/dexed.zip" "LICENSE" > "${OUT_DIR}/licenses/Dexed-LICENSE.txt"

# 3. OB-Xf v1.0.3 (GPL-3.0, CLAP binary + factory patches/themes)
download_and_verify \
	"https://github.com/surge-synthesizer/OB-Xf/releases/download/v1.0.3/ob-xf-Linux-v1.0.3.deb" \
	"${TMP_DIR}/obxf.deb" \
	"c61077525634be5c96693f81326ab6b29b5bbb4f8e8fd3a0482b9bb827898853"
mkdir -p "${TMP_DIR}/obxf_ext"
dpkg-deb -x "${TMP_DIR}/obxf.deb" "${TMP_DIR}/obxf_ext"
cp -f "${TMP_DIR}/obxf_ext/usr/lib/clap/OB-Xf.clap" "${OUT_DIR}/clap/OB-Xf.clap"
chmod 755 "${OUT_DIR}/clap/OB-Xf.clap"
if [ -d "${TMP_DIR}/obxf_ext/usr/share/Surge Synth Team/OB-Xf" ]; then
	mkdir -p "${OUT_DIR}/bundled-share/Surge Synth Team"
	cp -a "${TMP_DIR}/obxf_ext/usr/share/Surge Synth Team/OB-Xf" \
		"${OUT_DIR}/bundled-share/Surge Synth Team/"
fi

echo "Bundled content staged in ${OUT_DIR}:"
du -sh "${OUT_DIR}/clap" "${OUT_DIR}/bundled-share" "${OUT_DIR}/soundfonts" "${OUT_DIR}/licenses"
