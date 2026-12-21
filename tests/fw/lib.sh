# shellcheck shell=sh
# Shared helpers for tests/fw. Source after ROOT is set.

PF_TMP_HELPER=$ROOT/tests/lib/tmpclean.sh
# shellcheck disable=SC1090
. "$PF_TMP_HELPER"
stub_list_sources() {
    _sl_root=$1
    _sl_image=$2
    # Callers that omit the frame directory get a private temp tree.
    # The default must not be the repository out/frame.
    if [ -n "${3:-}" ]; then
        _sl_frame=$3
    else
        _sl_frame=$(mktemp -d "${TMPDIR:-/tmp}/frame-list.XXXXXX")
        pf_tmp_register "$_sl_frame"
        # gen.sh resolves @FRAME@ from this, so the stubs are found there.
        PF_FRAME_DIR=$_sl_frame
        export PF_FRAME_DIR
    fi
    mkdir -p "$_sl_image" "$_sl_frame"
    while read -r _sl_kind _sl_tgt _sl_src _sl_rest; do
        case "$_sl_kind" in
            file) ;;
            *) continue ;;
        esac
        [ -n "$_sl_src" ] || continue
        _sl_path=$(printf '%s\n' "$_sl_src" | sed -e "s|@IMAGE@|$_sl_image|g" -e "s|@FRAME@|$_sl_frame|g")
        case "$_sl_path" in
            /*) ;;
            *) _sl_path=$_sl_root/$_sl_path ;;
        esac
        if [ -e "$_sl_path" ]; then
            continue
        fi
        mkdir -p "$(dirname "$_sl_path")"
        printf 'stub\n' > "$_sl_path"
    done < "$_sl_root/image/initramfs/list.txt.in"
    # Dev-console gen.sh appends this binary. It is not in list.txt.in.
    # A missing source fails the release-manifest check on a dev list.
    if [ ! -e "$_sl_frame/pf1007-snd" ]; then
        printf 'stub\n' > "$_sl_frame/pf1007-snd"
    fi
    # gen.sh pins boot0 from a just-built u-boot-emmc.bin. Tests that do
    # not supply a real eMMC U-Boot still need a regular-file fixture.
    if [ ! -e "$_sl_image/u-boot-emmc.bin" ]; then
        printf 'u-boot-emmc-fixture\n' > "$_sl_image/u-boot-emmc.bin"
    fi
}

make_uinitrd() {
    _mu_tree=$1
    _mu_dest=$2
    (cd "$_mu_tree" && find . -print | cpio -o -H newc --quiet) | gzip -n > "$_mu_dest.payload"
    dd if=/dev/zero of="$_mu_dest" bs=64 count=1 status=none
    cat "$_mu_dest.payload" >> "$_mu_dest"
    rm -f "$_mu_dest.payload"
}

make_script_root() {
    _ms_fake=$1
    mkdir -p "$_ms_fake"
    ln -s "$ROOT/image" "$_ms_fake/image"
    ln -s "$ROOT/docker" "$_ms_fake/docker"
    ln -s "$ROOT/tools" "$_ms_fake/tools"
    ln -s "$ROOT/tests" "$_ms_fake/tests"
}

write_fake_docker() {
    _wd_bin=$1
    _wd_log=$2
    _wd_root=$3
    mkdir -p "$_wd_bin"
    : > "$_wd_log"
    cat > "$_wd_bin/docker" << EOF
#!/bin/sh
printf '%s\\n' "\$*" >> '$_wd_log'
if [ "\$1" = image ] && [ "\$2" = inspect ]; then
    exit 0
fi
if [ "\$1" = build ]; then
    exit 0
fi
if [ "\$1" != run ]; then
    exit 0
fi
saw_mkimage=0
d_next=0
mk_out=
for a in "\$@"; do
    if [ "\$d_next" = 1 ]; then
        d_next=0
        continue
    fi
    if [ "\$a" = mkimage ]; then
        saw_mkimage=1
        continue
    fi
    if [ "\$saw_mkimage" = 1 ] && [ "\$a" = -d ]; then
        d_next=1
        continue
    fi
    if [ "\$saw_mkimage" = 1 ]; then
        mk_out=\$a
    fi
done
if [ "\$saw_mkimage" = 1 ] && [ -n "\$mk_out" ]; then
    case "\$mk_out" in
        /src/*) mk_host='$_wd_root'/\${mk_out#/src/} ;;
        /*) mk_host=\$mk_out ;;
        *) mk_host='$_wd_root'/\$mk_out ;;
    esac
    mkdir -p "\$(dirname "\$mk_host")"
    printf 'stub-mkimage\\n' > "\$mk_host"
fi
exit 0
EOF
    chmod +x "$_wd_bin/docker"
}

anchor_has() {
    _ah_file=$1
    _ah_id=$2
    _ah_needle=$3
    awk -v id="$_ah_id" -v needle="$_ah_needle" '
        index($0, "# mutation-anchor: " id "-end") { inside = 0; next }
        index($0, "# mutation-anchor: " id) && !index($0, "# mutation-anchor: " id "-") {
            inside = 1
            next
        }
        inside && index($0, needle) { found = 1 }
        END { exit found ? 0 : 1 }
    ' "$_ah_file"
}
