package com.ziran.modules;

import android.Manifest;
import android.content.Context;
import android.content.pm.PackageManager;
import android.media.AudioAttributes;
import android.media.AudioDeviceInfo;
import android.media.AudioFormat;
import android.media.AudioManager;
import android.media.AudioRecord;
import android.media.AudioRouting;
import android.media.AudioTrack;
import android.media.MediaRecorder;
import android.os.Handler;
import android.os.Looper;
import android.util.JsonReader;
import android.util.JsonToken;
import java.io.IOException;
import java.io.StringReader;
import java.util.HashMap;
import java.util.Map;
import org.json.JSONArray;
import org.json.JSONException;
import org.json.JSONObject;

/** PCM16 devices owned by one ZX runtime. Call blocking I/O on a worker. */
public final class Pcm {
    private final Context context;
    private final AudioManager manager;
    private final Map<Integer, Endpoint> endpoints = new HashMap<>();
    private int next = 1;
    private boolean closed;

    public Pcm(Context context) {
        this.context = context.getApplicationContext();
        manager = this.context.getSystemService(AudioManager.class);
    }

    // Do not wait for a blocking microphone read before silencing a rerouted track.
    private static final class Endpoint {
        final AudioRouting audio;
        AudioRouting.OnRoutingChangedListener listener;
        boolean rerouted;

        Endpoint(AudioRouting audio) {
            this.audio = audio;
        }

        synchronized void watch(int expected) {
            if (listener != null || expected <= 0) {
                throw new IllegalArgumentException();
            }
            AudioTrack track = (AudioTrack) audio;
            listener = new AudioRouting.OnRoutingChangedListener() {
                @Override
                public void onRoutingChanged(AudioRouting router) {
                    synchronized (Endpoint.this) {
                        if (listener != this) {
                            return;
                        }
                        AudioDeviceInfo route = router.getRoutedDevice();
                        if (route == null || route.getId() != expected) {
                            rerouted = true;
                            track.setVolume(0f);
                        }
                    }
                }
            };
            audio.addOnRoutingChangedListener(
                listener, new Handler(Looper.getMainLooper()));
            rerouted = false;
        }

        synchronized void unwatch() {
            if (listener != null) {
                audio.removeOnRoutingChangedListener(listener);
                listener = null;
            }
        }

        synchronized int volume(double value) {
            if (!(value >= 0 && value <= 1)) {
                throw new IllegalArgumentException();
            }
            if (rerouted && value > 0) {
                throw new IllegalStateException();
            }
            return ((AudioTrack) audio).setVolume((float) value);
        }

        synchronized boolean rerouted() {
            return rerouted;
        }

        void release() {
            if (audio instanceof AudioRecord) {
                ((AudioRecord) audio).release();
            } else {
                try {
                    unwatch();
                } finally {
                    ((AudioTrack) audio).release();
                }
            }
        }
    }

    private static JSONObject parse(String input) throws IOException, JSONException {
        if (input == null || input.length() > 262656) {
            throw new IllegalArgumentException();
        }
        JSONObject fields = new JSONObject();
        try (JsonReader reader = new JsonReader(new StringReader(input))) {
            reader.beginObject();
            while (reader.hasNext()) {
                String key = reader.nextName();
                if (fields.has(key) || fields.length() >= 12) {
                    throw new IllegalArgumentException();
                }
                if (reader.peek() == JsonToken.STRING) {
                    fields.put(key, reader.nextString());
                } else if (reader.peek() == JsonToken.NUMBER) {
                    if (key.equals("volume")) {
                        fields.put(key, reader.nextDouble());
                    } else {
                        fields.put(key, Integer.parseInt(reader.nextString()));
                    }
                } else {
                    throw new IllegalArgumentException();
                }
            }
            reader.endObject();
            if (reader.peek() != JsonToken.END_DOCUMENT) {
                throw new IllegalArgumentException();
            }
        }
        return fields;
    }

    private static int number(JSONObject q, String key) throws JSONException {
        return (Integer) q.get(key);
    }

    private static int samples(int count) {
        if (count < 0 || count > 65536) {
            throw new IllegalArgumentException();
        }
        return count;
    }

