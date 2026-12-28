package com.ziran.app;

import android.app.Activity;
import android.content.Context;
import java.util.ArrayDeque;
import java.util.HashMap;
import java.util.concurrent.ConcurrentHashMap;
import java.util.concurrent.atomic.AtomicLong;
import java.util.concurrent.atomic.AtomicReference;
import org.json.JSONException;
import org.json.JSONObject;

/**
 * Window-scoped subscriptions. Workers never retain a VM or enter a Kotlin callback.
 */
public final class CameraBridge {
    private static final AtomicLong next = new AtomicLong();
    private static final ConcurrentHashMap<Long, Inbox> routes =
        new ConcurrentHashMap<>();
    private final HashMap<Long, Inbox> owned = new HashMap<>();
    private final AtomicReference<Activity> window;
    private final Context context;
    private long reader;
    private Activity readerActivity;

    private static final class Inbox {
        private final ArrayDeque<String> pending = new ArrayDeque<>();
        private boolean closed;

        synchronized void put(int kind, String event) {
            // Keep every analyzed result in order. Dropping a non-smile could turn
            // two separate smiles into one uninterrupted streak. Only the analysis
            // worker waits here, and CameraX keeps just the latest input frame.
            while (kind == 4 && pending.size() >= 4 && !closed) {
                try {
                    wait();
                } catch (InterruptedException interrupted) {
                    Thread.currentThread().interrupt();
                    return;
                }
            }
            if (closed)
                return;
            if (kind == 6 || kind == 2 || kind == 3)
                pending.clear();
            if (pending.size() < 4)
                pending.addLast(event);
        }

        synchronized String poll() {
            String value = pending.pollFirst();
            notifyAll();
            return value == null ? "{}" : value;
        }

        synchronized void close() {
            closed = true;
            pending.clear();
            notifyAll();
        }
    }

    public CameraBridge(Context context, AtomicReference<Activity> window) {
        this.context = context;
        this.window = window;
    }

    public static void result(
        long token, int kind, String text, int count, float probability) {
        Inbox inbox = routes.get(token);
        if (inbox == null)
            return;
        try {
            inbox.put(kind,
                new JSONObject()
                    .put("kind", kind)
                    .put("text", text)
                    .put("count", count)
                    .put("probability", probability)
                    .toString());
        } catch (JSONException invalid) {
            throw new IllegalArgumentException(invalid);
        }
    }

    private void stopReader() {
        if (readerActivity != null)
            CameraService.nfc(readerActivity, 0);
        readerActivity = null;
        reader = 0;
    }

    public synchronized String call(String request) {
        try {
            if (request.startsWith("feature:")) {
                return Boolean.toString(
                    context.getPackageManager().hasSystemFeature(request.substring(8)));
            }
            if (request.equals("status"))
                return Integer.toString(CameraService.nfcStatus(window.get()));
            if (request.equals("open")) {
                long token = next.incrementAndGet();
                Inbox inbox = new Inbox();
                owned.put(token, inbox);
                routes.put(token, inbox);
                return Long.toString(token);
            }
            int split = request.indexOf(':');
            long token = Long.parseLong(request.substring(split + 1));
            Inbox inbox = owned.get(token);
            if (inbox == null)
                throw new IllegalStateException();
            switch (request.substring(0, split)) {
                case "poll":
                    return inbox.poll();
                case "unbind":
                    Activity activity = window.get();
                    if (activity != null)
                        activity.runOnUiThread(() -> CameraService.unbind(token));
                    return "true";
                case "nfc":
                    stopReader();
                    readerActivity = window.get();
                    if (readerActivity == null)
                        throw new IllegalStateException();
                    reader = token;
                    CameraService.nfc(readerActivity, token);
                    return "true";
                case "close":
                    routes.remove(token);
                    owned.remove(token).close();
                    if (reader == token)
                        stopReader();
                    return "true";
                default:
                    throw new IllegalArgumentException();
            }
        } catch (RuntimeException failure) {
            return "{\"error\":" + JSONObject.quote(failure.getClass().getSimpleName())
                + "}";
        }
    }

    public synchronized void close() {
        for (Long token : owned.keySet())
            routes.remove(token).close();
        owned.clear();
        stopReader();
    }
}
