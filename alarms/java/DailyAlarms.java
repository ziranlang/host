package com.ziran.modules;

import android.app.AlarmManager;
import android.app.NotificationManager;
import android.app.PendingIntent;
import android.content.Context;
import android.content.Intent;
import android.os.Build;
import java.io.IOException;
import java.util.Calendar;
import java.util.Iterator;
import java.util.TimeZone;
import org.json.JSONException;
import org.json.JSONObject;

/** Persists local-calendar rules and arms their next Android alarm. */
final class DailyAlarms {
    static final String ACTION = "com.ziran.modules.ALARM_DAILY";

    private DailyAlarms() {
    }

    private static Calendar calendar(long time, TimeZone zone) {
        Calendar date = Calendar.getInstance(zone);
        date.setTimeInMillis(time);
        return date;
    }

    private static int day(Calendar date) {
        return date.get(Calendar.YEAR) * 10000 + (date.get(Calendar.MONTH) + 1) * 100
            + date.get(Calendar.DAY_OF_MONTH);
    }

    private static void setTime(Calendar date, int hour, int minute) {
        date.set(Calendar.HOUR_OF_DAY, hour);
        date.set(Calendar.MINUTE, minute);
        date.set(Calendar.SECOND, 0);
        date.set(Calendar.MILLISECOND, 0);
    }

    static long next(long now, TimeZone zone, int hour, int minute, long availableAfter,
        int highWater) {
        Calendar candidate = calendar(Math.max(now, availableAfter), zone);
        if (day(candidate) < highWater) {
            candidate.set(
                highWater / 10000, highWater / 100 % 100 - 1, highWater % 100);
        }
        for (;;) {
            Calendar target = (Calendar) candidate.clone();
            setTime(target, hour, minute);
            long at = target.getTimeInMillis();
            if (at > now && at >= availableAfter && day(target) > highWater) {
                return at;
            }
            candidate.add(Calendar.DAY_OF_MONTH, 1);
        }
    }

    private static int highWater(JSONObject spec) {
        return Math.max(spec.optInt("delivered"),
            spec.optBoolean("suppressOnOpen") ? spec.optInt("opened") : 0);
    }

    private static JSONObject rules(JSONObject state) throws JSONException {
        if (!state.has("daily")) {
            state.put("daily", new JSONObject());
        }
        return state.getJSONObject("daily");
    }

    private static boolean validId(String id) {
        return !id.isEmpty() && id.length() <= 128;
    }

    static String schedule(Context context, JSONObject request) throws JSONException {
        String id = request.getString("id");
        int hour = request.getInt("hour"), minute = request.getInt("minute");
        long availableAfter = request.getLong("availableAfter");
        if (!validId(id) || hour < 0 || hour > 23 || minute < 0 || minute > 59
            || availableAfter < 0 || availableAfter > 999999999999999L) {
            return Alarms.error("request");
        }
        String reason = Alarms.notificationPermission(context);
        if (reason != null) {
            return Alarms.error(reason);
        }
        try {
            JSONObject state = Alarms.read(context);
            JSONObject rules = rules(state);
            JSONObject previous = rules.optJSONObject(id);
            int rc = previous == null ? state.optInt("next", 1) : previous.getInt("rc");
            if (rc <= 0 || rc == Integer.MAX_VALUE) {
                return Alarms.error("capacity");
            }
            if (previous == null) {
                state.put("next", rc + 1);
            }
            long now = System.currentTimeMillis();
            int opened = previous == null ? 0 : previous.optInt("opened");
            boolean suppressOnOpen = request.optBoolean("suppressOnOpen");
            boolean markOpened = suppressOnOpen && request.optBoolean("opened");
            if (markOpened) {
                opened = Math.max(opened, day(calendar(now, TimeZone.getDefault())));
            }
            JSONObject spec =
                new JSONObject()
                    .put("rc", rc)
                    .put("title", request.getString("title"))
                    .put("text", request.getString("text"))
                    .put("open", request.optString("open"))
                    .put("hour", hour)
                    .put("minute", minute)
                    .put("availableAfter", availableAfter)
                    .put("suppressOnOpen", suppressOnOpen)
                    .put("suppressWhenFocused",
                        request.optBoolean("suppressWhenFocused"))
                    .put("opened", opened)
                    .put("delivered",
                        previous == null ? 0 : previous.optInt("delivered"));
            rules.put(id, spec);
            setNext(spec, now);
            Alarms.write(context, state);
            if (markOpened) {
                dismiss(context, spec);
            }
            arm(context, id, spec);
            return "{\"state\":\"scheduled\"}";
        } catch (IOException failure) {
            return Alarms.error("persist");
        }
    }

