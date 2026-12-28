package com.ziran.modules;

import android.app.Activity;
import android.app.Fragment;
import android.content.Context;
import android.content.Intent;
import android.os.Handler;
import android.os.Looper;
import androidx.activity.result.contract.ActivityResultContracts.RequestMultiplePermissions;
import androidx.health.connect.client.HealthConnectClient;
import androidx.health.connect.client.PermissionController;
import androidx.health.connect.client.changes.*;
import androidx.health.connect.client.records.HeartRateRecord;
import androidx.health.connect.client.records.Record;
import androidx.health.connect.client.records.SleepSessionRecord;
import androidx.health.connect.client.records.metadata.Metadata;
import androidx.health.connect.client.request.*;
import androidx.health.connect.client.response.*;
import androidx.health.connect.client.time.TimeRangeFilter;
import com.ziran.app.ResultHost;
import java.time.Instant;
import java.time.ZoneOffset;
import java.util.*;
import java.util.concurrent.*;
import java.util.concurrent.atomic.AtomicReference;
import kotlin.coroutines.EmptyCoroutineContext;
import kotlin.jvm.JvmClassMappingKt;
import kotlin.reflect.KClass;
import kotlinx.coroutines.BuildersKt;
import org.json.*;

/**
 * All suspending client calls run on an interruptible worker. Only the system
 * permission activity and its result registration belong to the main looper.
 */
public final class HealthConnect {
    private final Context context;
    private final AtomicReference<Activity> window;
    private final Handler main = new Handler(Looper.getMainLooper());
    private final ExecutorService worker = Executors.newSingleThreadExecutor();
    private final Map<Integer, Pending> jobs = new HashMap<>();
    private HealthConnectClient client;
    private int next;

    public HealthConnect(Context context, AtomicReference<Activity> window) {
        this.context = context;
        this.window = window;
    }

    /**
     * Android 14+ returns the AndroidX runtime-permissions pseudo intent.
     * Its extras must go through requestPermissions, never startActivityForResult.
     */
    @SuppressWarnings("deprecation")
    public static final class PermissionRequest extends Fragment {
        ResultHost.Result callback;

        @Override
        public void onRequestPermissionsResult(int code, String[] names, int[] grants) {
            if (callback != null) {
                callback.receive(Activity.RESULT_OK,
                    new Intent()
                        .putExtra(RequestMultiplePermissions.EXTRA_PERMISSIONS, names)
                        .putExtra(
                            RequestMultiplePermissions.EXTRA_PERMISSION_GRANT_RESULTS,
                            grants));
            }
            detach();
        }

        void detach() {
            callback = null;
            if (isAdded())
                getFragmentManager()
                    .beginTransaction()
                    .remove(this)
                    .commitAllowingStateLoss();
        }

        @Override
        public void onDestroy() {
            if (callback != null)
                callback.receive(Activity.RESULT_CANCELED, null);
            callback = null;
            super.onDestroy();
        }
    }

    private final class Pending {
        volatile String result;
        Future<?> task;
        ResultHost host;
        PermissionRequest fragment;
        int request;
        volatile boolean cancelled;

        void cancel() {
            cancelled = true;
            if (task != null)
                task.cancel(true); // interrupts runBlocking and cancels its Job
            else
                main.post(() -> {
                    if (host != null)
                        host.removeResult(request);
                    if (fragment != null)
                        fragment.detach();
                });
        }

        @SuppressWarnings("deprecation")
        void permissions(Set<String> input) {
            if (cancelled)
                return;
            try {
                Activity activity = window.get();
                if (!(activity instanceof ResultHost))
                    throw new IllegalStateException();
                var contract =
                    PermissionController.createRequestPermissionResultContract();
                var intent = contract.createIntent(activity, input);
                ResultHost.Result receive = (code, data) -> {
                    try {
                        result =
                            success(new JSONArray(contract.parseResult(code, data)));
                    } catch (Exception e) {
                        result = failure(e);
                    }
                };
                if (RequestMultiplePermissions.ACTION_REQUEST_PERMISSIONS.equals(
                        intent.getAction())) {
                    fragment = new PermissionRequest();
                    fragment.callback = receive;
                    activity.getFragmentManager()
                        .beginTransaction()
                        .add(fragment, null)
                        .commitNow();
                    fragment.requestPermissions(
                        intent.getStringArrayExtra(
                            RequestMultiplePermissions.EXTRA_PERMISSIONS),
                        1);
                } else {
                    host = (ResultHost) activity;
                    request = host.registerResult(receive);
                    activity.startActivityForResult(intent, request);
                }
            } catch (Exception e) {
                if (host != null)
                    host.removeResult(request);
                if (fragment != null)
                    fragment.detach();
                result = failure(e);
            }
        }
    }

