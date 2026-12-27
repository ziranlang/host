package com.ziran.modules;

import android.Manifest;
import android.app.Activity;
import android.app.AlarmManager;
import android.app.NotificationManager;
import android.app.PendingIntent;
import android.content.ActivityNotFoundException;
import android.content.Context;
import android.content.Intent;
import android.content.pm.PackageManager;
import android.net.Uri;
import android.os.Build;
import android.provider.Settings;
import android.util.AtomicFile;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileNotFoundException;
import java.io.FileOutputStream;
import java.io.IOException;
import java.lang.ref.WeakReference;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.HashMap;
import java.util.HashSet;
import java.util.TimeZone;
import java.util.concurrent.atomic.AtomicReference;
import org.json.JSONArray;
import org.json.JSONException;
import org.json.JSONObject;

/**
   Reminder scheduling host.

   One generic scheduling capability under the service name "alarms": a
   caller schedules, replaces or cancels one-shot reminders and can maintain
   a recurring local-calendar rule per id. Specifications persist atomically
   in the application's private files directory and survive process death.
   Failures surface in the reply instead of
   reporting success: persist failures report unavailable with error
   "persist", a denied exact-alarm capability reports
   "exact-alarm-permission" and disabled notifications report
   "notifications-disabled". There is no standalone backend and no fake
   readiness.
 */
public final class Alarms {
    static final String FILE = "ziran-alarms.json";
    static final String ACTION = "com.ziran.modules.ALARM";
    static final String OPEN = "com.ziran.modules.OPEN";

    private static final int NOTIFICATION_REQUEST = 62110;
    private static WeakReference<AtomicReference<Activity>> activeWindow =
        new WeakReference<>(null);

    private final AtomicReference<Activity> window;
    private final Context context;
    private boolean requestedNotifications;

    public Alarms(Context context, AtomicReference<Activity> window) {
        this.context = context;
        this.window = window;
    }

    public String call(String request) {
        synchronized (Alarms.class) {
            try {
                activeWindow = new WeakReference<>(window);
                JSONObject q = new JSONObject(request);
                switch (q.getString("op")) {
                    case "schedule":
                        return schedule(q);
                    case "cancel":
                        return cancel(q.getString("id"));
                    case "replace":
                        return replace(q.getString("prefix"), q.getJSONArray("alarms"));
                    case "status":
                        return status();
                    case "authorize":
                        return authorize();
                    case "opened":
                        return opened();
                    case "daily":
                        return DailyAlarms.schedule(context, q);
                    case "daily-cancel":
                        return DailyAlarms.cancel(context, q.getString("id"));
                    case "daily-opened":
                        return DailyAlarms.opened(context, q.getString("id"));
                    case "daily-status":
                        return status(notificationPermission(context));
                    case "daily-authorize":
                        return authorize(false);
                    default:
                        return error("request");
                }
            } catch (Exception failure) {
                return error("request");
            }
        }
    }

    static boolean focused() {
        AtomicReference<Activity> reference = activeWindow.get();
        Activity activity = reference == null ? null : reference.get();
        return activity != null && activity.hasWindowFocus();
    }

    static String notificationPermission(Context context) {
        AlarmManager manager =
            (AlarmManager) context.getSystemService(Context.ALARM_SERVICE);
        NotificationManager notifications =
            (NotificationManager) context.getSystemService(
                Context.NOTIFICATION_SERVICE);
        if (manager == null || notifications == null) {
            return "unavailable";
        }
        if (Build.VERSION.SDK_INT >= 24 && !notifications.areNotificationsEnabled()) {
            return "notifications-disabled";
        }
        return null;
    }

    private String permission() {
        String reason = notificationPermission(context);
        if (reason != null) {
            return reason;
        }
        AlarmManager manager =
            (AlarmManager) context.getSystemService(Context.ALARM_SERVICE);
        if (Build.VERSION.SDK_INT >= 31 && !manager.canScheduleExactAlarms()) {
            return "exact-alarm-permission";
        }
        return null;
    }

    private String status() throws JSONException {
        return status(permission());
    }

