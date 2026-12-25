#!/bin/sh
# Fetch a pinned geosite-inspector revision and install only libgeosite's
# public header, license, and selected binary artifact. Source stays ignored.
set -eu

mode=${1:-static}
case "$mode" in static|dynamic|both) ;; *) echo "Usage: $0 [static|dynamic|both]" >&2; exit 2 ;; esac

script_dir=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
revision=${GEOSITE_COMMIT:-c6a69130d1c08f20328b6a18a5dacaa1c44e453d}
install_dir=${LOCAL_GEOSITE_INSTALL:-"$script_dir/geosite/install"}
source_dir=${GEOSITE_SOURCE_DIR:-"$script_dir/geosite/source"}
core_header=${SMARTDNS_GEOSITE_HEADER:-"$script_dir/../src/include/smartdns/geosite.h"}
core_license="$script_dir/LICENSE-libgeosite"
compiler=${CC:-cc}
target=$($compiler -dumpmachine) || { echo "Cannot identify GeoSite compiler target" >&2; exit 1; }
build_id="$revision $target"

check_header() {
    if [ -f "$core_header" ] && ! cmp -s "$core_header" "$1"; then
        echo "libgeosite API header differs from the pinned source: $core_header" >&2
        exit 1
    fi
}
check_license() {
    if [ -f "$core_license" ] && ! cmp -s "$core_license" "$1"; then
        echo "libgeosite license differs from the pinned source" >&2
        exit 1
    fi
}

ready=1
[ -f "$install_dir/.geosite-commit" ] &&
    [ "$(cat "$install_dir/.geosite-commit")" = "$build_id" ] &&
    [ -f "$install_dir/include/geosite.h" ] &&
    [ -f "$install_dir/share/licenses/libgeosite/LICENSE" ] || ready=0
if [ "$mode" != dynamic ] && [ ! -f "$install_dir/lib/libgeosite.a" ]; then ready=0; fi
if [ "$mode" != static ] && [ ! -f "$install_dir/lib/libgeosite.so" ]; then ready=0; fi
if [ "$ready" = 1 ]; then
    check_header "$install_dir/include/geosite.h"
    check_license "$install_dir/share/licenses/libgeosite/LICENSE"
    exit 0
fi

if [ -n "${GEOSITE_SOURCE_DIR:-}" ]; then
    [ -d "$source_dir/.git" ] || { echo "GEOSITE_SOURCE_DIR must be a Git checkout" >&2; exit 1; }
else
    if [ ! -d "$source_dir/.git" ]; then
        [ ! -e "$source_dir" ] || { echo "Unexpected GeoSite source directory: $source_dir" >&2; exit 1; }
        mkdir -p "$(dirname "$source_dir")"
        git init -q "$source_dir"
        git -C "$source_dir" remote add origin https://github.com/onion83/geosite-inspector.git
    fi
    if [ "$(git -C "$source_dir" rev-parse HEAD 2>/dev/null || true)" != "$revision" ]; then
        [ -z "$(git -C "$source_dir" status --porcelain --untracked-files=no)" ] || {
            echo "GeoSite source has local changes; refusing to switch revision" >&2; exit 1;
        }
        git -C "$source_dir" fetch --depth 1 origin "$revision"
        git -C "$source_dir" checkout -q --detach "$revision"
    fi
fi

[ "$(git -C "$source_dir" rev-parse HEAD)" = "$revision" ] || {
    echo "GeoSite source revision does not match $revision" >&2; exit 1;
}
[ -z "$(git -C "$source_dir" status --porcelain --untracked-files=no)" ] || {
    echo "GeoSite source has uncommitted changes" >&2; exit 1;
}
check_header "$source_dir/include/geosite.h"
check_license "$source_dir/LICENSE"

if [ -f "$source_dir/build/.smartdns-toolchain" ] &&
    [ "$(cat "$source_dir/build/.smartdns-toolchain")" != "$target" ]; then
    if [ -n "${GEOSITE_SOURCE_DIR:-}" ]; then
        echo "GEOSITE_SOURCE_DIR contains artifacts for another compiler target" >&2
        exit 1
    fi
    make -C "$source_dir" clean
fi

if [ "$mode" != dynamic ]; then
    make -C "$source_dir" CC="$compiler" build/libgeosite.a
fi
if [ "$mode" != static ]; then
    make -C "$source_dir" CC="$compiler" build/libgeosite.so
fi
mkdir -p "$source_dir/build"
printf '%s\n' "$target" > "$source_dir/build/.smartdns-toolchain"

mkdir -p "$install_dir/lib" "$install_dir/include" "$install_dir/share/licenses/libgeosite"
copy_if_changed() {
    cmp -s "$1" "$2" || cp "$1" "$2"
}
copy_if_changed "$source_dir/include/geosite.h" "$install_dir/include/geosite.h"
copy_if_changed "$source_dir/LICENSE" "$install_dir/share/licenses/libgeosite/LICENSE"
if [ "$mode" != dynamic ]; then
    copy_if_changed "$source_dir/build/libgeosite.a" "$install_dir/lib/libgeosite.a"
fi
if [ "$mode" != static ]; then
    copy_if_changed "$source_dir/build/libgeosite.so" "$install_dir/lib/libgeosite.so"
fi
if [ -f "$install_dir/.geosite-commit" ] &&
    [ "$(cat "$install_dir/.geosite-commit")" != "$build_id" ]; then
    if [ "$mode" = static ]; then rm -f "$install_dir/lib/libgeosite.so"; fi
    if [ "$mode" = dynamic ]; then rm -f "$install_dir/lib/libgeosite.a"; fi
fi
printf '%s\n' "$build_id" > "$install_dir/.geosite-commit"
