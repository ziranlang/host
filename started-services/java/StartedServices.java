package com.ziran.modules;

import android.content.Context;
import com.ziran.app.ZxJobService;
import com.ziran.app.ZxService;
import org.json.JSONException;
import org.json.JSONObject;

/** Stop services and finish jobs owned by this process, by Android's own IDs. */
public final class StartedServices {
    public StartedServices(Context context) {
    }

    private static String reply(boolean value) throws JSONException {
        return new JSONObject().put("ok", true).put("value", value).toString();
    }

    private static boolean finishJob(JSONObject message) throws JSONException {
        Object component = message.get("component");
        Object token = message.get("token");
        Object reschedule = message.get("reschedule");
        if (!"jobFinished".equals(message.get("op")) || !(component instanceof String)
            || !(token instanceof String) || !(reschedule instanceof Boolean)) {
            throw new IllegalArgumentException();
        }
        return ZxJobService.finish(
            (String) component, (String) token, (Boolean) reschedule);
    }

    public String call(String request) {
        try {
            JSONObject message = new JSONObject(request);
            if (message.has("op")) {
                return reply(finishJob(message));
            }
            Object component = message.get("component");
            Object id = message.get("startId");
            Object result = message.get("result");
            if (!(component instanceof String) || !(id instanceof Integer)
                || !(result instanceof Boolean)) {
                throw new IllegalArgumentException();
            }
            return reply(
                ZxService.stop((String) component, (Integer) id, (Boolean) result));
        } catch (JSONException | IllegalArgumentException invalid) {
            return "{\"ok\":false,\"error\":\"IllegalArgumentException\"}";
        }
    }

    public void close() {
    }
}
