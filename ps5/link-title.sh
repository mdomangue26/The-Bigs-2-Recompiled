#!/usr/bin/env bash
# The Bigs 2 - link the PS5 title and package its folder. Adapted from rebluePS5 (BSD-3, ps5/LICENSE.rebluePS5).
#
#   link-title.sh CONFIG OUTPUT [OBJECT | ARCHIVE | -o PATH | other link flags]...
#
# The PS5 build (cmake/TheBigs2Ps5.cmake) makes this CMake's link rule for
# executables, so it receives the runtime's objects and CMake's fully resolved
# static libraries. The link itself is Mihawk's PS5_Vulkan recipe, as
# PS5_VulkanTemplate's ps5/tools/link-title.sh runs it: RADV's release archive,
# the platform layer of the payload SDK (heap, thread and libc wraps), the CRT,
# the AGC import stubs, then the native tool (ELF -> the console's fake SELF)
# and PS5_Vulkan's clean-room libc.prx. CONFIG (written at configure time)
# names those inputs and the title.
#
# The title folder (<dist>/<TITLE_ID>/) gets eboot.bin, sce_sys/ and
# sce_module/libc.prx; OUTPUT is the linked ELF, so CMake sees its target.

set -euo pipefail
export LC_ALL=C # sort and comm must agree on the order
[[ -n ${LINK_TRACE:-} ]] && set -x

config=$1 output=$2
shift 2
# shellcheck source=/dev/null
source "$config" # vulkan, sdk, title_id, title_name, dist, param_template, icon, work

objects=() archives=()
while (($#)); do
    case $1 in
        -o) output=$2; shift 2; continue ;;
        *.o | *.obj) objects+=("$1") ;;
        *.a) archives+=("$1") ;;
        # The SDK's stub libraries (every *.so below) stand for the console's
        # modules; libraries named to a desktop linker add nothing here.
        -l* | -pthread | -Wl,* | -rdynamic | -f* | -O* | -m* | --*) ;;
        *) echo "link-title.sh: ignoring link argument '$1'" >&2 ;;
    esac
    shift
done

# The SDK's own libraries link whole. On the desktop they are shared libraries,
# so every object in them is there; their parts that register themselves with
# static objects (rexxam's bodies, for one) are referenced by nothing, and a
# static link would drop them from the archive.
whole_archives=() rest=()
for a in "${archives[@]}"; do
    case ${a##*/} in
        librex*.a) whole_archives+=("$a") ;;
        *) rest+=("$a") ;;
    esac
