package com.viceversa.app;

import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.app.PendingIntent;
import android.app.Service;
import android.content.Context;
import android.content.Intent;
import android.content.pm.ServiceInfo;
import android.os.Build;
import android.os.IBinder;

/**
 * Keeps the link to the game open while the app is in the background. Without it Android
 * freezes the app after a while (or ends it): the game's calls and messages then come late
 * or not at all, and the PC cannot tell whether the app is on the screen.
 * A small, silent notification shows while it runs (Android asks for one).
 * The PC also starts it with "am start-foreground-service" when the app is not connected.
 */
public final class BridgeService extends Service {
    private static final String CHANNEL = "game_link";
    private static final int ID = 2;

    static void start(Context context) {
        context.startForegroundService(new Intent(context, BridgeService.class));
    }

    @Override
    public void onCreate() {
        super.onCreate();
        NotificationChannel channel = new NotificationChannel(CHANNEL, "Game link", NotificationManager.IMPORTANCE_MIN);
        channel.setShowBadge(false);
        getSystemService(NotificationManager.class).createNotificationChannel(channel);
    }

    @Override
    public int onStartCommand(Intent intent, int flags, int startId) {
        Intent open = new Intent(this, MenuActivity.class).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK);
        Notification n = new Notification.Builder(this, CHANNEL)
                .setSmallIcon(android.R.drawable.stat_notify_sync_noanim)
                .setContentTitle("Game link is on")
                .setContentText("Calls and messages of the game come here.")
                .setOngoing(true)
                .setContentIntent(PendingIntent.getActivity(this, 0, open, PendingIntent.FLAG_IMMUTABLE))
                .build();
        if (Build.VERSION.SDK_INT >= 34) startForeground(ID, n, ServiceInfo.FOREGROUND_SERVICE_TYPE_SPECIAL_USE);
        else startForeground(ID, n);
        Bridge.get().start(this);
        return START_STICKY;  // Android starts it again if it had to end it
    }

    @Override
    public IBinder onBind(Intent intent) {
        return null;
    }
}