    private static short[] decode(String value) {
        if (value.length() % 4 != 0) {
            throw new IllegalArgumentException();
        }
        short[] data = new short[samples(value.length() / 4)];
        for (int i = 0; i < data.length * 2; i++) {
            int high = Character.digit(value.charAt(2 * i), 16);
            int low = Character.digit(value.charAt(2 * i + 1), 16);
            if (high < 0 || low < 0) {
                throw new IllegalArgumentException();
            }
            int bits = (high * 16 + low) << (8 * (i % 2));
            data[i / 2] = (short) (data[i / 2] | bits);
        }
        return data;
    }

    private static String encode(short[] data, int count) {
        StringBuilder value = new StringBuilder(data.length * 4);
        for (int i = 0; i < count; i++) {
            int s = data[i];
            value.append(Character.forDigit((s >> 4) & 15, 16));
            value.append(Character.forDigit(s & 15, 16));
            value.append(Character.forDigit((s >> 12) & 15, 16));
            value.append(Character.forDigit((s >> 8) & 15, 16));
        }
        return value.toString();
    }

    private boolean permitted() {
        return context.checkSelfPermission(Manifest.permission.RECORD_AUDIO)
            == PackageManager.PERMISSION_GRANTED;
    }

    private JSONObject configure(String op, JSONObject q, JSONObject reply)
        throws JSONException {
        int rate = number(q, "sampleRate");
        int mask = number(q, "channelMask");
        int encoding = number(q, "encoding");
        if (op.equals("getMinBufferSize")) {
            switch ((String) q.get("kind")) {
                case "record":
                    return reply.put(
                        "result", AudioRecord.getMinBufferSize(rate, mask, encoding));
                case "track":
                    return reply.put(
                        "result", AudioTrack.getMinBufferSize(rate, mask, encoding));
                default:
                    throw new IllegalArgumentException();
            }
        }
        int size = number(q, "bufferSizeInBytes");
        if (encoding != AudioFormat.ENCODING_PCM_16BIT || rate <= 0 || size <= 0
            || size > 4194304 || size % 2 != 0) {
            throw new IllegalArgumentException();
        }
        if (endpoints.size() >= 8 || next <= 0) {
            throw new IllegalStateException();
        }
        AudioRouting audio;
        if (op.equals("createRecord")) {
            int source = number(q, "audioSource");
            if (source != MediaRecorder.AudioSource.MIC
                || mask != AudioFormat.CHANNEL_IN_MONO) {
                throw new IllegalArgumentException();
            }
            if (!permitted()) {
                throw new SecurityException();
            }
            audio = new AudioRecord(source, rate, mask, encoding, size);
        } else {
            if (mask != AudioFormat.CHANNEL_OUT_MONO
                && mask != AudioFormat.CHANNEL_OUT_STEREO) {
                throw new IllegalArgumentException();
            }
            AudioAttributes.Builder attributes =
                new AudioAttributes.Builder().setUsage(number(q, "usage"));
            if (q.has("contentType")) {
                attributes.setContentType(number(q, "contentType"));
            }
            audio =
                new AudioTrack.Builder()
                    .setAudioAttributes(attributes.build())
                    .setAudioFormat(new AudioFormat.Builder()
                            .setEncoding(encoding)
                            .setSampleRate(rate)
                            .setChannelMask(mask)
                            .build())
                    .setTransferMode(q.has("transferMode") ? number(q, "transferMode")
                                                           : AudioTrack.MODE_STREAM)
                    .setBufferSizeInBytes(size)
                    .build();
        }
        int handle = next++;
        endpoints.put(handle, new Endpoint(audio));
        return reply.put("handle", handle);
    }

