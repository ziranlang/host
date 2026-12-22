package com.ziran.modules;

import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import org.json.JSONArray;
import org.json.JSONObject;

/** Re-arms every still-future persisted reminder after the device boots. */
public final class BootReceiver extends BroadcastReceiver {
    @Override
    public void onReceive(Context context, Intent intent) {
        synchronized (Alarms.class) {
            receive(context, intent);
        }
    }

    private void receive(Context context, Intent intent) {
        String action = intent.getAction();
        // Android forgets one-shot alarms on a restart and may on an app update.
        boolean lost = Intent.ACTION_BOOT_COMPLETED.equals(action)
            || Intent.ACTION_MY_PACKAGE_REPLACED.equals(action);
        if (!lost && !Intent.ACTION_TIME_CHANGED.equals(action)
            && !Intent.ACTION_TIMEZONE_CHANGED.equals(action)) {
            return;
        }
        JSONObject state;
        try {
            state = Alarms.read(context);
        } catch (Exception failure) {
            return;
        }
        DailyAlarms.rearm(context, state);
        if (!lost) {
            return;
        }
        JSONArray alarms = state.optJSONArray("alarms");
        if (alarms == null) {
            return;
        }
        long now = System.currentTimeMillis();
        for (int i = 0; i < alarms.length(); i++) {
            JSONObject spec = alarms.optJSONObject(i);
            if (spec == null || spec.optLong("at", 0) <= now) {
                continue;
            }
            try {
                Alarms.arm(context, spec);
            } catch (SecurityException failure) {
                // The reminder re-arms when the caller schedules again.
            } catch (Exception failure) {
                // A stale specification is skipped.
            }
        }
    }
}
