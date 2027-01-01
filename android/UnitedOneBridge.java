package com.unitedone;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.ClipData;
import android.content.ClipboardManager;
import android.content.Context;
import android.os.Handler;
import android.os.Looper;

import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.lang.reflect.Field;
import java.lang.reflect.Method;
import java.net.HttpURLConnection;
import java.net.InetSocketAddress;
import java.net.Socket;
import java.net.URL;
import java.nio.charset.StandardCharsets;
import java.util.ArrayDeque;
import java.util.ArrayList;
import java.util.List;
import java.util.Locale;
import java.util.Map;
import java.util.concurrent.ConcurrentHashMap;
import java.util.concurrent.atomic.AtomicInteger;

import javax.net.ssl.SSLSocketFactory;

/**
 * Java side of the UnitedOne Android port. The native library
 * (libUnitedOne.so, loaded through libroblox.so) calls onNativeLoaded() from a
 * background thread; this class hands it the app's files directory, starts the
 * console server and launches the overlay UI on the main thread.
 */
public final class UnitedOneBridge {
    public static final int DEFAULT_PORT = 38470;
    public static final String DEFAULT_TOKEN = "unitedone";

    private static Context appContext;
    private static File dataDir;
    private static volatile boolean started;
    private static final Handler mainHandler = new Handler(Looper.getMainLooper());

    private UnitedOneBridge() {}

    // --- native entry points -------------------------------------------------

    public static native void nativeSetDataDir(String dir);
    public static native int nativeStart(int port, String token);
    public static native int nativeIsAttached();
    public static native long nativePlaceId();
    public static native int nativeOffsetCount();
    public static native int nativeGetIdentity();
    public static native void nativeSetIdentity(int identity);
    public static native String nativeAttach();
    public static native String nativeExecute(String source, String chunk);
    public static native String nativeReadFile(String path);
    public static native String nativeWriteFile(String path, String data);
    public static native String nativeListFiles(String path);
    public static native String nativeLastError();

    // --- called from native --------------------------------------------------

    /** Called by libUnitedOne.so once the ART VM is reachable. */
    public static void onNativeLoaded() {
        if (started) return;
        started = true;
        try {
            Context context = resolveContext();
            if (context == null) {
                android.util.Log.e("UnitedOne", "no Android context available");
                return;
            }
            appContext = context.getApplicationContext() != null ? context.getApplicationContext() : context;
            dataDir = new File(appContext.getFilesDir(), "UnitedOne");
            if (!dataDir.exists()) dataDir.mkdirs();
            new File(dataDir, "workspace").mkdirs();
            new File(dataDir, "content").mkdirs();
            nativeSetDataDir(dataDir.getAbsolutePath());
            seedOffsets();
            int rc = nativeStart(DEFAULT_PORT, DEFAULT_TOKEN);
            android.util.Log.i("UnitedOne", "nativeStart -> " + rc + " dir=" + dataDir);
            mainHandler.post(new Runnable() {
                @Override public void run() {
                    try {
                        UnitedOneOverlay.start(appContext);
                    } catch (Throwable t) {
                        android.util.Log.e("UnitedOne", "overlay start failed", t);
                    }
                }
            });
        } catch (Throwable t) {
            android.util.Log.e("UnitedOne", "bootstrap failed", t);
        }
    }

    private static void seedOffsets() {
        File target = new File(dataDir, "unitedone_offsets.json");
        if (target.exists() && target.length() > 0) return;
        try {
            InputStream in = appContext.getAssets().open("unitedone_offsets.json");
            FileOutputStream out = new FileOutputStream(target);
            byte[] buffer = new byte[8192];
            int read;
            while ((read = in.read(buffer)) > 0) out.write(buffer, 0, read);
            out.close();
            in.close();
            android.util.Log.i("UnitedOne", "seeded unitedone_offsets.json from assets");
        } catch (Throwable t) {
            android.util.Log.i("UnitedOne", "no bundled offsets: " + t);
        }
    }

    // --- Android context / activity lookup ------------------------------------

