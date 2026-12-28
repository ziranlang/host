package com.ziran.modules;

import android.bluetooth.BluetoothAdapter;
import android.bluetooth.BluetoothDevice;
import android.bluetooth.BluetoothGatt;
import android.bluetooth.BluetoothGattCallback;
import android.bluetooth.BluetoothGattCharacteristic;
import android.bluetooth.BluetoothGattDescriptor;
import android.bluetooth.BluetoothGattService;
import android.bluetooth.BluetoothManager;
import android.bluetooth.BluetoothProfile;
import android.content.Context;
import android.content.pm.PackageManager;
import android.os.Build;
import android.os.SystemClock;
import android.util.JsonReader;
import android.util.JsonToken;
import java.io.IOException;
import java.io.StringReader;
import java.util.ArrayDeque;
import java.util.HashMap;
import java.util.Iterator;
import java.util.Locale;
import java.util.Map;
import java.util.UUID;
import org.json.JSONException;
import org.json.JSONObject;

/** One instance per ZX runtime. Binder callbacks only enqueue immutable snapshots. */
@SuppressWarnings("deprecation")
// Android 26–32 uses mutable characteristic and descriptor values.
public final class Gatt {
    private final Context context;
    private final Map<Integer, Client> clients = new HashMap<>();
    private final ArrayDeque<JSONObject> events = new ArrayDeque<>();
    private int next = 1;
    private boolean disposed;
    private boolean overflow;

    public Gatt(Context context) {
        this.context = context.getApplicationContext();
    }

    private int allocate() {
        if (next <= 0) {
            throw new IllegalStateException();
        }
        return next++;
    }

    // Reject nested input before descending, including deeply nested tiny arrays.
    private static JSONObject parse(String input) throws IOException, JSONException {
        if (input == null || input.length() > 2048) {
            throw new IllegalArgumentException();
        }
        JSONObject fields = new JSONObject();
        try (JsonReader reader = new JsonReader(new StringReader(input))) {
            reader.beginObject();
            while (reader.hasNext()) {
                String key = reader.nextName();
                if (fields.has(key) || fields.length() >= 8) {
                    throw new IllegalArgumentException();
                }
                switch (reader.peek()) {
                    case STRING:
                        fields.put(key, reader.nextString());
                        break;
                    case NUMBER:
                        fields.put(key, Integer.parseInt(reader.nextString()));
                        break;
                    case BOOLEAN:
                        fields.put(key, reader.nextBoolean());
                        break;
                    default:
                        throw new IllegalArgumentException();
                }
            }
            reader.endObject();
            if (reader.peek() != JsonToken.END_DOCUMENT) {
                throw new IllegalArgumentException();
            }
        } catch (IllegalStateException malformed) {
            throw new IllegalArgumentException(malformed);
        }
        return fields;
    }

    private static UUID uuid(JSONObject request) throws JSONException {
        String text = (String) request.get("uuid");
        UUID id = UUID.fromString(text);
        if (!id.toString().equalsIgnoreCase(text)) {
            throw new IllegalArgumentException();
        }
        return id;
    }

    private static byte[] bytes(String hex) {
        if (hex.length() > 1024 || hex.length() % 2 != 0
            || !hex.matches("[0-9a-fA-F]*")) {
            throw new IllegalArgumentException();
        }
        byte[] value = new byte[hex.length() / 2];
        for (int i = 0; i < value.length; i++) {
            value[i] = (byte) Integer.parseInt(hex.substring(i * 2, i * 2 + 2), 16);
        }
        return value;
    }

    private static String hex(byte[] value) {
        StringBuilder text = new StringBuilder();
        if (value != null) {
            for (byte b : value) {
                text.append(Character.forDigit((b >> 4) & 15, 16));
                text.append(Character.forDigit(b & 15, 16));
            }
        }
        return text.toString();
    }

    public synchronized String call(String input) {
        try {
            if (disposed) {
                throw new IllegalStateException();
            }
            JSONObject request = parse(input);
            return dispatch((String) request.get("op"), request).toString();
        } catch (SecurityException denied) {
            return "{\"ok\":false,\"error\":\"SecurityException\"}";
        } catch (IOException | JSONException | ClassCastException
            | IllegalArgumentException bad) {
            return "{\"ok\":false,\"error\":\"IllegalArgumentException\"}";
        } catch (RuntimeException unavailable) {
            return "{\"ok\":false,\"error\":\"IllegalStateException\"}";
        }
    }

