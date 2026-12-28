package com.ziran.modules;

import android.app.AlarmManager;
import android.app.PendingIntent;
import android.content.ComponentName;
import android.content.Context;
import android.content.Intent;
import android.content.pm.ShortcutInfo;
import android.content.pm.ShortcutManager;
import android.graphics.drawable.Icon;
import android.net.Uri;
import android.os.Build;
import com.ziran.app.BroadcastMessage;
import com.ziran.app.ZxAudioFocus;
import com.ziran.app.ZxMediaPlayer;
import com.ziran.app.ZxNotifications;
import com.ziran.app.ZxPendingIntents;
import com.ziran.app.ZxPower;
import com.ziran.app.ZxSensors;
import java.util.ArrayList;
import java.util.Iterator;
import org.json.JSONArray;
import org.json.JSONException;
import org.json.JSONObject;

/** Send broadcasts and schedule alarms with explicit same-app pending intents. */
public final class Broadcasts {
    private final Context context;
    private final ZxPower power;
    private final ZxMediaPlayer player;
    private final ZxSensors sensors;
    private final ZxAudioFocus focus;

    public Broadcasts(Context context) {
        this.context = context;
        power = new ZxPower(context);
        player = new ZxMediaPlayer(context);
        sensors = new ZxSensors(context);
        focus = new ZxAudioFocus(context);
    }

    private static String string(Object value) {
        if (!(value instanceof String)) {
            throw new IllegalArgumentException();
        }
        return (String) value;
    }

    private static String decimal(Object value) {
        String text = string(value);
        if (!text.matches("[+-]?[0-9]+")) {
            throw new IllegalArgumentException();
        }
        return text;
    }

    private static void put(Intent intent, String key, JSONObject extra)
        throws JSONException {
        Object value = extra.get("value");
        switch (string(extra.get("type"))) {
            case "data":
                BroadcastMessage.putDataExtra(
                    intent, key, extra.getJSONObject("value"));
                break;
            case "intArray":
            case "intList":
                if (!(value instanceof JSONArray)) {
                    throw new IllegalArgumentException();
                }
                BroadcastMessage.putInts(intent, key, (JSONArray) value,
                    extra.get("type").equals("intList"));
                break;
            case "string":
                intent.putExtra(key, string(value));
                break;
            case "long":
                intent.putExtra(key, Long.parseLong(decimal(value)));
                break;
            case "int":
                intent.putExtra(key, Integer.parseInt(decimal(value)));
                break;
            case "boolean":
                if (!(value instanceof Boolean)) {
                    throw new IllegalArgumentException();
                }
                intent.putExtra(key, ((Boolean) value).booleanValue());
                break;
            default:
                throw new IllegalArgumentException();
        }
    }

    private Intent intent(JSONObject message) throws JSONException {
        boolean explicit = !message.isNull("component");
        String action =
            explicit && message.isNull("action") ? null : string(message.get("action"));
        String target = explicit && message.isNull("packageName")
            ? null
            : string(message.get("packageName"));
        if (action != null && action.trim().isEmpty()) {
            throw new IllegalArgumentException();
        }
        Intent intent = new Intent(action);
        if (explicit) {
            JSONObject component = message.getJSONObject("component");
            String owner = string(component.get("packageName"));
            String name = string(component.get("className"));
            if (!owner.equals(context.getPackageName())
                || (target != null && !owner.equals(target))
                || !name.matches(
                    "[a-zA-Z_$][a-zA-Z0-9_$]*(\\.[a-zA-Z_$][a-zA-Z0-9_$]*)*")) {
                throw new IllegalArgumentException();
            }
            intent.setClassName(owner, name);
        } else if (!target.matches(
                       "[a-zA-Z][a-zA-Z0-9_]*(\\.[a-zA-Z][a-zA-Z0-9_]*)*")) {
            throw new IllegalArgumentException();
        }
        intent.setPackage(target);
        if (!message.isNull("data")) {
            intent.setData(Uri.parse(string(message.get("data"))));
        }
        JSONObject extras = message.getJSONObject("extras");
        for (Iterator<String> keys = extras.keys(); keys.hasNext();) {
            String key = keys.next();
            put(intent, key, extras.getJSONObject(key));
        }
        return intent;
    }

    // Android owns the identity and the updatable extras. Reuse the handle when
    // getBroadcast/getActivity returns the same OS token, even after cancel().
    private final ZxPendingIntents tokens = new ZxPendingIntents();

