package com.psobb.port;

import android.app.Activity;
import android.content.pm.PackageInfo;
import android.content.res.AssetManager;
import android.system.Os;
import android.util.Log;
import java.io.BufferedReader;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.InputStream;
import java.io.InputStreamReader;
import java.io.OutputStream;
import java.util.ArrayList;
import java.util.List;

// Runs the bundled newserv (lib/arm64-v8a/libnewserv.so, an Android program) so the game needs no PC.
//
// Its data is in the APK's assets (newserv/system/...). On the first start after an install or update
// it is unpacked into the app's private storage (files/newserv/system), except saved data
// (players, licenses = accounts, teams), which is only ever added when missing: a newer APK never
// overwrites a save. The patch server's folder (system/patch-bb/data) holds links to the game's own
// files in files/game/data, so the server reads the same data the game does and never "patches" it.
//
// The server runs as a child process with its output in files/newserv.log (the external files
// folder, readable over adb). Its input stays an open pipe: newserv stops when its input ends.
final class ServerLauncher {
    private static final String TAG = "psobb";
    private static final String[] KEEP = {"players/", "licenses/", "teams/"};
    private final Activity act;
    private Process proc;
    private OutputStream stdin;   // held open for the server's lifetime

    ServerLauncher(Activity a) { act = a; }

    boolean bundled() {
        return new File(act.getApplicationInfo().nativeLibraryDir, "libnewserv.so").exists();
    }

    void start() {
        if (!bundled()) { Log.i(TAG, "[server] no bundled server in this APK"); return; }
        PsoActivity.nativeSetting("server_local", 1);   // the game waits for it when connecting
        new Thread(new Runnable() { @Override public void run() {
            try { prepare(); launch(); }
            catch (Exception e) { Log.e(TAG, "[server] failed to start", e); PsoActivity.nativeSetting("server_local", 0); }
        } }, "newserv-launcher").start();
    }

    void stop() {
        if (proc != null) { proc.destroy(); proc = null; Log.i(TAG, "[server] stopped"); }
    }

    // ---- unpack
    private void prepare() throws Exception {
        File root = new File(act.getFilesDir(), "newserv");
        File stamp = new File(root, ".installed");
        PackageInfo pi = act.getPackageManager().getPackageInfo(act.getPackageName(), 0);
        String want = pi.versionCode + ":" + pi.lastUpdateTime;
        if (want.equals(read(stamp))) return;
        long t0 = System.currentTimeMillis();
        AssetManager am = act.getAssets();
        int written = 0, kept = 0;
        for (String rel : lines(am.open("newserv/files.txt"))) {
            File out = new File(root, "system/" + rel);
            boolean save = false;
            for (String k : KEEP) if (rel.startsWith(k)) save = true;
            if (save && out.exists()) { kept++; continue; }
            out.getParentFile().mkdirs();
            InputStream in = am.open("newserv/system/" + rel);
            OutputStream o = new FileOutputStream(out);
            byte[] buf = new byte[1 << 16];
            for (int n; (n = in.read(buf)) > 0; ) o.write(buf, 0, n);
            o.close(); in.close();
            written++;
        }
        // the patch folder: links to the game's files
        File game = new File(act.getExternalFilesDir(null), "game/data");
        File pdir = new File(root, "system/patch-bb/data");
        int links = 0;
        for (String rel : lines(am.open("newserv/patch-bb.txt"))) {
            File link = new File(pdir, rel), target = new File(game, rel);
            link.getParentFile().mkdirs();
            link.delete();
            if (target.exists()) { Os.symlink(target.getAbsolutePath(), link.getAbsolutePath()); links++; }
        }
        new File(root, "system/patch-bb/.metadata-cache.json").delete();
        write(stamp, want);
        Log.i(TAG, "[server] unpacked " + written + " files (" + kept + " saved files kept), " + links + " game file links, "
                   + (System.currentTimeMillis() - t0) + " ms");
    }

    // ---- run
    private void launch() throws Exception {
        killStale();
        File root = new File(act.getFilesDir(), "newserv");
        File log = new File(act.getExternalFilesDir(null), "newserv.log");
        File prev = new File(act.getExternalFilesDir(null), "newserv_prev.log");
        if (log.exists()) { prev.delete(); log.renameTo(prev); }
        String exe = new File(act.getApplicationInfo().nativeLibraryDir, "libnewserv.so").getAbsolutePath();
        ProcessBuilder pb = new ProcessBuilder(exe).directory(root).redirectErrorStream(true).redirectOutput(log);
        proc = pb.start();
        stdin = proc.getOutputStream();
        Log.i(TAG, "[server] newserv started (log: " + log + ")");
        final Process p = proc;
        new Thread(new Runnable() { @Override public void run() {
            try { int code = p.waitFor(); Log.i(TAG, "[server] newserv exited with code " + code); } catch (InterruptedException e) {}
        } }, "newserv-wait").start();
    }

    // A server left running by an earlier app process (killed by the system) still holds the ports.
    private void killStale() {
        File[] procs = new File("/proc").listFiles();
        if (procs == null) return;
        int me = android.os.Process.myPid();
        for (File d : procs) {
            int pid;
            try { pid = Integer.parseInt(d.getName()); } catch (NumberFormatException e) { continue; }
            if (pid == me) continue;
            String cmd = read(new File(d, "cmdline"));
            if (cmd != null && cmd.contains("libnewserv.so")) {
                android.os.Process.killProcess(pid);
                Log.i(TAG, "[server] stopped an old server (pid " + pid + ")");
                try { Thread.sleep(300); } catch (InterruptedException e) {}
            }
        }
    }

    // ---- helpers
    private static List<String> lines(InputStream in) throws Exception {
        List<String> r = new ArrayList<String>();
        BufferedReader b = new BufferedReader(new InputStreamReader(in, "UTF-8"));
        for (String s; (s = b.readLine()) != null; ) if (!s.isEmpty()) r.add(s);
        b.close();
        return r;
    }
    private static String read(File f) {
        try {
            FileInputStream in = new FileInputStream(f);
            byte[] b = new byte[4096]; int n = in.read(b); in.close();
            return n > 0 ? new String(b, 0, n, "UTF-8") : "";
        } catch (Exception e) { return null; }
    }
    private static void write(File f, String s) throws Exception {
        FileOutputStream o = new FileOutputStream(f); o.write(s.getBytes("UTF-8")); o.close();
    }
}
