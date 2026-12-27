package com.ziran.modules;

import android.content.Context;
import android.content.Intent;
import java.util.Iterator;
import org.json.JSONException;
import org.json.JSONObject;

/** Submit a package or same-app component broadcast. Success does not confirm receipt. */
public final class Broadcasts {
    private final Context context;

    public Broadcasts(Context context) {
        this.context = context;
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

    public String call(String request) {
        try {
            if (request == null) {
                throw new IllegalArgumentException();
            }
            JSONObject message = new JSONObject(request);
            boolean explicit = !message.isNull("component");
            String action = explicit && message.isNull("action")
                ? null : string(message.get("action"));
            String target = explicit && message.isNull("packageName")
                ? null : string(message.get("packageName"));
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
                    || !name.matches("[a-zA-Z_$][a-zA-Z0-9_$]*(\\.[a-zA-Z_$][a-zA-Z0-9_$]*)*")) {
                    throw new IllegalArgumentException();
                }
                intent.setClassName(owner, name);
            } else if (!target.matches("[a-zA-Z][a-zA-Z0-9_]*(\\.[a-zA-Z][a-zA-Z0-9_]*)*")) {
                throw new IllegalArgumentException();
            }
            intent.setPackage(target);
            JSONObject extras = message.getJSONObject("extras");
            for (Iterator<String> keys = extras.keys(); keys.hasNext();) {
                String key = keys.next();
                put(intent, key, extras.getJSONObject(key));
            }
            context.sendBroadcast(intent);
            return "{\"ok\":true}";
        } catch (SecurityException denied) {
            return "{\"ok\":false,\"error\":\"SecurityException\"}";
        } catch (JSONException | IllegalArgumentException invalid) {
            return "{\"ok\":false,\"error\":\"IllegalArgumentException\"}";
        }
    }

    public void close() {
    }
}
