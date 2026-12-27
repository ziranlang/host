package com.ziran.modules;

import android.content.ContentResolver;
import android.content.Context;
import android.content.UriPermission;
import android.database.Cursor;
import android.net.Uri;
import android.provider.DocumentsContract;
import java.io.BufferedInputStream;
import java.io.BufferedReader;
import java.io.BufferedWriter;
import java.io.Closeable;
import java.io.IOException;
import java.io.InputStream;
import java.io.InputStreamReader;
import java.io.OutputStream;
import java.io.OutputStreamWriter;
import java.nio.charset.StandardCharsets;
import java.util.HashMap;
import java.util.zip.ZipEntry;
import java.util.zip.ZipInputStream;
import org.json.JSONArray;
import org.json.JSONException;
import org.json.JSONObject;

/** Android owns URI grants and the streams and cursors opened with those grants. */
public final class ContentAccess {
    private final ContentResolver resolver;
    private final HashMap<Integer, Closeable> handles = new HashMap<>();
    private int next;
    private boolean closed;

    public ContentAccess(Context context) {
        resolver = context.getContentResolver();
    }

    private static String text(Object value) {
        if (!(value instanceof String))
            throw new IllegalArgumentException();
        return (String) value;
    }

    private static int integer(JSONObject request, String key) throws JSONException {
        Object value = request.get(key);
        if (!(value instanceof Integer))
            throw new IllegalArgumentException();
        return (Integer) value;
    }

    private static String[] strings(JSONObject message, String key)
        throws JSONException {
        if (message.isNull(key))
            return null;
        JSONArray values = message.getJSONArray(key);
        String[] result = new String[values.length()];
        for (int index = 0; index < result.length; index++)
            result[index] = text(values.get(index));
        return result;
    }

    private static Uri uri(JSONObject message) throws JSONException {
        Uri value = Uri.parse(text(message.get("uri")));
        if (!ContentResolver.SCHEME_CONTENT.equals(value.getScheme())
            || value.getAuthority() == null)
            throw new IllegalArgumentException();
        return value;
    }

    private Object open(Closeable resource) throws IOException {
        if (resource == null)
            return JSONObject.NULL;
        if (next == Integer.MAX_VALUE) {
            resource.close();
            throw new IllegalStateException();
        }
        handles.put(++next, resource);
        return next;
    }

