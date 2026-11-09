# Upstream signature checks

Checked 2026-11-03 with gpg against the exact tarballs pinned in
`image/sources.lock`. The image build does not run gpg. Compile steps have no
network, and the signing keys are not vendored. `image/fetch.sh` checks the
sha256 pin and accepts only https URLs.

| Archive | Signature | Result |
|---|---|---|
| linux-6.12.113 | `linux-6.12.113.tar.sign` over the uncompressed `.tar` | good signature from Greg Kroah-Hartman, primary key 647F 2865 4894 E3BD 4571 99BE 38DB BDC8 6092 693E |
| busybox-1.37.0.tar.bz2 | `.sig` | good signature from Denys Vlasenko, C9E9 416F 76E6 10DB D09D 040F 47B7 0C55 ACC9 965B |
| iw-6.17 | `.tar.sign` over the `.tar` | good signature from Johannes Berg, primary C0EB C440 F6DA 091C 884D 8532 E0F3 73F3 7BF9 099A |
| wpa_supplicant-2.12.tar.gz | `.asc` | good signature from Jouni Malinen, EC4A A0A9 91A5 F246 4582 D52D 2B6E F432 EFC8 95FA |
| wireless-regdb-2026.09.03 | `.tar.sign` over the `.tar` | good signature from Chen-Yu Tsai, primary B3F2 469D 78D7 8BD0 9D36 6F37 C940 35C2 1B4F 2AEB |
| libnl-3.12.0 | none | no upstream signature; sha256 pin only |
| e2fsprogs-1.47.0.tar.xz | `e2fsprogs-1.47.0.tar.sign` over the uncompressed `.tar`; `sha256sums.asc` | good signature from Theodore Ts'o, primary 3AB0 57B7 E78D 945C 8C55 91FB D36F 769B C118 04F0 |
| U-Boot | none on the archive | commit e50b1e8715011def8aff1588081a2649a2c6cd47 (the v2025.10 tag commit), commit-pinned archive from source.denx.de, sha256 pin |

To re-check, download the signature published next to each tarball and run:

```
xz -dc linux-6.12.113.tar.xz | gpg --verify linux-6.12.113.tar.sign -
gpg --verify busybox-1.37.0.tar.bz2.sig busybox-1.37.0.tar.bz2
xz -dc iw-6.17.tar.xz | gpg --verify iw-6.17.tar.sign -
gpg --verify wpa_supplicant-2.12.tar.gz.asc wpa_supplicant-2.12.tar.gz
xz -dc wireless-regdb-2026.09.03.tar.xz | gpg --verify wireless-regdb-2026.09.03.tar.sign -
xz -dc e2fsprogs-1.47.0.tar.xz | gpg --verify e2fsprogs-1.47.0.tar.sign -
```

Those commands are not part of `make image-boot`.