    private String status(String reason) throws JSONException {
        JSONObject reply = new JSONObject();
        reply.put("state", reason == null ? "ready" : "unavailable");
        if (reason != null) {
            reply.put("error", reason);
        }
        reply.put("zone", TimeZone.getDefault().getID());
        return reply.toString();
    }

    /** Reports the target of the reminder that opened the window, once. */
    private String opened() throws JSONException {
        Activity activity = window.get();
        Intent intent = activity == null ? null : activity.getIntent();
        JSONObject reply = new JSONObject().put("state", "ready");
        if (intent != null && intent.hasExtra(OPEN)) {
            // Reopening the app from the recent apps repeats the old intent.
            if ((intent.getFlags() & Intent.FLAG_ACTIVITY_LAUNCHED_FROM_HISTORY) == 0) {
                reply.put("open", intent.getStringExtra(OPEN));
            }
            intent.removeExtra(OPEN);
        }
        return reply.toString();
    }

    private String authorize() throws JSONException {
        return authorize(true);
    }

    private String authorize(boolean exact) throws JSONException {
        String reason = exact ? permission() : notificationPermission(context);
        if (!"notifications-disabled".equals(reason)
            && !"exact-alarm-permission".equals(reason)) {
            return status(reason);
        }
        Activity activity = window.get();
        if (activity == null || activity.isFinishing()) {
            return status(reason);
        }
        activity.runOnUiThread(() -> {
            if (window.get() != activity || activity.isFinishing()) {
                return;
            }
            Intent settings;
            Uri packageUri = Uri.fromParts("package", context.getPackageName(), null);
            if ("exact-alarm-permission".equals(reason)) {
                settings = new Intent(
                    Settings.ACTION_REQUEST_SCHEDULE_EXACT_ALARM, packageUri);
            } else if (Build.VERSION.SDK_INT >= 33
                && activity.checkSelfPermission(Manifest.permission.POST_NOTIFICATIONS)
                    != PackageManager.PERMISSION_GRANTED
                && (!requestedNotifications
                    || activity.shouldShowRequestPermissionRationale(
                        Manifest.permission.POST_NOTIFICATIONS))) {
                requestedNotifications = true;
                activity.requestPermissions(
                    new String[] {Manifest.permission.POST_NOTIFICATIONS},
                    NOTIFICATION_REQUEST);
                return;
            } else if (Build.VERSION.SDK_INT >= 26) {
                settings =
                    new Intent(Settings.ACTION_APP_NOTIFICATION_SETTINGS)
                        .putExtra(Settings.EXTRA_APP_PACKAGE, context.getPackageName());
            } else {
                settings = new Intent(
                    Settings.ACTION_APPLICATION_DETAILS_SETTINGS, packageUri);
            }
            try {
                activity.startActivity(settings);
            } catch (ActivityNotFoundException ignored) {
                // A subsequent status check still reports the permission that is
                // missing.
            }
        });
        return new JSONObject().put("state", "requested").toString();
    }

