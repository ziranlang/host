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
import java.io.FileOutputStream;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.util.zip.ZipEntry;
import java.util.zip.ZipOutputStream;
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
    private static void verifyZip(ContentAccess access, File target, String body)
        throws Exception {
        try (ZipOutputStream zip = new ZipOutputStream(new FileOutputStream(target))) {
            zip.putNextEntry(new ZipEntry("other.bin"));
            zip.write(new byte[8193]);
            zip.putNextEntry(new ZipEntry("sleep-export.csv"));
            zip.write(body.getBytes(StandardCharsets.UTF_8));
        }
        Object stream = invoke(access, "input", "uri", DOCUMENT.toString());
        invoke(access, "buffered", "id", stream);
        invoke(access, "mark", "id", stream, "limit", 4);
        for (int value : new int[] { 0x50, 0x4b, 3, 4 })
            check((int) invoke(access, "readByte", "id", stream) == value, "ZIP magic");
        invoke(access, "reset", "id", stream);
        invoke(access, "zip", "id", stream);
        check("other.bin".equals(invoke(access, "nextEntry", "id", stream)), "first entry");
        int total = 0;
        while (true) {
            Object block = invoke(access, "read", "id", stream, "length", 8192);
            if (block == JSONObject.NULL)
                break;
            int count = ((JSONArray) block).length();
            check(count > 0 && count <= 8192, "entry block size");
            total += count;
        }
        check(total == 8193, "skipped bytes");
        check("sleep-export.csv".equals(invoke(access, "nextEntry", "id", stream)),
            "CSV entry");
        invoke(access, "reader", "id", stream);
        check("Sleep diary 1".equals(invoke(access, "line", "id", stream)), "ZIP header");
        check("Noche · 月".equals(invoke(access, "line", "id", stream)), "ZIP Unicode");
        check(invoke(access, "line", "id", stream) == JSONObject.NULL, "entry EOF");
        invoke(access, "close", "id", stream);

        stream = invoke(access, "input", "uri", DOCUMENT.toString());
        invoke(access, "zip", "id", stream);
        invoke(access, "nextEntry", "id", stream);
        invoke(access, "nextEntry", "id", stream);
        check(invoke(access, "nextEntry", "id", stream) == JSONObject.NULL, "ZIP EOF");
        invoke(access, "close", "id", stream);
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
            invoke(access, "buffered", "id", stream);
            invoke(access, "mark", "id", stream, "limit", 4);
            check((int) invoke(access, "readByte", "id", stream) == 'S', "plain text");
            invoke(access, "reset", "id", stream);
            invoke(access, "reader", "id", stream);
            StringBuilder characters = new StringBuilder();
            while (true) {
                JSONArray units = (JSONArray) invoke(access, "characters", "id", stream);
                if (units.length() == 0)
                    break;
                for (int i = 0; i < units.length(); i++)
                    characters.append((char) units.getInt(i));
            }
            check(body.contentEquals(characters), "UTF-16 and CRLF");
            invoke(access, "close", "id", stream);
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
            verifyZip(access, target, body);
        } finally {
            access.close();
            Files.deleteIfExists(target.toPath());
        }
    }
}
