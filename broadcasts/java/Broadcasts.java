package com.ziran.modules;

import android.app.AlarmManager;
import android.app.PendingIntent;
import android.content.ComponentName;
import android.content.Context;
import android.content.Intent;
import android.net.Uri;
import android.os.Build;
import com.ziran.app.BroadcastMessage;
import com.ziran.app.ZxAudioFocus;
import com.ziran.app.ZxMediaPlayer;
import com.ziran.app.ZxNotifications;
import com.ziran.app.ZxPower;
import com.ziran.app.ZxSensors;
import java.util.ArrayList;
import java.util.Iterator;
import org.json.JSONException;
import org.json.JSONObject;

/** Send broadcasts and schedule alarms with immutable same-app pending intents. */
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
    private final ArrayList<PendingIntent> tokens = new ArrayList<>();

    private String pending(JSONObject message) throws JSONException {
        Intent target = intent(message.getJSONObject("intent"));
        if (target.getComponent() == null) {
            throw new IllegalArgumentException();
        }
        int code = Integer.parseInt(decimal(message.get("requestCode")));
        int flags = Integer.parseInt(decimal(message.get("flags")));
        if (flags != PendingIntent.FLAG_IMMUTABLE
            && flags
                != (PendingIntent.FLAG_IMMUTABLE | PendingIntent.FLAG_UPDATE_CURRENT)) {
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
        int index = tokens.indexOf(token);
        if (index < 0) {
            index = tokens.size();
            tokens.add(token);
        }
        return new JSONObject()
            .put("ok", true)
            .put("token", Integer.toString(index))
            .toString();
    }

    private PendingIntent token(JSONObject message, String field) throws JSONException {
        return token(decimal(message.get(field)));
    }

    private PendingIntent token(String handle) {
        int index = Integer.parseInt(handle);
        if (index < 0 || index >= tokens.size()) {
            throw new IllegalArgumentException();
        }
        return tokens.get(index);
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

    public String call(String request) {
        try {
            if (request == null) {
                throw new IllegalArgumentException();
            }
            JSONObject message = new JSONObject(request);
            if (message.has("op")) {
                String op = string(message.get("op"));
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
                    ZxNotifications.dispatch(context, message, this::token);
                    return "{\"ok\":true}";
                }
                if (op.equals("startService") || op.equals("startForegroundService")
                    || op.equals("stopService")) {
                    return service(op, message);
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
