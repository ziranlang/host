package com.ziran.modules;

import android.app.Activity;
import android.app.AlertDialog;
import android.app.DatePickerDialog;
import android.app.TimePickerDialog;
import android.content.ComponentName;
import android.content.Context;
import android.content.Intent;
import android.media.RingtoneManager;
import android.net.Uri;
import android.os.Handler;
import android.os.Looper;
import android.provider.DocumentsContract;
import android.view.Window;
import com.ziran.app.BroadcastMessage;
import com.ziran.app.MainThread;
import com.ziran.app.ResultActivity;
import com.ziran.app.ResultHost;
import java.util.HashMap;
import java.util.Iterator;
import java.util.concurrent.TimeUnit;
import java.util.concurrent.atomic.AtomicReference;
import org.json.JSONArray;
import org.json.JSONException;
import org.json.JSONObject;

/** One-shot Android activity results. The caller owns the returned document URI. */
public final class ActivityResults {
    private final AtomicReference<Activity> window;
    private final Context context;
    private final HashMap<Integer, Pending> pending = new HashMap<>();
    private boolean closed;
    private int next;

    public ActivityResults(Context context, AtomicReference<Activity> window) {
        this.window = window;
        this.context = context;
    }

    private static String text(Object value) {
        if (!(value instanceof String))
            throw new IllegalArgumentException();
        return (String) value;
    }

    Intent intent(JSONObject request) throws JSONException {
        boolean explicit = !request.isNull("component");
        String action =
            explicit && request.isNull("action") ? null : text(request.get("action"));
        if (action != null && action.trim().isEmpty())
            throw new IllegalArgumentException();
        Intent intent = new Intent(action);
        if (!request.isNull("flags")) {
            Object flags = request.get("flags");
            if (!(flags instanceof Integer))
                throw new IllegalArgumentException();
            intent.setFlags((Integer) flags);
        }
        if (!request.isNull("packageName"))
            intent.setPackage(text(request.get("packageName")));
        if (explicit) {
            String owner = context.getPackageName();
            JSONObject component = request.getJSONObject("component");
            if (!owner.equals(text(component.get("packageName")))
                || (intent.getPackage() != null && !owner.equals(intent.getPackage())))
                throw new IllegalArgumentException();
            intent.setClassName(owner, text(component.get("className")));
        }
        if (Intent.ACTION_OPEN_DOCUMENT.equals(action)) {
            JSONArray values = request.getJSONArray("mimeTypes");
            String[] types = new String[values.length()];
            for (int i = 0; i < types.length; i++)
                types[i] = text(values.get(i));
            intent.setType("*/*").putExtra(Intent.EXTRA_MIME_TYPES, types);
        } else if (Intent.ACTION_CREATE_DOCUMENT.equals(action)) {
            intent.setType(text(request.get("mimeType")))
                .putExtra(Intent.EXTRA_TITLE, text(request.get("title")));
        }
        if (!request.isNull("initialUri")) {
            intent.putExtra(DocumentsContract.EXTRA_INITIAL_URI,
                Uri.parse(text(request.get("initialUri"))));
        }
        if (!request.isNull("data")) {
            intent.setDataAndType(
                Uri.parse(text(request.get("data"))), intent.getType());
        }
        if (!request.isNull("extras")) {
            JSONObject extras = request.getJSONObject("extras");
            for (Iterator<String> keys = extras.keys(); keys.hasNext();) {
                String key = keys.next();
                JSONObject extra = extras.getJSONObject(key);
                Object value = extra.get("value");
                switch (text(extra.get("type"))) {
                    case "uri":
                        intent.putExtra(key, Uri.parse(text(value)));
                        break;
                    case "string":
                        intent.putExtra(key, text(value));
                        break;
                    case "boolean":
                        if (!(value instanceof Boolean))
                            throw new IllegalArgumentException();
                        intent.putExtra(key, (boolean) value);
                        break;
                    case "int":
                        intent.putExtra(key, Integer.parseInt(text(value)));
                        break;
                    case "long":
                        intent.putExtra(key, Long.parseLong(text(value)));
                        break;
                    default:
                        throw new IllegalArgumentException();
                }
            }
        }
        return intent;
    }

