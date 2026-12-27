package com.ziran.gatt.test;

import android.app.Activity;
import android.app.Instrumentation;
import android.os.Bundle;
import com.ziran.modules.Gatt;
import org.json.JSONObject;

public final class GattTest extends Instrumentation {
    @Override
    public void onCreate(Bundle args) {
        super.onCreate(args);
        start();
    }

    private static void check(boolean ok, String detail) {
        if (!ok) {
            throw new AssertionError(detail);
        }
    }

    private static void reject(Gatt client, String request, String error)
        throws Exception {
        JSONObject reply = new JSONObject(client.call(request));
        check(!reply.getBoolean("ok") && error.equals(reply.getString("error")),
            reply.toString());
    }

    @Override
    public void onStart() {
        Bundle result = new Bundle();
        Gatt client = new Gatt(getTargetContext());
        try {
            JSONObject ready = new JSONObject(client.call("{\"op\":\"ready\"}"));
            check(ready.getBoolean("ok") && ready.getBoolean("available"),
                ready.toString());
            result.putString("adapter", ready.toString());
            check(ready.getInt("sdkInt") == android.os.Build.VERSION.SDK_INT, "sdk");
            for (String permission : new String[] {"android.permission.BLUETOOTH",
                     "android.permission.BLUETOOTH_CONNECT",
                     "android.permission.BLUETOOTH_SCAN",
                     "android.permission.ACCESS_FINE_LOCATION"}) {
                String request = new JSONObject()
                                     .put("op", "checkSelfPermission")
                                     .put("permission", permission)
                                     .toString();
                check(new JSONObject(client.call(request)).getInt("result")
                        == getTargetContext().checkSelfPermission(permission),
                    permission);
            }
            for (String address : new String[] {"00:11:22:33:AA:BB",
                     "00:11:22:33:aa:bb", "00:11:22:33:44", "invalid", ""}) {
                String request = new JSONObject()
                                     .put("op", "checkBluetoothAddress")
                                     .put("address", address)
                                     .toString();
                check(new JSONObject(client.call(request)).getBoolean("result")
                        == android.bluetooth.BluetoothAdapter.checkBluetoothAddress(
                            address),
                    "address validation");
            }
            long before = android.os.SystemClock.elapsedRealtime();
            long elapsed = new JSONObject(client.call("{\"op\":\"elapsedRealtime\"}"))
                               .getLong("result");
            check(elapsed >= before
                    && elapsed <= android.os.SystemClock.elapsedRealtime(),
                "clock");
            check(ready.has("enabled") && ready.has("permitted"), ready.toString());
            String invalid = "IllegalArgumentException";
            reject(client, "{\"op\":\"checkSelfPermission\"}", invalid);
            reject(client, "{\"op\":\"checkBluetoothAddress\",\"address\":1}", invalid);
            reject(client, null, invalid);
            reject(client, new String(new char[2049]), invalid);
            reject(client, "{}{}", invalid);
            reject(client, "{\"op\":\"poll\",\"nested\":[[]]}", invalid);
            reject(client,
                "{\"op\":\"connect\",\"address\":\"invalid\",\"autoConnect\":false,"
                    + "\"transport\":2}",
                invalid);
            for (String op :
                new String[] {"discoverServices", "close", "disconnect", "getService",
                    "getCharacteristic", "getDescriptor", "readCharacteristic",
                    "writeDescriptor", "setCharacteristicNotification"}) {
                reject(client,
                    new JSONObject().put("op", op).put("handle", 42).toString(),
                    invalid);
            }
            check("none".equals(new JSONObject(client.call("{\"op\":\"poll\"}"))
                          .getString("event")),
                "queue");
            client.close();
            reject(client, "{\"op\":\"ready\"}", "IllegalStateException");
            result.putString("stream", "PASS GATT readiness and rejection");
            finish(Activity.RESULT_OK, result);
        } catch (Throwable error) {
            result.putString("stream", error.toString());
            finish(Activity.RESULT_CANCELED, result);
        } finally {
            client.close();
        }
    }
}