    private static boolean hiddenApiBypassed;

    private static void bypassHiddenApi() {
        if (hiddenApiBypassed) return;
        hiddenApiBypassed = true;
        try {
            Method forName = Class.class.getDeclaredMethod("forName", String.class);
            Method getDeclaredMethod = Class.class.getDeclaredMethod(
                    "getDeclaredMethod", String.class, Class[].class);
            Class<?> vmRuntime = (Class<?>) forName.invoke(null, "dalvik.system.VMRuntime");
            Method getRuntime = (Method) getDeclaredMethod.invoke(vmRuntime, "getRuntime", null);
            Method setExemptions = (Method) getDeclaredMethod.invoke(
                    vmRuntime, "setHiddenApiExemptions", new Class[]{String[].class});
            Object runtime = getRuntime.invoke(null);
            setExemptions.invoke(runtime, new Object[]{new String[]{"L"}});
        } catch (Throwable ignored) {
        }
    }

    private static Context resolveContext() {
        bypassHiddenApi();
        try {
            Class<?> activityThread = Class.forName("android.app.ActivityThread");
            Method currentApplication = activityThread.getMethod("currentApplication");
            Object app = currentApplication.invoke(null);
            if (app instanceof Context) return (Context) app;
            Method currentThread = activityThread.getMethod("currentActivityThread");
            Object thread = currentThread.invoke(null);
            if (thread != null) {
                Method getSystemContext = activityThread.getMethod("getSystemContext");
                Object system = getSystemContext.invoke(thread);
                if (system instanceof Context) return (Context) system;
            }
        } catch (Throwable t) {
            android.util.Log.e("UnitedOne", "resolveContext failed", t);
        }
        return null;
    }

    /** Top resumed activity (reflection on ActivityThread.mActivities). */
    public static Activity currentActivity() {
        bypassHiddenApi();
        try {
            Class<?> activityThread = Class.forName("android.app.ActivityThread");
            Method currentThread = activityThread.getMethod("currentActivityThread");
            Object thread = currentThread.invoke(null);
            if (thread == null) return null;
            Field activitiesField = activityThread.getDeclaredField("mActivities");
            activitiesField.setAccessible(true);
            Object activities = activitiesField.get(thread);
            if (!(activities instanceof Map)) return null;
            Activity best = null;
            for (Object record : ((Map<?, ?>) activities).values()) {
                if (record == null) continue;
                try {
                    Field activityField = record.getClass().getDeclaredField("activity");
                    activityField.setAccessible(true);
                    Object activity = activityField.get(record);
                    if (!(activity instanceof Activity)) continue;
                    Field pausedField = record.getClass().getDeclaredField("paused");
                    pausedField.setAccessible(true);
                    boolean paused = pausedField.getBoolean(record);
                    if (!paused) return (Activity) activity;
                    if (best == null) best = (Activity) activity;
                } catch (Throwable ignored) {
                }
            }
            return best;
        } catch (Throwable t) {
            return null;
        }
    }

    // --- clipboard / activity / dialogs ---------------------------------------

    public static boolean setClipboard(String text) {
        try {
            final Context context = appContext;
            if (context == null) return false;
            final String value = text == null ? "" : text;
            final boolean[] ok = {false};
            runOnMainSync(new Runnable() {
                @Override public void run() {
                    ClipboardManager manager =
                            (ClipboardManager) context.getSystemService(Context.CLIPBOARD_SERVICE);
                    if (manager != null) {
                        manager.setPrimaryClip(ClipData.newPlainText("UnitedOne", value));
                        ok[0] = true;
                    }
                }
            });
            return ok[0];
        } catch (Throwable t) {
            return false;
        }
    }

