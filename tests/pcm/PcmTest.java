package com.ziran.pcm.test;

import android.Manifest;
import android.app.Activity;
import android.app.Instrumentation;
import android.content.Context;
import android.content.pm.PackageManager;
import android.media.AudioAttributes;
import android.media.AudioDeviceInfo;
import android.media.AudioFormat;
import android.media.AudioManager;
import android.media.AudioRecord;
import android.media.AudioTrack;
import android.os.Bundle;
import com.ziran.modules.Pcm;
import java.util.HashMap;
import java.util.Map;
import org.json.JSONArray;
import org.json.JSONObject;

public final class PcmTest extends Instrumentation {
    private static final int RATE = 48000;
    private static final int PCM16 = AudioFormat.ENCODING_PCM_16BIT;
    private static final int INPUT = AudioFormat.CHANNEL_IN_MONO;
    private static final int OUTPUT = AudioFormat.CHANNEL_OUT_MONO;
    private static final int FRAMES = 1024;

    @Override
    public void onCreate(Bundle args) {
        super.onCreate(args);
        start();
    }

    private static void check(boolean ok, String detail) {
        if (!ok) {
            throw new AssertionError(detail);
        }
    }

    private static JSONObject request(String op) throws Exception {
        return new JSONObject().put("op", op);
    }

    private static JSONObject call(Pcm client, JSONObject request) throws Exception {
        JSONObject reply = new JSONObject(client.call(request.toString()));
        check(reply.getBoolean("ok"), request.getString("op") + " " + reply);
        return reply;
    }

    private static void expect(Pcm client, JSONObject request, int expected)
        throws Exception {
        JSONObject reply = call(client, request);
        check(reply.getInt("result") == expected,
            request.getString("op") + " expected " + expected + ", got " + reply);
    }

    private static void reject(Pcm client, String request) throws Exception {
        JSONObject reply = new JSONObject(client.call(request));
        check(!reply.getBoolean("ok") && !reply.getString("error").isEmpty(),
            "expected rejection, got " + reply);
    }

    private static JSONObject format(String op, int mask) throws Exception {
        return request(op)
            .put("sampleRate", RATE)
            .put("channelMask", mask)
            .put("encoding", PCM16);
    }

    private static void checkQueries(Context context, Pcm client) throws Exception {
        boolean permitted =
            context.checkSelfPermission(Manifest.permission.RECORD_AUDIO)
            == PackageManager.PERMISSION_GRANTED;
        check(call(client, request("ready")).getBoolean("permitted") == permitted,
            "record permission mismatch");
        AudioManager manager = context.getSystemService(AudioManager.class);
        expect(client, request("mode"), manager.getMode());
        expect(client,
            request("getStreamVolume").put("streamType", AudioManager.STREAM_MUSIC),
            manager.getStreamVolume(AudioManager.STREAM_MUSIC));
        check(call(client, request("isMicrophoneMute")).getBoolean("result")
                == manager.isMicrophoneMute(),
            "mute state mismatch");
        call(client, request("isMusicActive")).getBoolean("result");
        check(
            !permitted, "test requires a fresh installation without microphone access");
        JSONObject denied = format("createRecord", INPUT)
                                .put("audioSource", 1)
                                .put("bufferSizeInBytes", 16384);
        check(new JSONObject(client.call(denied.toString()))
                  .getString("error")
                  .equals("SecurityException"),
            "missing microphone permission must fail before creating a recorder");
        for (int flags : new int[] {AudioManager.GET_DEVICES_INPUTS,
                 AudioManager.GET_DEVICES_OUTPUTS, AudioManager.GET_DEVICES_ALL}) {
            Map<Integer, Integer> expected = new HashMap<>();
            for (AudioDeviceInfo device : manager.getDevices(flags)) {
                expected.put(device.getId(), device.getType());
            }
            JSONArray devices = call(client, request("getDevices").put("flags", flags))
                                    .getJSONArray("devices");
            for (int i = 0; i < devices.length(); ++i) {
                JSONObject device = devices.getJSONObject(i);
                Integer type = expected.remove(device.getInt("id"));
                check(type != null && type == device.getInt("type"), device.toString());
            }
            check(expected.isEmpty(), "missing devices " + expected);
        }
        // Only query the platform's buffer sizes. Never construct a recorder.
        expect(client,
            format("getMinBufferSize", INPUT)
                .put("sampleRate", 16000)
                .put("kind", "record"),
            AudioRecord.getMinBufferSize(16000, INPUT, PCM16));
        expect(client, format("getMinBufferSize", INPUT).put("kind", "record"),
            AudioRecord.getMinBufferSize(RATE, INPUT, PCM16));
        expect(client, format("getMinBufferSize", OUTPUT).put("kind", "track"),
            AudioTrack.getMinBufferSize(RATE, OUTPUT, PCM16));
    }

    private static int createTrack(Pcm client) throws Exception {
        JSONObject track = format("createTrack", OUTPUT)
                               .put("bufferSizeInBytes", FRAMES * 2)
                               .put("usage", AudioAttributes.USAGE_MEDIA)
                               .put("contentType", AudioAttributes.CONTENT_TYPE_MUSIC)
                               .put("transferMode", AudioTrack.MODE_STATIC);
        return call(client, track).getInt("handle");
    }

