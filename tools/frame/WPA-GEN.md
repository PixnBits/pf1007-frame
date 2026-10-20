# wpa-gen (device-side, copied from PF1007 Frame for CISO review)

Copied byte for byte; do not edit here. Tests: `sh tools/frame/tests/wpa-gen/run.sh` (run by `make test`).
New HOOKS.md cases live in tests/wpa-gen/hooks-cases/ + hooks-expect.txt; run.sh is the driver.

| repo file | source (~/pf1007/) | sha256 |
|---|---|---|
| wpa-gen.sh | sdboot/stage2/wpa-gen.sh | `fee5b41987859e8379e95da72bb6162aab7e842e3b4e1ea048691bf86b0d656c` |
| tests/wpa-gen/check.sh | tests/wpa-gen/check.sh | `010d5b57cc2184f3ed75d3c922a137461ba9f1063f148b6167bbb7b7b42d2da2` |
| tests/wpa-gen/fixtures/01-valid | tests/wpa-gen/fixtures/01-valid | `f483e04b4f3269dd070fccf201b9012a9b9445123c91f007399aaaf464dc81ca` |
| tests/wpa-gen/fixtures/02-quoted-psk | tests/wpa-gen/fixtures/02-quoted-psk | `b51105cfba72868778b0c2acc71a80d4655276866f5725c6291f820c1653bd44` |
| tests/wpa-gen/fixtures/03-injected-brace | tests/wpa-gen/fixtures/03-injected-brace | `fbb77b4f7cfff3145603e875100a40252d2917545604e1a113e849d9ac8d3253` |
| tests/wpa-gen/fixtures/04-extra-key | tests/wpa-gen/fixtures/04-extra-key | `6686f6b97eb355e6999204ba5cba005052300f3fca4d724d38e8d63c991c6768` |
| tests/wpa-gen/fixtures/05-uppercase-hex | tests/wpa-gen/fixtures/05-uppercase-hex | `fc1ec9a2f302d933170a71326ed4df1b97c993954a8bfb4bd267a770ebc1ac4e` |
| tests/wpa-gen/fixtures/06-psk-31 | tests/wpa-gen/fixtures/06-psk-31 | `5d90f9fa9116ed11b5a75afcd55b5126fc208013f3f16ef86969ce46761a7845` |
| tests/wpa-gen/fixtures/07-empty | tests/wpa-gen/fixtures/07-empty | `e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855` |
| tests/wpa-gen/fixtures/08-duplicate-key | tests/wpa-gen/fixtures/08-duplicate-key | `22d6f2adca1eccf5c806fc877ce40acbe51fff68c6bdd754d33c98b8341b4e60` |
| tests/wpa-gen/fixtures/09-control-char | tests/wpa-gen/fixtures/09-control-char | `7547ac77799e5d05cd8eb89867d357178c9a10a3b8a935a5f7c72d3ec87c9113` |
| tests/wpa-gen/fixtures/10-bad-keymgmt | tests/wpa-gen/fixtures/10-bad-keymgmt | `075ba2882bc2121c2e608bdcc039244ce4d15947925ae0031cc32af900f3ba76` |
| pf-standalone-reapply.sh (lines 5-12 = source lines 61-68) | sdboot/stage2/pf-standalone.sh @ `70fb3d6413ce31ca38db10ef9e5e416885d634dd674686b9336e6c62ecdd9d3e` | section `2f3385407aa03396eb92e5cb71f40f5db4dfaa032ba8a4af2897ff23b716f2a8` |