    private static String error(Exception e) {
        return "{\"ok\":false,\"error\":\"" + e.getClass().getSimpleName() + "\"}";
    }

    @SuppressWarnings("deprecation")
    static String result(int code, Intent data, boolean ringtone) throws JSONException {
        JSONObject reply = new JSONObject().put("ok", true).put("resultCode", code);
        if (data == null)
            return reply.put("data", JSONObject.NULL).toString();
        JSONObject extras = new JSONObject();
        if (ringtone) {
            String key = RingtoneManager.EXTRA_RINGTONE_PICKED_URI;
            Uri picked = data.getParcelableExtra(key);
            if (picked != null)
                extras.put(key,
                    new JSONObject()
                        .put("type", "uri")
                        .put("value", picked.toString()));
        }
        return reply
            .put("data",
                new JSONObject()
                    .put("action", data.getAction())
                    .put("data", data.getDataString())
                    .put("flags", data.getFlags())
                    .put("extras", extras))
            .toString();
    }

    private static final class Pending {
        volatile Activity activity;
        volatile AlertDialog dialog;
        int request;
        String reply;
        volatile boolean cancelled;
    }

    private synchronized void complete(
        Pending job, int code, Intent data, boolean ringtone) {
        job.activity = null;
        if (job.cancelled)
            return;
        try {
            job.reply = result(code, data, ringtone);
        } catch (RuntimeException | JSONException invalid) {
            job.reply = error(invalid);
        }
    }

    private synchronized Activity attachedActivity(Pending job) {
        if (closed || job.cancelled)
            throw new IllegalStateException();
        Activity activity = window.get();
        if (activity == null || activity.isDestroyed())
            throw new IllegalStateException();
        return activity;
    }

    private Activity currentActivity(Pending job) {
        Activity activity = attachedActivity(job);
        if (activity.isFinishing())
            throw new IllegalStateException();
        return activity;
    }

    private static JSONObject currentIntent(Intent intent) throws JSONException {
        if (intent == null)
            throw new IllegalStateException();
        ComponentName component = intent.getComponent();
        return new JSONObject()
            .put("action", JSONObject.wrap(intent.getAction()))
            .put("data", JSONObject.wrap(intent.getDataString()))
            .put("flags", intent.getFlags())
            .put("packageName", JSONObject.wrap(intent.getPackage()))
            .put("component",
                component == null ? JSONObject.NULL
                                  : new JSONObject()
                                        .put("packageName", component.getPackageName())
                                        .put("className", component.getClassName()))
            .put("extras", BroadcastMessage.extras(intent));
    }

    private void accessCurrent(Pending job, boolean finish) {
        Activity activity = currentActivity(job);
        if (finish) {
            activity.finish();
            job.reply = "{\"ok\":true}";
            return;
        }
        try {
            job.reply = new JSONObject()
                            .put("ok", true)
                            .put("intent", currentIntent(activity.getIntent()))
                            .put("fontScale",
                                activity.getResources().getConfiguration().fontScale)
                            .put("saved",
                                JSONObject.wrap(activity instanceof ResultActivity
                                        ? ((ResultActivity) activity).programState()
                                        : null))
                            .toString();
        } catch (JSONException invalid) {
            job.reply = error(invalid);
        }
    }

    private void takeNewIntents(Pending job) {
        Activity activity = currentActivity(job);
        if (!(activity instanceof ResultActivity))
            throw new IllegalStateException();
        JSONArray intents = new JSONArray();
        try {
            for (Intent intent : ((ResultActivity) activity).takeNewIntents())
                intents.put(currentIntent(intent));
            job.reply =
                new JSONObject().put("ok", true).put("intents", intents).toString();
        } catch (JSONException invalid) {
            job.reply = error(invalid);
        }
    }