    private String pending(JSONObject message) throws JSONException {
        Intent target = intent(message.getJSONObject("intent"));
        if (target.getComponent() == null) {
            throw new IllegalArgumentException();
        }
        int code = Integer.parseInt(decimal(message.get("requestCode")));
        int flags = Integer.parseInt(decimal(message.get("flags")));
        // The explicit same-app component keeps a mutable broadcast private. Android 12
        // and later refuse a missing or contradictory mutability flag themselves.
        int known = PendingIntent.FLAG_IMMUTABLE | PendingIntent.FLAG_MUTABLE
            | PendingIntent.FLAG_UPDATE_CURRENT;
        if ((flags & ~known) != 0
            || ((flags & PendingIntent.FLAG_IMMUTABLE) == 0
                && !"broadcast".equals(message.get("kind")))) {
            throw new IllegalArgumentException();
        }
        PendingIntent token;
        switch (string(message.get("kind"))) {
            case "broadcast":
                token = PendingIntent.getBroadcast(context, code, target, flags);
                break;
            case "activity":
                token = PendingIntent.getActivity(context, code, target, flags);
                break;
            case "service":
                token = PendingIntent.getService(context, code, target, flags);
                break;
            default:
                throw new IllegalArgumentException();
        }
        if (token == null) {
            throw new IllegalStateException();
        }
        return new JSONObject()
            .put("ok", true)
            .put("token", tokens.add(token))
            .toString();
    }

    private PendingIntent token(JSONObject message, String field) throws JSONException {
        return tokens.get(decimal(message.get(field)));
    }

    private String service(String op, JSONObject message) throws JSONException {
        Intent target = intent(message.getJSONObject("intent"));
        if (target.getComponent() == null) {
            throw new IllegalArgumentException();
        }
        JSONObject reply = new JSONObject().put("ok", true);
        if (op.equals("stopService")) {
            return reply.put("value", context.stopService(target)).toString();
        }
        ComponentName component;
        if (op.equals("startForegroundService")) {
            if (Build.VERSION.SDK_INT < 26) {
                throw new IllegalStateException();
            }
            component = context.startForegroundService(target);
        } else {
            component = context.startService(target);
        }
        return reply
            .put("value",
                component == null ? JSONObject.NULL
                                  : new JSONObject()
                                        .put("packageName", component.getPackageName())
                                        .put("className", component.getClassName()))
            .toString();
    }

    private String alarm(String op, JSONObject message) throws JSONException {
        AlarmManager alarms = context.getSystemService(AlarmManager.class);
        if (alarms == null) {
            throw new IllegalStateException();
        }
        if (op.equals("canScheduleExactAlarms")) {
            if (Build.VERSION.SDK_INT < 31) {
                throw new IllegalStateException();
            }
            return new JSONObject()
                .put("ok", true)
                .put("allowed", alarms.canScheduleExactAlarms())
                .toString();
        }
        PendingIntent operation = token(message, "operation");
        if (op.equals("cancel")) {
            alarms.cancel(operation);
        } else {
            long at = Long.parseLong(decimal(message.get("at")));
            if (op.equals("setAlarmClock")) {
                alarms.setAlarmClock(
                    new AlarmManager.AlarmClockInfo(at, token(message, "show")),
                    operation);
            } else {
                int type = Integer.parseInt(decimal(message.get("type")));
                if (type < AlarmManager.RTC_WAKEUP
                    || type > AlarmManager.ELAPSED_REALTIME) {
                    throw new IllegalArgumentException();
                }
                if (op.equals("setExactAndAllowWhileIdle")) {
                    alarms.setExactAndAllowWhileIdle(type, at, operation);
                } else if (op.equals("setAndAllowWhileIdle")) {
                    alarms.setAndAllowWhileIdle(type, at, operation);
                } else {
                    throw new IllegalArgumentException();
                }
            }
        }
        return "{\"ok\":true}";
    }

    private static int integer(Object value) {
        if (!(value instanceof Integer)) {
            throw new IllegalArgumentException();
        }
        return (Integer) value;
    }

    private ShortcutInfo shortcut(JSONObject item) throws JSONException {
        String id = string(item.get("id"));
        String label = string(item.get("shortLabel"));
        int rank = integer(item.get("rank"));
        Intent target = intent(item.getJSONObject("intent"));
        if (target.getComponent() == null || target.getAction() == null || id.isEmpty()
            || label.isEmpty() || rank < 0) {
            throw new IllegalArgumentException();
        }
        ShortcutInfo.Builder builder = new ShortcutInfo.Builder(context, id)
                                           .setShortLabel(label)
                                           .setRank(rank)
                                           .setIntent(target);
        if (item.has("icon")) {
            int icon = integer(item.get("icon"));
            if (icon == 0)
                throw new IllegalArgumentException();
            builder.setIcon(Icon.createWithResource(context, icon));
        }
        return builder.build();
    }

