package com.ziran.segments.test;

import android.app.Activity;
import android.app.Instrumentation;
import android.app.PendingIntent;
import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.os.Build;
import android.os.Bundle;
import android.os.SystemClock;
import com.google.android.gms.common.internal.safeparcel.SafeParcelableSerializer;
import com.google.android.gms.location.SleepSegmentEvent;
import com.ziran.app.BroadcastMessage;
import com.ziran.app.ZxPendingIntents;
import com.ziran.modules.Broadcasts;
import com.ziran.modules.SleepSegments;
import java.util.ArrayList;
import java.util.concurrent.LinkedBlockingQueue;
import java.util.concurrent.TimeUnit;
import org.json.JSONArray;
import org.json.JSONException;
import org.json.JSONObject;

/** Subscribes through Google Play services and decodes its own event format. */
public final class SegmentsTest extends Instrumentation {
    // The key Play services 19.0.0 reads in SleepSegmentEvent.extractEvents.
    private static final String EVENTS =
        "com.google.android.location.internal.EXTRA_SLEEP_SEGMENT_RESULT";

    public static final class Receiver extends BroadcastReceiver {
        static final LinkedBlockingQueue<String> messages = new LinkedBlockingQueue<>();

        @Override
        public void onReceive(Context context, Intent intent) {
            try {
                messages.add(BroadcastMessage.encode(intent));
            } catch (JSONException error) {
                throw new AssertionError(error);
            }
        }
    }

    private boolean denied;

    @Override
    public void onCreate(Bundle arguments) {
        super.onCreate(arguments);
        denied = "true".equals(arguments.getString("denied"));
        start();
    }

    private static void check(boolean condition, String description) {
        if (!condition) {
            throw new AssertionError(description);
        }
    }

    private static JSONObject call(SleepSegments service, JSONObject message)
        throws JSONException {
        return new JSONObject(service.call(message.toString()));
    }

    private static JSONObject op(String name) throws JSONException {
        return new JSONObject().put("op", name);
    }

    private static void reject(SleepSegments service, JSONObject message)
        throws JSONException {
        JSONObject reply = call(service, message);
        check(!reply.getBoolean("ok")
                && "IllegalArgumentException".equals(reply.getString("error")),
            message + " -> " + reply);
    }

    private static JSONObject settle(SleepSegments service, JSONObject message)
        throws JSONException {
        JSONObject started = call(service, message);
        check(started.getBoolean("ok"), message + " -> " + started);
        JSONObject poll = op("task").put("task", started.getString("task"));
        long deadline = SystemClock.elapsedRealtime() + 15000;
        JSONObject reply = call(service, poll);
        while (reply.getBoolean("ok") && !reply.getBoolean("done")) {
            check(SystemClock.elapsedRealtime() < deadline, message + " timed out");
            SystemClock.sleep(25);
            reply = call(service, poll);
        }
        reject(service, poll); // The reply released its task.
        return reply;
    }

    private static void complete(SleepSegments service, JSONObject message)
        throws JSONException {
        JSONObject reply = settle(service, message);
        check(reply.getBoolean("ok"), message + " -> " + reply);
    }

    /** Without activity recognition access, Play services itself fails the task. */
    private String verifyDenied() throws Exception {
        Broadcasts broadcasts = new Broadcasts(getTargetContext());
        SleepSegments service = new SleepSegments(getTargetContext());
        String token =
            new JSONObject(broadcasts.call(pending().toString())).getString("token");
        try {
            JSONObject reply = settle(service,
                op("requestSleepSegmentUpdates")
                    .put("intent", token)
                    .put("request", 1));
            check(!reply.getBoolean("ok") && reply.getBoolean("done")
                    && "ExecutionException".equals(reply.getString("error"))
                    && "SecurityException".equals(reply.getString("cause"))
                    && reply.getString("message").contains("ACTIVITY_RECOGNITION"),
                "denied subscription " + reply);
            return reply.toString();
        } finally {
            service.close();
            broadcasts.call(op("cancelPending").put("operation", token).toString());
            broadcasts.close();
        }
    }