    private JSONObject dispatch(String op, JSONObject request) throws JSONException {
        JSONObject reply = new JSONObject().put("ok", true);
        if (op.equals("checkSelfPermission")) {
            String permission = (String) request.get("permission");
            return reply.put("result", context.checkSelfPermission(permission));
        }
        if (op.equals("checkBluetoothAddress")) {
            String address = (String) request.get("address");
            return reply.put("result", BluetoothAdapter.checkBluetoothAddress(address));
        }
        if (op.equals("elapsedRealtime")) {
            return reply.put("result", SystemClock.elapsedRealtime());
        }
        if (op.equals("poll")) {
            if (overflow) {
                overflow = false;
                return reply.put("ok", false).put("error", "QueueOverflowException");
            }
            return events.isEmpty() ? reply.put("event", "none") : events.remove();
        }
        if (op.equals("ready") || op.equals("connect") || op.equals("bondState")
            || op.equals("createBond")) {
            BluetoothManager manager = context.getSystemService(BluetoothManager.class);
            BluetoothAdapter adapter = manager == null ? null : manager.getAdapter();
            String permission = Build.VERSION.SDK_INT >= 31
                ? "android.permission.BLUETOOTH_CONNECT"
                : "android.permission.BLUETOOTH";
            boolean permitted = context.checkSelfPermission(permission)
                == PackageManager.PERMISSION_GRANTED;
            if (op.equals("ready")) {
                return reply.put("sdkInt", Build.VERSION.SDK_INT)
                    .put("available", adapter != null)
                    .put("permitted", permitted)
                    .put(
                        "enabled", permitted && adapter != null && adapter.isEnabled());
            }
            String address = ((String) request.get("address")).toUpperCase(Locale.ROOT);
            if (op.equals("bondState") || op.equals("createBond")) {
                if (!permitted) {
                    throw new SecurityException();
                }
                if (adapter == null) {
                    throw new IllegalStateException();
                }
                // An invalid address is an IllegalArgumentException here too.
                BluetoothDevice device = adapter.getRemoteDevice(address);
                return op.equals("bondState")
                    ? reply.put("result", device.getBondState())
                    : reply.put("result", device.createBond());
            }
            boolean auto = (Boolean) request.get("autoConnect");
            if (!BluetoothAdapter.checkBluetoothAddress(address)
                || (Integer) request.get("transport") != BluetoothDevice.TRANSPORT_LE) {
                throw new IllegalArgumentException();
            }
            if (!permitted) {
                throw new SecurityException();
            }
            if (adapter == null || !adapter.isEnabled() || clients.size() >= 8) {
                throw new IllegalStateException();
            }
            Client client = new Client();
            client.gatt = adapter.getRemoteDevice(address).connectGatt(
                context, auto, client, BluetoothDevice.TRANSPORT_LE);
            if (client.gatt == null) {
                throw new IllegalStateException();
            }
            clients.put(client.id, client);
            return reply.put("handle", client.id);
        }
        Client client = clients.get((Integer) request.get("handle"));
        if (client == null) {
            throw new IllegalArgumentException();
        }
        BluetoothGatt gatt = client.gatt;
        switch (op) {
            case "disconnect":
                gatt.disconnect();
                return reply.put("result", true);
            case "close":
                clients.remove(client.id);
                for (Iterator<JSONObject> it = events.iterator(); it.hasNext();) {
                    if (it.next().optInt("handle") == client.id) {
                        it.remove();
                    }
                }
                client.objects.clear();
                gatt.close();
                return reply.put("result", true);
            case "discoverServices":
                return reply.put("result", gatt.discoverServices());
            case "getService":
                return reply.put(
                    "handle", client.register(gatt.getService(uuid(request))));
            case "getCharacteristic":
                BluetoothGattService service =
                    (BluetoothGattService) client.object(request, "service");
                BluetoothGattCharacteristic target =
                    service.getCharacteristic(uuid(request));
                return reply.put("handle", client.register(target))
                    .put("properties", target == null ? 0 : target.getProperties());
            case "getDescriptor":
                return reply.put("handle",
                    client.register(
                        client.characteristic(request).getDescriptor(uuid(request))));
            case "setCharacteristicNotification":
                return reply.put("result",
                    gatt.setCharacteristicNotification(client.characteristic(request),
                        (Boolean) request.get("enable")));
            case "readCharacteristic":
                return reply.put(
                    "result", gatt.readCharacteristic(client.characteristic(request)));
            case "writeDescriptor":
                BluetoothGattDescriptor descriptor =
                    (BluetoothGattDescriptor) client.object(request, "descriptor");
                byte[] value = bytes((String) request.get("value"));
                int status;
                if (Build.VERSION.SDK_INT >= 33) {
                    status = gatt.writeDescriptor(descriptor, value);
                } else {
                    status =
                        descriptor.setValue(value) && gatt.writeDescriptor(descriptor)
                        ? 0
                        : -1;
                }
                return reply.put("result", status == 0).put("status", status);
            default:
                throw new IllegalArgumentException();
        }
    }