    private String shortcuts(String op, JSONObject message) throws JSONException {
        JSONObject reply = new JSONObject().put("ok", true);
        ShortcutManager manager = Build.VERSION.SDK_INT >= 25
            ? context.getSystemService(ShortcutManager.class)
            : null;
        if (op.equals("shortcutManager")) {
            return reply.put("value", manager != null).toString();
        }
        if (manager == null)
            throw new IllegalStateException();
        if (op.equals("maxShortcutCountPerActivity")) {
            return reply.put("value", manager.getMaxShortcutCountPerActivity())
                .toString();
        }
        if (op.equals("dynamicShortcuts")) {
            JSONArray items = new JSONArray();
            for (ShortcutInfo info : manager.getDynamicShortcuts()) {
                items.put(new JSONObject()
                        .put("id", info.getId())
                        .put("shortLabel", info.getShortLabel().toString())
                        .put("rank", info.getRank()));
            }
            return reply.put("value", items).toString();
        }
        // Validate every explicit same-app intent before replacing the launcher list.
        JSONArray items = message.getJSONArray("items");
        ArrayList<ShortcutInfo> entries = new ArrayList<>();
        for (int i = 0; i < items.length(); ++i) {
            entries.add(shortcut(items.getJSONObject(i)));
        }
        return reply.put("value", manager.setDynamicShortcuts(entries)).toString();
    }

    public String call(String request) {
        try {
            if (request == null) {
                throw new IllegalArgumentException();
            }
            JSONObject message = new JSONObject(request);
            if (message.has("op")) {
                String op = string(message.get("op"));
                if (op.equals("shortcutManager")
                    || op.equals("maxShortcutCountPerActivity")
                    || op.equals("dynamicShortcuts")
                    || op.equals("setDynamicShortcuts")) {
                    return shortcuts(op, message);
                }
                if (op.equals("audioFocus"))
                    return focus.dispatch(message.getJSONObject("request").toString());
                if (op.equals("focusEvents"))
                    return new JSONObject()
                        .put("ok", true)
                        .put("events", new org.json.JSONArray(focus.drain()))
                        .toString();
                if (op.equals("sensors"))
                    return sensors.dispatch(
                        message.getJSONObject("request").toString());
                if (op.equals("sensorEvents"))
                    return new JSONObject()
                        .put("ok", true)
                        .put("events", new org.json.JSONArray(sensors.drain()))
                        .toString();
                if (op.equals("mediaPlayer"))
                    return player.dispatch(message.getJSONObject("request").toString());
                if (op.equals("mediaEvents"))
                    return new JSONObject()
                        .put("ok", true)
                        .put("events", new org.json.JSONArray(player.drain()))
                        .toString();
                if (op.equals("defaultAlarm"))
                    return new JSONObject()
                        .put("ok", true)
                        .put("uri",
                            android.provider.Settings.System.DEFAULT_ALARM_ALERT_URI
                                .toString())
                        .toString();
                if (op.equals("wakeAcquire") || op.equals("wakeHeld")
                    || op.equals("wakeRelease") || op.equals("vibrate")
                    || op.equals("cancelVibration")) {
                    return power.dispatch(message);
                }
                if (op.equals("toast")) {
                    String text = string(message.get("text"));
                    int duration = message.getInt("duration");
                    if (duration != android.widget.Toast.LENGTH_SHORT
                        && duration != android.widget.Toast.LENGTH_LONG)
                        throw new IllegalArgumentException();
                    if (!new android.os.Handler(android.os.Looper.getMainLooper())
                            .post(()
                                      -> android.widget.Toast
                                          .makeText(context, text, duration)
                                          .show()))
                        throw new IllegalStateException();
                    return new JSONObject().put("ok", true).toString();
                }
                if (op.equals("channel") || op.equals("notify")
                    || op.equals("foreground") || op.equals("cancelNotification")) {
                    if (Build.VERSION.SDK_INT < 26) {
                        throw new IllegalStateException();
                    }
                    ZxNotifications.dispatch(context, message, tokens::get);
                    return "{\"ok\":true}";
                }
                if (op.equals("startService") || op.equals("startForegroundService")
                    || op.equals("stopService")) {
                    return service(op, message);
                }
                if (op.equals("cancelPending")) {
                    token(message, "operation").cancel();
                    return "{\"ok\":true}";
                }
                return op.equals("pending") ? pending(message) : alarm(op, message);
            }
            context.sendBroadcast(intent(message));
            return "{\"ok\":true}";
        } catch (IllegalStateException unavailable) {
            return "{\"ok\":false,\"error\":\"IllegalStateException\"}";
        } catch (SecurityException denied) {
            return "{\"ok\":false,\"error\":\"SecurityException\"}";
        } catch (JSONException | IllegalArgumentException invalid) {
            return "{\"ok\":false,\"error\":\"IllegalArgumentException\"}";
        }
    }

    public void close() {
        // Scheduled alarms must survive disposal of the image.
        tokens.clear();
        power.close();
        player.close();
        sensors.close();
        focus.close();
    }
}
