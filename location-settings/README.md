# Android location settings

`location-settings` reads the switch used by Bluetooth discovery on Android 11
and earlier. It also serves apps that need to explain a disabled location
provider. It requests no permissions and never reads coordinates.

`available` reports whether the application has a LocationManager. `enabled`
queries that manager each time. Both return `true` or `false` as text. Access
denial returns `SecurityException`. Unknown requests and a missing manager
for `enabled` have no result.

The portable caller uses the existing C99 service interface and Android JNI
bridge. As in AndroidX Core 1.18.0 LocationManagerCompat (Apache 2.0), the
host uses LocationManager.isLocationEnabled on API 28 and newer and checks
the network and GPS providers on API 26–27. No AndroidX implementation is
bundled. The Moto probe compares the live switch against the framework.
