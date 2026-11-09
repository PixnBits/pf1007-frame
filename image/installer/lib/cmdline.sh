# shellcheck shell=sh
# Whole-token cmdline match for the first-boot installer.
# Sourced by /init. A substring match would also hit notpf_firstboot=.

# mutation-anchor: init-firstboot-token
pf_cmdline_has_firstboot() {
    printf '%s\n' "$1" | tr ' ' '\n' | grep -q '^pf_firstboot='
}
# mutation-anchor: init-firstboot-token-end
