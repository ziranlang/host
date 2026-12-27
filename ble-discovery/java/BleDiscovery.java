package com.ziran.modules;

import android.bluetooth.BluetoothAdapter;
import android.bluetooth.BluetoothManager;
import android.content.Context;
import android.os.Handler;
import android.os.Looper;
import com.ziran.app.MainThread;
import com.ziran.app.ZxBleScan;
import java.util.ArrayDeque;
import java.util.UUID;
import java.util.concurrent.TimeUnit;
import org.json.JSONException;
import org.json.JSONObject;

/**
 * Each runtime owns an independent, bounded queue. Only the UI thread touches the
 * scanner.
 */
public final class BleDiscovery {
    private final Context app;
    private final ZxBleScan scanner;
    private final ArrayDeque<String> events = new ArrayDeque<>();
    private volatile boolean closed;
    private static final String INVALID = "{\"error\":\"IllegalArgumentException\"}";
    private static final String FAILED = "{\"error\":\"IllegalStateException\"}";

    public BleDiscovery(Context context) {
        app = context.getApplicationContext();
        scanner = new ZxBleScan(app);
    }

    private final ZxBleScan.Callback callback = new ZxBleScan.Callback() {
        public void onResult(String address, String advertised, String device) {
            try {
                String result =
                    new JSONObject()
                        .put("address", address)
                        .put("advertised",
                            advertised == null ? JSONObject.NULL : advertised)
                        .put("device", device == null ? JSONObject.NULL : device)
                        .toString();
                synchronized (events) {
                    if (closed)
                        return;
                    if (events.size() < 256) {
                        events.add(result);
                        return;
                    }
                }
                scanner.stop();
                onFailure(-4); // Host event queue overflow.
            } catch (JSONException invalid) {
                scanner.stop();
                onFailure(ZxBleScan.START_FAILED);
            }
        }
        public void onFailure(int code) {
            synchronized (events) {
                events.clear();
                if (!closed)
                    events.add("{\"failure\":" + code + "}");
            }
        }
    };

    private String dispatch(Runnable operation) throws InterruptedException {
        if (!MainThread.run(() -> {
                synchronized (events) {
                    events.clear();
                }
                if (!closed)
                    operation.run();
            }, 5, TimeUnit.SECONDS) || closed)
            return FAILED;
        return "{}";
    }

    public String call(String input) {
        if (closed)
            return FAILED;
        if (input == null || input.length() > 2048)
            return INVALID;
        try {
            if (input.equals("poll")) {
                synchronized (events) {
                    return events.isEmpty() ? "{}" : events.remove();
                }
            }
            if (input.equals("ready")) {
                BluetoothManager manager = app.getSystemService(BluetoothManager.class);
                BluetoothAdapter adapter =
                    manager == null ? null : manager.getAdapter();
                boolean available =
                    adapter != null && adapter.getBluetoothLeScanner() != null;
                return "{\"available\":" + available + "}";
            }
            if (input.equals("stop"))
                return dispatch(scanner::stop);
            if (!input.startsWith("start:"))
                return INVALID;
            String[] filters = input.substring(6).split(",", -1);
            UUID[] ids = new UUID[filters.length];
            for (int i = 0; i < filters.length; ++i) {
                ids[i] = UUID.fromString(filters[i]);
                if (!ids[i].toString().equalsIgnoreCase(filters[i]))
                    return INVALID;
            }
            return dispatch(() -> scanner.start(ids, callback));
        } catch (IllegalArgumentException invalid) {
            return INVALID;
        } catch (SecurityException denied) {
            return "{\"error\":\"SecurityException\"}";
        } catch (InterruptedException interrupted) {
            Thread.currentThread().interrupt();
            return FAILED;
        } catch (IllegalStateException unavailable) {
            return FAILED;
        }
    }

    public void close() {
        closed = true;
        synchronized (events) {
            events.clear();
        }
        if (Looper.myLooper() == Looper.getMainLooper())
            scanner.close();
        else
            new Handler(Looper.getMainLooper()).post(scanner::close);
    }
}
