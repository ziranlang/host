package com.ziran.app;

import android.Manifest;
import android.app.Activity;
import android.app.Application;
import android.content.pm.PackageManager;
import android.graphics.SurfaceTexture;
import android.hardware.Camera;
import android.nfc.NfcAdapter;
import android.os.Bundle;
import android.os.Handler;
import android.os.HandlerThread;
import android.view.TextureView;
import android.view.View;
import androidx.camera.core.CameraSelector;
import androidx.camera.core.CameraState;
import androidx.camera.core.ImageAnalysis;
import androidx.camera.core.Preview;
import androidx.camera.lifecycle.ProcessCameraProvider;
import androidx.camera.mlkit.vision.MlKitAnalyzer;
import androidx.camera.view.PreviewView;
import androidx.core.content.ContextCompat;
import androidx.lifecycle.Lifecycle;
import androidx.lifecycle.LifecycleOwner;
import androidx.lifecycle.LifecycleRegistry;
import com.google.common.util.concurrent.ListenableFuture;
import com.google.mlkit.vision.face.Face;
import com.google.mlkit.vision.face.FaceDetection;
import com.google.mlkit.vision.face.FaceDetector;
import com.google.mlkit.vision.face.FaceDetectorOptions;
import java.util.Arrays;
import java.util.Collections;
import java.util.IdentityHashMap;
import java.util.List;
import java.util.concurrent.Executor;
import java.util.concurrent.LinkedBlockingQueue;
import java.util.concurrent.ThreadPoolExecutor;
import java.util.concurrent.TimeUnit;
import org.json.JSONArray;
import org.json.JSONObject;

/**
 * Camera views belong to the window. All public view operations run on the main
 * thread.
 */
@SuppressWarnings("deprecation")
public final class CameraService {
    private static final IdentityHashMap<View, Session> sessions =
        new IdentityHashMap<>();

    private CameraService() {
    }

    public static View create(Activity activity, int mode, long token) {
        if (mode < 1 || mode > 3)
            throw new IllegalArgumentException("Camera mode");
        Session session = mode == 3 ? new Front(activity, token)
                                    : new Rear(activity, token, mode == 2);
        sessions.put(session.view, session);
        activity.getApplication().registerActivityLifecycleCallbacks(session);
        session.resume();
        return session.view;
    }

    public static void release(View view) {
        Session session = sessions.remove(view);
        if (session == null)
            return;
        session.activity.getApplication().unregisterActivityLifecycleCallbacks(session);
        session.pause();
        session.dispose();
    }

    // A successful analysis can unbind while its composition is still visible.
    static void unbind(long token) {
        for (Session session : sessions.values()) {
            if (session.token == token && session instanceof Front) {
                release(session.view);
                return;
            }
        }
    }

    public static int nfcStatus(Activity activity) {
        NfcAdapter adapter = NfcAdapter.getDefaultAdapter(activity);
        return adapter == null ? 0 : adapter.isEnabled() ? 2 : 1;
    }

    public static void nfc(Activity activity, long token) {
        NfcAdapter adapter = NfcAdapter.getDefaultAdapter(activity);
        if (adapter == null)
            throw new UnsupportedOperationException("NFC unavailable");
        if (token == 0) {
            adapter.disableReaderMode(activity);
            return;
        }
        adapter.enableReaderMode(activity,
            tag
            -> {
                byte[] id = tag.getId();
                if (id == null || id.length == 0) {
                    CameraBridge.result(token, 5, null, 0, -1);
                    return;
                }
                StringBuilder hex = new StringBuilder(id.length * 2);
                for (byte b : id) {
                    hex.append(Character.forDigit((b >> 4) & 15, 16));
                    hex.append(Character.forDigit(b & 15, 16));
                }
                CameraBridge.result(token, 1, hex.toString(), 0, -1);
            },
            NfcAdapter.FLAG_READER_NFC_A | NfcAdapter.FLAG_READER_NFC_B
                | NfcAdapter.FLAG_READER_NFC_F | NfcAdapter.FLAG_READER_NFC_V
                | NfcAdapter.FLAG_READER_SKIP_NDEF_CHECK,
            null);
    }

    private abstract static class Session
        implements Application.ActivityLifecycleCallbacks {
        final Activity activity;
        final long token;
        final View view;
        volatile boolean active;
        volatile int generation;

        Session(Activity activity, long token, View view) {
            this.activity = activity;
            this.token = token;
            this.view = view;
        }

        final void resume() {
            if (active)
                return;
            if (activity.checkSelfPermission(Manifest.permission.CAMERA)
                != PackageManager.PERMISSION_GRANTED) {
                CameraBridge.result(token, 2, "SecurityException", 0, -1);
                return;
            }
            active = true;
            start();
        }

        final void pause() {
            if (!active)
                return;
            active = false;
            generation++;
            stop();
        }

        abstract void start();
        abstract void stop();
        abstract void dispose();

        public void onActivityCreated(Activity a, Bundle b) {
        }
        public void onActivityStarted(Activity a) {
        }
        public void onActivityResumed(Activity a) {
            if (a == activity)
                resume();
        }
        public void onActivityPaused(Activity a) {
            if (a == activity)
                pause();
        }
        public void onActivityStopped(Activity a) {
        }
        public void onActivitySaveInstanceState(Activity a, Bundle b) {
        }
        public void onActivityDestroyed(Activity a) {
            if (a == activity)
                release(view);
        }
    }

