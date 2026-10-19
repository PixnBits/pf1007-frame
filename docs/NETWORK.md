# Network

The frame image does not run DHCP and does not set the clock. This tree ships the client that fetches a Synology Photos share link, plus the udhcpc hook the frame can run after Wi-Fi association. PF1007 Frame owns init. Nothing here edits the initramfs.

Screenshots and the simulator do not link the fetcher and do not start it. `make test`'s ASan binary links the same network objects as the host test and runs those tests before the UI. `platform/fbdev_main.c` starts one background thread after `pf_app_init`. The process split is follow-up 6 in `docs/HOOKS.md`. `SIGTERM` and `SIGINT` are caught without `SA_RESTART`, the UI loop breaks, and the thread is joined. The setup screens still use the scripted fake in `backend/backend_fake.c`.

## What v1 does

Relay only. The config holds the share link, not a bare sharing id. A link is `https://<QuickConnect ID>.quickconnect.to/mo/sharing/<share code>` or `https://<QuickConnect ID>.<region>.quickconnect.to/photo/mo/sharing/<share code>` (the `/photo` prefix is optional). The QuickConnect ID and the share code are different values. `POST https://global.quickconnect.to/Serv.php` sends that QuickConnect ID as both `id` and `serverID`. The photo host is `https://<QuickConnect ID>.<relay region>.quickconnect.to`. The relay region comes from `get_server_info`, not from the link. The share code is `sharing_id` on `SYNO.Core.Sharing.Login`, the raw `X-SYNO-SHARING` header, and the JSON-quoted `_sharing_id` query. There is no LAN or direct HTTPS path.

v1 accepts only those QuickConnect hosts, `https`, and port 443 or an omitted port. A DDNS name or any other direct host is state `not_supported` and the log says `synology host not supported yet`. No socket is opened. SPEC v6.8 question 3b is still open; see `docs/OPEN_QUESTIONS.md`. A `gofile.me` host, including `http` and a subdomain, is state `gofile` and the log says `synology gofile.me link rejected`. It is not fetched, and redirects are not followed. A malformed link is `bad_config` and the log says `synology share url rejected`. The log never includes the link, the share code next to the password, the password, or the session id.

The QuickConnect ID is 1–63 of `A-Za-z0-9-`, not starting or ending with a hyphen. One optional region label uses the same rule. The share code is 6–64 letters or digits. Every other server-supplied id (item id, cache key, relay region) is `[A-Za-z0-9_-]`, 1–63 characters, or 1–128 for a cache key. Anything else is dropped and counted. The photo file name is `sy-` plus that id. A stored stem in `synology.index` is ignored. Deletes and renames use `openat` / `unlinkat` on the photo directory and check the open path before unlinking a regular file. The whole share link must be printable ASCII (`0x21`–`0x7E`). A space or a control is `bad_config`. Query and fragment are still ignored. TLS verification is required. SNI is the host we dial. The certificate name is checked. Expiry checks stay on (`MBEDTLS_HAVE_TIME_DATE`). A fetch does not start until `CLOCK_REALTIME` is at or after the build instant baked in as `PF_SOURCE_DATE_EPOCH` (the last commit time). The UI and the fetcher do not call `clock_settime`. See `docs/HOOKS.md`.

