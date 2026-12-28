package com.ziran.modules;

import android.app.job.JobInfo;
import android.app.job.JobScheduler;
import android.content.ComponentName;
import android.content.Context;
import java.util.Iterator;
import org.json.JSONException;
import org.json.JSONObject;

/** Schedule and cancel this app's jobs. Android keeps them when the image closes. */
public final class BackgroundJobs {
    private final Context context;
    private final JobScheduler scheduler;

    public BackgroundJobs(Context context) {
        this.context = context;
        scheduler =
            (JobScheduler) context.getSystemService(Context.JOB_SCHEDULER_SERVICE);
    }

    private static <T> T typed(JSONObject object, String key, Class<T> type)
        throws JSONException {
        Object value = object.get(key);
        if (!type.isInstance(value)) {
            throw new IllegalArgumentException("Invalid " + key);
        }
        return type.cast(value);
    }

    private JobInfo job(JSONObject wire) throws JSONException {
        JSONObject component = typed(wire, "component", JSONObject.class);
        String owner = typed(component, "packageName", String.class);
        if (!owner.equals(context.getPackageName())) {
            throw new IllegalArgumentException("The job service must be in this app");
        }
        JobInfo.Builder builder = new JobInfo.Builder(typed(wire, "id", Integer.class),
            new ComponentName(owner, typed(component, "className", String.class)));
        for (Iterator<String> keys = wire.keys(); keys.hasNext();) {
            String key = keys.next();
            switch (key) {
                case "id":
                case "component":
                    break;
                case "periodic":
                    builder.setPeriodic(Long.parseLong(typed(wire, key, String.class)));
                    break;
                case "persisted":
                    builder.setPersisted(typed(wire, key, Boolean.class));
                    break;
                default:
                    throw new IllegalArgumentException("Unsupported job option " + key);
            }
        }
        return builder.build();
    }

    private JSONObject dispatch(JSONObject message) throws JSONException {
        JSONObject reply = new JSONObject().put("ok", true);
        String op = typed(message, "op", String.class);
        if (op.equals("scheduler")) {
            return reply.put("value", scheduler != null);
        }
        if (scheduler == null) {
            throw new IllegalStateException("JobScheduler is unavailable");
        }
        switch (op) {
            case "schedule":
                return reply.put("value",
                    scheduler.schedule(job(typed(message, "job", JSONObject.class))));
            case "cancel":
                scheduler.cancel(typed(message, "id", Integer.class));
                return reply;
            default:
                throw new IllegalArgumentException("Unknown job request " + op);
        }
    }

    private static String failure(String error, Exception cause) {
        try {
            return new JSONObject()
                .put("ok", false)
                .put("error", error)
                .put("message", cause.getMessage())
                .toString();
        } catch (JSONException impossible) {
            throw new IllegalStateException(impossible);
        }
    }

    public String call(String request) {
        try {
            return dispatch(new JSONObject(request)).toString();
        } catch (IllegalStateException unavailable) {
            return failure("IllegalStateException", unavailable);
        } catch (SecurityException denied) {
            return failure("SecurityException", denied);
        } catch (JSONException | IllegalArgumentException invalid) {
            return failure("IllegalArgumentException", invalid);
        }
    }

    public void close() {
        // Scheduled jobs must survive disposal of the image.
    }
}