    /** Replace one caller's complete pending set with a single durable update. */
    private String replace(String prefix, JSONArray requested)
        throws JSONException, IOException {
        if (prefix.isEmpty() || prefix.length() > 128) {
            return error("request");
        }
        String reason = permission();
        if (requested.length() > 0 && reason != null) {
            return error(reason);
        }
        JSONObject state = read(context);
        JSONArray previous = state.optJSONArray("alarms");
        JSONArray next = new JSONArray();
        HashMap<String, JSONObject> replaced = new HashMap<>();
        ArrayList<JSONObject> retired = new ArrayList<>();
        for (int i = 0; previous != null && i < previous.length(); i++) {
            JSONObject spec = previous.getJSONObject(i);
            if (spec.getString("id").startsWith(prefix)) {
                JSONObject duplicate = replaced.put(identity(spec), spec);
                if (duplicate != null) {
                    retired.add(duplicate);
                }
            } else {
                next.put(spec);
            }
        }
        int rc = state.optInt("next", 1);
        long now = System.currentTimeMillis();
        HashSet<String> considered = new HashSet<>();
        ArrayList<JSONObject> added = new ArrayList<>();
        ArrayList<JSONObject> retained = new ArrayList<>();
        for (int i = 0; i < requested.length(); i++) {
            JSONObject spec = requested.getJSONObject(i);
            String id = spec.getString("id");
            long at = spec.getLong("at");
            if (!id.startsWith(prefix) || id.length() > 128 || at <= 0) {
                return error("request");
            }
            boolean local = spec.has("localDate") || spec.has("localMinute");
            if (local && LocalAlarm.resolve(spec.getInt("localDate"),
                    spec.getInt("localMinute"), TimeZone.getDefault()) != at) {
                return error("request");
            }
            String key = identity(spec);
            if (!considered.add(key)) {
                return error("request");
            }
            if (at <= now) {
                continue;
            }
            String title = spec.getString("title"), text = spec.getString("text");
            String open = spec.optString("open");
            JSONObject same = replaced.remove(key);
            if (same != null && same.getString("title").equals(title)
                && same.getString("text").equals(text)
                && same.optString("open").equals(open)
                && same.optInt("localDate", -1) == spec.optInt("localDate", -1)
                && same.optInt("localMinute", -1) == spec.optInt("localMinute", -1)) {
                next.put(same);
                retained.add(same);
            } else {
                if (same != null) {
                    retired.add(same);
                }
                if (rc <= 0 || rc == Integer.MAX_VALUE) {
                    return error("capacity");
                }
                JSONObject addedSpec = new JSONObject()
                                           .put("id", id)
                                           .put("at", at)
                                           .put("title", title)
                                           .put("text", text)
                                           .put("open", open)
                                           .put("rc", rc++);
                if (local) {
                    addedSpec.put("localDate", spec.getInt("localDate"))
                        .put("localMinute", spec.getInt("localMinute"));
                }
                added.add(addedSpec);
                next.put(addedSpec);
            }
        }
        retired.addAll(replaced.values());
        boolean saved = false;
        try {
            for (JSONObject spec : added) {
                arm(context, spec);
            }
            for (JSONObject spec : retained) {
                arm(context, spec);
            }
            if (!added.isEmpty() || !retired.isEmpty()) {
                state.put("next", rc).put("alarms", next);
                write(context, state);
            }
            saved = true;
        } catch (SecurityException failure) {
            return error("exact-alarm-permission");
        } catch (IOException failure) {
            return error("persist");
        } catch (IllegalStateException failure) {
            return error("capacity");
        } finally {
            cancelSpecs(saved ? retired : added);
        }
        return new JSONObject().put("state", "replaced").toString();
    }

    private static String identity(JSONObject spec) throws JSONException {
        return spec.getString("id") + "\n" + spec.getLong("at");
    }

    private void cancelSpecs(ArrayList<JSONObject> specs) {
        AlarmManager manager =
            (AlarmManager) context.getSystemService(Context.ALARM_SERVICE);
        if (manager != null) {
            for (JSONObject spec : specs) {
                PendingIntent intent = pending(context, spec.optInt("rc"));
                manager.cancel(intent);
                intent.cancel();
            }
        }
    }

    public void close() {
    }

    static String error(String name) {
        JSONObject reply = new JSONObject();
        try {
            reply.put("state", "unavailable");
            reply.put("error", name);
        } catch (Exception impossible) {
            throw new IllegalStateException(impossible);
        }
        return reply.toString();
    }

    private String schedule(JSONObject q) {
        String id = q.optString("id", "");
        long at = q.optLong("at", 0);
        if (id.length() == 0 || id.length() > 128 || at <= 0) {
            return error("request");
        }
        String reason = permission();
        if (reason != null) {
            return error(reason);
        }
        try {
            JSONObject state = read(context);
            JSONArray alarms = state.optJSONArray("alarms");
            if (alarms == null) {
                alarms = new JSONArray();
            }
            JSONObject spec = new JSONObject();
            spec.put("id", id);
            spec.put("at", at);
            spec.put("title", q.optString("title", ""));
            spec.put("text", q.optString("text", ""));
            spec.put("open", q.optString("open"));
            spec.put("rc", state.optInt("next", 1));
            state.put("next", state.optInt("next", 1) + 1);
            alarms.put(spec);
            state.put("alarms", alarms);
            write(context, state);
            arm(context, spec);
            JSONObject reply = new JSONObject();
            reply.put("state", "scheduled");
            reply.put("id", id);
            reply.put("at", at);
            return reply.toString();
        } catch (SecurityException failure) {
            return error("exact-alarm-permission");
        } catch (IOException failure) {
            return error("persist");
        } catch (JSONException failure) {
            return error("persist");
        } catch (Exception failure) {
            return error("request");
        }
    }

