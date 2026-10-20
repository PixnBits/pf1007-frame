# wpa-gen (device-side, copied from PF1007 Frame for CISO review)

Copied byte for byte; do not edit here. `make test` runs `tools/frame/tests/wpa-gen/hooks-run.sh`, which runs Frame's own `run.sh` unchanged from a scratch copy, then the docs/HOOKS.md cases in `hooks-cases/` + `hooks-expect.txt` and the extra CISO cases (FIFO, exit 2, uid lookup).

| repo file (tools/frame/) | source (~/pf1007/) | sha256 |
|---|---|---|
| wpa-gen.sh | sdboot/stage2/wpa-gen.sh | `64d9e0eee4bb781ce6380ef7ffef3c15d2a4a6085d560a5442893989d7f9a1a1` |
| tests/wpa-gen/run.sh | tests/wpa-gen/run-proposed.sh | `c1214145e59fab24b9becd92d5de8f8f4558a8dedc3068987a31c52b95360ee4` |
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
| pf-standalone-reapply.sh (lines 5-28 = source lines 51-74: wst fallback + watcher) | sdboot/stage2/pf-standalone.sh @ `00cde2f84fd56d0563869f6a0cd38c209f921a139c7cb04aaeee4427780ff4bc` | section `990c350c17f6676676998465b7b123511ef11cb40563b1871df861e73d441390` (copy lines 5-28: `990c350c17f6676676998465b7b123511ef11cb40563b1871df861e73d441390`) |