    static String cancel(Context context, String id) throws JSONException {
        if (!validId(id)) {
            return Alarms.error("request");
        }
        try {
            JSONObject state = Alarms.read(context);
            JSONObject rules = rules(state);
            JSONObject spec = rules.optJSONObject(id);
            if (spec != null) {
                rules.remove(id);
                Alarms.write(context, state);
                AlarmManager manager =
                    (AlarmManager) context.getSystemService(Context.ALARM_SERVICE);
                PendingIntent intent = pending(context, id, spec);
                if (manager != null) {
                    manager.cancel(intent);
                }
                intent.cancel();
                dismiss(context, spec);
            }
            return "{\"state\":\"cancelled\"}";
        } catch (IOException failure) {
            return Alarms.error("persist");
        }
    }

    static String opened(Context context, String id) throws JSONException {
        if (!validId(id)) {
            return Alarms.error("request");
        }
        try {
            JSONObject state = Alarms.read(context);
            JSONObject spec = rules(state).optJSONObject(id);
            if (spec != null && spec.optBoolean("suppressOnOpen")) {
                long now = System.currentTimeMillis();
                int today = day(calendar(now, TimeZone.getDefault()));
                if (today > spec.optInt("opened")) {
                    spec.put("opened", today);
                    setNext(spec, now);
                    Alarms.write(context, state);
                    arm(context, id, spec);
                }
                dismiss(context, spec);
            }
            return "{\"state\":\"opened\"}";
        } catch (IOException failure) {
            return Alarms.error("persist");
        }
    }

    private static void setNext(JSONObject spec, long now) throws JSONException {
        long at = next(now, TimeZone.getDefault(), spec.getInt("hour"),
            spec.getInt("minute"), spec.getLong("availableAfter"), highWater(spec));
        spec.put("at", at);
    }

    private static PendingIntent pending(Context context, String id, JSONObject spec)
        throws JSONException {
        Intent intent = new Intent(context, AlarmReceiver.class).setAction(ACTION);
        intent.putExtra("id", id);
        intent.putExtra("at", spec.getLong("at"));
        return PendingIntent.getBroadcast(context, spec.getInt("rc"), intent,
            PendingIntent.FLAG_UPDATE_CURRENT | PendingIntent.FLAG_IMMUTABLE);
    }

    private static void arm(Context context, String id, JSONObject spec)
        throws JSONException {
        AlarmManager manager =
            (AlarmManager) context.getSystemService(Context.ALARM_SERVICE);
        if (manager == null) {
            throw new IllegalStateException("alarm manager missing");
        }
        long at = spec.getLong("at");
        PendingIntent intent = pending(context, id, spec);
        if (Build.VERSION.SDK_INT >= 23) {
            manager.setAndAllowWhileIdle(AlarmManager.RTC_WAKEUP, at, intent);
        } else {
            manager.set(AlarmManager.RTC_WAKEUP, at, intent);
        }
    }

    static void rearm(Context context, JSONObject state) {
        try {
            JSONObject rules = rules(state);
            if (rules.length() == 0) {
                return;
            }
            long now = System.currentTimeMillis();
            for (Iterator<String> ids = rules.keys(); ids.hasNext();) {
                setNext(rules.getJSONObject(ids.next()), now);
            }
            Alarms.write(context, state);
            for (Iterator<String> ids = rules.keys(); ids.hasNext();) {
                String id = ids.next();
                arm(context, id, rules.getJSONObject(id));
            }
        } catch (IOException | JSONException | RuntimeException failure) {
            // A future boot, time change or app open will retry the stored rules.
        }
    }

    static void receive(Context context, Intent intent) {
        try {
            JSONObject state = Alarms.read(context);
            String id = intent.getStringExtra("id");
            JSONObject spec = id == null ? null : rules(state).optJSONObject(id);
            long due = intent.getLongExtra("at", 0);
            if (spec == null || due <= 0 || due != spec.getLong("at")) {
                return;
            }
            long now = System.currentTimeMillis();
            TimeZone zone = TimeZone.getDefault();
            Calendar current = calendar(now, zone);
            int today = day(current);
            int minute =
                current.get(Calendar.HOUR_OF_DAY) * 60 + current.get(Calendar.MINUTE);
            boolean deliver = now >= due && now >= spec.getLong("availableAfter")
                && today == day(calendar(due, zone)) && today > highWater(spec)
                && minute >= spec.getInt("hour") * 60 + spec.getInt("minute")
                && !(spec.optBoolean("suppressWhenFocused") && Alarms.focused())
                && Alarms.notificationPermission(context) == null;
            if (deliver) {
                spec.put("delivered", today);
            }
            setNext(spec, now);
            Alarms.write(context, state);
            arm(context, id, spec);
            if (deliver) {
                AlarmReceiver.notify(context, spec);
            }
        } catch (IOException | JSONException | RuntimeException failure) {
            // A future boot, time change or app open will retry the stored rules.
        }
    }

    private static void dismiss(Context context, JSONObject spec) {
        NotificationManager manager = (NotificationManager) context.getSystemService(
            Context.NOTIFICATION_SERVICE);
        if (manager != null) {
            manager.cancel(spec.optInt("rc"));
        }
    }
}
