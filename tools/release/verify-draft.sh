#!/bin/sh
# Check a signed tag against the reviewed main head, rebuild unsigned
# assets with tools/release/build-unsigned.sh, and compare hashes with a
# downloaded CI directory. Does not sign.
set -eu
# dash and bash both support pipefail; keep the script POSIX otherwise.
# shellcheck disable=SC3040
set -o pipefail
ROOT=$(CDPATH='' cd -- "$(dirname "$0")/../.." && pwd)
PF_TMP_HELPER=$ROOT/tests/lib/tmpclean.sh
# shellcheck disable=SC1090
. "$PF_TMP_HELPER"
BUILD=$ROOT/tools/release/build-unsigned.sh

usage() {
    echo "usage: verify-draft.sh --tag TAG --ci-dir DIR [--main REF] [--version X.Y.Z] [--build N] [--rebuild-out DIR] [--skip-tag-check] [--signer FPR]" >&2
    echo "       verify-draft.sh --compare-only LOCAL-DIR CI-DIR [--tag TAG] [--signer FPR]" >&2
    exit 2
}

compare_only=0
skip_tag=0
tag=
signer=
ci_dir=
local_dir=
main=origin/main
version=1.0.0
build=1
rebuild_out=$ROOT/out/release-unsigned-rebuild

while [ $# -gt 0 ]; do
    case "$1" in
        --compare-only)
            compare_only=1
            if [ $# -lt 3 ]; then
                usage
            fi
            local_dir=$2
            ci_dir=$3
            shift 3
            ;;
        --tag)
            [ $# -ge 2 ] || usage
            tag=$2
            shift 2
            ;;
        --ci-dir)
            [ $# -ge 2 ] || usage
            ci_dir=$2
            shift 2
            ;;
        --main)
            [ $# -ge 2 ] || usage
            main=$2
            shift 2
            ;;
        --version)
            [ $# -ge 2 ] || usage
            version=$2
            shift 2
            ;;
        --build)
            [ $# -ge 2 ] || usage
            build=$2
            shift 2
            ;;
        --rebuild-out)
            [ $# -ge 2 ] || usage
            rebuild_out=$2
            shift 2
            ;;
        --skip-tag-check)
            skip_tag=1
            shift
            ;;
        --signer)
            [ $# -ge 2 ] || usage
            signer=$2
            shift 2
            ;;
        -h|--help)
            usage
            ;;
        *)
            usage
            ;;
    esac
done

pf_list_files() {
    _dir=$1
    if [ ! -d "$_dir" ]; then
        echo "not a directory: $_dir" >&2
        return 1
    fi
    if [ -n "$(find "$_dir" -mindepth 1 -type l -print)" ]; then
        echo "symlink in $_dir" >&2
        return 1
    fi
    (cd "$_dir" && find . -type f | sed 's|^\./||' | LC_ALL=C sort)
}

pf_file_sha() {
    sha256sum "$1" | awk '{ print $1 }'
}

pf_check_sums() {
    _dir=$1
    _label=$2
    _sumlog=$3
    if [ ! -f "$_dir/SHA256SUMS" ]; then
        echo "$_label missing SHA256SUMS" >&2
        return 1
    fi
    if ! (cd "$_dir" && sha256sum -c SHA256SUMS) >"$_sumlog" 2>&1; then
        echo "$_label SHA256SUMS does not match its files" >&2
        cat "$_sumlog" >&2
        return 1
    fi
    return 0
}

