package com.ziran.broadcasts.test;

import android.app.Activity;
import android.app.AlarmManager;
import android.app.Instrumentation;
import android.app.PendingIntent;
import android.content.BroadcastReceiver;
import android.content.ComponentName;
import android.content.Context;
import android.content.ContextWrapper;
import android.content.Intent;
import android.content.IntentFilter;
import android.content.pm.ShortcutInfo;
import android.content.pm.ShortcutManager;
import android.os.Build;
import android.os.Bundle;
import com.ziran.app.ZxPendingIntents;
import com.ziran.modules.Broadcasts;
import java.util.concurrent.LinkedBlockingQueue;
import java.util.concurrent.TimeUnit;
import org.json.JSONArray;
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

    public static final class PrivateReceiver extends BroadcastReceiver {
        static final LinkedBlockingQueue<Intent> deliveries =
            new LinkedBlockingQueue<>();

        @Override
        public void onReceive(Context context, Intent intent) {
            deliveries.add(intent);
        }
    }

    private static void reject(Broadcasts service, JSONObject request) {
        check(service.call(request.toString())
                  .equals("{\"ok\":false,\"error\":\"IllegalArgumentException\"}"),
            request.toString());
    }

    private static void verifyExtras(Intent result) {
        check("sleep".equals(result.getStringExtra("event")), "string");
        check(result.getLongExtra("timestamp", 0) == 9007199254740993L, "long");
        check(result.getIntExtra("count", 0) == Integer.MIN_VALUE, "int");
        check(!result.getBooleanExtra("active", true), "boolean");
        check(java.util.Arrays.equals(
                  new int[] {-1, 9}, result.getIntArrayExtra("codes")),
            "int array");
        check(java.util.Arrays.asList(2, 7).equals(
                  result.getIntegerArrayListExtra("days")),
            "integer list");
    }

    private static void verifyComponent(Broadcasts service, JSONObject request,
        Context context, String action) throws InterruptedException {
        check(service.call(request.toString()).equals("{\"ok\":true}"),
            request.toString());
        Intent result = PrivateReceiver.deliveries.poll(5, TimeUnit.SECONDS);
        check(result != null
                && new ComponentName(context, PrivateReceiver.class)
                    .equals(result.getComponent()),
            "private manifest receiver");
        check(java.util.Objects.equals(action, result.getAction()), "component action");
        verifyExtras(result);
    }

    public static final class Home extends Activity {}

    private static JSONObject call(Broadcasts service, JSONObject message)
        throws Exception {
        JSONObject result = new JSONObject(service.call(message.toString()));
        check(result.getBoolean("ok"), message + " -> " + result);
        return result;
    }

    private static final int FLAGS =
        PendingIntent.FLAG_IMMUTABLE | PendingIntent.FLAG_UPDATE_CURRENT;

    private JSONObject pending(String action, long due, boolean home) throws Exception {
        JSONObject component =
            new JSONObject()
                .put("packageName", getTargetContext().getPackageName())
                .put(
                    "className", (home ? Home.class : PrivateReceiver.class).getName());
        JSONObject extras = new JSONObject().put("due",
            new JSONObject().put("type", "long").put("value", Long.toString(due)));
        return new JSONObject()
            .put("op", "pending")
            .put("kind", home ? "activity" : "broadcast")
            .put("requestCode", "0")
            .put("flags", Integer.toString(FLAGS))
            .put("intent",
                new JSONObject()
                    .put("component", component)
                    .put("action", action)
                    .put("extras", extras));
    }

    private void verifyShortcuts() throws Exception {
        Context context = getTargetContext();
        Broadcasts service = new Broadcasts(context);
        ShortcutManager manager = context.getSystemService(ShortcutManager.class);
        try {
            check(call(service, new JSONObject().put("op", "shortcutManager"))
                      .getBoolean("value"),
                "service");
            check(
                call(service, new JSONObject().put("op", "maxShortcutCountPerActivity"))
                        .getInt("value")
                    == manager.getMaxShortcutCountPerActivity(),
                "shortcut limit");
            JSONObject intent =
                pending("OPEN_LOG", 9007199254740993L, true).getJSONObject("intent");
            JSONObject item = new JSONObject()
                                  .put("id", "log")
                                  .put("shortLabel", "Sleep log")
                                  .put("rank", 0)
                                  .put("icon", android.R.drawable.ic_media_play)
                                  .put("intent", intent);
            JSONObject set = new JSONObject()
                                 .put("op", "setDynamicShortcuts")
                                 .put("items", new JSONArray().put(item));
            check(call(service, set).getBoolean("value"), "publish shortcut");
            ShortcutInfo shortcut = manager.getDynamicShortcuts().get(0);
            check("log".equals(shortcut.getId())
                    && "OPEN_LOG".equals(shortcut.getIntent().getAction())
                    && new ComponentName(context, Home.class)
                        .equals(shortcut.getIntent().getComponent())
                    && shortcut.getIntent().getLongExtra("due", 0L)
                        == 9007199254740993L,
                "shortcut target");
            item.put("rank", 1.5);
            reject(service, set);
            item.put("rank", -1);
            reject(service, set);
            item.put("rank", 0).put("shortLabel", "Changed");
            JSONObject invalid = new JSONObject(item.toString()).put("id", "foreign");
            invalid.getJSONObject("intent")
                .getJSONObject("component")
                .put("packageName", "other.app");
            set.getJSONArray("items").put(invalid);
            reject(service, set);
            JSONArray items =
                call(service, new JSONObject().put("op", "dynamicShortcuts"))
                    .getJSONArray("value");
            check(items.length() == 1
                    && "log".equals(items.getJSONObject(0).getString("id"))
                    && "Sleep log".equals(
                        items.getJSONObject(0).getString("shortLabel"))
                    && items.getJSONObject(0).getInt("rank") == 0,
                "atomic shortcut replacement");
            check(call(service, set.put("items", new JSONArray())).getBoolean("value")
                    && manager.getDynamicShortcuts().isEmpty(),
                "clear shortcuts");
        } finally {
            manager.removeAllDynamicShortcuts();
            service.close();
        }
    }

    // Play services adds its result to a mutable broadcast when it sends the intent.
    private void verifyMutable(Context context, Broadcasts service) throws Exception {
        int mutable = Build.VERSION.SDK_INT >= 31 ? PendingIntent.FLAG_MUTABLE : 0;
        JSONObject request =
            pending("SEGMENTS", 5, false)
                .put("flags",
                    Integer.toString(mutable | PendingIntent.FLAG_UPDATE_CURRENT));
        String token = call(service, request).getString("token");
        ZxPendingIntents.find(token).send(
            context, 0, new Intent().putExtra("filled", "in"));
        Intent result = PrivateReceiver.deliveries.poll(5, TimeUnit.SECONDS);
        check(result != null && "in".equals(result.getStringExtra("filled"))
                && result.getLongExtra("due", 0) == 5,
            "mutable delivery " + result);
        PendingIntent old = ZxPendingIntents.find(token);
        call(service,
            new JSONObject().put("op", "cancelPending").put("operation", token));
        try {
            old.send();
            throw new AssertionError("cancelled intent was sent");
        } catch (PendingIntent.CanceledException expected) {
            check(!token.equals(call(service, request).getString("token")),
                "new token after cancel");
        }
    }

    private void verifyAlarms() throws Exception {
        Context context = getTargetContext();
        AlarmManager alarms = context.getSystemService(AlarmManager.class);
        long due = System.currentTimeMillis() + 7000;
        AlarmManager.AlarmClockInfo before = alarms.getNextAlarmClock();
        check(before == null || before.getTriggerTime() > due + 5000,
            "another alarm is imminent");
        Broadcasts service = new Broadcasts(context);
        PendingIntent home = PendingIntent.getActivity(
            context, 0, new Intent(context, Home.class), FLAGS);
        PendingIntent fire = PendingIntent.getBroadcast(context, 0,
            new Intent(context, PrivateReceiver.class).setAction("FIRE"), FLAGS);
        PendingIntent wake = PendingIntent.getBroadcast(context, 0,
            new Intent(context, PrivateReceiver.class).setAction("CHECK"), FLAGS);
        try {
            reject(service, pending("OPEN", 0, true).put("flags", "0"));
            reject(service, pending("FIRE", 0, false).put("flags", "1"));
            verifyMutable(context, service);
            reject(service, pending("FIRE", 0, false).put("requestCode", "2147483648"));
            JSONObject foreign = pending("FIRE", 0, false);
            foreign.getJSONObject("intent")
                .getJSONObject("component")
                .put("packageName", "com.other");
            reject(service, foreign);
            reject(service, new JSONObject().put("op", "cancel").put("operation", "0"));
            String first = call(service, pending("FIRE", 1, false)).getString("token");
            String second =
                call(service, pending("CHECK", 2, false)).getString("token");
            String show = call(service, pending(null, 0, true)).getString("token");
            check(!first.equals(second) && !first.equals(show), "pending identity");
            JSONObject clock = new JSONObject()
                                   .put("op", "setAlarmClock")
                                   .put("show", show)
                                   .put("operation", first)
                                   .put("at", Long.toString(due));
            call(service, clock);
            AlarmManager.AlarmClockInfo next = alarms.getNextAlarmClock();
            check(next != null && next.getTriggerTime() == due
                    && home.equals(next.getShowIntent()),
                "clock trigger and show intent");
            JSONObject idle = new JSONObject()
                                  .put("op", "setAndAllowWhileIdle")
                                  .put("operation", second)
                                  .put("at", Long.toString(due - 2500))
                                  .put("type", "0");
            call(service, idle);
            call(service, idle.put("op", "setExactAndAllowWhileIdle"));
            check(first.equals(call(service, pending("FIRE", 9007199254740993L, false))
                          .getString("token")),
                "extras changed pending identity");
            service.close();
            service = new Broadcasts(context);
            String again = call(service, pending("CHECK", 3, false)).getString("token");
            call(service, new JSONObject().put("op", "cancel").put("operation", again));
            Intent delivered = PrivateReceiver.deliveries.poll(15, TimeUnit.SECONDS);
            check(delivered != null && "FIRE".equals(delivered.getAction())
                    && delivered.getLongExtra("due", 0) == 9007199254740993L,
                "stale or canceled delivery");
            check(PrivateReceiver.deliveries.poll(2, TimeUnit.SECONDS) == null,
                "extra delivery");
        } finally {
            alarms.cancel(fire);
            alarms.cancel(wake);
            fire.cancel();
            wake.cancel();
            home.cancel();
            service.close();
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
                     "{\"type\":\"intArray\",\"value\":[1.5]}",
                     "{\"type\":\"intList\",\"value\":\"2\"}",
                     "{\"type\":\"parcel\",\"value\":\"AAAA\"}",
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
            extras.put(
                "codes", new JSONObject("{\"type\":\"intArray\",\"value\":[-1,9]}"));
            extras.put(
                "days", new JSONObject("{\"type\":\"intList\",\"value\":[2,7]}"));
            check(
                service.call(request.toString()).equals("{\"ok\":true}"), "submission");
            Intent result = received.poll(5, TimeUnit.SECONDS);
            check(result != null && target.equals(result.getPackage())
                    && action.equals(result.getAction()),
                "package and action");
            verifyExtras(result);

            JSONObject component =
                new JSONObject()
                    .put("packageName", target)
                    .put("className", PrivateReceiver.class.getName());
            Broadcasts rejecting = new Broadcasts(new ContextWrapper(context) {
                @Override
                public void sendBroadcast(Intent intent) {
                    throw new AssertionError("invalid request sent " + intent);
                }
            });
            reject(rejecting, request.put("action", JSONObject.NULL));
            request.put("action", action);
            reject(rejecting, request.put("packageName", JSONObject.NULL));
            request.put("packageName", target);
            for (Object invalid : new Object[] {"bad", false, new JSONObject(),
                     new JSONObject().put("packageName", target),
                     new JSONObject().put("className", PrivateReceiver.class.getName()),
                     new JSONObject()
                         .put("packageName", target + ".other")
                         .put("className", PrivateReceiver.class.getName())}) {
                reject(rejecting, request.put("component", invalid));
            }
            request.put("component", component);
            for (Object invalid :
                new Object[] {JSONObject.NULL, 7, "", " ", "bad name"}) {
                component.put("className", invalid);
                reject(rejecting, request);
            }
            component.put("className", PrivateReceiver.class.getName());
            reject(rejecting, request.put("packageName", target + ".other"));
            request.put("packageName", target);
            reject(rejecting, request.put("action", " "));
            rejecting.close();

            request.put("action", action);
            verifyComponent(service, request, context, action);
            request.put("packageName", JSONObject.NULL).put("action", JSONObject.NULL);
            verifyComponent(service, request, context, null);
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
            verifyShortcuts();
            result.putString("shortcuts", "PASS");
            verifyAlarms();
            result.putString("alarms", "PASS");
            result.putString("stream", "PASS package and private component broadcasts");
            finish(Activity.RESULT_OK, result);
        } catch (Exception | AssertionError failure) {
            result.putString("stream", android.util.Log.getStackTraceString(failure));
            finish(Activity.RESULT_CANCELED, result);
        }
    }
}
