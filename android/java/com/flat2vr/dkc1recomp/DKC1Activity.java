package com.flat2vr.dkc1recomp;

import android.content.Intent;
import android.content.pm.PackageInfo;
import android.content.res.AssetManager;
import android.database.Cursor;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.provider.OpenableColumns;
import android.util.Log;
import android.view.DisplayCutout;
import android.view.View;
import android.view.WindowInsets;
import android.view.WindowManager;

import org.libsdl.app.SDLActivity;

import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;

/**
 * SDL's activity running the SDL host (libmain.so, runner/sdl_host.c), plus
 * the few things the host asks Android for through runner/android:
 * the ROM picker, the display-cutout insets and the APK's bundled mods.
 */
public class DKC1Activity extends SDLActivity {
    private static final String TAG = "DKC1";
    private static final int PICK_ROM = 0xDC1;

    private final Object pickLock = new Object();
    private boolean pickDone;
    private String pickResult;
    private String pickDir;

    @Override
    protected String[] getLibraries() {
        // SDL2 is linked statically into libmain.so.
        return new String[] { "main" };
    }

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        extractBundledMods();
        super.onCreate(savedInstanceState);
        if (Build.VERSION.SDK_INT >= 28) {
            // Draw under the camera cutout; the touch controls keep clear of it.
            WindowManager.LayoutParams lp = getWindow().getAttributes();
            lp.layoutInDisplayCutoutMode =
                    WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_SHORT_EDGES;
            getWindow().setAttributes(lp);
        }
    }

    /**
     * Called from the SDL thread: opens the system document picker
     * (Storage Access Framework) and blocks until it closes. The picked
     * file is copied into dir; returns the copy's path, or null.
     */
    public String pickRom(String dir) {
        synchronized (pickLock) {
            pickDone = false;
            pickResult = null;
            pickDir = dir;
        }
        runOnUiThread(new Runnable() {
            @Override
            public void run() {
                Intent intent = new Intent(Intent.ACTION_OPEN_DOCUMENT);
                intent.addCategory(Intent.CATEGORY_OPENABLE);
                intent.setType("*/*");
                try {
                    startActivityForResult(intent, PICK_ROM);
                } catch (Exception e) {
                    Log.e(TAG, "no document picker", e);
                    finishPick(null);
                }
            }
        });
        synchronized (pickLock) {
            while (!pickDone) {
                try {
                    pickLock.wait();
                } catch (InterruptedException e) {
                    return null;
                }
            }
            return pickResult;
        }
    }

    private void finishPick(String path) {
        synchronized (pickLock) {
            pickResult = path;
            pickDone = true;
            pickLock.notifyAll();
        }
    }

    @Override
    protected void onActivityResult(int requestCode, int resultCode, Intent data) {
        if (requestCode == PICK_ROM) {
            final Uri uri = resultCode == RESULT_OK && data != null ? data.getData() : null;
            if (uri == null) {
                finishPick(null);
                return;
            }
            // Copy off the UI thread; the SDL thread is waiting anyway.
            new Thread(new Runnable() {
                @Override
                public void run() {
                    finishPick(copyIn(uri));
                }
            }).start();
            return;
        }
        super.onActivityResult(requestCode, resultCode, data);
    }

    private String copyIn(Uri uri) {
        String name = "rom.sfc";
        try (Cursor c = getContentResolver().query(uri,
                new String[] { OpenableColumns.DISPLAY_NAME }, null, null, null)) {
            if (c != null && c.moveToFirst() && !c.isNull(0)) name = c.getString(0);
        } catch (Exception e) {
            Log.w(TAG, "no display name", e);
        }
        name = name.replaceAll("[/\\\\:*?\"<>|\\x00-\\x1f]", "_");
        if (name.isEmpty() || name.startsWith(".")) name = "rom.sfc";
        String dir;
        synchronized (pickLock) {
            dir = pickDir;
        }
        File target = new File(dir == null || dir.isEmpty() ? getFilesDir().getPath() : dir, name);
        try (InputStream in = getContentResolver().openInputStream(uri);
             OutputStream out = new FileOutputStream(target)) {
            if (in == null) return null;
            byte[] buffer = new byte[1 << 16];
            long total = 0;
            for (int n; (n = in.read(buffer)) > 0; ) {
                total += n;
                if (total > (64L << 20)) throw new IOException("file too large for a ROM");
                out.write(buffer, 0, n);
            }
        } catch (IOException e) {
            Log.e(TAG, "copying the picked file failed", e);
            target.delete();
            return null;
        }
        return target.getPath();
    }

    /** Called from the SDL thread: display-cutout insets in pixels (l, t, r, b). */
    public int[] safeInsets() {
        int[] insets = new int[4];
        if (Build.VERSION.SDK_INT >= 28) {
            View view = getWindow().getDecorView();
            WindowInsets root = view.getRootWindowInsets();
            DisplayCutout cutout = root != null ? root.getDisplayCutout() : null;
            if (cutout != null) {
                insets[0] = cutout.getSafeInsetLeft();
                insets[1] = cutout.getSafeInsetTop();
                insets[2] = cutout.getSafeInsetRight();
                insets[3] = cutout.getSafeInsetBottom();
            }
        }
        return insets;
    }

    /**
     * Copies the APK's assets/mods to files/bundled/mods once per install
     * or update (runner/android/android_bridge.c points the host there).
     */
    private void extractBundledMods() {
        File root = new File(getFilesDir(), "bundled");
        File stamp = new File(root, ".stamp");
        String want = "";
        try {
            PackageInfo info = getPackageManager().getPackageInfo(getPackageName(), 0);
            want = info.lastUpdateTime + ":" + info.versionName;
        } catch (Exception e) {
            Log.w(TAG, "no package info", e);
        }
        if (want.equals(readSmall(stamp))) return;
        deleteTree(root);
        root.mkdirs();
        try {
            copyAssets(getAssets(), "mods", new File(root, "mods"));
            try (OutputStream out = new FileOutputStream(stamp)) {
                out.write(want.getBytes("UTF-8"));
            }
        } catch (IOException e) {
            Log.e(TAG, "extracting the bundled mods failed", e);
        }
    }

    private static void copyAssets(AssetManager assets, String path, File target) throws IOException {
        String[] children = assets.list(path);
        if (children != null && children.length > 0) {
            target.mkdirs();
            for (String child : children) copyAssets(assets, path + "/" + child, new File(target, child));
            return;
        }
        try (InputStream in = assets.open(path); OutputStream out = new FileOutputStream(target)) {
            byte[] buffer = new byte[1 << 15];
            for (int n; (n = in.read(buffer)) > 0; ) out.write(buffer, 0, n);
        }
    }

    private static String readSmall(File file) {
        try (InputStream in = new java.io.FileInputStream(file)) {
            byte[] data = new byte[256];
            int n = in.read(data);
            return n > 0 ? new String(data, 0, n, "UTF-8") : "";
        } catch (IOException e) {
            return null;
        }
    }

    private static void deleteTree(File file) {
        File[] children = file.listFiles();
        if (children != null) for (File child : children) deleteTree(child);
        file.delete();
    }
}
