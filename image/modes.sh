# shellcheck shell=sh
# Modes for the p1 and p2 populate trees. Source this; do not execute it.
# No work at source time.
#
# A caller umask must not change partition inodes. chmod is the record
# (umask cannot add bits the source lacks). Directories are 0755.
# Regular files are 0644, except zImage, which the boot partition
# already stores as 0755. The 0644 files include BUILDINFO, SHA256SUMS,
# firstboot/.present, pfboot/boot.cmd, config/photo_dir, and config/prefs.txt.

# $1 mode (for example 0644). Remaining arguments are paths.
pf_populate_chmod() {
    _pc_mode=$1
    shift
    # mutation-anchor: populate-file-mode
    chmod "$_pc_mode" "$@"
    # mutation-anchor: populate-file-mode-end
}

# Copy $1 into $2 in LC_ALL=C path order and pin atime/mtime to $3
# (default 0). mke2fs -d reads this tree. Directory entries are mkdir'd,
# so their modes are set here rather than taken from the source tree.
pf_stage_sorted() {
    _src=$1
    _dst=$2
    _st_epoch=${3:-0}
    rm -rf "$_dst"
    mkdir -p "$_dst"
    # mutation-anchor: stage-root-mode
    pf_populate_chmod 0755 "$_dst" || exit 1
    # mutation-anchor: stage-root-mode-end
    # files and dirs, parents before children via path sort
    (cd "$_src" && find . -mindepth 1 | sed 's|^\.\/||' ) | LC_ALL=C sort | while IFS= read -r _rel; do
        if [ -d "$_src/$_rel" ]; then
            mkdir -p "$_dst/$_rel"
            pf_populate_chmod 0755 "$_dst/$_rel" || exit 1
        elif [ -f "$_src/$_rel" ] || [ -L "$_src/$_rel" ]; then
            mkdir -p "$_dst/$(dirname "$_rel")"
            pf_populate_chmod 0755 "$_dst/$(dirname "$_rel")" || exit 1
            cp -a "$_src/$_rel" "$_dst/$_rel"
            if [ -f "$_dst/$_rel" ] && [ ! -L "$_dst/$_rel" ]; then
                case "$_rel" in
                    zImage)
                        pf_populate_chmod 0755 "$_dst/$_rel" || exit 1
                        ;;
                    *)
                        pf_populate_chmod 0644 "$_dst/$_rel" || exit 1
                        ;;
                esac
            fi
        fi
    done
    # Pin atime/mtime so mke2fs -d does not copy the host wall clock.
    find "$_dst" -exec touch -h -d "@$_st_epoch" {} +
}
