package com.ziran.modules;

import android.content.Context;
import com.ziran.app.ZxBarcode;
import org.json.JSONArray;
import org.json.JSONException;
import org.json.JSONObject;

/** A short JSON header followed by one unsigned luminance byte per UTF-16 unit. */
public final class Barcode {
    private boolean closed;

    public Barcode(Context context) {
    }

    public synchronized String call(String input) {
        if (closed) {
            return "{\"error\":\"IllegalStateException\"}";
        }
        try {
            int split = input.indexOf('\n');
            if (split < 0 || split > 2048) {
                throw new IllegalArgumentException();
            }
            JSONObject header = new JSONObject(input.substring(0, split));
            int width = header.getInt("width"), height = header.getInt("height");
            int count = input.length() - split - 1;
            if (width <= 0 || height <= 0 || width > 4096 || height > 4096
                || (long) width * height != count || !header.has("formats")) {
                throw new IllegalArgumentException();
            }
            byte[] pixels = new byte[count];
            for (int i = 0; i < count; ++i) {
                char value = input.charAt(split + 1 + i);
                if (value > 255) {
                    throw new IllegalArgumentException();
                }
                pixels[i] = (byte) value;
            }
            String[] result;
            if (header.isNull("formats")) {
                result = ZxBarcode.decodeQr(pixels, width, height);
            } else {
                JSONArray values = header.getJSONArray("formats");
                String[] formats = new String[values.length()];
                for (int i = 0; i < formats.length; ++i) {
                    formats[i] = values.getString(i);
                }
                result = ZxBarcode.decodeOneD(pixels, width, height, formats);
            }
            if (result == null) {
                return "{}";
            }
            return new JSONObject()
                .put("text", result[0])
                .put("format", result[1])
                .toString();
        } catch (JSONException | IllegalArgumentException failure) {
            return "{\"error\":\"IllegalArgumentException\"}";
        }
    }

    public synchronized void close() {
        closed = true;
    }
}
