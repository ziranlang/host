package com.ziran.modules;

import android.app.Activity;
import android.app.AlarmManager;
import android.app.NotificationManager;
import android.app.PendingIntent;
import android.content.Context;
import android.content.Intent;
import android.os.Build;
import android.util.AtomicFile;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileNotFoundException;
import java.io.FileOutputStream;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import org.json.JSONArray;
import org.json.JSONException;
import org.json.JSONObject;

/**
   Reminder scheduling host.

   One generic scheduling capability under the service name "alarms": a
   caller schedules one-shot reminders ({op: schedule, id, at, title, text})
   and cancels every pending reminder of one id ({op: cancel, id}). Times
   are epoch milliseconds, as AlarmManager consumes them. The recurrence
   scope stays with the caller: it schedules one alarm per occurrence it
   wants reminded about, so the package's own recurrence rules decide when
   alarms exist. Specifications persist atomically in the application's
   private files directory and are re-armed after boot by BootReceiver; the
   AlarmReceiver posts the notification when an alarm fires and consumes
   the one-shot specification. Failures surface in the reply instead of
   reporting success: persist failures report unavailable with error
   "persist", a denied exact-alarm capability reports
   "exact-alarm-permission" and disabled notifications report
   "notifications-disabled". There is no standalone backend and no fake
   readiness.
 */
public final class Alarms {
    static final String FILE = "ziran-alarms.json";
    static final String ACTION = "com.ziran.modules.ALARM";

    private final Context context;

    public Alarms(Activity activity) {
        context = activity.getApplicationContext();
    }

    public String call(String request) {
        try {
            JSONObject q = new JSONObject(request);
            String op = q.getString("op");
            if (op.equals("schedule")) {
                return schedule(q);
            }
            if (op.equals("cancel")) {
                return cancel(q.getString("id"));
            }
            return error("request");
        } catch (Exception failure) {
            return error("request");
        }
    }

    public void close() {
    }

    private static String error(String name) {
        JSONObject reply = new JSONObject();
        try {
            reply.put("state", "unavailable");
            reply.put("error", name);
        } catch (Exception impossible) {
            throw new IllegalStateException(impossible);
        }
        return reply.toString();
    }

    private synchronized String schedule(JSONObject q) {
        String id = q.optString("id", "");
        long at = q.optLong("at", 0);
        if (id.length() == 0 || id.length() > 128 || at <= 0) {
            return error("request");
        }
        AlarmManager manager =
            (AlarmManager) context.getSystemService(Context.ALARM_SERVICE);
        if (manager == null) {
            return error("request");
        }
        if (Build.VERSION.SDK_INT >= 31 && !manager.canScheduleExactAlarms()) {
            return error("exact-alarm-permission");
        }
        NotificationManager notifications =
            (NotificationManager) context.getSystemService(
                Context.NOTIFICATION_SERVICE);
        if (Build.VERSION.SDK_INT >= 24 && notifications != null
            && !notifications.areNotificationsEnabled()) {
            return error("notifications-disabled");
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

    private synchronized String cancel(String id) {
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
