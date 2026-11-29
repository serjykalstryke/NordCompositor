#!/usr/bin/env bash
set -Eeuo pipefail

cd "$(dirname "$0")/.."

output="$(realpath -m "${1:-$HOME/Development/NordPackages}")"
sdk="${CUTEFISH_SDK:-$HOME/Development/NordCompositor-SDK/usr}"
revision="$(git rev-parse --short=12 HEAD)"

original_packages=(
    "$HOME/Development/NordCompositor-Diagnostics/original-packages"/cutefish-compositor_*.deb
)

original="${UPSTREAM_COMPOSITOR_PACKAGE:-${original_packages[0]}}"

test -f "$original"
test -d "$sdk"

if [[ -n "$(git status --porcelain --untracked-files=no)" ]]; then
    echo "Commit tracked source changes before packaging."
    exit 1
fi

test "$(dpkg-deb -f "$original" Package)" = cutefish-compositor
test "$(dpkg-deb -f "$original" Architecture)" = amd64

upstream_version="$(dpkg-deb -f "$original" Version)"
version="${upstream_version}+nordgit${revision}"

mkdir -p "$output"

# Build and validate the compositor.
cmake -S . -B build -G Ninja \
    -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_PREFIX_PATH="$sdk" \
    -DBUILD_TESTING=ON

cmake --build build --parallel "${BUILD_JOBS:-6}"

ctest --test-dir build \
    -R '^accelerator_test$' \
    --output-on-failure

help="$(./build/cutefish-compositor --help)"
grep -q -- '--appliance' <<< "$help"

# Stage the upstream package and our replacement executable.
work="$(mktemp -d)"
trap 'rm -rf "$work"' EXIT

dpkg-deb -R "$original" "$work/package"

DESTDIR="$work/install" \
    cmake --install build --prefix /usr --strip

binary="$work/install/usr/bin/cutefish-compositor"
test -x "$binary"

# Reject embedded development-machine library paths.
if readelf -d "$binary" | grep -E 'RPATH|RUNPATH' | grep -F "$HOME"; then
    echo "Unexpected development runtime path."
    exit 1
fi

needed() {
    readelf -d "$1" |
        sed -n 's/.*Shared library: \[\(.*\)\]/\1/p' |
        sort -u
}

additions="$(comm -13 \
    <(needed "$work/package/usr/bin/cutefish-compositor") \
    <(needed "$binary"))"

if [[ -n "$additions" ]]; then
    echo "Unexpected new dependencies:"
    echo "$additions"
    exit 1
fi

install -m755 "$binary" \
    "$work/package/usr/bin/cutefish-compositor"

sed -i "s/^Version:.*/Version: $version/" \
    "$work/package/DEBIAN/control"

# Record exact source and upstream package provenance.
doc="$work/package/usr/share/doc/cutefish-compositor"

mkdir -p "$doc"

git rev-parse HEAD > "$doc/nord-source-revision"
printf '%s\n' "$upstream_version" > "$doc/upstream-package-version"
sha256sum "$original" | cut -d ' ' -f1 \
    > "$doc/upstream-package.sha256"

# Refresh package checksums.
(
    cd "$work/package"
    find . -path ./DEBIAN -prune -o -type f -print0 |
        sort -z |
        xargs -0 md5sum |
        sed 's/  \.\//  /' > DEBIAN/md5sums
)

filename="cutefish-compositor_${version}_amd64.deb"

dpkg-deb --root-owner-group --build \
    "$work/package" "$work/$filename"

mv "$work/$filename" "$output/$filename"

(
    cd "$output"
    sha256sum "$filename" > "$filename.sha256"
    sha256sum -c "$filename.sha256"
)

echo "Package: $output/$filename"
