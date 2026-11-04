#!/bin/sh
# Check a firmware directory against image/firmware.sha256.
# POSIX sh. External commands are sha256sum, awk, sed, grep, cat, mkdir, cp,
# and printf, so the frame installer can run this under busybox.
# PF_FIRMWARE_MANIFEST, when set, replaces the default manifest path.
set -eu

dir=${1:?}
report=${2:-}

if [ -n "${PF_FIRMWARE_MANIFEST:-}" ]; then
    manifest=$PF_FIRMWARE_MANIFEST
else
    manifest=${0%/*}/../../image/firmware.sha256
fi

if [ ! -d "$dir" ]; then
    printf 'not a directory: %s\n' "$dir" >&2
    exit 1
fi
if [ ! -f "$manifest" ]; then
    printf 'missing manifest: %s\n' "$manifest" >&2
    exit 1
fi

warn=0
if [ -n "$report" ]; then
    printf '' > "$report"
fi

note() {
    printf '%s\n' "$1"
    if [ -n "$report" ]; then
        printf '%s\n' "$1" >> "$report"
    fi
    warn=1
}

for name in \
    aic_userconfig_8800dc.txt \
    fmacfw_calib_8800dc_h_u02.bin \
    fmacfw_patch_8800dc_h_u02.bin \
    fmacfw_patch_tbl_8800dc_h_u02.bin \
    fw_adid_8800dc_u02h.bin \
    fw_patch_8800dc_u02h.bin \
    fw_patch_table_8800dc_u02h.bin
do
    if [ ! -f "$dir/$name" ]; then
        printf 'missing required firmware %s\n' "$name" >&2
        exit 1
    fi
done

if [ ! -f "$dir/silead/gsl_m86_hd.fw" ]; then
    note "WARNING: missing touch firmware silead/gsl_m86_hd.fw; continuing"
fi

names=$(awk 'NF >= 2 && $1 ~ /^[0-9a-f]{64}$/ && !seen[$2]++ { print $2 }' "$manifest")
for name in $names; do
    if [ ! -f "$dir/$name" ]; then
        continue
    fi
    hash=$(sha256sum "$dir/$name" | awk '{ print $1 }')
    if awk -v n="$name" -v h="$hash" '
        $1 ~ /^[0-9a-f]{64}$/ && $2 == n && $1 == h { found = 1 }
        END { exit found ? 0 : 1 }
    ' "$manifest"; then
        :
    else
        note "WARNING: unknown firmware hash $name $hash; continuing"
    fi
done

if [ -n "$report" ] && [ "$warn" = 0 ]; then
    printf 'OK\n' >> "$report"
fi
exit 0