    private static final class Rear
        extends Session implements TextureView.SurfaceTextureListener {
        static final String[] formats = {
            "EAN_13", "EAN_8", "UPC_A", "UPC_E", "CODE_128", "CODE_39"};
        final HandlerThread thread = new HandlerThread("ZX camera preview");
        final Handler worker;
        final boolean barcode;
        final TextureView texture;
        Camera camera; // worker looper only

        Rear(Activity a, long token, boolean barcode) {
            super(a, token, new TextureView(a));
            this.barcode = barcode;
            texture = (TextureView) view;
            texture.setSurfaceTextureListener(this);
            thread.start();
            worker = new Handler(thread.getLooper());
        }

        void start() {
            if (texture.isAvailable())
                open(texture.getSurfaceTexture());
        }

        void stop() {
            worker.post(this::closeCamera);
        }
        void dispose() {
            texture.setSurfaceTextureListener(null);
            thread.quitSafely();
        }

        public void onSurfaceTextureAvailable(SurfaceTexture surface, int w, int h) {
            if (active)
                open(surface);
        }
        public void onSurfaceTextureSizeChanged(SurfaceTexture surface, int w, int h) {
        }
        public void onSurfaceTextureUpdated(SurfaceTexture surface) {
        }
        public boolean onSurfaceTextureDestroyed(SurfaceTexture surface) {
            generation++;
            worker.post(() -> {
                closeCamera();
                surface.release();
            });
            return false;
        }

        void closeCamera() {
            Camera old = camera;
            camera = null;
            if (old != null) {
                try {
                    old.setPreviewCallback(null);
                } finally {
                    old.release();
                }
            }
        }

        void open(SurfaceTexture surface) {
            int epoch = ++generation;
            int rotation =
                activity.getWindowManager().getDefaultDisplay().getRotation();
            worker.post(() -> {
                if (!active || epoch != generation)
                    return;
                try {
                    closeCamera();
                    Camera.CameraInfo info = new Camera.CameraInfo();
                    int index = -1;
                    JSONArray inventory = new JSONArray();
                    int count = Camera.getNumberOfCameras();
                    for (int i = 0; i < count; i++) {
                        Camera.getCameraInfo(i, info);
                        inventory.put(new JSONObject()
                                .put("facing", info.facing)
                                .put("orientation", info.orientation));
                        if (index == -1
                            && info.facing == Camera.CameraInfo.CAMERA_FACING_BACK)
                            index = i;
                    }
                    if (index < 0)
                        throw new IllegalStateException("No rear camera");
                    Camera.getCameraInfo(index, info);
                    camera = Camera.open(index);
                    Camera.Parameters params = camera.getParameters();
                    Camera.Size best = null;
                    JSONArray sizes = new JSONArray();
                    for (Camera.Size size : params.getSupportedPreviewSizes()) {
                        sizes.put(new JSONObject()
                                .put("width", size.width)
                                .put("height", size.height));
                        if (best == null
                            || Math.abs(size.width - 1280)
                                < Math.abs(best.width - 1280))
                            best = size;
                    }
                    int width = best.width, height = best.height;
                    params.setPreviewSize(width, height);
                    List<String> modes = params.getSupportedFocusModes();
                    if (modes.contains(Camera.Parameters.FOCUS_MODE_CONTINUOUS_PICTURE))
                        params.setFocusMode(
                            Camera.Parameters.FOCUS_MODE_CONTINUOUS_PICTURE);
                    camera.setParameters(params);
                    camera.setDisplayOrientation(
                        (info.orientation - rotation * 90 + 360) % 360);
                    camera.setPreviewTexture(surface);
                    camera.setErrorCallback((error, source) -> failed(epoch));
                    camera.startPreview();
                    if (!active || epoch != generation) {
                        closeCamera();
                        return;
                    }
                    String metadata = new JSONObject()
                                          .put("index", index)
                                          .put("rotation", rotation)
                                          .put("inventory", inventory)
                                          .put("sizes", sizes)
                                          .put("orientation", info.orientation)
                                          .put("width", width)
                                          .put("height", height)
                                          .put("focusModes", new JSONArray(modes))
                                          .toString();
                    CameraBridge.result(token, 6, metadata, 0, -1);
                    camera.setOneShotPreviewCallback(new Camera.PreviewCallback() {
                        public void onPreviewFrame(byte[] data, Camera source) {
                            if (source != camera || epoch != generation || !active)
                                return;
                            try {
                                if (data != null && data.length >= width * height) {
                                    String[] decoded =
                                        decode(Arrays.copyOf(data, width * height),
                                            width, height, barcode);
                                    if (decoded != null && !decoded[0].isEmpty()
                                        && epoch == generation && active)
                                        CameraBridge.result(token, 1,
                                            barcode ? decoded[1] + ":" + decoded[0]
                                                    : decoded[0],
                                            width, height);
                                }
                                if (epoch == generation && active)
                                    source.setOneShotPreviewCallback(this);
                            } catch (RuntimeException failure) {
                                failed(epoch);
                            }
                        }
                    });
                } catch (Exception failure) {
                    failed(epoch);
                }
            });
        }

        void failed(int epoch) {
            if (epoch != generation || !active)
                return;
            closeCamera();
            CameraBridge.result(token, 2, null, 0, -1);
        }
    }

