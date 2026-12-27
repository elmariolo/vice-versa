package com.viceversa.app;

import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.app.PendingIntent;
import android.content.pm.ShortcutManager;
import android.content.Context;
import android.content.Intent;
import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.media.AudioAttributes;
import android.media.MediaPlayer;
import android.media.RingtoneManager;
import android.net.Uri;
import android.util.Log;

import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.util.ArrayList;
import java.util.HashMap;
import java.util.HashSet;
import java.util.List;
import java.util.Map;
import java.util.Set;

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
        long icon;
    }

    private static final class Notice {
        int uid;
        String header, body;
        long when;
        long appIcon, contactIcon;
    }

    /** The game's pictures (app icons, contact pictures) by id, as the link sends them. */
    private final Map<Long, Bitmap> icons = new HashMap<>();

    private final Context context;
    private final NotificationManager manager;
    private final Map<Integer, Notice> notices = new HashMap<>();
    private Call call;
    private MediaPlayer ring;
    private MediaPlayer preview;     // a ringtone tried in the phone's Settings
    private boolean ringIsGame;      // the ring that plays is the game's own ringtone
    private final Map<Integer, File> gameRings = new HashMap<>();  // cue -> its file, as the link has it
    private int gameRingCue;         // the ringtone the game made last, and when
    private long gameRingAt;
    /** The game makes its ringtone's sound a few seconds before the call screen: that long it counts. */
    private static final long GAME_RING_FOR_MS = 20000;

    GameAlerts(Context context) {
        this.context = context.getApplicationContext();
        manager = this.context.getSystemService(NotificationManager.class);
        // Version 5 made the game's senders into conversations: they go away.
        try {
            ShortcutManager shortcuts = this.context.getSystemService(ShortcutManager.class);
            if (shortcuts != null) shortcuts.removeAllDynamicShortcuts();
        } catch (RuntimeException ignored) {
        }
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
        stopPreview();
        onCall(0, "", "", 0);
    }

    // --- calls --------------------------------------------------------------------------------

    synchronized void onCall(int state, String caller, String status, long icon) {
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
        c.icon = icon;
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
                .setLargeIcon(icons.get(call.icon))
                .setOngoing(true)
                .setOnlyAlertOnce(true)
                .setContentIntent(openApp());
        post(null, CALL_ID, b.build());
    }

    private void startRing() {
        stopRing();
        stopPreview();
        File game = gameRings.get(gameRingCue);
        if (game != null && System.currentTimeMillis() - gameRingAt < GAME_RING_FOR_MS) {
            ring = play(Uri.fromFile(game), AudioAttributes.USAGE_NOTIFICATION_RINGTONE, true);
            ringIsGame = ring != null;
        }
        if (ring == null)
            ring = play(RingtoneManager.getDefaultUri(RingtoneManager.TYPE_RINGTONE), AudioAttributes.USAGE_NOTIFICATION_RINGTONE, true);
    }

    // --- the game's ringtones ---------------------------------------------------------------
    // Kept in the app's files as ringtone_<cue>_<FNV-1a>.opus: a file the link has changed is asked for again.

    private File ringFile(int cue, int sum) {
        return new File(context.getFilesDir(), String.format("ringtone_%08x_%08x.opus", cue, sum));
    }

    /** The link's list of the game's ringtones: the answer is the ones this app does not have. */
    synchronized int[] onRingtoneList(int[] cues, int[] sums, int[] sizes) {
        gameRings.clear();
        List<Integer> need = new ArrayList<>();
        Set<String> keep = new HashSet<>();
        for (int i = 0; i < cues.length; i++) {
            File f = ringFile(cues[i], sums[i]);
            keep.add(f.getName());
            if (f.isFile() && f.length() == (sizes[i] & 0xFFFFFFFFL)) gameRings.put(cues[i], f);
            else need.add(cues[i]);
        }
        File[] old = context.getFilesDir().listFiles((dir, name) -> name.startsWith("ringtone_") && !keep.contains(name));
        if (old != null) for (File f : old) f.delete();
        int[] out = new int[need.size()];
        for (int i = 0; i < out.length; i++) out[i] = need.get(i);
        return out;
    }

    /** One of the game's ringtones, as the link has it. */
    synchronized void onRingtone(int cue, int sum, byte[] data, int at, int size) {
        File f = ringFile(cue, sum);
        try (FileOutputStream out = new FileOutputStream(f)) {
            out.write(data, at, size);
        } catch (IOException e) {
            Log.w(TAG, "could not keep the game's ringtone", e);
            f.delete();
            return;
        }
        gameRings.put(cue, f);
    }

    /** The game made the sound of one of its ringtones: the call that comes next rings with it. */
    synchronized void onRingtonePlay(int cue) {
        gameRingCue = cue;
        gameRingAt = System.currentTimeMillis();
        // The call already rings with the phone's own ringtone: it changes to the game's.
        if (call != null && call.state == 1 && ring != null && !ringIsGame) startRing();
    }

    /** A ringtone tried in the phone's Settings: it plays once, with no call screen. 0 stops it. */
    synchronized void onRingtonePreview(int cue) {
        stopPreview();
        File f = cue != 0 ? gameRings.get(cue) : null;
        if (f == null || ring != null) return;  // a real call rings: it goes first
        MediaPlayer p = new MediaPlayer();
        try {
            p.setAudioAttributes(new AudioAttributes.Builder().setUsage(AudioAttributes.USAGE_NOTIFICATION_RINGTONE)
                    .setContentType(AudioAttributes.CONTENT_TYPE_SONIFICATION).build());
            p.setDataSource(context, Uri.fromFile(f));
            p.setOnCompletionListener(done -> {
                synchronized (GameAlerts.this) {
                    if (preview == done) preview = null;
                }
                done.release();
            });
            p.prepare();
            p.start();
            preview = p;
        } catch (IOException | IllegalStateException | IllegalArgumentException | SecurityException e) {
            p.release();
        }
    }

    private void stopPreview() {
        if (preview == null) return;
        try {
            preview.stop();
        } catch (IllegalStateException ignored) {
        }
        preview.release();
        preview = null;
    }

    private void stopRing() {
        if (ring == null) return;
        try {
            ring.stop();
        } catch (IllegalStateException ignored) {
        }
        ring.release();
        ring = null;
        ringIsGame = false;
    }

    // --- notifications ------------------------------------------------------------------------

    synchronized void onNotice(int uid, String header, String body, long appIcon, long contactIcon) {
        Notice n = new Notice();
        n.uid = uid;
        n.appIcon = appIcon;
        n.contactIcon = contactIcon;
        n.header = clean(header);
        n.body = clean(body);
        n.when = System.currentTimeMillis();
        notices.put(uid, n);
        postNotice(n);
        play(RingtoneManager.getDefaultUri(RingtoneManager.TYPE_NOTIFICATION), AudioAttributes.USAGE_NOTIFICATION, false);
    }

    /** One of the game's pictures. A notification or call already shown with it gets it now. */
    synchronized void onIcon(long id, byte[] data, int at, int size) {
        Bitmap bitmap = BitmapFactory.decodeByteArray(data, at, size);
        if (bitmap == null) return;
        icons.put(id, bitmap);
        if (call != null && call.icon == id) postCall();
        for (Notice n : notices.values())
            if (n.contactIcon == id || n.appIcon == id) postNotice(n);
    }

    /** The game took it away from its list. The phone keeps it until the player looks at it. */
    synchronized void onNoticeGone(int uid) {
        notices.remove(uid);
    }

    /** The game's app icon of its SMS messages: their notifications show the contact's picture. */
    private static final long SMS_ICON = 0x3656CF6A2E116706L;

    // The picture on the right: an SMS, or a notification with no app icon, shows the contact's
    // picture; any other notification its app icon.
    private void postNotice(Notice n) {
        final Bitmap right = icons.get(n.appIcon == 0 || n.appIcon == SMS_ICON ? n.contactIcon : n.appIcon);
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
        if (right != null) b.setLargeIcon(right);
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
