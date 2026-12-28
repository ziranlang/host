package com.ziran.modules;

import android.app.Activity;
import android.app.Instrumentation;
import android.content.Intent;
import android.media.RingtoneManager;
import android.net.Uri;
import android.os.Bundle;
import android.os.Looper;
import android.os.SystemClock;
import android.provider.DocumentsContract;
import android.view.KeyEvent;
import android.view.View;
import android.view.Window;
import android.view.WindowManager;
import android.view.accessibility.AccessibilityNodeInfo;
import com.ziran.app.ResultActivity;
import java.util.List;
import java.util.concurrent.atomic.AtomicReference;
import org.json.JSONArray;
import org.json.JSONObject;

public final class ActivityResultsTest extends Instrumentation {
    @Override
    public void onCreate(Bundle args) {
        super.onCreate(args);
        start();
    }

    public static final class Home extends ResultActivity {
        private ActivityResults finishingService;
        private volatile String finalSnapshot;

        @Override
        protected void onNewIntent(Intent intent) {
            super.onNewIntent(intent);
            keepNewIntent(intent);
        }

        @Override
        public void finish() {
            check(Looper.myLooper() == Looper.getMainLooper(), "finish thread");
            super.finish();
            if (finishingService != null)
                finalSnapshot =
                    finishingService.call("{\"op\":\"saveState\",\"state\":\"[2]\"}");
        }
    }

