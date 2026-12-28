package com.ziran.modules;

import static com.ziran.app.HostReply.field;

import android.app.job.JobInfo;
import android.app.job.JobScheduler;
import android.content.ComponentName;
import android.content.Context;
import com.ziran.app.HostReply;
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

    private JobInfo job(JSONObject wire) throws JSONException {
        JSONObject component = field(wire, "component", JSONObject.class);
        String owner = field(component, "packageName", String.class);
        if (!owner.equals(context.getPackageName())) {
            throw new IllegalArgumentException("The job service must be in this app");
        }
        JobInfo.Builder builder = new JobInfo.Builder(field(wire, "id", Integer.class),
            new ComponentName(owner, field(component, "className", String.class)));
        for (Iterator<String> keys = wire.keys(); keys.hasNext();) {
            String key = keys.next();
            switch (key) {
                case "id":
                case "component":
                    break;
                case "periodic":
                    builder.setPeriodic(Long.parseLong(field(wire, key, String.class)));
                    break;
                case "persisted":
                    builder.setPersisted(field(wire, key, Boolean.class));
                    break;
                default:
                    throw new IllegalArgumentException("Unsupported job option " + key);
            }
        }
        return builder.build();
    }

    private JSONObject dispatch(JSONObject message) throws JSONException {
        JSONObject reply = HostReply.ok();
        String op = field(message, "op", String.class);
        if (op.equals("scheduler")) {
            return reply.put("value", scheduler != null);
        }
        if (scheduler == null) {
            throw new IllegalStateException("JobScheduler is unavailable");
        }
        switch (op) {
            case "schedule":
                return reply.put("value",
                    scheduler.schedule(job(field(message, "job", JSONObject.class))));
            case "cancel":
                scheduler.cancel(field(message, "id", Integer.class));
                return reply;
            default:
                throw new IllegalArgumentException("Unknown job request " + op);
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
        // Scheduled jobs must survive disposal of the image.
    }
}
