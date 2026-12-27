# Android GATT client

`gatt` uses the existing BSD-3-Clause host JNI bridge used by `broadcasts`.
Android's BluetoothGatt API (26–36) owns device I/O and object identity.
No portable GATT client in the SDK provides Android callbacks or permissions.
The caller owns permission prompts, operation ordering, reconnect policy and
sensor decoding. This provider never scans or changes adapter settings.

Send flat JSON objects with `op`. Replies contain `ok` and either the fields
below or an `error` exception name. `ready` returns `available`, `permitted`,
`enabled` (false when permission is missing) and `sdkInt`. `elapsedRealtime`
returns Android monotonic milliseconds in `result`. `checkSelfPermission` takes
`permission` and returns Android’s integer permission status in `result` without
requesting a grant. `checkBluetoothAddress` takes `address` and returns the
platform validation result as a boolean without contacting the device.

`{"op":"connect","address":"AA:BB:CC:DD:EE:FF","autoConnect":true,"transport":2}`
returns a positive `handle`. Include that GATT `handle` on each operation below.

| Operation | Additional fields | Success fields |
| --- | --- | --- |
| getService | uuid | handle |
| getCharacteristic | service, uuid | handle, properties |
| getDescriptor | characteristic, uuid | handle |
| discoverServices, disconnect, close | | result |
| setCharacteristicNotification | characteristic, enable | result |
| writeDescriptor | descriptor, value | result, status |
| readCharacteristic | characteristic | result |

Use full UUIDs and hex strings for bytes. Lookup returns 0 for missing objects.
Child handles belong to one connection and expire on disconnect or rediscovery.
A true `result` means Android accepted the request. Wait for descriptorWrite
before requesting a battery read. Closing removes queued events for the client.

Call `{"op":"poll"}` on the ZX thread until `event` is `none`. Other events
include `handle` and `status`. `connectionStateChange` adds `newState`,
`servicesDiscovered` adds no fields, `descriptorWrite` adds `descriptor`, and
`characteristicRead` and `characteristicChanged` add `characteristic` and `value`.

Limits are 2048 UTF-16 units and eight fields per request, eight clients,
256 child objects per client, 512 bytes per value and 256 pending events.
Poll reports `QueueOverflowException` on event loss. Close affected sessions
and reconnect before relying on further events.
