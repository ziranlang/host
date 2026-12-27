package com.ziran.broadcasts.test;

import android.app.Activity;
import android.app.Instrumentation;
import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.content.IntentFilter;
import android.os.Build;
import android.os.Bundle;
import com.ziran.modules.Broadcasts;
import java.util.concurrent.LinkedBlockingQueue;
import java.util.concurrent.TimeUnit;
import org.json.JSONObject;

public final class BroadcastTest extends Instrumentation {
    @Override
    public void onCreate(Bundle arguments) {
        super.onCreate(arguments);
        start();
    }

    private static void check(boolean condition, String description) {
        if (!condition) {
            throw new AssertionError(description);
        }
    }

    private void verify() throws Exception {
        Context context = getTargetContext();
        String target = context.getPackageName();
        String action = target + ".EVENT";
        LinkedBlockingQueue<Intent> received = new LinkedBlockingQueue<>();
        BroadcastReceiver receiver = new BroadcastReceiver() {
            @Override
            public void onReceive(Context context, Intent intent) {
                received.add(intent);
            }
        };
        IntentFilter filter = new IntentFilter(action);
        if (Build.VERSION.SDK_INT >= 33) {
            context.registerReceiver(receiver, filter, Context.RECEIVER_NOT_EXPORTED);
        } else {
            context.registerReceiver(receiver, filter);
        }
        Broadcasts service = new Broadcasts(context);
        try {
            JSONObject extras = new JSONObject();
            JSONObject request = new JSONObject()
                                     .put("action", action)
                                     .put("packageName", target)
                                     .put("extras", extras);
            for (String invalid : new String[] {"{\"type\":\"long\",\"value\":123}",
                     "{\"type\":\"long\",\"value\":\"9223372036854775808\"}",
                     "{\"type\":\"int\",\"value\":\"2147483648\"}",
                     "{\"type\":\"boolean\",\"value\":\"true\"}",
                     "{\"type\":\"string\",\"value\":false}",
                     "{\"type\":\"float\",\"value\":\"3\"}"}) {
                extras.put("invalid", new JSONObject(invalid));
                check(service.call(request.toString())
                          .equals(
                              "{\"ok\":false,\"error\":\"IllegalArgumentException\"}"),
                    invalid);
            }
            extras.remove("invalid");
            extras.put(
                "event", new JSONObject().put("type", "string").put("value", "sleep"));
            extras.put("timestamp",
                new JSONObject().put("type", "long").put("value", "9007199254740993"));
            extras.put("count",
                new JSONObject().put("type", "int").put("value", "-2147483648"));
            extras.put(
                "active", new JSONObject().put("type", "boolean").put("value", false));
            check(
                service.call(request.toString()).equals("{\"ok\":true}"), "submission");
            Intent result = received.poll(5, TimeUnit.SECONDS);
            check(result != null && target.equals(result.getPackage())
                    && action.equals(result.getAction()),
                "package and action");
            check("sleep".equals(result.getStringExtra("event")), "string");
            check(result.getLongExtra("timestamp", 0) == 9007199254740993L, "long");
            check(result.getIntExtra("count", 0) == Integer.MIN_VALUE, "int");
            check(!result.getBooleanExtra("active", true), "boolean");
            check(received.isEmpty(), "unexpected delivery");
        } finally {
            context.unregisterReceiver(receiver);
            service.close();
        }
    }

    @Override
    public void onStart() {
        Bundle result = new Bundle();
        try {
            verify();
            result.putString("stream", "PASS package-scoped broadcasts");
            finish(Activity.RESULT_OK, result);
        } catch (Exception | AssertionError failure) {
            result.putString("stream", android.util.Log.getStackTraceString(failure));
            finish(Activity.RESULT_CANCELED, result);
        }
    }
}
