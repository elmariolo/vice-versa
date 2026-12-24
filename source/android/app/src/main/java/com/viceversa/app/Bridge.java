package com.viceversa.app;

import android.content.Context;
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

    synchronized void start(Context context) {
        if (thread != null) return;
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
            case Protocol.HIDE:
                if (a != null) a.hideForGame();
                break;
            case Protocol.CALL: {
                ByteBuffer b = ByteBuffer.wrap(body, 0, size);
                int state = b.get() & 0xFF;
                alerts.onCall(state, text(b), text(b));
                break;
            }
            case Protocol.NOTICE: {
                ByteBuffer b = ByteBuffer.wrap(body, 0, size);
                int uid = b.getInt();
                alerts.onNotice(uid, text(b), text(b));
                break;
            }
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