    // Registration and removal both run on the UI thread. Polls never wait on it.
    private void launch(Pending job, Intent intent, boolean forResult) {
        Activity activity = currentActivity(job);
        if (!forResult) {
            activity.startActivity(intent);
            return;
        }
        if (!(activity instanceof ResultHost))
            throw new IllegalStateException();
        boolean ringtone =
            RingtoneManager.ACTION_RINGTONE_PICKER.equals(intent.getAction());
        job.activity = activity;
        if (job.cancelled)
            throw new IllegalStateException();
        job.request =
            ((ResultHost) activity)
                .registerResult((code, data) -> complete(job, code, data, ringtone));
        activity.startActivityForResult(intent, job.request);
    }

    private static int number(JSONObject request, String key) throws JSONException {
        Object value = request.get(key);
        if (!(value instanceof Integer))
            throw new IllegalArgumentException();
        return (Integer) value;
    }

    private static String picked(int... values) {
        JSONArray list = new JSONArray();
        for (int value : values)
            list.put(value);
        return "{\"ok\":true,\"values\":" + list + "}";
    }

    private synchronized void answer(Pending job, String reply) {
        if (job.reply == null && !job.cancelled)
            job.reply = reply;
        job.activity = null;
    }

    /** Shows the platform's own dialog. Leaving it without a choice answers null. */
    private void pick(Pending job, JSONObject request, boolean time)
        throws JSONException {
        Activity activity = currentActivity(job);
        AlertDialog dialog = time
            ? new TimePickerDialog(activity,
                  (view, hour, minute)
                      -> answer(job, picked(hour, minute)),
                  number(request, "hour"), number(request, "minute"),
                  request.getBoolean("is24"))
            : new DatePickerDialog(activity,
                  (view, year, month, day)
                      -> answer(job, picked(year, month, day)),
                  number(request, "year"), number(request, "month"),
                  number(request, "day"));
        dialog.setOnDismissListener(
            ignored -> answer(job, "{\"ok\":true,\"values\":null}"));
        job.activity = activity;
        job.dialog = dialog;
        dialog.show();
    }

    private static void cancel(Pending job) {
        job.cancelled = true;
        AlertDialog dialog = job.dialog;
        if (dialog != null) {
            job.activity = null;
            new Handler(Looper.getMainLooper()).post(dialog::dismiss);
            return;
        }
        if (job.activity == null)
            return;
        new Handler(Looper.getMainLooper()).post(() -> {
            Activity activity = job.activity;
            if (activity != null && job.request != 0) {
                ((ResultHost) activity).removeResult(job.request);
                job.activity = null;
            }
        });
    }

    private synchronized String read(JSONObject message, boolean dispose)
        throws JSONException {
        Object id = message.get("id");
        Pending job = pending.get(id);
        if (job == null)
            throw new IllegalArgumentException();
        Activity owner = job.activity;
        /* Android drops a dialog with its window and sends no dismissal. */
        if (job.dialog != null && owner != null && owner.isDestroyed())
            answer(job, "{\"ok\":true,\"values\":null}");
        if (dispose || job.reply != null)
            pending.remove(id);
        if (dispose) {
            cancel(job);
            return "{\"ok\":true}";
        }
        return job.reply == null ? "{\"ok\":true,\"pending\":true}" : job.reply;
    }