    private static List<String> strings(JSONArray array) throws JSONException {
        List<String> values = new ArrayList<>();
        for (int i = 0; i < array.length(); i++)
            values.add(array.getString(i));
        return values;
    }

    private static KClass<? extends Record> type(String name) {
        switch (name) {
            case "HeartRateRecord":
                return JvmClassMappingKt.getKotlinClass(HeartRateRecord.class);
            case "SleepSessionRecord":
                return JvmClassMappingKt.getKotlinClass(SleepSessionRecord.class);
            default:
                throw new IllegalArgumentException();
        }
    }

    private static JSONObject interval(Instant start, Instant end)
        throws JSONException {
        return new JSONObject()
            .put("startTime", start.toEpochMilli())
            .put("endTime", end.toEpochMilli());
    }

    private static JSONObject encode(Record record) throws JSONException {
        Metadata meta = record.getMetadata();
        JSONObject metadata =
            new JSONObject()
                .put("id", meta.getId())
                .put("clientRecordId",
                    meta.getClientRecordId() == null ? JSONObject.NULL
                                                     : meta.getClientRecordId())
                .put("dataOrigin",
                    new JSONObject().put(
                        "packageName", meta.getDataOrigin().getPackageName()));
        JSONArray items = new JSONArray();
        if (record instanceof SleepSessionRecord) {
            SleepSessionRecord sleep = (SleepSessionRecord) record;
            for (var stage : sleep.getStages())
                items.put(interval(stage.getStartTime(), stage.getEndTime())
                        .put("stage", stage.getStage()));
            return interval(sleep.getStartTime(), sleep.getEndTime())
                .put("metadata", metadata)
                .put("stages", items);
        }
        HeartRateRecord heart = (HeartRateRecord) record;
        for (var sample : heart.getSamples())
            items.put(new JSONObject()
                    .put("time", sample.getTime().toEpochMilli())
                    .put("beatsPerMinute", sample.getBeatsPerMinute()));
        return interval(heart.getStartTime(), heart.getEndTime())
            .put("metadata", metadata)
            .put("samples", items);
    }

    private static TimeRangeFilter range(JSONObject r) throws JSONException {
        return TimeRangeFilter.between(Instant.ofEpochMilli(r.getLong("start")),
            Instant.ofEpochMilli(r.getLong("end")));
    }

    private static <T extends Record> JSONObject read(
        HealthConnectClient client, KClass<T> type, JSONObject r) throws Exception {
        var query = new ReadRecordsRequest<>(type,
            range(r.getJSONObject("timeRangeFilter")), Collections.emptySet(),
            r.optBoolean("ascendingOrder", true), r.optInt("pageSize", 1000),
            r.isNull("pageToken") ? null : r.getString("pageToken"));
        ReadRecordsResponse<T> page =
            BuildersKt.runBlocking(EmptyCoroutineContext.INSTANCE,
                (scope, co) -> client.readRecords(query, co));
        JSONArray records = new JSONArray();
        for (T record : page.getRecords())
            records.put(encode(record));
        return new JSONObject()
            .put("records", records)
            .put("pageToken",
                page.getPageToken() == null ? JSONObject.NULL : page.getPageToken());
    }