    private JSONObject dispatch(JSONObject q) throws JSONException {
        JSONObject reply = new JSONObject().put("ok", true);
        String op = (String) q.get("op");
        switch (op) {
            case "ready":
                return reply.put("permitted", permitted());
            case "mode":
                return reply.put("result", manager.getMode());
            case "isMusicActive":
                return reply.put("result", manager.isMusicActive());
            case "isMicrophoneMute":
                return reply.put("result", manager.isMicrophoneMute());
            case "getStreamVolume":
                return reply.put(
                    "result", manager.getStreamVolume(number(q, "streamType")));
            case "getDevices":
                JSONArray devices = new JSONArray();
                for (AudioDeviceInfo device : manager.getDevices(number(q, "flags"))) {
                    devices.put(new JSONObject()
                            .put("id", device.getId())
                            .put("type", device.getType()));
                }
                return reply.put("devices", devices);
            case "getMinBufferSize":
            case "createRecord":
            case "createTrack":
                return configure(op, q, reply);
        }
        int handle = number(q, "handle");
        Endpoint endpoint = endpoints.get(handle);
        if (endpoint == null) {
            throw new IllegalArgumentException();
        }
        AudioRouting audio = endpoint.audio;
        boolean input = audio instanceof AudioRecord;
        switch (op) {
            case "state":
                return reply.put("result",
                    input ? ((AudioRecord) audio).getState()
                          : ((AudioTrack) audio).getState());
            case "release":
                endpoints.remove(handle);
                endpoint.release();
                return reply.put("result", true);
            case "setPreferredDevice":
                int id = number(q, "device");
                int flags = input ? AudioManager.GET_DEVICES_INPUTS
                                  : AudioManager.GET_DEVICES_OUTPUTS;
                for (AudioDeviceInfo device : manager.getDevices(flags)) {
                    if (device.getId() == id) {
                        return reply.put("result", audio.setPreferredDevice(device));
                    }
                }
                return reply.put("result", false);
            case "routedDevice":
                AudioDeviceInfo route = audio.getRoutedDevice();
                return reply.put("result", route == null ? 0 : route.getId());
            case "stop":
                if (input) {
                    ((AudioRecord) audio).stop();
                } else {
                    ((AudioTrack) audio).stop();
                }
                return reply.put("result", true);
        }
        if (input) {
            AudioRecord record = (AudioRecord) audio;
            switch (op) {
                case "recordingState":
                    return reply.put("result", record.getRecordingState());
                case "startRecording":
                    record.startRecording();
                    return reply.put("result", true);
                case "read":
                    short[] data = new short[samples(number(q, "count"))];
                    int mode =
                        q.has("mode") ? number(q, "mode") : AudioRecord.READ_BLOCKING;
                    int n = record.read(data, 0, data.length, mode);
                    return reply.put("result", n).put("value", encode(data, n));
                default:
                    throw new IllegalArgumentException();
            }
        }
        AudioTrack track = (AudioTrack) audio;
        switch (op) {
            case "playState":
                return reply.put("result", track.getPlayState());
            case "play":
                track.play();
                break;
            case "write":
                short[] data = decode((String) q.get("value"));
                int mode =
                    q.has("mode") ? number(q, "mode") : AudioTrack.WRITE_BLOCKING;
                return reply.put("result", track.write(data, 0, data.length, mode));
            case "setVolume":
                return reply.put("result", endpoint.volume((Double) q.get("volume")));
            case "setLoopPoints":
                return reply.put("result",
                    track.setLoopPoints(
                        number(q, "start"), number(q, "end"), number(q, "count")));
            case "reloadStaticData":
                return reply.put("result", track.reloadStaticData());
            case "addOnRoutingChangedListener":
                endpoint.watch(number(q, "device"));
                break;
            case "removeOnRoutingChangedListener":
                endpoint.unwatch();
                break;
            case "rerouted":
                return reply.put("result", endpoint.rerouted());
            default:
                throw new IllegalArgumentException();
        }
        return reply.put("result", true);
    }

    public synchronized String call(String input) {
        try {
            if (closed) {
                throw new IllegalStateException();
            }
            return dispatch(parse(input)).toString();
        } catch (IOException | JSONException | RuntimeException error) {
            return "{\"ok\":false,\"error\":"
                + JSONObject.quote(error.getClass().getSimpleName()) + "}";
        }
    }

    public synchronized void close() {
        closed = true;
        for (Endpoint endpoint : endpoints.values()) {
            try {
                endpoint.release();
            } catch (RuntimeException ignored) {
                // Continue disposing the other devices even if Android lost one.
            }
        }
        endpoints.clear();
    }
}
