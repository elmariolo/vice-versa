package com.viceversa.app;

import android.content.Context;
import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.Paint;
import android.graphics.Rect;
import android.view.HapticFeedbackConstants;
import android.view.MotionEvent;
import android.view.View;
import android.view.ViewConfiguration;

import java.util.Collections;
import java.util.function.IntConsumer;

/**
 * Dibuja el menu del juego lo mas grande posible, centrado, con negro alrededor, y convierte
 * los gestos en botones: deslizar es el D-pad, tocar es A (aceptar), mantener es B (atras).
 * Las teclas de volumen estan en MenuActivity.
 */
final class MenuView extends View {
    private static final long HOLD_MS = 500;
    private final Object lock = new Object();
    private Bitmap frame;  // con `lock`: el hilo de la red la cambia, onDraw la lee
    private volatile boolean connected, visible = true;

    private final Paint picture = new Paint(Paint.FILTER_BITMAP_FLAG);
    private final Paint shade = new Paint();
    private final Paint text = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Rect to = new Rect();

    private IntConsumer onButton = b -> {};
    private final float swipe, slop;  // en pixeles
    private float downX, downY;
    private boolean tracking, held;
    private final Runnable hold = () -> {
        if (tracking && !held) {
            held = true;
            fire(Protocol.BACK, HapticFeedbackConstants.LONG_PRESS);
        }
    };

    MenuView(Context context) {
        super(context);
        final float dp = getResources().getDisplayMetrics().density;
        swipe = 48 * dp;
        slop = Math.max(ViewConfiguration.get(context).getScaledTouchSlop(), 12 * dp);

        setBackgroundColor(Color.BLACK);
        shade.setColor(0xB0000000);
        text.setColor(0xFFE6E6E6);
        text.setTextAlign(Paint.Align.CENTER);
        text.setTextSize(18 * getResources().getDisplayMetrics().scaledDensity);
    }

    void setOnButton(IntConsumer listener) {
        onButton = listener;
    }

    /** Un boton que no viene de la pantalla (las teclas de volumen): la misma vibracion. */
    void button(int button, boolean held) {
        fire(button, held ? HapticFeedbackConstants.LONG_PRESS : HapticFeedbackConstants.VIRTUAL_KEY);
    }

    private void fire(int button, int haptic) {
        performHapticFeedback(haptic);
        onButton.accept(button);
    }

    @Override
    public boolean onTouchEvent(MotionEvent e) {
        final float dx = e.getX() - downX, dy = e.getY() - downY;
        switch (e.getActionMasked()) {
            case MotionEvent.ACTION_DOWN:
                downX = e.getX();
                downY = e.getY();
                tracking = true;
                held = false;
                postDelayed(hold, HOLD_MS);
                return true;
            case MotionEvent.ACTION_MOVE:
                if (tracking && Math.hypot(dx, dy) > slop) removeCallbacks(hold);
                return true;
            case MotionEvent.ACTION_UP:
                removeCallbacks(hold);
                if (!tracking || held) {
                    tracking = false;
                    return true;
                }
                tracking = false;
                if (Math.max(Math.abs(dx), Math.abs(dy)) >= swipe) {
                    // La direccion que mas se movio.
                    final int button = Math.abs(dx) > Math.abs(dy) ? (dx > 0 ? Protocol.RIGHT : Protocol.LEFT)
                                                                   : (dy > 0 ? Protocol.DOWN : Protocol.UP);
                    fire(button, HapticFeedbackConstants.VIRTUAL_KEY);
                } else if (Math.hypot(dx, dy) <= slop) {
                    performClick();
                    fire(Protocol.ACCEPT, HapticFeedbackConstants.VIRTUAL_KEY);
                }
                return true;
            case MotionEvent.ACTION_CANCEL:
                removeCallbacks(hold);
                tracking = false;
                return true;
            default:
                return true;
        }
    }

    @Override
    public boolean performClick() {
        return super.performClick();
    }

    /** Con la navegacion por gestos, deslizar desde un borde es "atras": se pide que no lo sea aca. */
    @Override
    protected void onLayout(boolean changed, int left, int top, int right, int bottom) {
        super.onLayout(changed, left, top, right, bottom);
        final int h = bottom - top, band = (int) (200 * getResources().getDisplayMetrics().density);
        setSystemGestureExclusionRects(Collections.singletonList(new Rect(0, (h - band) / 2, right - left, (h + band) / 2)));
    }

    void setFrame(Bitmap next) {
        synchronized (lock) {
            frame = next;
        }
        postInvalidate();
    }

    void setState(boolean gamePhoneVisible, boolean realPhoneShown) {
        visible = gamePhoneVisible;
        postInvalidate();
    }

    void setConnected(boolean on) {
        connected = on;
        postInvalidate();
    }

    @Override
    protected void onDraw(Canvas canvas) {
        final int w = getWidth(), h = getHeight();
        boolean any;
        synchronized (lock) {
            any = frame != null;
            if (any) {
                // Como entra: el alto o el ancho manda.
                int fw = w, fh = (int) ((long) frame.getHeight() * w / frame.getWidth());
                if (fh > h) {
                    fh = h;
                    fw = (int) ((long) frame.getWidth() * h / frame.getHeight());
                }
                to.set((w - fw) / 2, (h - fh) / 2, (w + fw) / 2, (h + fh) / 2);
                canvas.drawBitmap(frame, null, to, picture);
            }
        }
        String message = null;
        if (!connected) message = "Waiting for the game\u2026\n\nStart the game on the PC: Vice-Versa connects by itself.";
        else if (!visible) message = "The game's phone is closed.";
        else if (!any) message = "Waiting for the game's phone menu\u2026";
        if (message == null) return;
        if (any) canvas.drawRect(0, 0, w, h, shade);
        String[] lines = message.split("\n");
        float line = text.getTextSize() * 1.4f, y = h / 2f - line * (lines.length - 1) / 2f;
        for (String l : lines) {
            canvas.drawText(l, w / 2f, y, text);
            y += line;
        }
    }
}
