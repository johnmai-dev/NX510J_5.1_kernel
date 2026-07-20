#!/bin/sh
# Build the NX510J qcacld-2.0 module against an already configured 3.11 tree.
set -eu

script_dir=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
kernel_src=$(CDPATH= cd -- "$script_dir/.." && pwd)
wlan_src="$kernel_src/drivers/staging/qcacld-2.0"
kernel_out=${KERNEL_OUT:-${1:-"$kernel_src/out"}}
arch=${ARCH:-arm64}

if test -z "${CROSS_COMPILE:-}"; then
	echo "CROSS_COMPILE must name the AArch64 toolchain prefix." >&2
	echo "Example: CROSS_COMPILE=/path/to/bin/aarch64-linux-android-" >&2
	exit 2
fi

if test ! -f "$kernel_out/Makefile" || test ! -f "$kernel_out/.config"; then
	echo "KERNEL_OUT is not a configured kernel output directory: $kernel_out" >&2
	exit 2
fi

if test ! -f "$wlan_src/Kbuild"; then
	echo "qcacld source is missing: $wlan_src" >&2
	exit 2
fi

jobs=${JOBS:-}
if test -z "$jobs"; then
	jobs=$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 8)
fi

make -C "$kernel_out" \
	M="$wlan_src" \
	ARCH="$arch" \
	CROSS_COMPILE="$CROSS_COMPILE" \
	WLAN_ROOT="$wlan_src" \
	MODNAME=wlan \
	BOARD_PLATFORM=msm8994 \
	CONFIG_QCA_CLD_WLAN=m \
	CONFIG_QCA_WIFI_ISOC=0 \
	CONFIG_QCA_WIFI_2_0=1 \
	WLAN_OPEN_SOURCE=1 \
	-j"$jobs" modules

module="$wlan_src/wlan.ko"
if test ! -f "$module"; then
	echo "Build completed without producing $module" >&2
	exit 1
fi

module_out=${MODULE_OUT:-"$kernel_out/qca_cld_wlan-3.11-v4.4.21.78.ko"}
mkdir -p "$(dirname -- "$module_out")"
cp "$module" "$module_out"

strip_tool="${CROSS_COMPILE}strip"
if command -v "$strip_tool" >/dev/null 2>&1; then
	"$strip_tool" --strip-unneeded "$module_out"
fi

echo "Built: $module_out"
sha256sum "$module_out"
