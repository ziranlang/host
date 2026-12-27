package com.ziran.modules;

import android.content.ContentProvider;
import android.content.ContentValues;
import android.content.Context;
import android.database.Cursor;
import android.database.MatrixCursor;
import android.net.Uri;
import android.os.ParcelFileDescriptor;
import android.provider.DocumentsContract;
import android.provider.OpenableColumns;
import java.io.File;
import java.io.FileNotFoundException;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import org.json.JSONArray;
import org.json.JSONObject;

/** Exercise the device's ContentResolver with a private, file-backed test document. */
public final class ContentAccessTest extends ContentProvider {
    private static final String AUTHORITY = "com.ziran.activityresults.test.documents";
    private static final Uri DOCUMENT =
        Uri.parse("content://" + AUTHORITY + "/backup.sleep");
    private static File file(Context context) {
        return new File(context.getCacheDir(), "backup.sleep");
    }
    @Override
    public boolean onCreate() {
        return true;
    }
    @Override
    public String getType(Uri uri) {
        return "application/octet-stream";
    }
    @Override
    public ParcelFileDescriptor openFile(Uri uri, String mode)
        throws FileNotFoundException {
        if (!DOCUMENT.equals(uri))
            throw new FileNotFoundException();
        return ParcelFileDescriptor.open(
            file(getContext()), ParcelFileDescriptor.parseMode(mode));
    }
    @Override
    public Cursor query(
        Uri uri, String[] columns, String selection, String[] args, String order) {
        if (!DOCUMENT.equals(uri))
            throw new IllegalArgumentException();
        MatrixCursor rows = new MatrixCursor(columns);
        MatrixCursor.RowBuilder row = rows.newRow();
        for (String column : columns) {
            if (OpenableColumns.DISPLAY_NAME.equals(column))
                row.add(file(getContext()).getName());
            else if (OpenableColumns.SIZE.equals(column))
                row.add(file(getContext()).length());
            else
                throw new IllegalArgumentException();
        }
        return rows;
    }
    @Override
    public int delete(Uri uri, String where, String[] args) {
        throw new UnsupportedOperationException();
    }
    @Override
    public int update(Uri uri, ContentValues values, String where, String[] args) {
        throw new UnsupportedOperationException();
    }
    @Override
    public Uri insert(Uri uri, ContentValues values) {
        throw new UnsupportedOperationException();
    }

    private static void check(boolean ok, String message) {
        if (!ok)
            throw new AssertionError(message);
    }
    private static Object invoke(ContentAccess access, String op, Object... fields)
        throws Exception {
        JSONObject request = new JSONObject().put("op", op);
        for (int i = 0; i < fields.length; i += 2)
            request.put((String) fields[i], fields[i + 1]);
        JSONObject response = new JSONObject(access.call(request.toString()));
        check(response.getBoolean("ok"), op + " -> " + response);
        return response.get("value");
    }
    static void verify(Context context) throws Exception {
        ContentAccess access = new ContentAccess(context);
        File target = file(context);
        try {
            String uri = DOCUMENT.toString();
            String id = "primary:Download/Sleep";
            Uri tree = DocumentsContract.buildTreeDocumentUri(AUTHORITY, id);
            check(
                id.equals(invoke(access, "treeId", "uri", tree.toString())), "tree ID");
            check(
                DocumentsContract.buildDocumentUriUsingTree(tree, id).toString().equals(
                    invoke(access, "treeDocument", "uri", tree.toString(), "documentId",
                        id)),
                "encoded document ID");
            JSONArray grants = (JSONArray) invoke(access, "grants");
            check(grants.length()
                    == context.getContentResolver().getPersistedUriPermissions().size(),
                "grants");
            Object stream = invoke(access, "output", "uri", uri, "mode", "w");
            invoke(access, "writeBytes", "id", stream, "bytes",
                new JSONArray().put(0).put(-1).put(127).put(-128));
            invoke(access, "close", "id", stream);
            stream = invoke(access, "input", "uri", uri);
            check("[0,-1,127,-128]".equals(
                      invoke(access, "read", "id", stream, "length", 8192).toString()),
                "signed bytes");
            check(invoke(access, "read", "id", stream, "length", 1) == JSONObject.NULL,
                "EOF");
            invoke(access, "close", "id", stream);
            String body = "Sleep diary 1\nNoche · 月\r\n";
            Files.write(
                target.toPath(), (body + body).getBytes(StandardCharsets.UTF_8));
            stream = invoke(access, "output", "uri", uri, "mode", "wt");
            invoke(access, "writer", "id", stream);
            invoke(access, "write", "id", stream, "text", body);
            invoke(access, "close", "id", stream);
            check(body.equals(new String(
                      Files.readAllBytes(target.toPath()), StandardCharsets.UTF_8)),
                "truncated UTF-8");
            Object cursor = invoke(access, "query", "uri", uri, "columns",
                new JSONArray()
                    .put(OpenableColumns.DISPLAY_NAME)
                    .put(OpenableColumns.SIZE));
            check(Boolean.TRUE.equals(invoke(access, "first", "id", cursor)),
                "first row");
            check(target.getName().equals(
                      invoke(access, "string", "id", cursor, "column", 0)),
                "display name");
            check(Long.toString(target.length())
                      .equals(invoke(access, "long", "id", cursor, "column", 1)),
                "size");
            check(Boolean.FALSE.equals(invoke(access, "next", "id", cursor)),
                "end of cursor");
            invoke(access, "close", "id", cursor);
            stream = invoke(access, "input", "uri", uri);
            invoke(access, "reader", "id", stream);
            check("Sleep diary 1".equals(invoke(access, "line", "id", stream)),
                "header");
            check("Noche · 月".equals(invoke(access, "line", "id", stream)), "Unicode");
            check(invoke(access, "line", "id", stream) == JSONObject.NULL, "line EOF");
            invoke(access, "close", "id", stream);
            check(!new JSONObject(access.call(new JSONObject()
                                          .put("op", "line")
                                          .put("id", stream)
                                          .toString()))
                      .getBoolean("ok"),
                "closed stream");
            check(
                !new JSONObject(access.call("{\"op\":\"input\",\"uri\":\"file:///\"}"))
                    .getBoolean("ok"),
                "non-content URI");
        } finally {
            access.close();
            Files.deleteIfExists(target.toPath());
        }
    }
}