    static String[] decode(byte[] y, int width, int height, boolean barcode) {
        if (!barcode)
            return ZxBarcode.decodeQr(y, width, height);
        String[] result = ZxBarcode.decodeOneD(y, width, height, Rear.formats);
        if (result != null)
            return result;
        byte[] columns = new byte[y.length];
        for (int x = 0; x < width; x++) {
            for (int row = 0; row < height; row++)
                columns[x * height + row] = y[row * width + x];
        }
        return ZxBarcode.decodeOneD(columns, height, width, Rear.formats);
    }

    private static final class Front extends Session implements LifecycleOwner {
        final LifecycleRegistry lifecycle = new LifecycleRegistry(this);
        // In-flight ML Kit tasks can still submit their completion after unbind.
        // Let the thread expire when idle so the completion can close its ImageProxy.
        final Executor worker = new ThreadPoolExecutor(
            0, 1, 1, TimeUnit.SECONDS, new LinkedBlockingQueue<>());
        final Executor main;
        ProcessCameraProvider provider;
        Preview preview;
        ImageAnalysis analysis;
        FaceDetector detector;
        androidx.lifecycle.LiveData<CameraState> states;

        Front(Activity a, long token) {
            super(a, token, new PreviewView(a));
            main = ContextCompat.getMainExecutor(a);
            ((PreviewView) view)
                .setImplementationMode(PreviewView.ImplementationMode.COMPATIBLE);
            lifecycle.setCurrentState(Lifecycle.State.CREATED);
        }

        public Lifecycle getLifecycle() {
            return lifecycle;
        }

        void start() {
            lifecycle.setCurrentState(Lifecycle.State.RESUMED);
            int epoch = generation;
            try {
                ListenableFuture<ProcessCameraProvider> future =
                    ProcessCameraProvider.getInstance(activity);
                future.addListener(() -> {
                    if (!active || epoch != generation)
                        return;
                    try {
                        bind(future.get(), epoch);
                    } catch (Exception failure) {
                        failed(epoch, 2);
                    }
                }, main);
            } catch (RuntimeException failure) {
                failed(epoch, 2);
            }
        }

        void bind(ProcessCameraProvider cameras, int epoch) {
            provider = cameras;
            preview = new Preview.Builder().build();
            preview.setSurfaceProvider(((PreviewView) view).getSurfaceProvider());
            analysis =
                new ImageAnalysis.Builder()
                    .setBackpressureStrategy(ImageAnalysis.STRATEGY_KEEP_ONLY_LATEST)
                    .build();
            FaceDetector faces = FaceDetection.getClient(
                new FaceDetectorOptions.Builder()
                    .setLandmarkMode(FaceDetectorOptions.LANDMARK_MODE_ALL)
                    .setClassificationMode(FaceDetectorOptions.CLASSIFICATION_MODE_ALL)
                    .build());
            detector = faces;
            analysis.setAnalyzer(worker,
                new MlKitAnalyzer(Collections.singletonList(faces),
                    ImageAnalysis.COORDINATE_SYSTEM_ORIGINAL, worker, result -> {
                        if (!active || epoch != generation)
                            return;
                        List<Face> detected = result.getValue(faces);
                        if (detected == null) {
                            main.execute(() -> failed(epoch, 3));
                            return;
                        }
                        Float probability = detected.size() == 1
                            ? detected.get(0).getSmilingProbability()
                            : null;
                        CameraBridge.result(token, 4, null, detected.size(),
                            probability == null ? -1 : probability);
                    }));
            states = cameras
                         .bindToLifecycle(this, CameraSelector.DEFAULT_FRONT_CAMERA,
                             preview, analysis)
                         .getCameraInfo()
                         .getCameraState();
            states.observe(this, state -> {
                if (state.getError() != null)
                    failed(epoch, 2);
            });
        }

        void failed(int epoch, int kind) {
            if (!active || epoch != generation)
                return;
            pause();
            CameraBridge.result(token, kind, null, 0, -1);
        }

        void stop() {
            lifecycle.setCurrentState(Lifecycle.State.CREATED);
            if (states != null)
                states.removeObservers(this);
            if (analysis != null)
                analysis.clearAnalyzer();
            if (provider != null && preview != null && analysis != null)
                provider.unbind(preview, analysis);
            if (detector != null)
                detector.close();
            states = null;
            detector = null;
            provider = null;
            preview = null;
            analysis = null;
        }

        void dispose() {
            lifecycle.setCurrentState(Lifecycle.State.DESTROYED);
        }
    }
}