pf_compare_dirs() {
    _local=$1
    _ci=$2
    _bad=0
    _work=$(mktemp -d "${TMPDIR:-/tmp}/vfycmp.XXXXXX")
    pf_tmp_register "$_work"
    if ! pf_check_sums "$_local" "local" "$_work/sum-local"; then
        _bad=1
    fi
    if ! pf_check_sums "$_ci" "ci" "$_work/sum-ci"; then
        _bad=1
    fi
    if ! pf_list_files "$_local" > "$_work/local"; then
        rm -rf "$_work"
        return 1
    fi
    if ! pf_list_files "$_ci" > "$_work/ci"; then
        rm -rf "$_work"
        return 1
    fi
    comm -23 "$_work/local" "$_work/ci" > "$_work/onlylocal"
    comm -13 "$_work/local" "$_work/ci" > "$_work/onlyci"
    if [ -s "$_work/onlylocal" ]; then
        while IFS= read -r _n; do
            echo "missing in ci: $_n" >&2
        done < "$_work/onlylocal"
        _bad=1
    fi
    if [ -s "$_work/onlyci" ]; then
        while IFS= read -r _n; do
            echo "extra in ci: $_n" >&2
        done < "$_work/onlyci"
        _bad=1
    fi
    comm -12 "$_work/local" "$_work/ci" > "$_work/both"
    while IFS= read -r _n; do
        [ -n "$_n" ] || continue
        _hl=$(pf_file_sha "$_local/$_n")
        _hc=$(pf_file_sha "$_ci/$_n")
        if [ "$_hl" != "$_hc" ]; then
            echo "mismatch: $_n" >&2
            echo "  local $_hl" >&2
            echo "  ci    $_hc" >&2
            _bad=1
        fi
    done < "$_work/both"
    rm -rf "$_work"
    if [ "$_bad" -ne 0 ]; then
        return 1
    fi
    echo "assets match"
    if [ "$compare_only" = 1 ] || [ "$skip_tag" = 1 ]; then
        echo "rehearsal only, not for signing"
    else
        echo "next: PF_SIGN_RELEASE=1 tools/release/sign.sh --version $version --build $build --min-from MIN --zimage $_ci/zImage --dtb $_ci/sun8i-a33-pf1007-emmc.dtb --initrd $_ci/uInitrd --out DIR --issued-at N --prev-issued-at PREV"
    fi
    return 0
}

pf_fpr_norm() {
    printf '%s' "$1" | tr -d ' \t' | tr 'a-f' 'A-F'
}

pf_fpr_ok() {
    _f=$1
    case "$_f" in
        ""|*[!0-9A-F]*) return 1 ;;
    esac
    _n=${#_f}
    [ "$_n" -eq 40 ] || [ "$_n" -eq 64 ]
}

pf_validsig_fpr() {
    printf '%s\n' "$1" | awk '
        $1 == "[GNUPG:]" && $2 == "VALIDSIG" {
            sign = $3
            prim = $12
            if (prim != "") print prim
            else print sign
            exit
        }
    '
}

pf_check_tag() {
    if [ -z "$tag" ]; then
        usage
    fi
    signer_n=
    if [ -n "$signer" ]; then
        signer_n=$(pf_fpr_norm "$signer")
        if ! pf_fpr_ok "$signer_n"; then
            echo "invalid --signer fingerprint" >&2
            exit 1
        fi
    fi
    git -C "$ROOT" -c gpg.minTrustLevel=fully verify-tag "$tag"
    if [ -n "$signer" ]; then
        _raw=$(git -C "$ROOT" -c gpg.minTrustLevel=fully verify-tag --raw "$tag" 2>&1) || {
            printf '%s\n' "$_raw" >&2
            exit 1
        }
        got=$(pf_validsig_fpr "$_raw")
        got_n=$(pf_fpr_norm "$got")
        if [ -z "$got_n" ] || [ "$got_n" != "$signer_n" ]; then
            echo "signer fingerprint mismatch" >&2
            exit 1
        fi
    fi
    tag_commit=$(git -C "$ROOT" rev-parse "${tag}^{commit}")
    main_commit=$(git -C "$ROOT" rev-parse "${main}^{commit}")
    if [ "$tag_commit" != "$main_commit" ]; then
        echo "tag $tag is $tag_commit, $main is $main_commit" >&2
        exit 1
    fi
    head_commit=$(git -C "$ROOT" rev-parse HEAD)
    if [ "$head_commit" != "$tag_commit" ]; then
        echo "HEAD $head_commit is not tag $tag ($tag_commit)" >&2
        exit 1
    fi
    echo "tag $tag verified at $tag_commit ($main)"
}

if [ "$compare_only" = 1 ]; then
    if [ -z "$local_dir" ] || [ -z "$ci_dir" ]; then
        usage
    fi
    local_dir=$(realpath -m "$local_dir")
    ci_dir=$(realpath -m "$ci_dir")
    if [ "$skip_tag" != 1 ] && [ -n "$tag" ]; then
        pf_check_tag
    fi
    pf_compare_dirs "$local_dir" "$ci_dir"
    exit 0
fi

if [ -z "$ci_dir" ]; then
    usage
fi
ci_dir=$(realpath -m "$ci_dir")
if [ ! -d "$ci_dir" ]; then
    echo "not a directory: $ci_dir" >&2
    exit 1
fi

if [ "$skip_tag" != 1 ]; then
    pf_check_tag
fi

rebuild_out=$(realpath -m "$rebuild_out")
"$BUILD" --version "$version" --build "$build" --out "$rebuild_out"
pf_compare_dirs "$rebuild_out" "$ci_dir"
