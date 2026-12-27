package com.viceversa.app;

import android.content.Context;
import android.content.Intent;
import android.provider.Settings;
import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.util.Log;

import java.io.BufferedInputStream;
import java.io.DataInputStream;
import java.io.DataOutputStream;
import java.io.IOException;
import java.io.OutputStream;
import java.net.InetSocketAddress;
import java.net.Socket;
import java.nio.ByteBuffer;
import java.nio.charset.StandardCharsets;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;

/**
 * La conexion con el link del PC. Vive mientras vive el proceso de la app, tambien con la
 * pantalla en segundo plano, para poder avisar al PC y recibir la orden de volver.
 * Se reconecta sola cada segundo.
 */
final class Bridge implements Runnable {
    private static final String TAG = "Vice-Versa";
    private static final Bridge INSTANCE = new Bridge();

    static Bridge get() {
        return INSTANCE;
    }

    private Thread thread;
    /** Escribir en el socket no puede pasar en el hilo de la pantalla. */
    private final ExecutorService writer = Executors.newSingleThreadExecutor();

    private volatile MenuActivity activity;
    private volatile Socket socket;
    private volatile boolean foreground;
    private GameAlerts alerts;
    private Context context;

    synchronized void start(Context context) {
        if (thread != null) return;
        this.context = context.getApplicationContext();
        alerts = new GameAlerts(context);
        thread = new Thread(this, "viceversa-bridge");
        thread.setDaemon(true);
        thread.start();
    }

    // What the screen last showed: a screen made again (Android can end and make the activity
    // while the link stays up in BridgeService) gets it at once, not "Waiting for the game".
    private volatile boolean connected;
    private volatile Bitmap lastFrame;
    private volatile boolean lastVisible, lastAndroid, haveState;

    void attach(MenuActivity a) {
        activity = a;
        a.view().setConnected(connected);
        if (haveState) a.view().setState(lastVisible, lastAndroid);
        final Bitmap frame = lastFrame;
        if (frame != null && connected) a.view().setFrame(frame);
    }

    void detach(MenuActivity a) {
        if (activity == a) activity = null;
    }

    /** La pantalla de la app paso al frente o al fondo. */
    void setForeground(boolean on, boolean byUser) {
        foreground = on;
        send(Protocol.FOREGROUND, new byte[] {(byte) (on ? 1 : 0), (byte) (byUser ? 1 : 0)});
    }

    /** Un gesto de la pantalla: el juego lo pulsa en su telefono. */
    void sendButton(int button) {
        send(Protocol.BUTTON, new byte[] {(byte) button});
    }

    private void send(int type, byte[] body) {
        final Socket s = socket;
        if (s == null) return;
        writer.execute(() -> {
            try {
                OutputStream out = s.getOutputStream();
                byte[] head = {(byte) type, (byte) (body.length >>> 24), (byte) (body.length >>> 16),
                        (byte) (body.length >>> 8), (byte) body.length};
                synchronized (out) {
                    out.write(head);
                    out.write(body);
                    out.flush();
                }
            } catch (IOException e) {
                close(s);
            }
        });
    }

