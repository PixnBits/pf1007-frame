# U-Boot inputs

Base is U-Boot v2025.10, commit e50b1e8715011def8aff1588081a2649a2c6cd47.
`image/sources.lock` pins the commit archive from source.denx.de for that
commit, which is the v2025.10 tag commit. The build checks the sha256 pin.
Upstream signature notes are in `image/SIGNATURES.md`.

The patches came from a third-party tree and were reviewed as data. Apply them
in this order:

1. `pf1007l-uboot.patch`
2. `pf1007l-v2025.10-no-mmc-hs.patch`

They add `configs/pf1007l_backup_defconfig` and
`arch/arm/dts/sun8i-a33-pf1007l-backup.dts`, then set the eMMC to 4-bit, 26
MHz, without HS.

The build target is `pf1007l_backup_defconfig`. The SPL image must end at or
before `0x5e00`. A binary built earlier with a different toolchain has sha256
`fb6bfff13f0cd4257716a9dc6dd1041192eda9ac998b7b080639a8d60be76d26`. This tree's
toolchain is the pinned bookworm cross compiler, so the hash differs.
