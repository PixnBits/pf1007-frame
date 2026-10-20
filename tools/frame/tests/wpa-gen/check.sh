# every output line must be one of: fixed header, network={, }, ssid=<hex>, key_mgmt=NONE|WPA-PSK, psk=<64 lc hex>, # skipped N
LC_ALL=C grep -cvE '^(ctrl_interface=DIR=/run/wpa_supplicant GROUP=pf1007|country=US|ap_scan=1|network=\{|\}|	ssid=([0-9a-f]{2}){1,32}|	key_mgmt=(NONE|WPA-PSK)|	psk=[0-9a-f]{64}|# skipped [0-9]+)$' "$1"
