package com.ziran.modules;

import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import java.util.ArrayList;
import java.util.TimeZone;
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
        rearm(context, state, lost);
    }

    // Both receivers hold the Alarms lock while reconciling the persisted queue.
    static void rearm(Context context, JSONObject state, boolean lost) {
        JSONArray alarms = state.optJSONArray("alarms");
        if (alarms == null) {
            return;
        }
        long now = System.currentTimeMillis();
        TimeZone zone = TimeZone.getDefault();
        JSONArray kept = new JSONArray();
        ArrayList<Integer> retired = new ArrayList<>();
        boolean changed = false;
        try {
            for (int i = 0; i < alarms.length(); i++) {
                JSONObject spec = alarms.getJSONObject(i);
                if (spec.has("localDate")) {
                    long at = LocalAlarm.resolve(spec.getInt("localDate"),
                        spec.getInt("localMinute"), zone);
                    if (at <= now) {
                        retired.add(spec.getInt("rc"));
                        changed = true;
                        continue;
                    }
                    if (at != spec.getLong("at")) {
                        spec.put("at", at);
                        changed = true;
                    }
                }
                kept.put(spec);
            }
            if (changed) {
                Alarms.write(context, state.put("alarms", kept));
            }
        } catch (Exception failure) {
            return;
        }
        for (int rc : retired) {
            Alarms.pending(context, rc).cancel();
        }
        for (int i = 0; i < kept.length(); i++) {
            JSONObject spec = kept.optJSONObject(i);
            if (spec == null || (!lost && !spec.has("localDate"))
                || spec.optLong("at", 0) <= now) {
                continue;
            }
            try {
                Alarms.arm(context, spec);
            } catch (Exception failure) {
                // Retry on the next reschedule if exact alarms are denied.
            }
        }
    }
}
