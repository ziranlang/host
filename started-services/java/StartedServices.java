package com.ziran.modules;

import android.content.Context;
import com.ziran.app.ZxService;
import org.json.JSONException;
import org.json.JSONObject;

/** Stop only services owned by this process, preserving Android's start IDs. */
public final class StartedServices {
    public StartedServices(Context context) {
    }

    public String call(String request) {
        try {
            JSONObject message = new JSONObject(request);
            Object component = message.get("component");
            Object id = message.get("startId");
            Object result = message.get("result");
            if (!(component instanceof String) || !(id instanceof Integer)
                || !(result instanceof Boolean)) {
                throw new IllegalArgumentException();
            }
            boolean stopped =
                ZxService.stop((String) component, (Integer) id, (Boolean) result);
            return new JSONObject().put("ok", true).put("value", stopped).toString();
        } catch (JSONException | IllegalArgumentException invalid) {
            return "{\"ok\":false,\"error\":\"IllegalArgumentException\"}";
        }
    }

    public void close() {
    }
}