    /**
     * Exercise Android's real activity result routing without opening a system picker.
     */
    public static final class ReturnActivity extends Activity {
        @Override
        protected void onCreate(Bundle state) {
            super.onCreate(state);
            if (getIntent().getData() != null) {
                setResult(RESULT_OK,
                    new Intent()
                        .setData(getIntent().getData())
                        .addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION));
            }
            finish();
        }
    }

    private static void check(boolean valid, String message) {
        if (!valid)
            throw new AssertionError(message);
    }

    private static JSONObject call(ActivityResults service, JSONObject request)
        throws Exception {
        JSONObject reply = new JSONObject(service.call(request.toString()));
        check(reply.getBoolean("ok"), request + " -> " + reply);
        return reply;
    }

    private static JSONObject launch(ActivityResults service, JSONObject intent)
        throws Exception {
        JSONObject started =
            call(service, new JSONObject().put("op", "launch").put("intent", intent));
        JSONObject poll =
            new JSONObject().put("op", "poll").put("id", started.getInt("id"));
        long deadline = SystemClock.elapsedRealtime() + 5000;
        do {
            JSONObject result = call(service, poll);
            if (!result.optBoolean("pending")) {
                check(!new JSONObject(service.call(poll.toString())).getBoolean("ok"),
                    "result replay");
                return result;
            }
            SystemClock.sleep(20);
        } while (SystemClock.elapsedRealtime() < deadline);
        throw new AssertionError("result timeout");
    }

    @SuppressWarnings("deprecation")
    private void verify(ActivityResults service) throws Exception {
        Uri initial = DocumentsContract.buildDocumentUri(
            "com.android.externalstorage.documents", "primary:Download");
        Intent open = service.intent(new JSONObject()
                .put("action", Intent.ACTION_OPEN_DOCUMENT)
                .put("mimeTypes",
                    new JSONArray().put("text/csv").put("application/octet-stream"))
                .put("initialUri", initial.toString()));
        check("*/*".equals(open.getType())
                && open.getStringArrayExtra(Intent.EXTRA_MIME_TYPES).length == 2
                && initial.equals(
                    open.getParcelableExtra(DocumentsContract.EXTRA_INITIAL_URI)),
            "open document");
        Intent save = service.intent(new JSONObject()
                .put("action", Intent.ACTION_CREATE_DOCUMENT)
                .put("mimeType", "application/octet-stream")
                .put("title", "Sleep.sleep"));
        check("application/octet-stream".equals(save.getType())
                && "Sleep.sleep".equals(save.getStringExtra(Intent.EXTRA_TITLE)),
            "save document");
        Intent tree = service.intent(new JSONObject()
                .put("action", Intent.ACTION_OPEN_DOCUMENT_TREE)
                .put("flags",
                    Intent.FLAG_GRANT_READ_URI_PERMISSION
                        | Intent.FLAG_GRANT_PERSISTABLE_URI_PERMISSION)
                .put("initialUri", initial.toString()));
        check(tree.getFlags()
                == (Intent.FLAG_GRANT_READ_URI_PERMISSION
                    | Intent.FLAG_GRANT_PERSISTABLE_URI_PERMISSION),
            "tree grant flags");
        check(initial.equals(
                  tree.getParcelableExtra(DocumentsContract.EXTRA_INITIAL_URI)),
            "tree URI");
        Uri tone = RingtoneManager.getDefaultUri(RingtoneManager.TYPE_ALARM);
        check(tone.toString().equals(call(service,
                  new JSONObject()
                      .put("op", "defaultTone")
                      .put("type", RingtoneManager.TYPE_ALARM))
                      .getString("value")),
            "system alarm URI");
        check(
            call(service,
                new JSONObject().put("op", "isDefaultTone").put("uri", tone.toString()))
                .getBoolean("value"),
            "default alarm recognition");
        Intent picker = service.intent(new JSONObject()
                .put("action", RingtoneManager.ACTION_RINGTONE_PICKER)
                .put("extras",
                    new JSONObject().put(RingtoneManager.EXTRA_RINGTONE_EXISTING_URI,
                        new JSONObject()
                            .put("type", "uri")
                            .put("value", tone.toString()))));
        check(tone.equals(picker.getParcelableExtra(
                  RingtoneManager.EXTRA_RINGTONE_EXISTING_URI)),
            "existing tone");
        String picked = RingtoneManager.EXTRA_RINGTONE_PICKED_URI;
        JSONObject result = new JSONObject(ActivityResults.result(
            Activity.RESULT_OK, new Intent().putExtra(picked, tone), true));
        check(tone.toString().equals(result.getJSONObject("data")
                      .getJSONObject("extras")
                      .getJSONObject(picked)
                      .getString("value")),
            "selected tone");
        JSONObject intent = new JSONObject().put("component",
            new JSONObject()
                .put("packageName", getTargetContext().getPackageName())
                .put("className", ReturnActivity.class.getName()));
        JSONObject cancelled = launch(service, intent);
        check(cancelled.getInt("resultCode") == Activity.RESULT_CANCELED
                && cancelled.isNull("data"),
            "cancelled picker");
        JSONObject ok = launch(service, intent.put("data", tone.toString()));
        check(ok.getInt("resultCode") == Activity.RESULT_OK
                && tone.toString().equals(ok.getJSONObject("data").getString("data")),
            "returned URI");
        check((ok.getJSONObject("data").getInt("flags")
                  & Intent.FLAG_GRANT_READ_URI_PERMISSION)
                != 0,
            "result flags");
        service.close();
        check(!new JSONObject(service.call(new JSONObject()
                                      .put("op", "launch")
                                      .put("intent", intent)
                                      .toString()))
                  .getBoolean("ok"),
            "closed service");
    }

    private AccessibilityNodeInfo okButton() {
        long deadline = SystemClock.elapsedRealtime() + 5000;
        do {
            AccessibilityNodeInfo root = getUiAutomation().getRootInActiveWindow();
            if (root != null) {
                List<AccessibilityNodeInfo> found =
                    root.findAccessibilityNodeInfosByViewId("android:id/button1");
                if (!found.isEmpty())
                    return found.get(0);
            }
            SystemClock.sleep(50);
        } while (SystemClock.elapsedRealtime() < deadline);
        throw new AssertionError("no picker dialog");
    }

    /** Opens the system dialog, accepts or leaves it, and returns the reply. */
    private JSONObject picked(
        ActivityResults service, JSONObject request, boolean accept) throws Exception {
        int id = call(service, request).getInt("id");
        JSONObject poll = new JSONObject().put("op", "poll").put("id", id);
        AccessibilityNodeInfo button = okButton();
        check(call(service, poll).getBoolean("pending"), "open dialog pending");
        if (accept)
            check(button.performAction(AccessibilityNodeInfo.ACTION_CLICK), "press OK");
        else
            sendKeyDownUpSync(KeyEvent.KEYCODE_BACK);
        long deadline = SystemClock.elapsedRealtime() + 5000;
        do {
            JSONObject reply = call(service, poll);
            if (!reply.optBoolean("pending")) {
                waitForIdleSync();
                return reply;
            }
            SystemClock.sleep(20);
        } while (SystemClock.elapsedRealtime() < deadline);
        throw new AssertionError("dialog timeout");
    }

    private void verifyDialogs(ActivityResults service) throws Exception {
        JSONObject time = new JSONObject()
                              .put("op", "pickTime")
                              .put("hour", 22)
                              .put("minute", 45)
                              .put("is24", true);
        JSONObject date = new JSONObject()
                              .put("op", "pickDate")
                              .put("year", 2026)
                              .put("month", 11)
                              .put("day", 27);
        check("[22,45]".equals(picked(service, time, true).get("values").toString()),
            "picked time");
        check("[2026,11,27]".equals(
                  picked(service, date, true).get("values").toString()),
            "picked date");
        check(picked(service, time, false).isNull("values"), "left time dialog");
        int id = call(service, date).getInt("id");
        okButton();
        call(service, new JSONObject().put("op", "cancel").put("id", id));
        waitForIdleSync();
        check(!new JSONObject(service.call(time.put("hour", "22").toString()))
                  .getBoolean("ok"),
            "invalid hour");
    }

    private static void unavailable(ActivityResults service) throws Exception {
        for (String op :
            new String[] {"currentIntent", "newIntents", "finish", "darkSystemBars"}) {
            JSONObject reply = new JSONObject(service.call(new JSONObject()
                    .put("op", op)
                    .put("statusBarStyle", 0)
                    .put("navigationBarStyle", -1)
                    .toString()));
            check(!reply.getBoolean("ok")
                    && "IllegalStateException".equals(reply.getString("error")),
                op + " unavailable: " + reply);
        }
    }

    private static void extra(JSONObject extras, String key, String type, Object value)
        throws Exception {
        JSONObject entry = extras.getJSONObject(key);
        check(type.equals(entry.getString("type")) && value.equals(entry.get("value")),
            key + " extra: " + entry);
    }

    @SuppressWarnings("deprecation")
    private void verifyBars(ActivityResults service, Activity home) throws Exception {
        JSONObject request = new JSONObject()
                                 .put("op", "darkSystemBars")
                                 .put("statusBarStyle", 0)
                                 .put("navigationBarStyle", 0xff11182d);
        call(service, request);
        for (Object color :
            new Object[] {"1", 1.5, 4294967296L, true, JSONObject.NULL}) {
            JSONObject reply = new JSONObject(
                service.call(request.put("navigationBarStyle", color).toString()));
            check(!reply.getBoolean("ok")
                    && "IllegalArgumentException".equals(reply.getString("error")),
                "invalid bar color");
        }
        waitForIdleSync();
        runOnMainSync(() -> {
            Window window = home.getWindow();
            if (android.os.Build.VERSION.SDK_INT < 35) {
                check(window.getStatusBarColor() == 0
                        && window.getNavigationBarColor() == 0xff11182d,
                    "dark bar colors");
            }
            if (android.os.Build.VERSION.SDK_INT < 30) {
                int flags = window.getDecorView().getSystemUiVisibility();
                int layout = View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN
                    | View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION
                    | View.SYSTEM_UI_FLAG_LAYOUT_STABLE;
                check((flags & layout) == layout
                        && (flags
                               & (View.SYSTEM_UI_FLAG_LIGHT_STATUS_BAR
                                   | View.SYSTEM_UI_FLAG_LIGHT_NAVIGATION_BAR))
                            == 0,
                    "edge layout and light icons");
            }
        });
    }

    private void verifyCurrent(Activity home) throws Exception {
        AtomicReference<Activity> window = new AtomicReference<>();
        ActivityResults service = new ActivityResults(getTargetContext(), window);
        unavailable(service);
        window.set(home);
        ActivityResults closed = new ActivityResults(getTargetContext(), window);
        closed.close();
        unavailable(closed);
        verifyBars(service, home);
        JSONObject request = new JSONObject().put("op", "currentIntent");
        JSONObject started = call(service, request);
        check((float) started.getDouble("fontScale")
                == home.getResources().getConfiguration().fontScale,
            "font scale: " + started);
        check(started.isNull("saved"), "a new activity has no state: " + started);
        call(service, new JSONObject().put("op", "saveState").put("state", "[1]"));
        check("[1]".equals(call(service, request).getString("saved")), "kept state");
        check(!new JSONObject(service.call("{\"op\":\"saveState\",\"state\":1}"))
                  .getBoolean("ok"),
            "state must be text");
        JSONObject intent = started.getJSONObject("intent");
        JSONObject component = intent.getJSONObject("component");
        check("test.ALARM".equals(intent.getString("action"))
                && Home.class.getName().equals(component.getString("className"))
                && getTargetContext().getPackageName().equals(
                    component.getString("packageName")),
            "launch identity");
        JSONObject extras = intent.getJSONObject("extras");
        extra(extras, "alarm", "long", "9223372036854775807");
        extra(extras, "count", "int", "-2");
        extra(extras, "enabled", "boolean", false);
        extra(extras, "label", "string", "007");
        extra(extras, "tone", "uri", "content://test/tone");
        check("{\"type\":\"intList\",\"value\":[2,7]}".equals(
                  extras.getJSONObject("days").toString()),
            "integer list: " + extras);
        check("parcel".equals(extras.getJSONObject("rate").getString("type"))
                && "java.lang.Double".equals(
                    extras.getJSONObject("rate").getString("className")),
            "unread type: " + extras);
        int awake = WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON;
        JSONObject flags = new JSONObject().put("op", "windowFlags");
        call(service, flags.put("add", awake).put("clear", 0));
        check((home.getWindow().getAttributes().flags & awake) != 0, "window flag set");
        call(service, flags.put("add", 0).put("clear", awake));
        check((home.getWindow().getAttributes().flags & awake) == 0,
            "window flag cleared");
        JSONObject arrivals = new JSONObject().put("op", "newIntents");
        check(call(service, arrivals).getJSONArray("intents").length() == 0,
            "no new intents");
        runOnMainSync(() -> {
            callActivityOnNewIntent(home, new Intent("first").putExtra("count", 7));
            callActivityOnNewIntent(home, new Intent("second"));
        });
        JSONArray arrived = call(service, arrivals).getJSONArray("intents");
        extra(arrived.getJSONObject(0).getJSONObject("extras"), "count", "int", "7");
        check(arrived.length() == 2
                && "first".equals(arrived.getJSONObject(0).getString("action"))
                && "second".equals(arrived.getJSONObject(1).getString("action"))
                && "test.ALARM".equals(home.getIntent().getAction())
                && call(service, arrivals).getJSONArray("intents").length() == 0,
            "new intents arrive once, in order");
        runOnMainSync(() -> home.setIntent(new Intent()));
        JSONObject empty = call(service, request).getJSONObject("intent");
        check(empty.get("action") == JSONObject.NULL
                && empty.get("component") == JSONObject.NULL
                && empty.getJSONObject("extras").length() == 0,
            "updated intent");
        Home owner = (Home) home;
        owner.finishingService = service;
        call(service, new JSONObject().put("op", "finish"));
        check(new JSONObject(owner.finalSnapshot).getBoolean("ok")
                && "[2]".equals(owner.programState()),
            "snapshot while finishing");
        check(home.isFinishing(), "finish current activity");
        unavailable(service);
        service.close();
    }

    @Override
    public void onStart() {
        Bundle report = new Bundle();
        Activity home = null;
        int code = Activity.RESULT_CANCELED;
        try {
            ContentAccessTest.verify(getTargetContext());
            home = startActivitySync(new Intent(getTargetContext(), Home.class)
                    .setAction("test.ALARM")
                    .putExtra("alarm", Long.MAX_VALUE)
                    .putExtra("count", -2)
                    .putExtra("enabled", false)
                    .putExtra("label", "007")
                    .putIntegerArrayListExtra("days",
                        new java.util.ArrayList<>(java.util.Arrays.asList(2, 7)))
                    .putExtra("rate", 1.5)
                    .putExtra("tone", Uri.parse("content://test/tone"))
                    .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK));
            verifyDialogs(
                new ActivityResults(getTargetContext(), new AtomicReference<>(home)));
            verify(
                new ActivityResults(getTargetContext(), new AtomicReference<>(home)));
            verifyCurrent(home);
            report.putString("stream", "PASS activity results");
            report.putString("bars", "PASS");
            code = Activity.RESULT_OK;
        } catch (Throwable failure) {
            report.putString("stream", android.util.Log.getStackTraceString(failure));
        } finally {
            if (home != null && !home.isFinishing())
                runOnMainSync(home::finish);
            finish(code, report);
        }
    }
}