    private Object operate(JSONObject request) throws JSONException, IOException {
        String op = text(request.get("op"));
        switch (op) {
            case "grants": {
                JSONArray entries = new JSONArray();
                for (UriPermission grant : resolver.getPersistedUriPermissions()) {
                    entries.put(new JSONObject()
                            .put("uri", grant.getUri().toString())
                            .put("isReadPermission", grant.isReadPermission())
                            .put("isWritePermission", grant.isWritePermission()));
                }
                return entries;
            }
            case "take":
                resolver.takePersistableUriPermission(
                    uri(request), integer(request, "flags"));
                return true;
            case "release":
                resolver.releasePersistableUriPermission(
                    uri(request), integer(request, "flags"));
                return true;
            case "treeId":
                return DocumentsContract.getTreeDocumentId(uri(request));
            case "treeDocument":
                return DocumentsContract
                    .buildDocumentUriUsingTree(
                        uri(request), text(request.get("documentId")))
                    .toString();
            case "create": {
                Uri document = DocumentsContract.createDocument(resolver, uri(request),
                    text(request.get("mimeType")), text(request.get("name")));
                return document == null ? JSONObject.NULL : document.toString();
            }
            case "query":
                return open(resolver.query(uri(request), strings(request, "columns"),
                    request.isNull("selection") ? null : text(request.get("selection")),
                    strings(request, "args"),
                    request.isNull("order") ? null : text(request.get("order"))));
            case "input":
                return open(resolver.openInputStream(uri(request)));
            case "output":
                return open(
                    resolver.openOutputStream(uri(request), text(request.get("mode"))));
            default:
                break;
        }
        int id = integer(request, "id");
        Closeable item = handles.get(id);
        if (item == null)
            throw new IllegalStateException();
        if (op.equals("close")) {
            handles.remove(id);
            item.close();
            return true;
        }
        if (item instanceof Cursor) {
            Cursor rows = (Cursor) item;
            switch (op) {
                case "first":
                    return rows.moveToFirst();
                case "next":
                    return rows.moveToNext();
                case "int":
                    return rows.getInt(integer(request, "column"));
                case "long":
                    return Long.toString(rows.getLong(integer(request, "column")));
                case "string": {
                    String value = rows.getString(integer(request, "column"));
                    return value == null ? JSONObject.NULL : value;
                }
                default:
                    throw new IllegalArgumentException();
            }
        }
        if (item instanceof InputStream) {
            InputStream input = (InputStream) item;
            switch (op) {
                case "buffered":
                    if (!(input instanceof BufferedInputStream))
                        handles.put(id, new BufferedInputStream(input));
                    return true;
                case "mark":
                    input.mark(integer(request, "limit"));
                    return true;
                case "reset":
                    input.reset();
                    return true;
                case "readByte":
                    return input.read();
                case "zip":
                    handles.put(id, new ZipInputStream(input));
                    return true;
                case "nextEntry": {
                    if (!(input instanceof ZipInputStream))
                        throw new IllegalArgumentException();
                    ZipEntry entry = ((ZipInputStream) input).getNextEntry();
                    return entry == null ? JSONObject.NULL : entry.getName();
                }
                case "reader":
                    handles.put(id, new BufferedReader(
                        new InputStreamReader(input, StandardCharsets.UTF_8)));
                    return true;
                default:
                    break;
            }
        }
        if (op.equals("writer") && item instanceof OutputStream) {
            handles.put(id,
                new BufferedWriter(new OutputStreamWriter(
                    (OutputStream) item, StandardCharsets.UTF_8)));
            return true;
        }
        if (item instanceof BufferedReader && op.equals("characters")) {
            // Preserve individual UTF-16 units even across a surrogate pair boundary.
            char[] units = new char[2048];
            int count = ((BufferedReader) item).read(units);
            JSONArray data = new JSONArray();
            for (int i = 0; i < count; i++)
                data.put((int) units[i]);
            return data;
        }
        if (item instanceof BufferedReader && op.equals("line")) {
            String line = ((BufferedReader) item).readLine();
            return line == null ? JSONObject.NULL : line;
        }
        if (item instanceof BufferedWriter) {
            BufferedWriter writer = (BufferedWriter) item;
            if (op.equals("write"))
                writer.write(text(request.get("text")));
            else if (op.equals("flush"))
                writer.flush();
            else
                throw new IllegalArgumentException();
            return true;
        }
        if (item instanceof InputStream && op.equals("read")) {
            int length = integer(request, "length");
            if (length < 0 || length > 8192)
                throw new IllegalArgumentException();
            byte[] bytes = new byte[length];
            int count = length == 0 ? 0 : ((InputStream) item).read(bytes);
            if (count < 0)
                return JSONObject.NULL;
            JSONArray data = new JSONArray();
            for (int i = 0; i < count; i++)
                data.put((int) bytes[i]);
            return data;
        }
        if (item instanceof OutputStream && op.equals("writeBytes")) {
            JSONArray data = request.getJSONArray("bytes");
            if (data.length() > 8192)
                throw new IllegalArgumentException();
            byte[] bytes = new byte[data.length()];
            for (int i = 0; i < bytes.length; i++) {
                Object value = data.get(i);
                if (!(value instanceof Integer) || (int) value < -128
                    || (int) value > 255)
                    throw new IllegalArgumentException();
                bytes[i] = (byte) (int) value;
            }
            ((OutputStream) item).write(bytes);
            return true;
        }
        if (item instanceof OutputStream && op.equals("flush")) {
            ((OutputStream) item).flush();
            return true;
        }
        throw new IllegalArgumentException();
    }

    public synchronized String call(String request) {
        try {
            if (closed)
                throw new IllegalStateException();
            return new JSONObject()
                .put("ok", true)
                .put("value", operate(new JSONObject(request)))
                .toString();
        } catch (JSONException | RuntimeException | IOException failure) {
            return "{\"ok\":false,\"error\":\"" + failure.getClass().getSimpleName()
                + "\"}";
        }
    }

    public synchronized void close() {
        closed = true;
        for (Closeable resource : handles.values()) {
            try {
                resource.close();
            } catch (IOException | RuntimeException failure) {
                android.util.Log.w(
                    "ContentAccess", "Could not close document", failure);
            }
        }
        handles.clear();
    }
}