    private JSONObject pending() throws JSONException {
        int mutable = Build.VERSION.SDK_INT >= 31 ? PendingIntent.FLAG_MUTABLE : 0;
        JSONObject component =
            new JSONObject()
                .put("packageName", getTargetContext().getPackageName())
                .put("className", Receiver.class.getName());
        return op("pending")
            .put("kind", "broadcast")
            .put("requestCode", "0")
            .put("flags", Integer.toString(PendingIntent.FLAG_UPDATE_CURRENT | mutable))
            .put("intent",
                new JSONObject()
                    .put("component", component)
                    .put("action", "SEGMENTS")
                    .put("extras", new JSONObject()));
    }

    /** Sends the intent as Play services does and returns the extras a program sees. */
    private JSONObject deliver(String token, Intent result) throws Exception {
        ZxPendingIntents.find(token).send(getTargetContext(), 0, result);
        String message = Receiver.messages.poll(10, TimeUnit.SECONDS);
        check(message != null, "no delivery");
        return new JSONObject(message).getJSONObject("extras");
    }

    private void verify() throws Exception {
        Context context = getTargetContext();
        Broadcasts broadcasts = new Broadcasts(context);
        SleepSegments service = new SleepSegments(context);
        String token =
            new JSONObject(broadcasts.call(pending().toString())).getString("token");
        try {
            JSONObject request =
                op("requestSleepSegmentUpdates").put("intent", token).put("request", 1);
            complete(service, request);
            JSONObject again = call(service, request);
            JSONObject forgotten = new JSONObject().put("task", again.get("task"));
            check(call(service, forgotten.put("op", "forget")).getBoolean("ok"),
                "forget");
            reject(service, forgotten.put("op", "task"));
            reject(service,
                op("requestSleepSegmentUpdates").put("intent", "0").put("request", 1));
            reject(service, request.put("request", "1"));

            long start = 1766800000123L;
            ArrayList<byte[]> events = new ArrayList<>();
            events.add(SafeParcelableSerializer.serializeToBytes(
                new SleepSegmentEvent(start, start + 28800456, 0, 0, 0)));
            events.add(SafeParcelableSerializer.serializeToBytes(
                new SleepSegmentEvent(start + 40000000, start + 40000001, 2, 0, 0)));
            JSONObject extras =
                deliver(token, new Intent().putExtra(EVENTS, events).putExtra("n", 1));
            check("parcel".equals(extras.getJSONObject(EVENTS).getString("type")),
                "extras " + extras);
            check(call(service, op("hasEvents").put("extras", extras))
                      .getBoolean("value"),
                "has events");
            JSONArray found = call(service, op("extractEvents").put("extras", extras))
                                  .getJSONArray("value");
            JSONObject first = found.getJSONObject(0), second = found.getJSONObject(1);
            check(found.length() == 2
                    && Long.toString(start).equals(first.get("startTimeMillis"))
                    && Long.toString(start + 28800456)
                        .equals(first.get("endTimeMillis"))
                    && "28800456".equals(first.get("segmentDurationMillis"))
                    && first.getInt("status") == SleepSegmentEvent.STATUS_SUCCESSFUL
                    && "1".equals(second.get("segmentDurationMillis"))
                    && second.getInt("status") == SleepSegmentEvent.STATUS_NOT_DETECTED,
                "events " + found);

            JSONObject none = deliver(token, new Intent().putExtra("n", 1));
            check(
                !call(service, op("hasEvents").put("extras", none)).getBoolean("value")
                    && call(service, op("extractEvents").put("extras", none))
                            .getJSONArray("value")
                            .length()
                        == 0,
                "no events " + none);
            complete(service, op("removeSleepSegmentUpdates").put("intent", token));
        } finally {
            service.close();
            broadcasts.call(op("cancelPending").put("operation", token).toString());
            broadcasts.close();
        }
    }

    @Override
    public void onStart() {
        Bundle result = new Bundle();
        try {
            if (denied) {
                result.putString("failure", verifyDenied());
                result.putString("stream", "PASS denied sleep segments");
            } else {
                verify();
                result.putString("stream", "PASS sleep segments");
            }
            finish(Activity.RESULT_OK, result);
        } catch (Exception | AssertionError failure) {
            result.putString("stream", android.util.Log.getStackTraceString(failure));
            finish(Activity.RESULT_CANCELED, result);
        }
    }
}
