package com.ziran.modules;

import static com.ziran.app.HostReply.field;

import android.appwidget.AppWidgetManager;
import android.content.ComponentName;
import android.content.Context;
import android.widget.RemoteViews;
import com.ziran.app.HostReply;
import com.ziran.app.ZxPendingIntents;
import org.json.JSONArray;
import org.json.JSONException;
import org.json.JSONObject;

/** Update this app's Home Screen widgets. Android keeps the views it receives. */
public final class AppWidgets {
    private final Context context;

    public AppWidgets(Context context) {
        this.context = context;
    }

    private String own(JSONObject object) throws JSONException {
        String owner = field(object, "packageName", String.class);
        if (!owner.equals(context.getPackageName())) {
            throw new IllegalArgumentException("The widget must be in this app");
        }
        return owner;
    }

    private static int[] ids(JSONArray items) throws JSONException {
        int[] ids = new int[items.length()];
        for (int i = 0; i < ids.length; ++i) {
            if (!(items.get(i) instanceof Integer)) {
                throw new IllegalArgumentException("Invalid widget ID");
            }
            ids[i] = (Integer) items.get(i);
        }
        return ids;
    }

    private RemoteViews views(JSONObject wire) throws JSONException {
        RemoteViews views =
            new RemoteViews(own(wire), field(wire, "layout", Integer.class));
        JSONArray actions = field(wire, "actions", JSONArray.class);
        for (int i = 0; i < actions.length(); ++i) {
            JSONObject action = actions.getJSONObject(i);
            int id = field(action, "id", Integer.class);
            String op = field(action, "op", String.class);
            switch (op) {
                case "setTextViewText":
                    views.setTextViewText(id, field(action, "text", String.class));
                    break;
                case "setOnClickPendingIntent":
                    views.setOnClickPendingIntent(id,
                        ZxPendingIntents.find(field(action, "intent", String.class)));
                    break;
                default:
                    throw new IllegalArgumentException("Unsupported view action " + op);
            }
        }
        return views;
    }

    private JSONObject dispatch(JSONObject message) throws JSONException {
        AppWidgetManager manager = AppWidgetManager.getInstance(context);
        if (manager == null) {
            throw new IllegalStateException("AppWidgetManager is unavailable");
        }
        String op = field(message, "op", String.class);
        switch (op) {
            case "getAppWidgetIds":
                JSONObject component = field(message, "component", JSONObject.class);
                JSONArray found = new JSONArray();
                for (int id : manager.getAppWidgetIds(new ComponentName(own(component),
                         field(component, "className", String.class)))) {
                    found.put(id);
                }
                return HostReply.ok().put("value", found);
            case "updateAppWidget":
                manager.updateAppWidget(ids(field(message, "ids", JSONArray.class)),
                    views(field(message, "views", JSONObject.class)));
                return HostReply.ok();
            default:
                throw new IllegalArgumentException("Unknown widget request " + op);
        }
    }

    public String call(String request) {
        try {
            return dispatch(new JSONObject(request)).toString();
        } catch (JSONException | IllegalStateException | IllegalArgumentException
            | SecurityException failure) {
            return HostReply.failure(failure);
        }
    }

    public void close() {
        // Placed widgets must survive disposal of the image.
    }
}
