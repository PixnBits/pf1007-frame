# FEL SD stub

Source is sunxi-tools v1.4.2, commit 85943dfa8f5cc6613a65f622801d3cd951efbf6a.
License is GPL-2.0, as stated in the headers of `fel-sdboot.S` and
`fel-sdboot.lds`.

Blob ids:

- `fel-sdboot.S` `1ad1bd0d6033d20cec89e8a916a62fdd7e43d069`
- `fel-sdboot.lds` `9ba718d5545069cc381536d7dea69d8923cc1f29`

The two files are the upstream sources. No prebuilt stub is committed.

Build: armv5te soft-float freestanding gcc, objcopy, then `mkimage -T sunxi_egon`.
The raw binary sha256 is
`3d1654075a8888eafd51c9d699cb7e37deea293ad91063175d01ae1d1b78a27b`.
Today's `fel-sdboot.sunxi` sha256 is
`14214923b9c18481317006268301f45c7873e35d6883be7de2760b14ebd32768`.
Debian `mkimage` is tried first. If that hash differs, the U-Boot v2025.10
`tools/mkimage` is built and used instead.
