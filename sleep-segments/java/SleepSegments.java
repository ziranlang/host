package com.ziran.modules;

import static com.ziran.app.HostReply.field;

import android.app.PendingIntent;
import android.content.Context;
import android.content.Intent;
import com.google.android.gms.common.api.ApiException;
import com.google.android.gms.location.ActivityRecognition;
import com.google.android.gms.location.ActivityRecognitionClient;
import com.google.android.gms.location.SleepSegmentEvent;
import com.google.android.gms.location.SleepSegmentRequest;
import com.google.android.gms.tasks.Task;
import com.ziran.app.BroadcastMessage;
import com.ziran.app.HostReply;
import com.ziran.app.ZxPendingIntents;
import java.util.HashMap;
import org.json.JSONArray;
import org.json.JSONException;
import org.json.JSONObject;

/** Google Play services sleep detection. Requests return a task to poll. */
public final class SleepSegments {
    private final Context context;
    private final HashMap<String, Task<Void>> tasks = new HashMap<>();
    private ActivityRecognitionClient client;
    private long last;

    public SleepSegments(Context context) {
        this.context = context;
    }

    private JSONObject track(Task<Void> task) throws JSONException {
        String id = Long.toString(++last);
        tasks.put(id, task);
        return HostReply.ok().put("task", id);
    }

    private JSONObject poll(String id) throws JSONException {
        Task<Void> task = tasks.get(id);
        if (task == null) {
            throw new IllegalArgumentException("Unknown task " + id);
        }
        if (!task.isComplete()) {
            return HostReply.ok().put("done", false);
        }
        tasks.remove(id);
        if (task.isSuccessful()) {
            return HostReply.ok().put("done", true);
        }
        JSONObject reply = new JSONObject().put("ok", false).put("done", true);
        if (task.isCanceled()) {
            return reply.put("error", "CancellationException");
        }
        Exception cause = task.getException();
        reply.put("error", "ExecutionException")
            .put("cause", cause.getClass().getSimpleName())
            .put("message", cause.getMessage());
        if (cause instanceof ApiException) {
            reply.put("status", ((ApiException) cause).getStatusCode());
        }
        return reply;
    }

    private static JSONArray events(Intent intent) throws JSONException {
        JSONArray events = new JSONArray();
        for (SleepSegmentEvent event : SleepSegmentEvent.extractEvents(intent)) {
            events.put(new JSONObject()
                    .put("startTimeMillis", Long.toString(event.getStartTimeMillis()))
                    .put("endTimeMillis", Long.toString(event.getEndTimeMillis()))
                    .put("segmentDurationMillis",
                        Long.toString(event.getSegmentDurationMillis()))
                    .put("status", event.getStatus()));
        }
        return events;
    }

    private JSONObject updates(String op, JSONObject message) throws JSONException {
        PendingIntent delivery =
            ZxPendingIntents.find(field(message, "intent", String.class));
        if (client == null) {
            client = ActivityRecognition.getClient(context);
        }
        if (op.equals("removeSleepSegmentUpdates")) {
            return track(client.removeSleepSegmentUpdates(delivery));
        }
        return track(client.requestSleepSegmentUpdates(delivery,
            new SleepSegmentRequest(field(message, "request", Integer.class))));
    }

    private JSONObject dispatch(JSONObject message) throws JSONException {
        String op = field(message, "op", String.class);
        switch (op) {
            case "requestSleepSegmentUpdates":
            case "removeSleepSegmentUpdates":
                return updates(op, message);
            case "task":
                return poll(field(message, "task", String.class));
            case "forget":
                tasks.remove(field(message, "task", String.class));
                return HostReply.ok();
            case "hasEvents":
                return HostReply.ok().put("value",
                    SleepSegmentEvent.hasEvents(BroadcastMessage.serialized(
                        field(message, "extras", JSONObject.class))));
            case "extractEvents":
                return HostReply.ok().put("value",
                    events(BroadcastMessage.serialized(
                        field(message, "extras", JSONObject.class))));
            default:
                throw new IllegalArgumentException("Unknown sleep request " + op);
        }
    }

    public String call(String request) {
        try {
            return dispatch(new JSONObject(request)).toString();
        } catch (JSONException | RuntimeException failure) {
            return HostReply.failure(failure);
        }
    }

    public void close() {
        // The subscription and its pending intent survive disposal of the image.
        tasks.clear();
    }
}