    // A stopped streaming track fills up without ever playing a sample. Verify
    // that the caller sees the short write and can still query and release it.
    private static void checkNonBlocking(Pcm client) throws Exception {
        int bytes =
            Math.max(FRAMES * 2, AudioTrack.getMinBufferSize(RATE, OUTPUT, PCM16));
        int handle = call(client,
            format("createTrack", OUTPUT)
                .put("bufferSizeInBytes", bytes)
                .put("usage", AudioAttributes.USAGE_MEDIA)
                .put("transferMode", AudioTrack.MODE_STREAM))
                         .getInt("handle");
        try {
            StringBuilder block = new StringBuilder();
            for (int i = 0; i < FRAMES; i++)
                block.append("0000");
            JSONObject write =
                request("write").put("handle", handle).put("value", block.toString());
            expect(client, write.put("mode", -1), AudioTrack.ERROR_BAD_VALUE);
            write.put("mode", AudioTrack.WRITE_NON_BLOCKING);
            int total = 0;
            for (int i = 0; i < 64; i++) {
                int n = call(client, write).getInt("result");
                check(n >= 0 && n <= FRAMES, "invalid nonblocking count " + n);
                if (n == 0)
                    break;
                total += n;
            }
            check(total > 0, "empty streaming buffer");
            expect(client, write, 0);
            expect(client, request("playState").put("handle", handle),
                AudioTrack.PLAYSTATE_STOPPED);
        } finally {
            call(client, request("release").put("handle", handle));
        }
    }

    private static void checkTrack(Pcm client) throws Exception {
        int handle = createTrack(client);
        JSONObject state = request("state").put("handle", handle);
        JSONObject playState = request("playState").put("handle", handle);
        expect(client, state, AudioTrack.STATE_NO_STATIC_DATA);
        expect(client, playState, AudioTrack.PLAYSTATE_STOPPED);
        int route = call(client, request("routedDevice").put("handle", handle))
                        .getInt("result");
        JSONArray outputs = call(client,
            request("getDevices").put("flags", AudioManager.GET_DEVICES_OUTPUTS))
                                .getJSONArray("devices");
        boolean known = route == 0;
        for (int i = 0; i < outputs.length(); i++) {
            known |= outputs.getJSONObject(i).getInt("id") == route;
        }
        check(known, "unexpected route " + route);
        int device = outputs.getJSONObject(0).getInt("id");
        call(client,
            request("addOnRoutingChangedListener")
                .put("handle", handle)
                .put("device", device));
        call(client, request("rerouted").put("handle", handle)).getBoolean("result");
        call(client, request("removeOnRoutingChangedListener").put("handle", handle));
        reject(
            client, request("read").put("handle", handle).put("count", 1).toString());
        reject(client,
            request("setVolume").put("handle", handle).put("volume", 1.1).toString());
        JSONObject write = request("write").put("handle", handle);
        for (String invalid : new String[] {"0", "00", "zzzz"}) {
            reject(client, write.put("value", invalid).toString());
        }
        expect(client, state, AudioTrack.STATE_NO_STATIC_DATA);
        StringBuilder silence = new StringBuilder(FRAMES * 4);
        for (int i = 0; i < FRAMES; ++i) {
            silence.append("0000");
        }
        expect(client, write.put("value", silence.toString()), FRAMES);
        expect(client, state, AudioTrack.STATE_INITIALIZED);
        expect(client,
            request("setLoopPoints")
                .put("handle", handle)
                .put("start", 0)
                .put("end", FRAMES)
                .put("count", 1),
            AudioTrack.SUCCESS);
        expect(client, request("setVolume").put("handle", handle).put("volume", 0.0),
            AudioTrack.SUCCESS);
        expect(client, request("reloadStaticData").put("handle", handle),
            AudioTrack.SUCCESS);
        expect(client, playState, AudioTrack.PLAYSTATE_STOPPED);
        JSONObject release = request("release").put("handle", handle);
        check(call(client, release).has("result"), "missing release result");
        reject(client, state.toString());
        reject(client, release.toString());
    }

    @Override
    public void onStart() {
        Bundle result = new Bundle();
        try {
            Context context = getTargetContext();
            Pcm client = new Pcm(context);
            try {
                checkQueries(context, client);
                reject(client, "{");
                reject(client, "{}");
                reject(client, "{\"op\":\"ready\",\"op\":\"ready\"}");
                reject(client, "{\"op\":[]}");
                reject(client, request("unknown").toString());
                reject(client, request("state").toString());
                reject(client,
                    format("getMinBufferSize", INPUT)
                        .put("kind", "invalid")
                        .toString());
                checkTrack(client);
                checkNonBlocking(client);
                int pending = createTrack(client);
                client.close();
                reject(client, request("state").put("handle", pending).toString());
                reject(client, request("ready").toString());
            } finally {
                client.close();
            }
            result.putString("stream", "PASS PCM silent static track and disposal");
            finish(Activity.RESULT_OK, result);
        } catch (Throwable error) {
            result.putString("stream", error.toString());
            finish(Activity.RESULT_CANCELED, result);
        }
    }
}