done
archives=("${rest[@]}")
if ((${#whole_archives[@]})); then
    whole_archives=(--whole-archive "${whole_archives[@]}" --no-whole-archive)
fi

archive=$vulkan/.deps/native/radv-release/lib/libvulkan_radeon.ps5.a
tool=$vulkan/build/host/ps5-native-tool
native=$vulkan/tooling/native
for file in "$archive" "$tool" "$param_template" "$sdk/bin/prospero-lld" "$vulkan/tools/radv-link.sh" \
        "$vulkan/runtime/libc.prx"; do
    [[ -e $file ]] || { echo "link-title.sh: missing $file (see docs/PS5.md)" >&2; exit 2; }
done
mkdir -p "$work/link/obj" "$work/link/stubs"
export PS5_CLANG=${PS5_CLANG:-$(command -v clang-20 || command -v clang || true)}
cc() { PS5_PAYLOAD_SDK="$sdk" sh "$vulkan/tooling/prospero-clang18" "$@"; }

# The CRT; the C++ runtime is libc++abi's (the runtime throws and catches).
cc -std=c++20 -O2 -fno-exceptions -fno-rtti -c "$native/app_crt.cpp" -o "$work/link/obj/app_crt.o"
# RADV calls AGC, which the SDK has no stubs for: these name its imports.
stub() {
    local library=$1 source=$2
    cc -std=c11 -O2 -fPIC -c "$vulkan/$source" -o "$work/link/obj/${library}_stub.o"
    "$sdk/bin/prospero-lld" --shared -soname "${library}.prx" \
        -o "$work/link/stubs/${library}.so" "$work/link/obj/${library}_stub.o"
}
stub libSceAgc vendor/ps5/sdk/stubs/agc_canary_link_stub.c
stub libSceAgcDriver vendor/ps5/sdk/stubs/agc_driver_canary_link_stub.c

# shellcheck source=/dev/null
source "$vulkan/tools/radv-link.sh"
radv_link_recipe "$vulkan" "$sdk" "$archive" || exit 2

# libc names the recipe does not bind yet but the runtime calls: libc's
# getcwd asks __getcwd, which only libkernel_sys exports, so it faults in a
# title (std::filesystem::current_path, realpath, canonical). The platform
# layer has working versions; bind them and keep the names local, as the
# recipe keeps its own.
platform_symbols=$("$sdk/bin/llvm-nm" --defined-only "$sdk/target/lib/libps5platform.a" 2>/dev/null || true)
extra_local=()
for name in getcwd realpath; do
    if grep -q " T ps5_$name$" <<<"$platform_symbols" &&
            [[ " ${radv_link_flags[*]} " != *" --defsym=$name=ps5_$name "* ]]; then
        radv_link_flags+=("--defsym=$name=ps5_$name")
        extra_local+=("$name")
    fi
done
# The libc names src/platform/ps5_libc.cpp defines stay local too: a
# console module defines some of them, and a title publishes no exports.
extra_local+=(pathconf ffs tempnam timegm backtrace_symbols fork setsid isatty)
# A title must not exit(): it asks the shell to close it
# (src/platform/ps5_title.cpp defines the wrappers).
radv_link_flags+=(--wrap=exit --wrap=_exit --wrap=_Exit)
if ((${#extra_local[@]})); then
    {
        printf '{\n    local:\n'
        printf '        %s;\n' "${extra_local[@]}"
        printf '};\n'
    } > "$work/link/title-local.map"
    radv_link_flags+=(--version-script "$work/link/title-local.map")
fi

# Every error at once: a title link is long, and the first ones hide the rest.
"$sdk/bin/prospero-lld" "${radv_linker_script[@]}" --eh-frame-hdr --error-limit=0 "${radv_link_flags[@]}" \
    --version-script "$native/app-symbols.map" --exclude-libs=ALL \
    -e _start -o "$work/link/llvm-pie.elf" \
    "$work/link/obj/app_crt.o" "${objects[@]}" \
    --start-group "${whole_archives[@]}" "${archives[@]}" --end-group \
    "$work/link/stubs/libSceAgc.so" "$work/link/stubs/libSceAgcDriver.so" \
    "${radv_link_inputs[@]}" \
    --as-needed "$sdk"/target/lib/*.so

# An import that no module a title loads exports is null at run time, and its
# first call jumps to address 0: refuse the title here, not on the console.
null_imports=$(comm -23 \
    <("$sdk/bin/llvm-nm" -D --undefined-only "$work/link/llvm-pie.elf" |
        awk '$1 == "U" { sub(/@.*/, "", $2); print $2 }' | sort -u) \
    <(for library in "$sdk"/target/lib/*.so "$work/link/stubs/libSceAgc.so" "$work/link/stubs/libSceAgcDriver.so"; do
        case ${library##*/} in libkernel_sys.so | libScePosixForWebKit.so) continue ;; esac
        "$sdk/bin/llvm-nm" -D --defined-only "$library" 2>/dev/null | awk '{ print $NF }'
    done | sort -u))
if [[ -n $null_imports ]]; then
    echo "link-title.sh: imports that no module a title loads exports (null at run time): ${null_imports//$'\n'/ }" >&2
    if [[ -z ${TB2_PS5_ALLOW_NULL_IMPORTS:-} ]]; then
        echo "link-title.sh: bind them to the platform layer, or set TB2_PS5_ALLOW_NULL_IMPORTS=1 to accept them" >&2
        exit 1
    fi
fi

"$tool" link --in "$work/link/llvm-pie.elf" --out "$work/eboot.elf.new" \
    --stub-dir "$sdk/target/lib" --stub "$work/link/stubs/libSceAgc.so" \
    --stub "$work/link/stubs/libSceAgcDriver.so" --module-sdk 0x02000009 \
    --companion-sdk 0x08050001 --file-name eboot.elf

# The converter makes one code segment up to the last executable section, so code placed after the
# read-only data (the large code model's .ltext) gives overlapping segments, which cannot load.
python3 - "$work/eboot.elf.new" <<'PY'
import struct, sys
with open(sys.argv[1], "rb") as f:
    data = f.read(64 + 56 * 64)
count = struct.unpack_from("<H", data, 56)[0]
headers = [struct.unpack_from("<IIQQQQQQ", data, 64 + 56 * i) for i in range(count)]
loads = sorted((h[3], h[3] + h[6]) for h in headers if h[0] == 1)
for (start, end), (following, _) in zip(loads, loads[1:]):
    if following < end:
        sys.exit(f"link-title.sh: segments overlap ({start:#x}-{end:#x} and {following:#x}): "
                 "is something built with -mcmodel=large?")
PY

# The title folder.
app="$dist/$title_id"
mkdir -p "$app/sce_sys" "$app/sce_module"
"$tool" self --sign --in "$work/eboot.elf.new" --out "$app/eboot.bin" --magic 0x1D3D154F
"$tool" self --inspect --file "$app/eboot.bin" > /dev/null
# contentVersion: the PS5 release version 1.MMM.BBB as XX.YYY.ZZZ (the game's
# major and minor version, then the PS5 build number from ps5/build-number.txt;
# docs/PS5.md). The console and the stores compare it. Read at link time, so a
# new build number needs no reconfigure. The committed ps5/sce_sys/param.json
# must carry the same value: ProsperoStore's catalog reads contentVersion from
# that file at the release tag, not from the zip.
build_number=$(head -n1 "${build_number_file:-/dev/null}" 2>/dev/null | tr -dc 0-9)
python3 - "$param_template" "$app/sce_sys/param.json" "$title_id" "$title_name" \
    "${app_version:-0.0.0}" "${build_number:-0}" <<'PY'
import json, re, sys
template, out, title_id, name, version, build = sys.argv[1:7]
param = json.load(open(template))
parts = [int(n) for n in re.findall(r"\d+", version)[:2]] + [0, 0]
major, minor = parts[:2]
build = int(build or 0)
if not (major <= 99 and minor <= 999 and build <= 999):
    sys.exit(f"link-title.sh: {version} build {build} does not fit the console's XX.YYY.ZZZ")
content_version = f"{major:02d}.{minor:03d}.{build:03d}"
if param.get("contentVersion") != content_version:
    sys.exit(f"link-title.sh: ps5/sce_sys/param.json has contentVersion "
             f"{param.get('contentVersion')}, but this build is {content_version} "
             f"(version {version}, ps5/build-number.txt {build}). Set it to "
             f"{content_version} and commit it with the build number (docs/PS5.md).")
param["contentVersion"] = content_version
print(f"contentVersion {content_version}")
param["titleId"] = title_id
param["conceptId"] = title_id[4:]
param["contentId"] = f"UP9000-{title_id}_00-THEBIGS2PS500000"
param["localizedParameters"]["en-US"]["titleName"] = name
json.dump(param, open(out, "w"), indent=2)
PY
# A personal icon (icon0.local.png next to the placeholder, ignored by git)
# wins over the placeholder, so it survives rebuilds and stays unpublished.
local_icon="$(dirname "$icon")/icon0.local.png"
[[ -f $local_icon ]] && icon=$local_icon
cp "$icon" "$app/sce_sys/icon0.png"
# The same for the home screen and launch backgrounds (3840x2160 BC7 DDS, made by PS5_Vulkan's
# tools/prepare-assets.sh); without them the title has none.
for picture in pic0 pic1; do
    rm -f "$app/sce_sys/$picture.dds"
    local_picture="$(dirname "$icon")/$picture.local.dds"
    [[ -f $local_picture ]] && cp "$local_picture" "$app/sce_sys/$picture.dds"
done
# The game's shader list (ps5/merge-shaders.py), built on the first start. It holds shader code from
# the game, so git ignores it; without it the shaders are built as they first appear.
rm -rf "$app/shader-seed"
shader_seed="$(dirname "$param_template")/../shader-seed.local"
[[ -d $shader_seed ]] && cp -r "$shader_seed" "$app/shader-seed"
(cd "$vulkan/runtime" && sha256sum --check --strict --quiet libc.prx.sha256)
cp "$vulkan/runtime/libc.prx" "$app/sce_module/libc.prx"
mv "$work/eboot.elf.new" "$output"
radv_revision=$(sed -n 's/^revision: //p' "$(dirname "$(dirname "$archive")")/PROVENANCE.txt" 2>/dev/null || true)
printf '==> %s: %s (eboot.bin %s bytes; RADV %s)\n' "$title_id" "$app" \
    "$(stat -c %s "$app/eboot.bin")" "${radv_revision:0:11}"