    public synchronized void close() {
        disposed = true;
        for (Client client : clients.values()) {
            try {
                client.gatt.close();
            } catch (RuntimeException ignored) {
                // Permission may have been revoked. Still release every other client.
            }
        }
        clients.clear();
        events.clear();
    }

    private final class Client extends BluetoothGattCallback {
        final int id = allocate();
        final Map<Integer, Object> objects = new HashMap<>();
        BluetoothGatt gatt;

        Object object(JSONObject request, String key) throws JSONException {
            Object object = objects.get((Integer) request.get(key));
            if (object == null) {
                throw new IllegalArgumentException();
            }
            return object;
        }

        BluetoothGattCharacteristic characteristic(JSONObject request)
            throws JSONException {
            return (BluetoothGattCharacteristic) object(request, "characteristic");
        }

        int lookup(Object object) {
            for (Map.Entry<Integer, Object> entry : objects.entrySet()) {
                if (entry.getValue() == object) {
                    return entry.getKey();
                }
            }
            return 0;
        }

        int register(Object object) {
            int handle = lookup(object);
            if (object != null && handle == 0) {
                if (objects.size() >= 256) {
                    throw new IllegalStateException();
                }
                handle = allocate();
                objects.put(handle, object);
            }
            return handle;
        }

        void post(BluetoothGatt source, String name, int status, int state,
            Object target, byte[] value) {
            synchronized (Gatt.this) {
                if (disposed || source != gatt || clients.get(id) != this) {
                    return;
                }
                int handle = lookup(target);
                if (target != null && handle == 0) {
                    return; // Stale object from a previous discovery.
                }
                if (state == BluetoothProfile.STATE_DISCONNECTED
                    || name.equals("servicesDiscovered")) {
                    objects.clear();
                }
                if (events.size() >= 256 || (value != null && value.length > 512)) {
                    overflow = true;
                    return;
                }
                try {
                    JSONObject event = new JSONObject()
                                           .put("ok", true)
                                           .put("event", name)
                                           .put("handle", id)
                                           .put("status", status);
                    if (state >= 0) {
                        event.put("newState", state);
                    } else if (target instanceof BluetoothGattDescriptor) {
                        event.put("descriptor", handle);
                    } else if (target instanceof BluetoothGattCharacteristic) {
                        event.put("characteristic", handle).put("value", hex(value));
                    }
                    events.add(event);
                } catch (JSONException impossible) {
                    throw new AssertionError(impossible);
                }
            }
        }

        @Override
        public void onConnectionStateChange(BluetoothGatt g, int status, int state) {
            post(g, "connectionStateChange", status, state, null, null);
        }

        @Override
        public void onServicesDiscovered(BluetoothGatt g, int status) {
            post(g, "servicesDiscovered", status, -1, null, null);
        }

        @Override
        public void onDescriptorWrite(
            BluetoothGatt g, BluetoothGattDescriptor d, int status) {
            post(g, "descriptorWrite", status, -1, d, null);
        }

        @Override
        public void onCharacteristicRead(
            BluetoothGatt g, BluetoothGattCharacteristic c, int status) {
            onCharacteristicRead(g, c, c.getValue(), status);
        }

        @Override
        public void onCharacteristicRead(
            BluetoothGatt g, BluetoothGattCharacteristic c, byte[] value, int status) {
            post(g, "characteristicRead", status, -1, c, value);
        }

        @Override
        public void onCharacteristicChanged(
            BluetoothGatt g, BluetoothGattCharacteristic c) {
            onCharacteristicChanged(g, c, c.getValue());
        }

        @Override
        public void onCharacteristicChanged(
            BluetoothGatt g, BluetoothGattCharacteristic c, byte[] value) {
            post(g, "characteristicChanged", 0, -1, c, value);
        }
    }
}