Login is `SYNO.Core.Sharing.Login` v1. The share code and the password are JSON-quoted (`"` and `\` escaped), then form-urlencoded. An empty password is still sent, as JSON `""` (`%22%22`). Login is not skipped: that call is what returns `sharing_sid`. Error 1001 backs off from 2 s, doubling, capped at 900 s, and does not retry inside the same pass. Error 101 logs in once more, then fails. The `sharing_sid` cookie is kept in memory and wiped at the end of the pass. It is not written to disk.

List is `SYNO.Foto.Browse.Item` v1, 100 items a page, until a short page. Non-photo types are skipped (`synology skip non-photo`) and are not counted as format failures. A JPEG body is prescaled to `<stem>.land.jpg`, `<stem>.port.jpg`, and `<stem>.json` (album `synology`) through the existing prescaler. The JSON is renamed into the photo directory last. The index is `synology.index` in that directory (not a `.json`, so the catalog ignores it). A removed id is unlinked so the usual removal rules apply. An incomplete list does not delete local items. The index holds at most 4096 rows. Each row may carry a fail count in a fourth column; a three-column row counts as zero fails.

Thumbnails are `SYNO.Foto.Thumbnail` with `size=xl`. The body is judged by its magic bytes, not by the item name or the item type. A JPEG (`FF D8`) is kept whatever `Content-Type` says, including a JPEG rendition of a PNG original sent as `image/png`. A body that is not JPEG is skipped and counted. A PNG signature is refused by `pf_png_file_to_jpeg`, and the log says `synology png skipped; no pinned png decoder`. `Content-Type: image/png` on any other non-JPEG body uses that same line. Anything else logs `synology skip non-jpeg body`. A JSON error from the API is not a format skip; code 101 still re-logins once. Three format skips in one hour set `photo_problem=1` in `synology.state` (the hook for the 20s "Can't show some photos" chip). The chip is not wired to the slideshow. A later finished pass with no new bad body clears `photo_problem`. The same cache key is left out after three failed fetches (`synology item left out`) until that key changes.

The vendored lodepng under `third_party/lvgl` is LVGL's draw-buffer fork. It is compiled only when `LV_USE_LODEPNG` is on, and `lodepng_decode24` returns an `lv_draw_buf` rather than pixels. That switch stays off so the UI image path does not change. There is no other pinned PNG decoder, and none is added.

## TLS, HTTP, DNS, time

Mbed TLS 3.6.7 LTS, Apache-2.0, vendored as `third_party/mbedtls/mbedtls-3.6.7.tar.bz2`. `tools/build_mbedtls.sh` checks the sha256, builds a static library, and uses `SOURCE_DATE_EPOCH` and `ZERO_AR_DATE`. Plan the move to mbedtls 4.1 LTS before March 2027, when 3.6 LTS support ends. The frame links the client config in `src/net/pf_mbedtls_config.h`: TLS 1.2 and 1.3, ECDHE (X25519, secp256r1, secp384r1), AES-GCM, ChaCha20-Poly1305, RSA and ECDSA verify, X.509 parse, SHA-384/512, secp384r1, and secp521r1. SHA-1 parse is on so the five SHA-1 roots in the bundle still load. The verify profile trusts only SHA-256, SHA-384, and SHA-512. No server, no DTLS, no renegotiation, no PSK, no filesystem API. Entropy is mbedtls's `getrandom` path. Certificate time comes from `pf_clock_now` (`MBEDTLS_PLATFORM_TIME_ALT`). The host test binary links a second build (`testsrv`) that adds `MBEDTLS_SSL_SRV_C` for the in-process mock only.

The trust store stays the full Mozilla bundle from host `ca-certificates` 20260601, 121 certificates. A smaller set would miss the next rotation: QuickConnect's global chain runs through Sectigo DV R36 and Sectigo Root R46 to USERTrust RSA (RSA with SHA-384), not through ISRG; the relay chain is Let's Encrypt YE2 to ISRG Root YE (ECDSA P-384 / SHA-384), cross-signed to an ISRG root that is already in this bundle; another QuickConnect chain is Amazon RSA 2048 to Amazon Root CA 1 to Starfield. ISRG roots are not vendored as separate files.

`third_party/certs/ca-certificates-20260601.crt`
sha256 `80eedd808e4cbd6fd42e125da2ea225fd1365d8e29edef8bcc45ff8bc7044ce2`

`make frame` installs that file as `out/frame/share/pf1007/pf1007-ca.pem` and checks the sha256 against `third_party/LOCK`. At run time the only path is `/usr/share/pf1007/pf1007-ca.pem`. The same hash is compiled into the binary and checked before the file is parsed. A hash mismatch, a short read, or a certificate count other than 121 is a hard error and does not fetch. There is no `ca_path` key and no `/etc` copy. The file must be a regular file, at most 256 KiB. SHA-1 signatures are not trusted.

HTTP is our own client (no libcurl): HTTP/1.1, `Content-Length` or chunked, not both, headers capped at 8 KiB, a memory body at 1 MiB, a file body at 16 MiB. `Content-Length` must be digits only. A second `Content-Length`, trailing junk, or two different values is a protocol error. A 1xx status is not final: the client reads the next status, and a 1xx response that carries a body is refused. POST redirects are refused. A GET may follow at most three redirects, and only to the same host and the same port. `Location` must be printable ASCII, either one absolute path or an `https` URL for the same host and port. An absolute URL that omits the port means port 443, so it does not match another port. `http://` and protocol-relative URLs are refused. The header buffer is wiped with `mbedtls_platform_zeroize` after the exchange. `Set-Cookie` is parsed only for `sharing_sid`. `Content-Type` is stored as the media type (lowercased, cut at `;`) and is not logged. Connect timeout 10 s, read idle 20 s, total 60 s. One keep-alive connection per host per pass. No listening socket.

JPEG decode refuses a width or height of 0, a product above 64 megapixels (equal is allowed), and more than 32 progressive scans. `max_memory_to_use` is 512 MiB. The scan count uses libjpeg-turbo's progress monitor. A successive-approximation image is about ten scans, and spectral selection is about one DC scan plus one scan per coefficient, so 32 is the cap.

DNS does not use NSS, c-ares, or `getaddrinfo`. It reads up to three `nameserver` lines from `/etc/resolv.conf` (or the test path). UDP A and AAAA, TCP when the TC bit is set, two retries by default, a per-try timeout. Query ids and the UDP source port come from `getrandom`. The UDP socket is connected with `connect()`; nothing in `src`, `photo`, `platform`, `ui`, `backend`, or `config` calls `bind()` or `listen()`. The answer must match the id, the question name, and the type. A rejected packet drops every answer it carried. For a public name, loopback, RFC1918, link-local, unspecified (`0.0.0.0` and `::`), and multicast answers are discarded, in v4 and v6, including a v4-mapped address whose v4 part is one of those. `100.64.0.0/10` and `192.0.2.0/24` are kept. Names that are `localhost` or end in `.local`, `.localhost`, `.test`, `.example`, or `.invalid` keep those answers. CNAME chains stop after 8. TTL is capped at 300 s. If the resolver file is missing or empty, the state is `no_resolver`. A public resolver is not compiled in. `allow_public_resolver=1` plus `resolver=<ip>[:port]` in the secret file is the only way to set one, and it is off unless that line is present.

SNTP queries the configured `ntp` names, or `0.pool.ntp.org`, `1.pool.ntp.org`, and `2.pool.ntp.org` when none are set, through the same resolver. At least two of the three samples must agree within 2 seconds. The step is their median. A sample is accepted only for mode 4, stratum 1–15, an originate timestamp echo, and a non-zero transmit timestamp. The 32-bit NTP seconds field is placed in the era whose unix time is at or after the saved floor and within 2^32 seconds of it, so the 2036 rollover follows the build-date floor. The result must also sit between the build instant and that instant plus 20 years. The step is refused when it is below the floor or more than 300 seconds behind the current clock. `pf1007-timeset` is the only caller of `clock_settime`. A refused step leaves the gate closed. The armhf build defines `_TIME_BITS=64` and `_FILE_OFFSET_BITS=64` for the frame objects, mbedtls, and libjpeg.

The secret file is `<config>/secrets/synology.conf`, mode 0600, owned by the process uid. The file is refused, before the bytes are read, when group or other can read it, or when the owner is someone else. The login response buffer is wiped with `mbedtls_platform_zeroize`. Production keys are `share_url` (required, at most 256 characters) and `password` (optional, at most 64 characters, one line). `refresh_s`, `ntp`, `allow_public_resolver`, and `resolver` stay. `sharing_id=` alone is rejected. `sharing_id=` together with `qc_id=`, and no `share_url`, is accepted for tests. When `share_url` is present it wins and those two keys are ignored. The link is parsed into the QuickConnect ID and the share code and is not kept on the config struct. Dial overrides (`qc_host`, `relay_host`, ports, resolv path) are set on the struct after load. They are not file keys. The log never receives the password, the cookie, the session id, or the share link. States written to `synology.state`: `need_config`, `bad_config`, `no_resolver`, `clock_closed`, `wrong_password`, `auth_failed`, `tls_failed`, `unreachable`, `ok`, `cancelled`, `fail`, `not_supported`, `gofile`, `storage_full`. `storage_full` is SPEC 07z's state string. The 07z screen is not drawn here. A new download needs 8 MiB under a 200 MiB free-space reserve and a 1 GiB photo-store quota. The same file stores `skip_n`, `skip_since`, and `photo_problem`. `fail_count` is only the password backoff. The setup wizard is not wired to this file.

Refresh is 900 s unless `refresh_s` says otherwise (1–86400), plus 0–60 s of jitter. The thread sleeps in 200 ms slices so cancel is noticed. A missing config file waits and does not open a socket.

## DHCP hook

`tools/frame/udhcpc.script` is installed to `out/frame/share/pf1007/udhcpc.script` (mode 0755). On the image that path is `/usr/share/pf1007/udhcpc.script`. It handles `deconfig`, `bound`, `renew`, and `leasefail`. It sets the address and prefix, the default route via the first router only, and `nameserver` lines. The resolv file is replaced atomically. It does not set a host name, start time sync, or add any other route.

After association:

```sh
udhcpc -i wlan0 -s /usr/share/pf1007/udhcpc.script -q -n -t 5
```

busybox 1.35 has `udhcpc` and does not have `ntpd`. This script is the only writer of `/etc/resolv.conf` shipped here. `/etc` is RAM. The host test sets `PF_UDHCP_TEST=1` and refuses to run unless `PF_IP_CMD` points at a fake `ip`.

## No listeners

The fetcher, the resolver, and SNTP use connected client sockets only. `tests/check_sockets.sh` fails if `listen(` or `bind(` appears under `src`, `photo`, `platform`, `ui`, `backend`, or `config`. `tests/check_clock.sh` fails if `clock_settime` appears outside `src/net/timeset_main.c`. The test mock in `tests/mock_net.c` listens on 127.0.0.1. That file is not in the frame image. `/proc/self/net` lists every socket in the network namespace, so the test keeps a row only when that inode is open in `/proc/self/fd`. pthreads share one file table, so a thread id cannot isolate the harness listener. Those four inodes (`pf_mock_socket_inodes`, from `fstat`) are the allow-list. inode 0 (TIME_WAIT) is ignored. Any other LISTEN or unconnected UDP entry we own fails the test. After the mock stops, the allow-list is empty.

## Sizes

`arm-linux-gnueabihf-size` is not on the host. The numbers below are `size` (GNU) on the armhf ELF, which matches that format. HEAD before this fetcher was `2678e3d86b03ad82f192ace2242b072924a88444`.

| | file bytes | text | data | bss | dec | sha256 |
|---|---:|---:|---:|---:|---:|---|
| before | 6852544 | 6518650 | 25972 | 96212 | 6640834 | `34cdc51b6f24fe0584088d3dd37eac291acda0360ed4f66d6694a83174b905a6` |
| fetcher | 7127632 | 6723904 | 29456 | 109280 | 6862640 | `89375758a226c5dce85a82b84ee0d5989dcfe0225ab4e330ec683b9e8aef8515` |
| security follow-up | 7156780 | 6745008 | 30584 | 111000 | 6886592 | `433efb7264683b7f2b9f46b428a23c2500026a7cdf0ff51fd4adcc7b5238f392` |

The fetcher row is the previous clean `rm -rf out && make frame` (file +275088 from before: text +205254, data +3484, bss +13068). The security follow-up row is two clean builds of this tree; both hashes match. From the fetcher row the file grew by 29148 bytes (text +21104, data +1128, bss +1720). `pf1007-timeset` is a separate static binary, 466620 bytes, sha256 `9a2f6eed7b953aba6bcb9e06a6771d413bc3d2ccca2e3be7ef444ed7cbaf0d89`, and the two clean builds match. It is not linked into `pf1007-ui`.

mbedtls's client config is what the frame links. SHA-1 parse is included so the bundle's SHA-1 roots load; the verify profile does not trust SHA-1. Server, DTLS, and `net_sockets` stay out of the client config. `libeverest.a` and `libp256m.a` are built and not linked. The frame image adds `bzip2` next to `cmake` because the mbedtls release is a `.tar.bz2`.

`make test` replays `tests/corpus/dns/`, `tests/corpus/json/`, and `tests/corpus/url/` (64 KiB cap) through `pf_fuzz_dns`, `pf_fuzz_json`, and `pf_fuzz_url`. A libFuzzer build defines `PF_FUZZ_STANDALONE` and `PF_LIBFUZZER` so the file exports `LLVMFuzzerTestOneInput`. Without `PF_LIBFUZZER`, the same file's `main` replays the paths on its command line. The DNS parser does not need the TLS library:

```sh
cc -std=c11 -O1 -DPF_FUZZ_STANDALONE -DPF_SOURCE_DATE_EPOCH=$(git -C . log -1 --format=%ct) \
  -I. tests/fuzz_dns.c src/net/dns.c src/net/clock.c src/net/log.c \
  src/net/udp_ephemeral.c src/net/timepol.c -o /tmp/pf-fuzz-dns
/tmp/pf-fuzz-dns tests/corpus/dns/*
```

The JSON and URL entries need `src/sources/synology.c` and the same net objects `make test` links.
