# Android sleep segments

The `sleep-segments` service uses Google Play services to detect sleep. It needs
physical activity access, which the app requests itself.

Create a mutable broadcast with the `broadcasts` service’s `pending` request and
pass its token as `intent` to `requestSleepSegmentUpdates` or
`removeSleepSegmentUpdates`. Both return a `task`. Poll it with `task` until `done`,
or give up with `forget`. A failed task names the Play services error.

Pass a delivered broadcast’s `extras` unchanged to `hasEvents` or `extractEvents`.
Times are decimal strings in milliseconds.

`bash tests/sleep-segments/check.sh` subscribes and decodes events on the attached
Moto. Real overnight delivery is not part of that test.
