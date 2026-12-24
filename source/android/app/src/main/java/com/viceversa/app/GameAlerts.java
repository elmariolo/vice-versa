package com.viceversa.app;

import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.app.PendingIntent;
import android.content.Context;
import android.content.Intent;
import android.media.AudioAttributes;
import android.media.MediaPlayer;
import android.media.RingtoneManager;
import android.net.Uri;
import android.util.Log;

import java.io.IOException;
import java.util.HashMap;
import java.util.Map;

/**
 * The calls and notifications of the game's phone, shown as notifications of this app.
 * A call rings with the phone's own ringtone, a notification sounds like the phone's own.
 */
final class GameAlerts {
    private static final String TAG = "Vice-Versa";
    private static final String CALLS = "game_calls", NOTICES = "game_notifications";
    private static final int CALL_ID = 1;
    private static final String NOTICE_TAG = "notice";

    private static final class Call {
        int state;
        String caller, status;
    }

    private static final class Notice {
        int uid;
        String header, body;
        long when;
    }

    private final Context context;
    private final NotificationManager manager;
    private final Map<Integer, Notice> notices = new HashMap<>();
    private Call call;
    private MediaPlayer ring;

    GameAlerts(Context context) {
        this.context = context.getApplicationContext();
        manager = this.context.getSystemService(NotificationManager.class);
        // The app plays the sounds itself (the ring stops with the call): the channels are silent.
        NotificationChannel calls = new NotificationChannel(CALLS, "Game calls", NotificationManager.IMPORTANCE_HIGH);
        calls.setSound(null, null);
        calls.enableVibration(true);
        NotificationChannel messages = new NotificationChannel(NOTICES, "Game messages", NotificationManager.IMPORTANCE_HIGH);
        messages.setSound(null, null);
        messages.enableVibration(true);
        manager.createNotificationChannel(calls);
        manager.createNotificationChannel(messages);
    }

    /** The link is gone: nobody can say when the call ends, so it ends now. */
    synchronized void disconnected() {
        onCall(0, "", "");
    }

    // --- calls --------------------------------------------------------------------------------

    synchronized void onCall(int state, String caller, String status) {
        if (state == 0) {
            stopRing();
            if (call != null) manager.cancel(CALL_ID);
            call = null;
            return;
        }
        final boolean rings = state == 1 && (call == null || call.state != 1);
        Call c = new Call();
        c.state = state;
        c.caller = clean(caller);
        c.status = clean(status);
        call = c;
        postCall();
        if (rings) startRing();
        else if (state != 1) stopRing();
    }

    private void postCall() {
        Notification.Builder b = new Notification.Builder(context, CALLS)
                .setSmallIcon(android.R.drawable.sym_call_incoming)
                .setContentTitle(call.caller.isEmpty() ? (call.state == 1 ? "Incoming call" : "Call") : call.caller)
                .setContentText(call.status.isEmpty() && call.state == 1 ? "Take out the phone in the game to answer" : call.status)
                .setCategory(Notification.CATEGORY_CALL)
                .setOngoing(true)
                .setOnlyAlertOnce(true)
                .setContentIntent(openApp());
        post(null, CALL_ID, b.build());
    }

    private void startRing() {
        stopRing();
        ring = play(RingtoneManager.getDefaultUri(RingtoneManager.TYPE_RINGTONE), AudioAttributes.USAGE_NOTIFICATION_RINGTONE, true);
    }

    private void stopRing() {
        if (ring == null) return;
        try {
            ring.stop();
        } catch (IllegalStateException ignored) {
        }
        ring.release();
        ring = null;
    }

    // --- notifications ------------------------------------------------------------------------

    synchronized void onNotice(int uid, String header, String body) {
        Notice n = new Notice();
        n.uid = uid;
        n.header = clean(header);
        n.body = clean(body);
        n.when = System.currentTimeMillis();
        notices.put(uid, n);
        postNotice(n);
        play(RingtoneManager.getDefaultUri(RingtoneManager.TYPE_NOTIFICATION), AudioAttributes.USAGE_NOTIFICATION, false);
    }

    /** The game took it away from its list. The phone keeps it until the player looks at it. */
    synchronized void onNoticeGone(int uid) {
        notices.remove(uid);
    }

    private void postNotice(Notice n) {
        Notification.Builder b = new Notification.Builder(context, NOTICES)
                .setSmallIcon(android.R.drawable.sym_action_chat)
                .setContentTitle(n.header)
                .setContentText(n.body)
                .setStyle(new Notification.BigTextStyle().bigText(n.body))
                .setCategory(Notification.CATEGORY_MESSAGE)
                .setWhen(n.when)
                .setShowWhen(true)
                .setOnlyAlertOnce(true)
                .setAutoCancel(true)
                .setContentIntent(openApp());
        post(NOTICE_TAG, n.uid, b.build());
    }

    // --- shared -------------------------------------------------------------------------------

    /** The game's texts can hold its own marks, like ~BLIP_EMOJI_HEART~. */
    private static String clean(String text) {
        return text == null ? "" : text.replaceAll("~[A-Za-z0-9_:]+~", "").replaceAll("\\s+", " ").trim();
    }

    private PendingIntent openApp() {
        Intent open = new Intent(context, MenuActivity.class).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK);
        return PendingIntent.getActivity(context, 0, open, PendingIntent.FLAG_IMMUTABLE | PendingIntent.FLAG_UPDATE_CURRENT);
    }

    private void post(String tag, int id, Notification n) {
        try {
            manager.notify(tag, id, n);
        } catch (SecurityException e) {
            Log.w(TAG, "no permission for notifications");
        }
    }

    private MediaPlayer play(Uri uri, int usage, boolean loop) {
        if (uri == null) return null;
        MediaPlayer p = new MediaPlayer();
        try {
            p.setAudioAttributes(new AudioAttributes.Builder().setUsage(usage)
                    .setContentType(AudioAttributes.CONTENT_TYPE_SONIFICATION).build());
            p.setDataSource(context, uri);
            p.setLooping(loop);
            if (!loop) p.setOnCompletionListener(MediaPlayer::release);
            p.prepare();
            p.start();
            return p;
        } catch (IOException | IllegalStateException | IllegalArgumentException | SecurityException e) {
            p.release();
            return null;
        }
    }
}
