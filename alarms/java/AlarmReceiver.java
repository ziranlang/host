package com.ziran.modules;

import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.os.Build;
import org.json.JSONArray;
import org.json.JSONObject;

/** Posts the notification for one fired reminder and consumes it. */
public final class AlarmReceiver extends BroadcastReceiver {
    private static final String CHANNEL = "ziran-alarms";

    @Override
    public void onReceive(Context context, Intent intent) {
        synchronized (Alarms.class) {
            if (DailyAlarms.ACTION.equals(intent.getAction())) {
                DailyAlarms.receive(context, intent);
            } else if (Alarms.ACTION.equals(intent.getAction())) {
                receive(context, intent);
            }
        }
    }

    private void receive(Context context, Intent intent) {
        int rc = intent.getIntExtra("rc", -1);
        if (rc < 0) {
            return;
        }
        JSONObject state;
        try {
            state = Alarms.read(context);
        } catch (Exception failure) {
            return;
        }
        JSONArray alarms = state.optJSONArray("alarms");
        if (alarms == null) {
            return;
        }
        JSONArray kept = new JSONArray();
        JSONObject fired = null;
        for (int i = 0; i < alarms.length(); i++) {
            JSONObject spec = alarms.optJSONObject(i);
            if (spec == null) {
                continue;
            }
            if (spec.optInt("rc", -1) == rc && fired == null) {
                if (spec.has("localDate")) {
                    // The alarm can arrive before the time-zone broadcast. Never
                    // deliver at the old instant or lose the new one-shot.
                    long local = LocalAlarm.resolve(spec.optInt("localDate"),
                        spec.optInt("localMinute", -1), java.util.TimeZone.getDefault());
                    if (local != spec.optLong("at")) {
                        BootReceiver.rearm(context, state, false);
                        return;
                    }
                    if (local > System.currentTimeMillis()) {
                        return;
                    }
                }
                fired = spec;
            } else {
                kept.put(spec);
            }
        }
        if (fired == null) {
            return;
        }
        try {
            state.put("alarms", kept);
            Alarms.write(context, state);
        } catch (Exception failure) {
            // The fired specification stays until the next sync cleans it.
        }
        notify(context, fired);
    }

    static void notify(Context context, JSONObject spec) {
        NotificationManager manager = (NotificationManager) context.getSystemService(
            Context.NOTIFICATION_SERVICE);
        if (manager == null) {
            return;
        }
        String title = spec.optString("title", ""), text = spec.optString("text", "");
        int icon = context.getResources().getIdentifier(
            "icon", "drawable", context.getPackageName());
        if (icon == 0) {
            icon = android.R.drawable.ic_dialog_info;
        }
        Notification.Builder builder;
        if (Build.VERSION.SDK_INT >= 26) {
            NotificationChannel channel = new NotificationChannel(
                CHANNEL, CHANNEL, NotificationManager.IMPORTANCE_DEFAULT);
            manager.createNotificationChannel(channel);
            builder = new Notification.Builder(context, CHANNEL);
        } else {
            builder = new Notification.Builder(context);
        }
        int request = spec.optInt("rc", 0);
        Intent launch = context.getPackageManager().getLaunchIntentForPackage(
            context.getPackageName());
        if (launch != null) {
            launch.putExtra(Alarms.OPEN, spec.optString("open"));
            builder.setContentIntent(
                android.app.PendingIntent.getActivity(context, request, launch,
                    android.app.PendingIntent.FLAG_UPDATE_CURRENT
                        | android.app.PendingIntent.FLAG_IMMUTABLE));
        }
        manager.notify(request,
            builder.setSmallIcon(icon)
                .setContentTitle(title)
                .setContentText(text)
                .setAutoCancel(true)
                .build());
    }
}