    public static String getClipboard() {
        try {
            final Context context = appContext;
            if (context == null) return null;
            final String[] out = {null};
            runOnMainSync(new Runnable() {
                @Override public void run() {
                    ClipboardManager manager =
                            (ClipboardManager) context.getSystemService(Context.CLIPBOARD_SERVICE);
                    if (manager != null && manager.getPrimaryClip() != null
                            && manager.getPrimaryClip().getItemCount() > 0) {
                        CharSequence text = manager.getPrimaryClip().getItemAt(0).coerceToText(context);
                        out[0] = text == null ? null : text.toString();
                    }
                }
            });
            return out[0];
        } catch (Throwable t) {
            return null;
        }
    }

    public static boolean isAppActive() {
        Activity activity = currentActivity();
        return activity != null && !activity.isFinishing();
    }

    public static void showMessage(final String title, final String text) {
        mainHandler.post(new Runnable() {
            @Override public void run() {
                try {
                    Activity activity = currentActivity();
                    if (activity == null) return;
                    new AlertDialog.Builder(activity)
                            .setTitle(title == null || title.isEmpty() ? "UnitedOne" : title)
                            .setMessage(text == null ? "" : text)
                            .setPositiveButton("OK", null)
                            .show();
                } catch (Throwable ignored) {
                }
            }
        });
    }

    static void runOnMainSync(Runnable work) {
        if (Looper.myLooper() == Looper.getMainLooper()) {
            work.run();
            return;
        }
        final Object lock = new Object();
        final boolean[] done = {false};
        mainHandler.post(new Runnable() {
            @Override public void run() {
                try {
                    work.run();
                } finally {
                    synchronized (lock) {
                        done[0] = true;
                        lock.notifyAll();
                    }
                }
            }
        });
        synchronized (lock) {
            long deadline = System.currentTimeMillis() + 2000;
            while (!done[0]) {
                long remaining = deadline - System.currentTimeMillis();
                if (remaining <= 0) break;
                try {
                    lock.wait(remaining);
                } catch (InterruptedException e) {
                    break;
                }
            }
        }
    }

    // --- HTTP -----------------------------------------------------------------

    private static final char[] B64 =
            "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/".toCharArray();

    static String base64(byte[] data) {
        StringBuilder out = new StringBuilder(data.length * 4 / 3 + 4);
        int i = 0;
        while (i + 2 < data.length) {
            int n = ((data[i] & 0xFF) << 16) | ((data[i + 1] & 0xFF) << 8) | (data[i + 2] & 0xFF);
            out.append(B64[(n >> 18) & 63]).append(B64[(n >> 12) & 63])
                    .append(B64[(n >> 6) & 63]).append(B64[n & 63]);
            i += 3;
        }
        if (i < data.length) {
            int n = (data[i] & 0xFF) << 16;
            if (i + 1 < data.length) n |= (data[i + 1] & 0xFF) << 8;
            out.append(B64[(n >> 18) & 63]).append(B64[(n >> 12) & 63]);
            out.append(i + 1 < data.length ? B64[(n >> 6) & 63] : '=');
            out.append('=');
        }
        return out.toString();
    }

