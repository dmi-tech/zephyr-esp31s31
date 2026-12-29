# esp32s3 OTA integration

Board-owned status reporting that connects the OTA lifecycle to this board's
physical indicators. Public contracts live in include/; implementation lives
in src/.

`otafleet_network_time` is the board-owned IPv4 SNTP bootstrap. It resolves all
A records and shares one bounded deadline across them so DNS ordering cannot
block authenticated TLS startup.
