# Network

The frame image does not run DHCP and does not set the clock. This tree ships the client that fetches a Synology Photos share link, plus the udhcpc hook the frame can run after Wi-Fi association. PF1007 Frame owns init. Nothing here edits the initramfs.

Screenshots, the simulator, and `make test`'s ASan binary do not link the fetcher and do not start it. `platform/fbdev_main.c` starts one background thread after `pf_app_init`. `SIGTERM` and `SIGINT` are caught without `SA_RESTART`, the UI loop breaks, and the thread is joined. The setup screens still use the scripted fake in `backend/backend_fake.c`.

## What v1 does

Relay only. `POST https://global.quickconnect.to/Serv.php` with `get_server_info` yields `relay_region`. The photo host is `https://<sharing id>.<region>.quickconnect.to`. There is no LAN or direct HTTPS path.

The sharing id and the region are limited to `A-Za-z0-9_-`, 1–63 characters, so they cannot inject a host name. TLS verification is required. SNI is the host we dial. The certificate name is checked. Expiry checks stay on (`MBEDTLS_HAVE_TIME_DATE`). A fetch does not start until `CLOCK_REALTIME` is at or after the build instant baked in as `PF_SOURCE_DATE_EPOCH` (the last commit time). If `clock_settime` is not permitted, that gate stays closed.

Login is `SYNO.Core.Sharing.Login` v1. The password and the sharing id are JSON-quoted, then form-urlencoded. Error 1001 backs off from 2 s, doubling, capped at 900 s, and does not retry inside the same pass. Error 101 logs in once more, then fails. The `sharing_sid` cookie is kept in memory and wiped at the end of the pass. It is not written to disk.

List is `SYNO.Foto.Browse.Item` v1, 100 items a page, until a short page. Non-photo types are skipped. A JPEG is prescaled to `<stem>.land.jpg`, `<stem>.port.jpg`, and `<stem>.json` (album `synology`) through the existing prescaler. The JSON is renamed into the photo directory last. The index is `synology.index` in that directory (not a `.json`, so the catalog ignores it). A removed id is unlinked so the usual removal rules apply. An incomplete list does not delete local items. The index holds at most 4096 rows.

PNG: the vendored lodepng under `third_party/lvgl` is LVGL's draw-buffer fork. It is compiled only when `LV_USE_LODEPNG` is on, and `lodepng_decode24` returns an `lv_draw_buf` rather than pixels. That switch stays off so the UI image path does not change. There is no other pinned PNG decoder. A PNG photo is skipped and the log says `synology png skipped; no pinned png decoder`.

## TLS, HTTP, DNS, time

Mbed TLS 3.6.7 LTS, Apache-2.0, vendored as `third_party/mbedtls/mbedtls-3.6.7.tar.bz2`. `tools/build_mbedtls.sh` checks the sha256, builds a static library, and uses `SOURCE_DATE_EPOCH` and `ZERO_AR_DATE`. The frame links the client config in `src/net/pf_mbedtls_config.h`: TLS 1.2 and 1.3, ECDHE (X25519, secp256r1, secp384r1), AES-GCM, ChaCha20-Poly1305, RSA and ECDSA verify, X.509 parse. No server, no DTLS, no renegotiation, no PSK, no filesystem API. Entropy is mbedtls's `getrandom` path. The host test binary links a second build (`testsrv`) that adds `MBEDTLS_SSL_SRV_C` for the in-process mock only.

`global.quickconnect.to` presents a certificate for `*.quickconnect.to` issued by Sectigo DV R36, then Sectigo Root R46, then USERTrust RSA Certification Authority. That chain does not end at ISRG Root X1 or X2. The trust store is the full Mozilla bundle from host `ca-certificates` 20260601, 121 certificates:

`third_party/certs/ca-certificates-20260601.crt`
sha256 `80eedd808e4cbd6fd42e125da2ea225fd1365d8e29edef8bcc45ff8bc7044ce2`

ISRG roots are not vendored as separate files. `make frame` installs the bundle as `out/frame/etc/ssl/certs/pf1007-ca.pem` and `out/frame/share/pf1007/pf1007-ca.pem` and checks the sha256 against `third_party/LOCK`. At run time the fetcher uses the config `ca_path` when set, else `/etc/ssl/certs/pf1007-ca.pem`, else `/usr/share/pf1007/pf1007-ca.pem`. The file must be a regular file, at most 256 KiB. SHA-1 trust is not enabled.

HTTP is our own client (no libcurl): HTTP/1.1, `Content-Length` or chunked, not both, headers capped at 8 KiB, a memory body at 1 MiB, a file body at 16 MiB. POST redirects are refused. A GET may follow at most three redirects, and only to the same host and the same port. An absolute URL that omits the port means port 443, so it does not match another port. `http://` and protocol-relative URLs are refused. `Set-Cookie` is parsed only for `sharing_sid`. Connect timeout 10 s, read idle 20 s, total 60 s. One keep-alive connection per host per pass. No listening socket.

DNS does not use NSS, c-ares, or `getaddrinfo`. It reads up to three `nameserver` lines from `/etc/resolv.conf` (or the test path). UDP A and AAAA, TCP when the TC bit is set, two retries by default, a per-try timeout. Query ids and the UDP source port come from `getrandom`. The answer must match the id, the question name, and the type. CNAME chains stop after 8. TTL is capped at 300 s. The only `bind` is the ephemeral UDP source port in `src/net/udp_ephemeral.c`, and that socket is connected immediately. If the resolver file is missing or empty, the state is `no_resolver`. A public resolver is not compiled in. `allow_public_resolver=1` plus `resolver=<ip>[:port]` in the secret file is the only way to set one, and it is off unless that line is present.

SNTP queries the configured `ntp` names, or `pool.ntp.org` when none are set, through the same resolver. A sample is accepted only for mode 4, stratum 1–15, an originate timestamp echo, a non-zero transmit timestamp, and a time at or after the build instant. The clock is stepped only when the skew is more than one second. A denied `clock_settime` leaves the gate closed.

The password lives in `<config>/secrets/synology.conf`, mode 0600. The file is refused, before the bytes are read, when group or other can read it. The log never receives the password, the cookie, or the session id. States are written to `synology.state` for a later UI: `need_config`, `bad_config`, `no_resolver`, `clock_closed`, `wrong_password`, `auth_failed`, `tls_failed`, `unreachable`, `ok`, `cancelled`, `fail`. The setup wizard is not wired to this file.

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
| after | 7123060 | 6720442 | 29456 | 109272 | 6859170 | `f4cbc72b79f3ff786ed60047f57f49f787ba896b4276b17add06ad1d6152bc8e` |

The after row is a clean `rm -rf out && make frame`. A second clean build of the same tree matches that sha256. The file grew by 270516 bytes (text +201792, data +3484, bss +13060).

mbedtls's client config is what the frame links. `size -t` of the three armhf archives is text 182014, data 3336, bss 10952 (dec 196302). Archive bytes: `libmbedtls.a` 83192, `libmbedx509.a` 36450, `libmbedcrypto.a` 329320. Server, DTLS, `net_sockets`, and SHA-1 members in those archives are empty. `libeverest.a` and `libp256m.a` are built and not linked. Our own objects add 18999 bytes of text; `src/sources/synology.o` is 9157 of that. The frame image adds `bzip2` next to `cmake` because the mbedtls release is a `.tar.bz2`.