    /** Returns {ok, status, headers, base64Body, error}. */
    public static String[] httpRequest(String method, String url, String headers, byte[] body,
                                       int timeoutMs) {
        String[] result = new String[]{"0", "0", "", "", ""};
        HttpURLConnection connection = null;
        try {
            URL target = new URL(url);
            connection = (HttpURLConnection) target.openConnection();
            connection.setRequestMethod(method == null || method.isEmpty() ? "GET" : method.toUpperCase(Locale.ROOT));
            connection.setInstanceFollowRedirects(true);
            connection.setConnectTimeout(timeoutMs > 0 ? timeoutMs : 15000);
            connection.setReadTimeout(timeoutMs > 0 ? timeoutMs : 15000);
            connection.setUseCaches(false);
            if (headers != null && !headers.isEmpty()) {
                for (String line : headers.split("\n")) {
                    int colon = line.indexOf(':');
                    if (colon <= 0) continue;
                    String name = line.substring(0, colon).trim();
                    String value = line.substring(colon + 1).trim();
                    if (!name.isEmpty()) connection.setRequestProperty(name, value);
                }
            }
            if (body != null && body.length > 0) {
                connection.setDoOutput(true);
                OutputStream out = connection.getOutputStream();
                out.write(body);
                out.close();
            }
            int status = connection.getResponseCode();
            InputStream in = status >= 400 ? connection.getErrorStream() : connection.getInputStream();
            ByteArrayOutputStream buffer = new ByteArrayOutputStream();
            if (in != null) {
                byte[] chunk = new byte[8192];
                int read;
                while ((read = in.read(chunk)) > 0) buffer.write(chunk, 0, read);
                in.close();
            }
            StringBuilder headerText = new StringBuilder();
            for (Map.Entry<String, List<String>> entry : connection.getHeaderFields().entrySet()) {
                if (entry.getKey() == null) continue;
                for (String value : entry.getValue()) {
                    if (headerText.length() > 0) headerText.append('\n');
                    headerText.append(entry.getKey().toLowerCase(Locale.ROOT)).append(": ").append(value);
                }
            }
            result[0] = "1";
            result[1] = String.valueOf(status);
            result[2] = headerText.toString();
            result[3] = base64(buffer.toByteArray());
            return result;
        } catch (Throwable t) {
            result[4] = t.getClass().getSimpleName() + ": " + String.valueOf(t.getMessage());
            return result;
        } finally {
            if (connection != null) connection.disconnect();
        }
    }

    // --- Drawing (forwarded to the overlay's DrawView) -------------------------

    public static void drawCreate(int id, String type) {
        UnitedOneOverlay.drawCreate(id, type);
    }

    public static void drawUpdate(int id, String property, String value) {
        UnitedOneOverlay.drawUpdate(id, property, value);
    }

    public static void drawDestroy(int id) {
        UnitedOneOverlay.drawDestroy(id);
    }

    // --- WebSocket (minimal RFC 6455 client over Socket/SSLSocket) -------------

    private static final class WsConnection {
        final int id;
        Socket socket;
        OutputStream out;
        volatile boolean closed;
        final ArrayDeque<String[]> events = new ArrayDeque<>();
        WsConnection(int id) { this.id = id; }
        void push(String kind, String payload) {
            synchronized (events) { events.add(new String[]{String.valueOf(id), kind, payload}); }
        }
    }

    private static final AtomicInteger wsNextId = new AtomicInteger(1);
    private static final ConcurrentHashMap<Integer, WsConnection> wsConnections = new ConcurrentHashMap<>();

    public static int wsOpen(String url) {
        try {
            String scheme = url.startsWith("wss://") ? "wss" : "ws";
            String rest = url.substring(scheme.length() + 3);
            String host; int port; String path;
            int slash = rest.indexOf('/');
            String authority = slash < 0 ? rest : rest.substring(0, slash);
            path = slash < 0 ? "/" : rest.substring(slash);
            int colon = authority.lastIndexOf(':');
            if (colon > 0) {
                host = authority.substring(0, colon);
                port = Integer.parseInt(authority.substring(colon + 1));
            } else {
                host = authority;
                port = scheme.equals("wss") ? 443 : 80;
            }
            final WsConnection conn = new WsConnection(wsNextId.getAndIncrement());
            Socket socket = scheme.equals("wss")
                    ? SSLSocketFactory.getDefault().createSocket()
                    : new Socket();
            socket.connect(new InetSocketAddress(host, port), 15000);
            conn.socket = socket;
            conn.out = socket.getOutputStream();
            String key = base64(java.util.UUID.randomUUID().toString().getBytes(StandardCharsets.UTF_8)).substring(0, 22) + "==";
            String request = "GET " + path + " HTTP/1.1\r\nHost: " + host + "\r\nUpgrade: websocket\r\n"
                    + "Connection: Upgrade\r\nSec-WebSocket-Key: " + key + "\r\nSec-WebSocket-Version: 13\r\n\r\n";
            conn.out.write(request.getBytes(StandardCharsets.US_ASCII));
            conn.out.flush();
            InputStream in = socket.getInputStream();
            StringBuilder response = new StringBuilder();
            int matched = 0;
            while (matched < 4) {
                int ch = in.read();
                if (ch < 0) throw new IOException("handshake closed");
                response.append((char) ch);
                if ((matched == 0 || matched == 2) && ch == '\r') matched++;
                else if ((matched == 1 || matched == 3) && ch == '\n') matched++;
                else matched = 0;
            }
            if (!response.toString().startsWith("HTTP/1.1 101")) {
                throw new IOException("handshake rejected: " + response.toString().split("\r\n")[0]);
            }
            wsConnections.put(conn.id, conn);
            Thread reader = new Thread(new Runnable() {
                @Override public void run() { wsReadLoop(conn); }
            }, "unitedone-ws-" + conn.id);
            reader.setDaemon(true);
            reader.start();
            return conn.id;
        } catch (Throwable t) {
            android.util.Log.e("UnitedOne", "wsOpen failed: " + url, t);
            return 0;
        }
    }