    private String cancel(String id) {
        try {
            JSONObject state = read(context);
            JSONArray alarms = state.optJSONArray("alarms");
            JSONArray kept = new JSONArray();
            AlarmManager manager =
                (AlarmManager) context.getSystemService(Context.ALARM_SERVICE);
            if (alarms != null) {
                for (int i = 0; i < alarms.length(); i++) {
                    JSONObject spec = alarms.getJSONObject(i);
                    if (spec.optString("id", "").equals(id)) {
                        PendingIntent pending = pending(context, spec.getInt("rc"));
                        if (manager != null) {
                            manager.cancel(pending);
                        }
                    } else {
                        kept.put(spec);
                    }
                }
            }
            state.put("alarms", kept);
            write(context, state);
            JSONObject reply = new JSONObject();
            reply.put("state", "cancelled");
            reply.put("id", id);
            return reply.toString();
        } catch (IOException failure) {
            return error("persist");
        } catch (JSONException failure) {
            return error("persist");
        } catch (Exception failure) {
            return error("request");
        }
    }

    static PendingIntent pending(Context context, int rc) {
        Intent intent = new Intent(context, AlarmReceiver.class).setAction(ACTION);
        intent.putExtra("rc", rc);
        int flags = PendingIntent.FLAG_UPDATE_CURRENT
            | (Build.VERSION.SDK_INT >= 23 ? PendingIntent.FLAG_IMMUTABLE : 0);
        return PendingIntent.getBroadcast(context, rc, intent, flags);
    }

    /**
       Arms one persisted specification; throws SecurityException when the
       platform denies exact alarms on this build.
     */
    static void arm(Context context, JSONObject spec) throws JSONException {
        AlarmManager manager =
            (AlarmManager) context.getSystemService(Context.ALARM_SERVICE);
        if (manager == null) {
            throw new IllegalStateException("alarm manager missing");
        }
        PendingIntent pending = pending(context, spec.getInt("rc"));
        if (Build.VERSION.SDK_INT >= 23) {
            manager.setExactAndAllowWhileIdle(
                AlarmManager.RTC_WAKEUP, spec.getLong("at"), pending);
        } else {
            manager.setExact(AlarmManager.RTC_WAKEUP, spec.getLong("at"), pending);
        }
    }

    private static AtomicFile atomic(Context context) {
        return new AtomicFile(new File(context.getFilesDir(), FILE));
    }

    /**
       Reads the persisted state; a missing file is empty, other read or
        parse failures propagate so callers never report fake readiness.
     */
    static synchronized JSONObject read(Context context)
        throws IOException, JSONException {
        AtomicFile file = atomic(context);
        FileInputStream input;
        try {
            input = file.openRead();
        } catch (FileNotFoundException missing) {
            return new JSONObject();
        }
        try {
            byte[] bytes = new byte[(int) input.getChannel().size()];
            int used = 0;
            while (used < bytes.length) {
                int n = input.read(bytes, used, bytes.length - used);
                if (n < 0) {
                    break;
                }
                used += n;
            }
            return new JSONObject(new String(bytes, 0, used, StandardCharsets.UTF_8));
        } finally {
            input.close();
        }
    }

    /** Writes the persisted state atomically; failures propagate. */
    static synchronized void write(Context context, JSONObject state)
        throws IOException {
        AtomicFile file = atomic(context);
        FileOutputStream output = file.startWrite();
        try {
            output.write(state.toString().getBytes(StandardCharsets.UTF_8));
            file.finishWrite(output);
        } catch (IOException failure) {
            file.failWrite(output);
            throw failure;
        }
    }
}
