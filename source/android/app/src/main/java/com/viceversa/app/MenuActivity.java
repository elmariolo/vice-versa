package com.viceversa.app;

import android.Manifest;
import android.app.Activity;
import android.app.AlertDialog;
import android.content.SharedPreferences;
import android.net.Uri;
import android.provider.Settings;
import android.content.pm.PackageManager;
import android.os.Build;
import android.content.Intent;
import android.os.Bundle;
import android.os.PowerManager;
import android.view.KeyEvent;
import android.view.WindowInsets;
import android.view.WindowInsetsController;
import android.view.WindowManager;

/**
 * La unica pantalla: el menu del telefono del juego, a pantalla completa.
 * Las teclas de volumen manejan el juego: un toque es Izquierda (+) o Derecha (-),
 * mantener medio segundo es B, atras (+) o A, aceptar (-).
 *
 * Le dice al PC cuando pasa al frente o al fondo, y si lo hizo el usuario. Asi el juego la sigue:
 * si el usuario la cierra mientras el juego muestra su menu, el juego pasa al telefono real, y
 * si el usuario la abre mientras el juego muestra el telefono real, el juego vuelve a su menu.
 * Lo que hace el propio PC (traerla con "am start", mandarla al fondo con HIDE) no cuenta como
 * del usuario, y tampoco apagar o encender la pantalla.
 */
public final class MenuActivity extends Activity {
    /** El extra que pone el link en "am start". */
    static final String FROM_GAME = "fromGame";

    private MenuView view;
    private boolean fromGame;       // la trajo el PC
    private boolean hidingForGame;  // la manda al fondo el PC
    private boolean screenWasOff;   // paso al fondo porque se apago la pantalla

    // Las teclas de volumen: un toque es Izquierda (+) o Derecha (-), mantener es B (+) o A (-).
    private static final long VOLUME_HOLD_MS = 500;
    private int volumeKey;        // la tecla de volumen abajo ahora, 0: ninguna
    private boolean volumeHeld;   // ya se mando su boton de mantener
    private final Runnable volumeHold = () -> {
        if (volumeKey == 0) return;
        volumeHeld = true;
        view.button(volumeKey == KeyEvent.KEYCODE_VOLUME_UP ? Protocol.BACK : Protocol.ACCEPT, true);
    };

    private boolean started;  // between onStart and onStop

    MenuView view() {
        return view;
    }

    @Override
    protected void onCreate(Bundle saved) {
        super.onCreate(saved);
        setShowWhenLocked(true);
        setTurnScreenOn(true);
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        view = new MenuView(this);
        view.setOnButton(button -> Bridge.get().sendButton(button));
        setContentView(view);
        fromGame = getIntent().getBooleanExtra(FROM_GAME, false);
        Bridge.get().attach(this);
        BridgeService.start(this);  // keeps the link open in the background, and starts it
        // The game's calls and messages are notifications of this app (Android 13 asks first).
        if (Build.VERSION.SDK_INT >= 33
                && checkSelfPermission(Manifest.permission.POST_NOTIFICATIONS) != PackageManager.PERMISSION_GRANTED)
            requestPermissions(new String[] {Manifest.permission.POST_NOTIFICATIONS}, 1);
        else
            askOverlay();
    }

    @Override
    public void onRequestPermissionsResult(int code, String[] permissions, int[] results) {
        super.onRequestPermissionsResult(code, permissions, results);
        askOverlay();
    }