    private static void wsReadLoop(WsConnection conn) {
        try {
            InputStream in = conn.socket.getInputStream();
            while (!conn.closed) {
                int b0 = in.read();
                if (b0 < 0) break;
                int b1 = in.read();
                if (b1 < 0) break;
                int opcode = b0 & 0x0F;
                boolean masked = (b1 & 0x80) != 0;
                long length = b1 & 0x7F;
                if (length == 126) {
                    length = ((long) in.read() << 8) | in.read();
                } else if (length == 127) {
                    length = 0;
                    for (int i = 0; i < 8; ++i) length = (length << 8) | in.read();
                }
                byte[] mask = new byte[4];
                if (masked) {
                    for (int i = 0; i < 4; ++i) mask[i] = (byte) in.read();
                }
                byte[] payload = new byte[(int) length];
                int offset = 0;
                while (offset < payload.length) {
                    int read = in.read(payload, offset, payload.length - offset);
                    if (read < 0) throw new IOException("closed");
                    offset += read;
                }
                if (masked) for (int i = 0; i < payload.length; ++i) payload[i] ^= mask[i % 4];
                if (opcode == 1 || opcode == 2) {
                    conn.push("1", new String(payload, StandardCharsets.UTF_8));
                } else if (opcode == 8) {
                    conn.push("2", "");
                    break;
                }
            }
        } catch (Throwable t) {
            if (!conn.closed) conn.push("3", String.valueOf(t.getMessage()));
        }
    }

    public static boolean wsSend(int id, byte[] data) {
        WsConnection conn = wsConnections.get(id);
        if (conn == null || conn.closed) return false;
        try {
            byte[] payload = data == null ? new byte[0] : data;
            byte[] mask = new byte[]{1, 2, 3, 4};
            ByteArrayOutputStream frame = new ByteArrayOutputStream();
            frame.write(0x81);
            if (payload.length < 126) {
                frame.write(0x80 | payload.length);
            } else if (payload.length <= 0xFFFF) {
                frame.write(0x80 | 126);
                frame.write((payload.length >> 8) & 0xFF);
                frame.write(payload.length & 0xFF);
            } else {
                frame.write(0x80 | 127);
                for (int i = 7; i >= 0; --i) frame.write((int) (((long) payload.length >> (8 * i)) & 0xFF));
            }
            frame.write(mask);
            for (int i = 0; i < payload.length; ++i) frame.write(payload[i] ^ mask[i % 4]);
            synchronized (conn) {
                conn.out.write(frame.toByteArray());
                conn.out.flush();
            }
            return true;
        } catch (Throwable t) {
            return false;
        }
    }

    public static void wsClose(int id) {
        WsConnection conn = wsConnections.remove(id);
        if (conn == null) return;
        conn.closed = true;
        try {
            conn.socket.close();
        } catch (Throwable ignored) {
        }
    }

    /** Returns {id, kind, payload} or null when no event is queued. */
    public static String[] wsPoll() {
        for (WsConnection conn : wsConnections.values()) {
            synchronized (conn.events) {
                if (!conn.events.isEmpty()) return conn.events.poll();
            }
        }
        return null;
    }
}