    private static Object execute(HealthConnectClient client, JSONObject r)
        throws Exception {
        var ctx = EmptyCoroutineContext.INSTANCE;
        switch (r.getString("method")) {
            case "getGrantedPermissions": {
                Set<String> permissions = BuildersKt.runBlocking(ctx,
                    (scope, co)
                        -> client.getPermissionController().getGrantedPermissions(co));
                return new JSONArray(permissions);
            }
            case "readRecords":
                return read(client, type(r.getString("recordType")), r);
            case "insertRecords": {
                List<Record> batch = new ArrayList<>();
                JSONArray records = r.getJSONArray("records");
                for (int i = 0; i < records.length(); i++) {
                    JSONObject s = records.getJSONObject(i);
                    batch.add(new SleepSessionRecord(
                        Instant.ofEpochMilli(s.getLong("startTime")),
                        offset(s, "startZoneOffset"),
                        Instant.ofEpochMilli(s.getLong("endTime")),
                        offset(s, "endZoneOffset"),
                        Metadata.unknownRecordingMethod(
                            s.getJSONObject("metadata").getString("clientRecordId")),
                        null, null, Collections.emptyList()));
                }
                InsertRecordsResponse response = BuildersKt.runBlocking(
                    ctx, (scope, co) -> client.insertRecords(batch, co));
                return new JSONObject().put(
                    "recordIdsList", new JSONArray(response.getRecordIdsList()));
            }
            case "deleteRecords": {
                var kind = type(r.getString("recordType"));
                if (r.has("timeRangeFilter")) {
                    var filter = range(r.getJSONObject("timeRangeFilter"));
                    BuildersKt.runBlocking(
                        ctx, (scope, co) -> client.deleteRecords(kind, filter, co));
                } else {
                    var ids = strings(r.getJSONArray("recordIdsList"));
                    var clients = strings(r.getJSONArray("clientRecordIdsList"));
                    BuildersKt.runBlocking(ctx,
                        (scope, co) -> client.deleteRecords(kind, ids, clients, co));
                }
                return JSONObject.NULL;
            }
            case "getChangesToken": {
                Set<KClass<? extends Record>> types = new HashSet<>();
                for (String name : strings(r.getJSONArray("recordTypes")))
                    types.add(type(name));
                var query = new ChangesTokenRequest(types, Collections.emptySet());
                return BuildersKt.runBlocking(
                    ctx, (scope, co) -> client.getChangesToken(query, co));
            }
            case "getChanges": {
                String token = r.getString("token");
                ChangesResponse page = BuildersKt.runBlocking(
                    ctx, (scope, co) -> client.getChanges(token, co));
                JSONArray changes = new JSONArray();
                for (Change change : page.getChanges()) {
                    if (change instanceof UpsertionChange)
                        changes.put(new JSONObject().put(
                            "record", encode(((UpsertionChange) change).getRecord())));
                    else
                        changes.put(new JSONObject().put(
                            "recordId", ((DeletionChange) change).getRecordId()));
                }
                return new JSONObject()
                    .put("changes", changes)
                    .put("hasMore", page.hasMore())
                    .put("nextChangesToken", page.getNextChangesToken())
                    .put("changesTokenExpired", page.getChangesTokenExpired());
            }
            default:
                throw new IllegalArgumentException();
        }
    }

    private static ZoneOffset offset(JSONObject r, String key) throws JSONException {
        return r.isNull(key) ? null : ZoneOffset.ofTotalSeconds(r.getInt(key));
    }

    private static String failure(Exception e) {
        return "{\"error\":" + JSONObject.quote(e.getClass().getSimpleName()) + "}";
    }

    private static String success(Object value) throws JSONException {
        return new JSONObject().put("value", value).toString();
    }

    public synchronized String call(String wire) {
        try {
            JSONObject r = new JSONObject(wire);
            switch (r.getString("op")) {
                case "status":
                    return success(HealthConnectClient.getSdkStatus(context));
                case "settings":
                    return success(
                        HealthConnectClient.Companion.getHealthConnectSettingsAction());
                case "open":
                    client = HealthConnectClient.getOrCreate(context);
                    return success(true);
                case "launch": {
                    Pending job = new Pending();
                    if (r.has("permissions")) {
                        var input =
                            new LinkedHashSet<>(strings(r.getJSONArray("permissions")));
                        main.post(() -> job.permissions(input));
                    } else {
                        HealthConnectClient active = Objects.requireNonNull(client);
                        job.task = worker.submit(() -> {
                            try {
                                job.result = success(execute(active, r));
                            } catch (Exception e) {
                                job.result = failure(e);
                            }
                        });
                    }
                    jobs.put(++next, job);
                    return new JSONObject().put("id", next).toString();
                }
                case "poll": {
                    int id = r.getInt("id");
                    Pending job = jobs.get(id);
                    if (job == null)
                        throw new IllegalStateException();
                    String result = job.result;
                    if (result == null)
                        return "{\"pending\":true}";
                    jobs.remove(id);
                    return result;
                }
                case "cancel": {
                    Pending job = jobs.remove(r.getInt("id"));
                    if (job != null)
                        job.cancel();
                    return "{}";
                }
                default:
                    throw new IllegalArgumentException();
            }
        } catch (Exception e) {
            return failure(e);
        }
    }

    public synchronized void close() {
        for (Pending job : jobs.values())
            job.cancel();
        jobs.clear();
        worker.shutdownNow();
    }
}
