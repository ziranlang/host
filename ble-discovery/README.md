# Android Bluetooth LE discovery

`ble-discovery` performs one filtered, low-latency scan per ZX runtime.
The app owns permission prompts, the timeout and the Location setting check.
For API 30 and below declare `ACCESS_FINE_LOCATION` with `maxSdkVersion="30"`.
For apps that never derive location from scans, explicitly declare the
`neverForLocation` flag on `BLUETOOTH_SCAN` in the app manifest.

`ready` reports scanner availability. `start:` takes one or more comma-separated
canonical service UUIDs. `stop` clears queued events. `poll` returns an object
with an address and nullable advertised and device names, `{}` when idle, or
`failure` with an Android error code. Negative codes indicate denied access
(-1), an unavailable scanner (-2), a start error (-3) or queue overflow (-4).
Starting another scan cancels the previous one. Closing releases the scanner.
The queue holds up to 256 events. No results are saved to disk.