    /** The game's phone is out: the screen comes to the front. Without "Display over other
     *  apps" Android does not let it from the background, and the PC opens it with adb. */
    private void open() {
        final Context c = context;
        if (c == null || foreground || !Settings.canDrawOverlays(c)) return;
        try {
            c.startActivity(new Intent(c, MenuActivity.class)
                    .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK)
                    .putExtra(MenuActivity.FROM_GAME, true));
        } catch (RuntimeException e) {
            Log.w(TAG, "could not come to the front", e);
        }
    }

    private static void close(Socket s) {
        try {
            s.close();
        } catch (IOException ignored) {
        }
    }

    @Override
    public void run() {
        byte[] body = new byte[256 << 10];
        while (true) {
            Socket s = new Socket();
            try {
                s.connect(new InetSocketAddress("127.0.0.1", Protocol.PORT), 1000);
                s.setTcpNoDelay(true);
                socket = s;
                Log.i(TAG, "connected to the phone link");
                send(Protocol.HELLO, new byte[] {0, 0, 0, (byte) Protocol.VERSION});
                send(Protocol.FOREGROUND, new byte[] {(byte) (foreground ? 1 : 0), 0});
                showConnected(true);

                DataInputStream in = new DataInputStream(new BufferedInputStream(s.getInputStream(), 64 << 10));
                while (true) {
                    int type = in.readUnsignedByte();
                    int size = in.readInt();
                    if (size < 0 || size > Protocol.MAX_SIZE) throw new IOException("message of " + size + " bytes");
                    if (size > body.length) body = new byte[size + (size >> 2)];
                    in.readFully(body, 0, size);
                    try {
                        handle(type, body, size);
                    } catch (RuntimeException e) {
                        Log.w(TAG, "a wrong message of type " + type, e);  // the next one may be right
                    }
                }
            } catch (IOException e) {
                // Sin link, o se corto: probar otra vez.
            } finally {
                if (socket == s) socket = null;
                close(s);
                showConnected(false);
                alerts.disconnected();
            }
            try {
                Thread.sleep(1000);
            } catch (InterruptedException e) {
                return;
            }
        }
    }

    private void handle(int type, byte[] body, int size) {
        MenuActivity a = activity;
        switch (type) {
            case Protocol.FRAME: {
                // Un bitmap nuevo por imagen: el dibujado por hardware puede leer todavia el anterior.
                Bitmap frame = BitmapFactory.decodeByteArray(body, 0, size);
                if (frame == null) break;
                lastFrame = frame;
                if (a != null) a.view().setFrame(frame);
                break;
            }
            case Protocol.STATE:
                if (size < 2) break;
                lastVisible = body[0] != 0;
                lastAndroid = body[1] != 0;
                haveState = true;
                if (a != null) a.view().setState(lastVisible, lastAndroid);
                break;
            case Protocol.ICON:
                if (size > 8) alerts.onIcon(ByteBuffer.wrap(body, 0, size).getLong(), body, 8, size - 8);
                break;
            case Protocol.OPEN:
                open();
                break;
            case Protocol.HIDE:
                if (a != null) a.hideForGame();
                break;
            case Protocol.CALL: {
                ByteBuffer b = ByteBuffer.wrap(body, 0, size);
                int state = b.get() & 0xFF;
                String caller = text(b), status = text(b);
                long icon = b.remaining() >= 8 ? b.getLong() : 0;
                alerts.onCall(state, caller, status, icon);
                break;
            }
            case Protocol.NOTICE: {
                ByteBuffer b = ByteBuffer.wrap(body, 0, size);
                int uid = b.getInt();
                String header = text(b), message = text(b);
                long appIcon = 0, contactIcon = 0;
                if (b.remaining() >= 16) {
                    appIcon = b.getLong();
                    contactIcon = b.getLong();
                }
                alerts.onNotice(uid, header, message, appIcon, contactIcon);
                break;
            }
            case Protocol.RINGTONE_LIST: {
                ByteBuffer b = ByteBuffer.wrap(body, 0, size);
                int n = b.getShort() & 0xFFFF;
                int[] cues = new int[n], sums = new int[n], sizes = new int[n];
                for (int i = 0; i < n; i++) {
                    cues[i] = b.getInt();
                    sums[i] = b.getInt();
                    sizes[i] = b.getInt();
                }
                int[] need = alerts.onRingtoneList(cues, sums, sizes);
                ByteBuffer out = ByteBuffer.allocate(2 + 4 * need.length);
                out.putShort((short) need.length);
                for (int cue : need) out.putInt(cue);
                send(Protocol.RINGTONE_NEED, out.array());
                break;
            }
            case Protocol.RINGTONE:
                if (size > 8) {
                    ByteBuffer b = ByteBuffer.wrap(body, 0, size);
                    alerts.onRingtone(b.getInt(), b.getInt(), body, 8, size - 8);
                }
                break;
            case Protocol.RINGTONE_PREVIEW:
                if (size >= 4) alerts.onRingtonePreview(ByteBuffer.wrap(body, 0, size).getInt());
                break;
            case Protocol.RINGTONE_PLAY:
                if (size >= 4) alerts.onRingtonePlay(ByteBuffer.wrap(body, 0, size).getInt());
                break;
            case Protocol.NOTICE_GONE:
                if (size >= 4) alerts.onNoticeGone(ByteBuffer.wrap(body, 0, size).getInt());
                break;
            default:
                break;  // un mensaje de una version nueva: se ignora
        }
    }

    /** A text of the protocol: u16 length, then UTF-8. */
    private static String text(ByteBuffer b) {
        int n = b.getShort() & 0xFFFF;
        String t = new String(b.array(), b.arrayOffset() + b.position(), n, StandardCharsets.UTF_8);
        b.position(b.position() + n);
        return t;
    }

    private void showConnected(boolean on) {
        connected = on;
        if (!on) lastFrame = null;  // a picture of the last game is not this one's
        MenuActivity a = activity;
        if (a != null) a.view().setConnected(on);
    }
}