    /** Once: "Display over other apps" lets this screen come to the front by itself when the
     *  game's phone is taken out. Without it the PC opens it with adb, as before. */
    private void askOverlay() {
        if (Settings.canDrawOverlays(this)) return;
        final SharedPreferences prefs = getSharedPreferences("viceversa", MODE_PRIVATE);
        if (prefs.getBoolean("overlay_asked", false)) return;
        prefs.edit().putBoolean("overlay_asked", true).apply();
        new AlertDialog.Builder(this)
                .setTitle("Display over other apps")
                .setMessage("Allow it, and this screen opens by itself when you take out the phone in the game. "
                        + "Without it, the PC opens it, as before.")
                .setPositiveButton("Allow", (d, w) -> {
                    try {
                        startActivity(new Intent(Settings.ACTION_MANAGE_OVERLAY_PERMISSION,
                                Uri.parse("package:" + getPackageName())));
                    } catch (RuntimeException ignored) {
                    }
                })
                .setNegativeButton("Not now", null)
                .show();
    }

    @Override
    protected void onNewIntent(Intent intent) {
        super.onNewIntent(intent);
        setIntent(intent);
        // Only an opening that brings it to the front counts: asked while it was already there,
        // it would stay and make the next opening by the player look like the PC's.
        if (!started) fromGame |= intent.getBooleanExtra(FROM_GAME, false);
    }

    @Override
    protected void onStart() {
        super.onStart();
        started = true;
        hideSystemBars();
        final boolean byUser = !fromGame && !screenWasOff;
        fromGame = screenWasOff = false;
        Bridge.get().setForeground(true, byUser);
    }

    private static boolean isVolume(int code) {
        return code == KeyEvent.KEYCODE_VOLUME_UP || code == KeyEvent.KEYCODE_VOLUME_DOWN;
    }

    /** Mientras la app esta al frente, el volumen es el control del juego, no el del telefono. */
    @Override
    public boolean onKeyDown(int code, KeyEvent event) {
        if (!isVolume(code)) return super.onKeyDown(code, event);
        if (event.getRepeatCount() == 0 && volumeKey == 0) {  // la repeticion de la tecla no cuenta, ni una segunda tecla
            volumeKey = code;
            volumeHeld = false;
            view.postDelayed(volumeHold, VOLUME_HOLD_MS);
        }
        return true;
    }

    @Override
    public boolean onKeyUp(int code, KeyEvent event) {
        if (!isVolume(code)) return super.onKeyUp(code, event);
        if (code == volumeKey) {
            view.removeCallbacks(volumeHold);
            if (!volumeHeld) view.button(code == KeyEvent.KEYCODE_VOLUME_UP ? Protocol.LEFT : Protocol.RIGHT, false);
            volumeKey = 0;
        }
        return true;
    }

    @Override
    protected void onStop() {
        super.onStop();
        started = false;
        view.removeCallbacks(volumeHold);  // una tecla que queda abajo al irse no manda nada
        volumeKey = 0;
        final PowerManager power = getSystemService(PowerManager.class);
        final boolean screenOff = power != null && !power.isInteractive();
        final boolean byUser = !hidingForGame && !screenOff && !isChangingConfigurations();
        if (screenOff) screenWasOff = true;
        hidingForGame = false;
        Bridge.get().setForeground(false, byUser);
    }

    @Override
    protected void onDestroy() {
        Bridge.get().detach(this);
        super.onDestroy();
    }

    /** Atras deja la app viva en el fondo, para que el PC la pueda traer otra vez. */
    @Override
    @SuppressWarnings("deprecation")
    public void onBackPressed() {
        moveTaskToBack(true);
    }

    @Override
    public void onWindowFocusChanged(boolean focus) {
        super.onWindowFocusChanged(focus);
        if (focus) hideSystemBars();
    }

    /** El PC pide el fondo: el usuario pulso T en el juego, o cerro el telefono del juego. */
    void hideForGame() {
        runOnUiThread(() -> {
            if (isFinishing()) return;
            hidingForGame = true;
            if (!moveTaskToBack(true)) hidingForGame = false;
        });
    }

    private void hideSystemBars() {
        final WindowInsetsController bars = getWindow().getInsetsController();
        if (bars == null) return;
        bars.hide(WindowInsets.Type.systemBars());
        bars.setSystemBarsBehavior(WindowInsetsController.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE);
    }
}
