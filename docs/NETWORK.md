# Network

The frame image does not run DHCP and does not set the clock. This tree ships the client that fetches a Synology Photos share link, plus the udhcpc hook the frame can run after Wi-Fi association. PF1007 Frame owns init. Nothing here edits the initramfs.

Screenshots, the simulator, and `make test`'s ASan binary do not link the fetcher and do not start it. `platform/fbdev_main.c` starts one background thread after `pf_app_init`. `SIGTERM` and `SIGINT` are caught without `SA_RESTART`, the UI loop breaks, and the thread is joined. The setup screens still use the scripted fake in `backend/backend_fake.c`.

## What v1 does

Relay only. The config holds the share link, not a bare sharing id. A link is `https://<QuickConnect ID>.quickconnect.to/mo/sharing/<share code>` or `https://<QuickConnect ID>.<region>.quickconnect.to/photo/mo/sharing/<share code>` (the `/photo` prefix is optional). The QuickConnect ID and the share code are different values. `POST https://global.quickconnect.to/Serv.php` sends that QuickConnect ID as both `id` and `serverID`. The photo host is `https://<QuickConnect ID>.<relay region>.quickconnect.to`. The relay region comes from `get_server_info`, not from the link. The share code is `sharing_id` on `SYNO.Core.Sharing.Login`, the raw `X-SYNO-SHARING` header, and the JSON-quoted `_sharing_id` query. There is no LAN or direct HTTPS path.

v1 accepts only those QuickConnect hosts, `https`, and port 443 or an omitted port. A DDNS name or any other direct host is state `not_supported` and the log says `synology host not supported yet`. No socket is opened. SPEC v6.8 question 3b is still open; see `docs/OPEN_QUESTIONS.md`. A `gofile.me` host, including `http` and a subdomain, is state `gofile` and the log says `synology gofile.me link rejected`. It is not fetched, and redirects are not followed. A malformed link is `bad_config` and the log says `synology share url rejected`. The log never includes the link, the share code next to the password, the password, or the session id.

The QuickConnect ID is 1–63 of `A-Za-z0-9-`, not starting or ending with a hyphen. One optional region label uses the same rule. The share code is 6–64 letters or digits. The relay region from the server is `A-Za-z0-9_-`, 1–63 characters. Query and fragment on the link are ignored. Those checks keep the values out of the host and the query. TLS verification is required. SNI is the host we dial. The certificate name is checked. Expiry checks stay on (`MBEDTLS_HAVE_TIME_DATE`). A fetch does not start until `CLOCK_REALTIME` is at or after the build instant baked in as `PF_SOURCE_DATE_EPOCH` (the last commit time). If `clock_settime` is not permitted, that gate stays closed.

