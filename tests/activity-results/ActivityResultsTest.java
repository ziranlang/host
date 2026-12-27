package com.ziran.modules;

import android.app.Activity;
import android.app.Instrumentation;
import android.content.Intent;
import android.media.RingtoneManager;
import android.net.Uri;
import android.os.Bundle;
import android.os.SystemClock;
import android.provider.DocumentsContract;
import com.ziran.app.ResultActivity;
import java.util.concurrent.atomic.AtomicReference;
import org.json.JSONArray;
import org.json.JSONObject;

public final class ActivityResultsTest extends Instrumentation {
    @Override
    public void onCreate(Bundle args) {
        super.onCreate(args);
        start();
    }

    public static final class Home extends ResultActivity {}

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
                .put("flags", Intent.FLAG_GRANT_READ_URI_PERMISSION
                        | Intent.FLAG_GRANT_PERSISTABLE_URI_PERMISSION)
                .put("initialUri", initial.toString()));
        check(tree.getFlags() == (Intent.FLAG_GRANT_READ_URI_PERMISSION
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

    @Override
    public void onStart() {
        Bundle report = new Bundle();
        Activity home = null;
        int code = Activity.RESULT_CANCELED;
        try {
            ContentAccessTest.verify(getTargetContext());
            home = startActivitySync(new Intent(getTargetContext(), Home.class)
                    .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK));
            verify(
                new ActivityResults(getTargetContext(), new AtomicReference<>(home)));
            report.putString("stream", "PASS activity results");
            code = Activity.RESULT_OK;
        } catch (Throwable failure) {
            report.putString("stream", android.util.Log.getStackTraceString(failure));
        } finally {
            if (home != null)
                runOnMainSync(home::finish);
            finish(code, report);
        }
    }
}