    public String call(String request) {
        Pending job = new Pending();
        try {
            JSONObject message = new JSONObject(request);
            String op = text(message.get("op"));
            if (op.equals("darkSystemBars")) {
                Object status = message.get("statusBarStyle");
                Object navigation = message.get("navigationBarStyle");
                if (!(status instanceof Integer) || !(navigation instanceof Integer))
                    throw new IllegalArgumentException();
                if (!MainThread.run(() -> {
                        Activity activity = currentActivity(job);
                        if (!(activity instanceof ResultActivity))
                            throw new IllegalStateException();
                        ((ResultActivity) activity)
                            .setDarkSystemBars((Integer) status, (Integer) navigation);
                    }, 2, TimeUnit.SECONDS))
                    throw new IllegalStateException();
                return "{\"ok\":true}";
            }
            if (op.equals("windowFlags")) {
                int add = number(message, "add"), clear = number(message, "clear");
                if (!MainThread.run(() -> {
                        Window shown = currentActivity(job).getWindow();
                        shown.addFlags(add);
                        shown.clearFlags(clear);
                    }, 2, TimeUnit.SECONDS))
                    throw new IllegalStateException();
                return "{\"ok\":true}";
            }
            if (op.equals("saveState")) {
                // The UI thread waits for this while Android saves the activity.
                String state = text(message.get("state"));
                // finish() precedes onPause. Its final snapshot still belongs to
                // this activity even though it cannot launch any more UI.
                Activity activity = attachedActivity(job);
                if (!(activity instanceof ResultActivity))
                    throw new IllegalStateException();
                ((ResultActivity) activity).keepProgramState(state);
                return "{\"ok\":true}";
            }
            if (op.equals("newIntents")) {
                if (!MainThread.run(() -> takeNewIntents(job), 2, TimeUnit.SECONDS))
                    throw new IllegalStateException();
                return job.reply;
            }
            if (op.equals("currentIntent") || op.equals("finish")) {
                if (!MainThread.run(()
                                        -> accessCurrent(job, op.equals("finish")),
                        2, TimeUnit.SECONDS))
                    throw new IllegalStateException();
                return job.reply;
            }
            if (op.equals("defaultTone") || op.equals("isDefaultTone")
                || op.equals("toneTitle")) {
                synchronized (this) {
                    if (closed)
                        throw new IllegalStateException();
                }
                JSONObject reply = new JSONObject().put("ok", true);
                if (op.equals("defaultTone")) {
                    Object type = message.get("type");
                    if (!(type instanceof Integer))
                        throw new IllegalArgumentException();
                    Uri uri = RingtoneManager.getDefaultUri((Integer) type);
                    return reply
                        .put("value", uri == null ? JSONObject.NULL : uri.toString())
                        .toString();
                }
                Uri uri = Uri.parse(text(message.get("uri")));
                if (op.equals("isDefaultTone"))
                    return reply.put("value", RingtoneManager.isDefault(uri))
                        .toString();
                android.media.Ringtone tone = RingtoneManager.getRingtone(context, uri);
                return reply
                    .put("value",
                        tone == null ? JSONObject.NULL : tone.getTitle(context))
                    .toString();
            }
            if (op.equals("poll") || op.equals("cancel"))
                return read(message, op.equals("cancel"));
            boolean picking = op.equals("pickTime") || op.equals("pickDate");
            boolean forResult = picking || op.equals("launch");
            if (!forResult && !op.equals("start"))
                throw new IllegalArgumentException();
            Intent intent = picking ? null : intent(message.getJSONObject("intent"));
            if (!MainThread.run(() -> {
                    if (!picking) {
                        launch(job, intent, forResult);
                        return;
                    }
                    try {
                        pick(job, message, op.equals("pickTime"));
                    } catch (JSONException invalid) {
                        throw new IllegalArgumentException(invalid);
                    }
                }, 2, TimeUnit.SECONDS))
                throw new IllegalStateException();
            synchronized (this) {
                if (closed)
                    throw new IllegalStateException();
                if (!forResult)
                    return "{\"ok\":true}";
                if (next == Integer.MAX_VALUE)
                    throw new IllegalStateException();
                pending.put(++next, job);
                return new JSONObject().put("ok", true).put("id", next).toString();
            }
        } catch (InterruptedException e) {
            Thread.currentThread().interrupt();
            cancel(job);
            return error(e);
        } catch (RuntimeException | JSONException e) {
            cancel(job);
            return error(e);
        }
    }

    public synchronized void close() {
        closed = true;
        for (Pending job : pending.values())
            cancel(job);
        pending.clear();
    }
}
