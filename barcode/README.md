# Android barcode reader

The `barcode` service decodes caller-supplied luminance frames with the SDK’s
optional ZXing provider. It does not open the camera or need camera permission.

Send a JSON object with `width`, `height` and `formats`, then a newline and
one unsigned luminance value per UTF-16 code unit in row order. Each dimension
must be between 1 and 4096. The header can use up to 2048 code units.
Set `formats` to `null` for QR or pass an array of supported 1D format names.

A successful reply contains `text` and `format`. An unreadable frame returns
`{}`. Invalid requests or a closed reader return an `error` field. A missing
Android service or an oversized transport request returns no value.
