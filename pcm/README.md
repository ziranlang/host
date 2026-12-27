# Android PCM devices

`host/pcm` registers `pcm` through the BSD-3-Clause host JNI bridge used by
`gatt`. Android API 26+ owns AudioRecord and AudioTrack. The existing
`ziran/audio` AAudio recorder collects bounded 16 kHz clips. It cannot expose
48 kHz input, Android routing callbacks or static AudioTrack loop points.
The caller owns permission prompts, scheduling, signal processing and retries.

Send a flat JSON object with `op` and the listed fields. Use Android integer
constants. Success includes `ok:true` and the fields below. Scalar operations
return `result`, including Android negative status codes and partial counts.
Void calls return `result:true`. Exceptions return `ok:false` and `error`
(simple class name). An unavailable bridge or oversized input returns ZX void.

| Operation | Fields | Reply |
| --- | --- | --- |
| ready | | permitted (RECORD_AUDIO) |
| mode, isMusicActive, isMicrophoneMute | | result |
| getStreamVolume | streamType | result |
| getDevices | flags | devices array of id and type |
| getMinBufferSize | kind (`record` or `track`), sampleRate, channelMask, encoding | result in bytes |
| createRecord | audioSource, sampleRate, channelMask, encoding, bufferSizeInBytes | handle |
| createTrack | usage, optional contentType and transferMode, sampleRate, channelMask, encoding, bufferSizeInBytes | handle |

Use MIC mono input and mono or stereo output, PCM16. Omitted transferMode
means MODE_STREAM. Omitted contentType leaves the attribute builder default.
Include `handle` on every operation below.

| Endpoint | Operations and additional fields |
| --- | --- |
| Both | state, stop, release, setPreferredDevice(device), routedDevice |
| Record | startRecording, recordingState, read(count, optional mode) |
| Track | play, playState, write(value, optional mode), setVolume(volume), setLoopPoints(start,end,count), reloadStaticData |
| Track | addOnRoutingChangedListener(device), rerouted, removeOnRoutingChangedListener |

`device` is an integer ID. `routedDevice` returns the current ID or 0 for null.
The listener latches `rerouted` and mutes on any missing or unexpected route.
Positive volume is then rejected until a new listener is registered. Volume
ranges from 0 to 1. Loop positions are frames. Release invalidates the handle.

`read` and `write` pass `mode` to Android's ShortArray overloads. Omit it for
blocking transfers on a worker. Use `READ_NON_BLOCKING` or `WRITE_NON_BLOCKING`
to return immediately with the available count. A zero count means no progress.
Resume with the remaining slice when the device is ready. Invalid modes return
Android's `ERROR_BAD_VALUE` on initialized devices. Pass only the requested slice
as `value` in little-endian hex. `read` returns `value` containing exactly the
positive `result` samples, or an empty string on zero or error. Copy into the
caller's offset. Counts are shorts, up to 65536 per call. Limits are 8 handles,
4 MiB per requested buffer, 12 fields and 262656 UTF-16 units per request.

`tests/pcm/check.sh` builds the ARM bridge and runs silent instrumentation on
the locked Moto. `--build-only` skips device access. No test starts either device.
