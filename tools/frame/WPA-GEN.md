# wpa-gen (device-side, copied from PF1007 Frame for CISO review)

Copied byte for byte; do not edit here. `make test` runs `tools/frame/tests/wpa-gen/hooks-run.sh`, which runs Frame's own `run.sh` unchanged from a scratch copy, then the docs/HOOKS.md cases in `hooks-cases/` + `hooks-expect.txt`.

| repo file (tools/frame/) | source (~/pf1007/) | sha256 |
|---|---|---|
| wpa-gen.sh | sdboot/stage2/wpa-gen.sh | `71a164360986b47cb89865d96df5e6c9001dd88aafcdc3390b6528152e921e1e` |
| tests/wpa-gen/run.sh | tests/wpa-gen/run.sh | `13f311866101262de797073c0151c4063600e84b9716fa0eee75b3c5872ada69` |
| tests/wpa-gen/check.sh | tests/wpa-gen/check.sh | `010d5b57cc2184f3ed75d3c922a137461ba9f1063f148b6167bbb7b7b42d2da2` |
| tests/wpa-gen/fixtures/01-valid | tests/wpa-gen/fixtures/01-valid | `a830e77bdfbe5bffa56d08b976056297aca068d8f79560a60ee79f5ee6cf698f` |
| tests/wpa-gen/fixtures/02-quoted-psk | tests/wpa-gen/fixtures/02-quoted-psk | `b51105cfba72868778b0c2acc71a80d4655276866f5725c6291f820c1653bd44` |
| tests/wpa-gen/fixtures/03-injected-brace | tests/wpa-gen/fixtures/03-injected-brace | `fbb77b4f7cfff3145603e875100a40252d2917545604e1a113e849d9ac8d3253` |
| tests/wpa-gen/fixtures/04-extra-key | tests/wpa-gen/fixtures/04-extra-key | `6686f6b97eb355e6999204ba5cba005052300f3fca4d724d38e8d63c991c6768` |
| tests/wpa-gen/fixtures/05-uppercase-hex | tests/wpa-gen/fixtures/05-uppercase-hex | `fc1ec9a2f302d933170a71326ed4df1b97c993954a8bfb4bd267a770ebc1ac4e` |
| tests/wpa-gen/fixtures/06-psk-31 | tests/wpa-gen/fixtures/06-psk-31 | `5d90f9fa9116ed11b5a75afcd55b5126fc208013f3f16ef86969ce46761a7845` |
| tests/wpa-gen/fixtures/07-empty | tests/wpa-gen/fixtures/07-empty | `e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855` |
| tests/wpa-gen/fixtures/08-duplicate-key | tests/wpa-gen/fixtures/08-duplicate-key | `22d6f2adca1eccf5c806fc877ce40acbe51fff68c6bdd754d33c98b8341b4e60` |
| tests/wpa-gen/fixtures/09-control-char | tests/wpa-gen/fixtures/09-control-char | `7547ac77799e5d05cd8eb89867d357178c9a10a3b8a935a5f7c72d3ec87c9113` |
| tests/wpa-gen/fixtures/10-bad-keymgmt | tests/wpa-gen/fixtures/10-bad-keymgmt | `075ba2882bc2121c2e608bdcc039244ce4d15947925ae0031cc32af900f3ba76` |
| tests/wpa-gen/fixtures/13-oversize | tests/wpa-gen/fixtures/13-oversize | `1166f17204bba138a02aa6a2e89d07fe65b38ed8c9b7d1c087699a5b2d6c0c1c` |
| pf-standalone-reapply.sh (lines 5-16 = source lines 61-72) | sdboot/stage2/pf-standalone.sh @ `d3d5f6dc67c4a071b66115a236969d33ee0df403cf218808cfd9b15da8adb886` | section `90eefac3571810f6faaa418d81d1a4f36f9b130b5d3df4aa5cad4fdb25908f25` (copy lines 5-16: `90eefac3571810f6faaa418d81d1a4f36f9b130b5d3df4aa5cad4fdb25908f25`) |