Login is `SYNO.Core.Sharing.Login` v1. The share code and the password are JSON-quoted (`"` and `\` escaped), then form-urlencoded. An empty password is still sent, as JSON `""` (`%22%22`). Login is not skipped: that call is what returns `sharing_sid`. Error 1001 backs off from 2 s, doubling, capped at 900 s, and does not retry inside the same pass. Error 101 logs in once more, then fails. The `sharing_sid` cookie is kept in memory and wiped at the end of the pass. It is not written to disk.

List is `SYNO.Foto.Browse.Item` v1, 100 items a page, until a short page. Non-photo types are skipped (`synology skip non-photo`) and are not counted as format failures. A JPEG body is prescaled to `<stem>.land.jpg`, `<stem>.port.jpg`, and `<stem>.json` (album `synology`) through the existing prescaler. The JSON is renamed into the photo directory last. The index is `synology.index` in that directory (not a `.json`, so the catalog ignores it). A removed id is unlinked so the usual removal rules apply. An incomplete list does not delete local items. The index holds at most 4096 rows. Each row may carry a fail count in a fourth column; a three-column row counts as zero fails.

Thumbnails are `SYNO.Foto.Thumbnail` with `size=xl`. The body is judged by its magic bytes, not by the item name or the item type. A JPEG (`FF D8`) is kept whatever `Content-Type` says, including a JPEG rendition of a PNG original sent as `image/png`. A body that is not JPEG is skipped and counted. A PNG signature is refused by `pf_png_file_to_jpeg`, and the log says `synology png skipped; no pinned png decoder`. `Content-Type: image/png` on any other non-JPEG body uses that same line. Anything else logs `synology skip non-jpeg body`. A JSON error from the API is not a format skip; code 101 still re-logins once. Three format skips in one hour set `photo_problem=1` in `synology.state` (the hook for the 20s "Can't show some photos" chip). The chip is not wired to the slideshow. A later finished pass with no new bad body clears `photo_problem`. The same cache key is left out after three failed fetches (`synology item left out`) until that key changes.

The vendored lodepng under `third_party/lvgl` is LVGL's draw-buffer fork. It is compiled only when `LV_USE_LODEPNG` is on, and `lodepng_decode24` returns an `lv_draw_buf` rather than pixels. That switch stays off so the UI image path does not change. There is no other pinned PNG decoder, and none is added.

## TLS, HTTP, DNS, time

Mbed TLS 3.6.7 LTS, Apache-2.0, vendored as `third_party/mbedtls/mbedtls-3.6.7.tar.bz2`. `tools/build_mbedtls.sh` checks the sha256, builds a static library, and uses `SOURCE_DATE_EPOCH` and `ZERO_AR_DATE`. The frame links the client config in `src/net/pf_mbedtls_config.h`: TLS 1.2 and 1.3, ECDHE (X25519, secp256r1, secp384r1), AES-GCM, ChaCha20-Poly1305, RSA and ECDSA verify, X.509 parse. No server, no DTLS, no renegotiation, no PSK, no filesystem API. Entropy is mbedtls's `getrandom` path. The host test binary links a second build (`testsrv`) that adds `MBEDTLS_SSL_SRV_C` for the in-process mock only.

`global.quickconnect.to` presents a certificate for `*.quickconnect.to` issued by Sectigo DV R36, then Sectigo Root R46, then USERTrust RSA Certification Authority. That chain does not end at ISRG Root X1 or X2. The trust store is the full Mozilla bundle from host `ca-certificates` 20260601, 121 certificates:

`third_party/certs/ca-certificates-20260601.crt`
sha256 `80eedd808e4cbd6fd42e125da2ea225fd1365d8e29edef8bcc45ff8bc7044ce2`

ISRG roots are not vendored as separate files. `make frame` installs the bundle as `out/frame/etc/ssl/certs/pf1007-ca.pem` and `out/frame/share/pf1007/pf1007-ca.pem` and checks the sha256 against `third_party/LOCK`. At run time the fetcher uses the config `ca_path` when set, else `/etc/ssl/certs/pf1007-ca.pem`, else `/usr/share/pf1007/pf1007-ca.pem`. The file must be a regular file, at most 256 KiB. SHA-1 trust is not enabled.

HTTP is our own client (no libcurl): HTTP/1.1, `Content-Length` or chunked, not both, headers capped at 8 KiB, a memory body at 1 MiB, a file body at 16 MiB. POST redirects are refused. A GET may follow at most three redirects, and only to the same host and the same port. An absolute URL that omits the port means port 443, so it does not match another port. `http://` and protocol-relative URLs are refused. `Set-Cookie` is parsed only for `sharing_sid`. `Content-Type` is stored as the media type (lowercased, cut at `;`) and is not logged. Connect timeout 10 s, read idle 20 s, total 60 s. One keep-alive connection per host per pass. No listening socket.

DNS does not use NSS, c-ares, or `getaddrinfo`. It reads up to three `nameserver` lines from `/etc/resolv.conf` (or the test path). UDP A and AAAA, TCP when the TC bit is set, two retries by default, a per-try timeout. Query ids and the UDP source port come from `getrandom`. The answer must match the id, the question name, and the type. CNAME chains stop after 8. TTL is capped at 300 s. The only `bind` is the ephemeral UDP source port in `src/net/udp_ephemeral.c`, and that socket is connected immediately. If the resolver file is missing or empty, the state is `no_resolver`. A public resolver is not compiled in. `allow_public_resolver=1` plus `resolver=<ip>[:port]` in the secret file is the only way to set one, and it is off unless that line is present.

SNTP queries the configured `ntp` names, or `pool.ntp.org` when none are set, through the same resolver. A sample is accepted only for mode 4, stratum 1–15, an originate timestamp echo, a non-zero transmit timestamp, and a time at or after the build instant. The clock is stepped only when the skew is more than one second. A denied `clock_settime` leaves the gate closed.

The secret file is `<config>/secrets/synology.conf`, mode 0600. The file is refused, before the bytes are read, when group or other can read it. Production keys are `share_url` (required, at most 256 characters) and `password` (optional, at most 64 characters, one line). `refresh_s`, `ntp`, `allow_public_resolver`, and `resolver` stay. `sharing_id=` alone is rejected. `sharing_id=` together with `qc_id=`, and no `share_url`, is accepted for tests. When `share_url` is present it wins and those two keys are ignored. The link is parsed into the QuickConnect ID and the share code and is not kept on the config struct. Dial overrides (`qc_host`, ports, CA path, resolv path) are set on the struct after load. They are not file keys. The log never receives the password, the cookie, the session id, or the share link. States written to `synology.state`: `need_config`, `bad_config`, `no_resolver`, `clock_closed`, `wrong_password`, `auth_failed`, `tls_failed`, `unreachable`, `ok`, `cancelled`, `fail`, `not_supported`, `gofile`. The same file stores `skip_n`, `skip_since`, and `photo_problem`. `fail_count` is only the password backoff. The setup wizard is not wired to this file.

Refresh is 900 s unless `refresh_s` says otherwise (1–86400), plus 0–60 s of jitter. The thread sleeps in 200 ms slices so cancel is noticed. A missing config file waits and does not open a socket.

## DHCP hook

`tools/frame/udhcpc.script` is installed to `out/frame/share/pf1007/udhcpc.script` (mode 0755). On the image that path is `/usr/share/pf1007/udhcpc.script`. It handles `deconfig`, `bound`, `renew`, and `leasefail`. It sets the address and prefix, the default route via the first router only, and `nameserver` lines. The resolv file is replaced atomically. It does not set a host name, start time sync, or add any other route.

After association:

```sh
udhcpc -i wlan0 -s /usr/share/pf1007/udhcpc.script -q -n -t 5
```

busybox 1.35 has `udhcpc` and does not have `ntpd`. This script is the only writer of `/etc/resolv.conf` shipped here. `/etc` is RAM. The host test sets `PF_UDHCP_TEST=1` and refuses to run unless `PF_IP_CMD` points at a fake `ip`.

## No listeners

The fetcher, the resolver, and SNTP use connected client sockets only. `tests/check_sockets.sh` fails if `listen(` appears under `src`, `photo`, `platform`, `ui`, `backend`, or `config`, or if `bind(` appears outside `src/net/udp_ephemeral.c`. The test mock in `tests/mock_net.c` listens on 127.0.0.1. That file is not in the frame image. `/proc/self/net` lists every socket in the network namespace, so the test keeps a row only when that inode is open in `/proc/self/fd`. pthreads share one file table, so a thread id cannot isolate the harness listener. Those four inodes (`pf_mock_socket_inodes`, from `fstat`) are the allow-list. inode 0 (TIME_WAIT) is ignored. Any other LISTEN or unconnected UDP entry we own fails the test. After the mock stops, the allow-list is empty.

## Sizes

`arm-linux-gnueabihf-size` is not on the host. The numbers below are `size` (GNU) on the armhf ELF, which matches that format. HEAD before this fetcher was `2678e3d86b03ad82f192ace2242b072924a88444`.

| | file bytes | text | data | bss | dec | sha256 |
|---|---:|---:|---:|---:|---:|---|
| before | 6852544 | 6518650 | 25972 | 96212 | 6640834 | `34cdc51b6f24fe0584088d3dd37eac291acda0360ed4f66d6694a83174b905a6` |
| after | 7127632 | 6723904 | 29456 | 109280 | 6862640 | `89375758a226c5dce85a82b84ee0d5989dcfe0225ab4e330ec683b9e8aef8515` |

The after row is a clean `rm -rf out && make frame`. A second clean build of the same tree matches that sha256. The file grew by 275088 bytes (text +205254, data +3484, bss +13068).

mbedtls's client config is what the frame links. `size -t` of the three armhf archives is text 182014, data 3336, bss 10952 (dec 196302). Archive bytes: `libmbedtls.a` 83192, `libmbedx509.a` 36450, `libmbedcrypto.a` 329320. Server, DTLS, `net_sockets`, and SHA-1 members in those archives are empty. `libeverest.a` and `libp256m.a` are built and not linked. Our own objects add 22498 bytes of text; `src/sources/synology.o` is 12499 of that. The frame image adds `bzip2` next to `cmake` because the mbedtls release is a `.tar.bz2`.
