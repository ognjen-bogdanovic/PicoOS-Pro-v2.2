PicoOS with Wi-Fi for Intel AX211 (PCI 8086:54f0)

Use:   Network window -> "Wi-Fi networks..." (or Settings -> "Wi-Fi..."),
       click your network, type the password, press Enter.
       Terminal: wifi scan / wifi join <name>
Build: sh tools/make_isos.sh ../isos

Limits: WPA2-Personal (CCMP) only. Other Intel chips are not supported.
The group key is not installed, so broadcasts from the router are not read.
Legacy rates only (no 802.11n/ac/ax). No automatic reconnect; the password
is not saved.
