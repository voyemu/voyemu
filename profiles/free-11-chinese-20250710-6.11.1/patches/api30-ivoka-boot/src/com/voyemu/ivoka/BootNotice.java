package com.voyemu.ivoka;

import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.app.PendingIntent;
import android.app.Service;
import android.content.Intent;
import android.content.res.Resources;
import android.database.Cursor;
import android.media.RingtoneManager;
import android.net.Uri;
import android.os.Handler;
import android.os.Looper;
import android.os.Process;
import android.provider.MediaStore;
import android.provider.Settings;

@SuppressWarnings("ReferenceEquality") // Only the first WindowService instance at boot qualifies.
public final class BootNotice {
    private static boolean started;
    private static boolean waiting;
    private static boolean boot;
    private static Service first;

    private BootNotice() {}

    // These lifecycle callbacks all run on the main thread. Do not carry eligibility past the
    // callbacks already queued when Application.onCreate returns from the service request.
    public static void requested() {
        if (started) {
            clear();

            return;
        }

        started = true;
        waiting = new Handler(Looper.getMainLooper()).post(BootNotice::clear);
    }

    private static void clear() {
        waiting = false;
        boot = false;
        first = null;
    }

    public static void received(Intent intent) {
        boot = waiting && intent != null && Intent.ACTION_BOOT_COMPLETED.equals(intent.getAction());
        waiting = false;
    }

    public static void created(Service service) {
        first = boot ? service : null;
        waiting = false;
        boot = false;
    }

    public static void prepare(Service service, Notification.Builder notice) {
        boolean initial = first == service;

        clear();

        if (initial
                && service != null
                && Process.myUid() == Process.SYSTEM_UID
                && defaultTone(service)
                && foregroundContent(service, notice)) {
            // Suppress alerting for this child alone, not the channel or the next service.
            notice.setGroup("com.voyemu.ivoka.boot")
                    .setGroupAlertBehavior(Notification.GROUP_ALERT_SUMMARY);
        }
    }

    // API 30 replaces an iconless foreground notification, losing its group. Supply the
    // same localized running-app notice and details action as ServiceRecord.postNotification.
    private static boolean foregroundContent(Service service, Notification.Builder notice) {
        try {
            Resources system = Resources.getSystem();
            int icon = service.getApplicationInfo().icon;
            int title = system.getIdentifier("app_running_notification_title", "string", "android");
            int text = system.getIdentifier("app_running_notification_text", "string", "android");
            int accent =
                    system.getIdentifier("system_notification_accent_color", "color", "android");

            if (icon == 0 || title == 0 || text == 0 || accent == 0) {
                return false;
            }

            CharSequence label =
                    service.getApplicationInfo().loadLabel(service.getPackageManager());
            String heading = service.getString(title, label);
            String description = service.getString(text, label);
            int color = service.getColor(accent);
            Intent details = new Intent(Settings.ACTION_APPLICATION_DETAILS_SETTINGS);

            details.setData(Uri.fromParts("package", service.getPackageName(), null));

            PendingIntent action =
                    PendingIntent.getActivity(service, 0, details, PendingIntent.FLAG_IMMUTABLE);

            if (action == null) {
                return false;
            }

            notice.setColor(color)
                    .setContentTitle(heading)
                    .setContentText(description)
                    .setContentIntent(action)
                    .setSmallIcon(icon);

            return true;
        } catch (RuntimeException unavailable) {
            // checkstyle-allow IllegalCatch: keep the framework fallback on resource or Binder
            // errors
            return false;
        }
    }

    private static boolean defaultTone(Service service) {
        try {
            NotificationManager manager = service.getSystemService(NotificationManager.class);
            NotificationChannel channel = manager.getNotificationChannel("40");

            return channel != null
                    && !channel.hasUserSetSound()
                    && !channel.hasUserSetImportance()
                    && channel.getImportance() == NotificationManager.IMPORTANCE_DEFAULT
                    && !channel.shouldVibrate()
                    && !channel.shouldShowLights()
                    && Settings.System.DEFAULT_NOTIFICATION_URI.equals(channel.getSound())
                    && isPixieDust(service);
        } catch (RuntimeException unavailable) {
            // checkstyle-allow IllegalCatch: any provider or Binder failure must preserve OEM sound
            return false;
        }
    }

    private static boolean isPixieDust(Service service) {
        Uri uri =
                RingtoneManager.getActualDefaultRingtoneUri(
                        service, RingtoneManager.TYPE_NOTIFICATION);

        if (uri == null
                || !"content".equals(uri.getScheme())
                || !"media".equals(uri.getAuthority())
                || !uri.getPath().matches("/internal/audio/media/[0-9]+")) {
            return false;
        }

        String[] columns = {
            MediaStore.Audio.Media.DISPLAY_NAME, MediaStore.Audio.Media.IS_NOTIFICATION
        };

        try (Cursor result = service.getContentResolver().query(uri, columns, null, null, null)) {
            return result != null
                    && result.getCount() == 1
                    && result.moveToFirst()
                    && "pixiedust.ogg".equals(result.getString(0))
                    && result.getInt(1) == 1;
        }
    }
}
