#!/bin/bash
# Build the game on Linux from your own files. The Windows launcher does these steps there
# (src/launcher/setup.cpp); this is the same sequence for a shell.
#
#   tools/build-linux.sh --disc DIR --eboot FILE --modules DIR [--game-data DIR]
#                        [--data DIR] [--build DIR] [--jobs N]
#
#   --disc       the folder that contains PS3_GAME (read only)
#   --eboot      EBOOT.elf, the disc's EBOOT.BIN as RPCS3 decrypts it
#   --modules    a folder with the ten system modules as RPCS3 decrypts them from system
#                software 4.93 (libsre.prx, ...; src/common/known_inputs.cpp lists them) and
#                flashATRAC.pic; RPCS3's dev_flash/sys/external after decrypting there
#   --game-data  optional: the installed update 01.35 (dev_hdd0/game/BLUS30187) or its regulation.bin
#   --data       where prepared files, generated code and caches go (default: ./local)
#   --build      the build tree (default: ./local/build/release)
#   --jobs       parallel compile jobs (default: all processors)
#
# Needs clang, cmake, ninja, pkg-config, OpenSSL, SDL3, pangocairo, vkd3d (libvkd3d-utils) and
# DXVK native built with SDL3 window support (dxvk-d3d11 and dxvk-dxgi in pkg-config; set
# PKG_CONFIG_PATH if they are in a private prefix). Every input is checked by SHA-256 before use;
# nothing is downloaded and nothing outside --data and --build is written.
#
# Afterwards, once, with a display: <build>/acfa --data <data> --disc <disc> --flash <data>/dev_flash
#   --warm-shaders --shader-manifest data/shader_manifest.txt
set -euo pipefail

root=$(cd "$(dirname "$0")/.." && pwd)
disc="" eboot="" modules="" game_data="" data="$root/local" build="" jobs=$(nproc)
while (($#)); do
	case $1 in
	--disc) disc=$2 ;;
	--eboot) eboot=$2 ;;
	--modules) modules=$2 ;;
	--game-data) game_data=$2 ;;
	--data) data=$2 ;;
	--build) build=$2 ;;
	--jobs) jobs=$2 ;;
	*)
		echo "unknown argument $1" >&2
		exit 2
		;;
	esac
	shift 2
done
[[ -n $disc && -n $eboot && -n $modules ]] || {
	sed -n '2,12p' "$0" >&2
	exit 2
}
build=${build:-$data/build/release}
prepared=$data/game/BLUS30187
mkdir -p "$data/gen/ppu" "$data/gen/spu" "$build"

configure() {
	cmake -S "$root" -B "$build" -G Ninja -DCMAKE_BUILD_TYPE=Release \
		-DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ \
		-DACFA_GEN_DIR="$data/gen/ppu" -DACFA_SPU_GEN_DIR="$data/gen/spu"
}

echo "== tools"
configure
cmake --build "$build" --target acfa-prep acfa-recomp acfa-spurecomp -- -j"$jobs"
"$build/acfa-prep" cpu

echo "== your files"
import=(import --disc "$disc" --eboot "$eboot" --modules-dir "$modules"
	--flash-file "$modules/flashATRAC.pic" --out "$prepared" --flash-out "$data/dev_flash")
[[ -n $game_data ]] && import+=(--game-data "$game_data")
"$build/acfa-prep" "${import[@]}"

echo "== recompile the game's code"
# The module order is the load order (known_inputs.cpp kModules): each gets the next address slot.
emit=(emit "$prepared/eboot.elf" "$data/gen/ppu")
for m in libsre libsail libpamf libdmux libdmuxpamf libadec libvpost libatrac3plus libatxdec libat3dec; do
	emit+=(--module "$prepared/lle/$m.elf")
done
emit+=(--hooks "$root/src/runtime/game/hooks.txt")
"$build/acfa-recomp" "${emit[@]}"

echo "== recompile the SPU programs"
"$build/acfa-prep" spu-records --manifest "$root/data/spu_manifest.txt" --out "$data/spu_cache" "$prepared"
"$build/acfa-spurecomp" "$data/gen/spu" "$data/spu_cache"

echo "== build the game"
configure # again: the generated files exist now, and the game target appears with them
cmake --build "$build" --target acfa -- -j"$jobs"
# The binary that was just built, not an older one left by a failed step.
"$build/acfa" --version
ls -l "$build/acfa"
