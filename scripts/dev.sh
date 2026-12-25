#!/usr/bin/env bash
# Linux developer loop: configure, build and test one preset (CMakePresets.json).
#
#   scripts/dev.sh                          # linux-debug -> build/linux-debug, then ctest
#   scripts/dev.sh --preset linux-release
#   scripts/dev.sh --golden                 # also run the golden-image cases
#   scripts/dev.sh --no-test --target aether-editor -j 3
#   scripts/dev.sh --git-deps               # where GitHub tarball downloads are blocked
#   scripts/dev.sh -- -DAE_WERROR=ON        # everything after -- goes to the configure step
#
# FETCHCONTENT_SOURCE_DIR_<NAME> environment variables are passed on to CMake, so a
# dependency can come from a local directory. --git-deps (or AE_GIT_DEPS=1) does that for every
# URL-downloaded dependency in cmake/deps, cloning it with git into build/_gitdeps.
# Without a DISPLAY the tests run under xvfb-run (if installed).
set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
preset=linux-debug
golden=0
run_tests=1
git_deps=${AE_GIT_DEPS:-0}
jobs=""
targets=()
cmake_args=()

usage() { sed -n '2,/^set /{/^#/s/^# \{0,1\}//p}' "${BASH_SOURCE[0]}"; }
need_value() { [ "$1" -ge 2 ] || { echo "dev.sh: $2 needs a value" >&2; exit 2; }; }

while [ $# -gt 0 ]; do
    case $1 in
        --preset)   need_value $# "$1"; preset=$2; shift ;;
        --target)   need_value $# "$1"; targets+=("$2"); shift ;;
        -j|--jobs)  need_value $# "$1"; jobs=$2; shift ;;
        --golden)   golden=1 ;;
        --no-test)  run_tests=0 ;;
        --git-deps) git_deps=1 ;;
        -h|--help)  usage; exit 0 ;;
        --)         shift; cmake_args+=("$@"); break ;;
        *)          echo "dev.sh: unknown argument '$1' (--help)" >&2; exit 2 ;;
    esac
    shift
done

build="$root/build/$preset"

# clone <name> <repo url> <commit or tag>: shallow checkout in build/_gitdeps/<name>.
clone() {
    local dir="$root/build/_gitdeps/$1"
    if [ "$(cat "$dir/.aether-rev" 2>/dev/null || true)" != "$3" ]; then
        echo "[dev] git fetch $2 @ $3"
        rm -rf "$dir"
        git init -q "$dir"
        git -C "$dir" fetch -q --depth 1 "$2" "$3"
        git -C "$dir" -c advice.detachedHead=false checkout -q FETCH_HEAD
        echo "$3" > "$dir/.aether-rev"
    fi
}

if [ "$git_deps" = 1 ]; then
    # "<name> <owner/repo> <rev>" for each FetchContent_Declare that downloads from GitHub by URL.
    deps=$(awk '
        /FetchContent_Declare\(/ { name = $0; sub(/.*FetchContent_Declare\(/, "", name); sub(/[ )].*/, "", name) }
        $1 == "URL" && $2 ~ /github\.com/ {
            split($2, p, "/")
            rev = p[6] == "releases" ? p[8] : p[7]
            sub(/\.tar\..z.*$/, "", rev)
            print name, p[4] "/" p[5], rev
        }' "$root"/cmake/deps/*.cmake)
    while read -r name repo rev; do
        [ -n "$name" ] || continue
        var="FETCHCONTENT_SOURCE_DIR_${name^^}"
        if [ -z "${!var:-}" ]; then
            clone "$name" "https://github.com/$repo.git" "$rev"
            cmake_args+=("-D$var=$root/build/_gitdeps/$name")
        fi
    done <<< "$deps"
fi

for var in $(compgen -e | grep '^FETCHCONTENT_SOURCE_DIR_' || true); do
    cmake_args+=("-D$var=${!var}")
done
[ "$golden" = 1 ] && cmake_args+=(-DAE_GOLDEN_TESTS=ON)
if command -v ccache >/dev/null; then
    cmake_args+=(-DCMAKE_C_COMPILER_LAUNCHER=ccache -DCMAKE_CXX_COMPILER_LAUNCHER=ccache)
fi

cd "$root"
if ! cmake --preset "$preset" ${cmake_args[@]+"${cmake_args[@]}"}; then
    [ "$git_deps" = 1 ] || echo "[dev] If a dependency download failed, try: scripts/dev.sh --git-deps" >&2
    exit 1
fi

build_args=(--build "$build")
[ -n "$jobs" ] && build_args+=(--parallel "$jobs")
[ ${#targets[@]} -gt 0 ] && build_args+=(--target "${targets[@]}")
cmake "${build_args[@]}" -- -k 0 # keep going: report every error in one run

if [ "$run_tests" = 1 ]; then
    runner=()
    if [ -z "${DISPLAY:-}" ] && command -v xvfb-run >/dev/null; then
        runner=(xvfb-run -a -s "-screen 0 1920x1080x24")
    fi
    test_args=(--test-dir "$build" -j "${jobs:-4}" --output-on-failure --no-tests=error)
    [ "$golden" = 1 ] || test_args+=(-LE golden)
    ${runner[@]+"${runner[@]}"} ctest "${test_args[@]}"
fi
echo "[dev] OK -> $build/bin"
