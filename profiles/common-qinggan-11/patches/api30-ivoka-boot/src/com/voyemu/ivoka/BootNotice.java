package com.voyemu.ivoka;

import android.app.Notification;
import android.app.PendingIntent;
import android.app.Service;
import android.content.Context;
import android.content.Intent;
import android.content.SharedPreferences;
import android.content.res.Resources;
import android.net.Uri;
import android.os.Process;
import android.provider.Settings;

import java.lang.ref.WeakReference;

@SuppressWarnings("ReferenceEquality") // Only the WindowService that owns this notice qualifies.
public final class BootNotice {
    private static final String GROUP = "com.voyemu.ivoka.boot";
    private static boolean requested;
    private static boolean received;
    private static WeakReference<Service> current;
    private static boolean startupNotice;

    private BootNotice() {}

    // The main thread may deliver BOOT_COMPLETED either side of the foreground publication.
    // Neither sys.boot_completed nor draining the main queue establishes Ivoka readiness.
    public static void requested() {
        requested = true;
    }

    public static void received(Intent intent) {
        if (intent != null && Intent.ACTION_BOOT_COMPLETED.equals(intent.getAction())) {
            received = true;
        }
    }

    public static void created(Service service) {
        // A recreation before the receiver is still startup. After it, only updates of the
        // original service's foreground notice retain its alert policy.
        startupNotice = startupNotice && !received;
        current = new WeakReference<>(service);
    }

    public static void prepare(Service service, Notification.Builder notice) {
        if (service == null
                || current == null
                || current.get() != service
                || Process.myUid() != Process.SYSTEM_UID) {
            return;
        }

        if (requested) {
            requested = false;
            startupNotice = firstPublication(service);
        }

        if (startupNotice) {
            // API 30 replaces an iconless FGS notice, dropping both group and alert flags.
            int icon = service.getApplicationInfo().icon;

            notice.setSmallIcon(icon != 0 ? icon : android.R.drawable.sym_def_app_icon)
                    .setGroup(GROUP)
                    .setGroupAlertBehavior(Notification.GROUP_ALERT_SUMMARY)
                    .setOnlyAlertOnce(true);
            foregroundContent(service, notice);
        }
    }

    // A process restart, APK replacement or RAM restore is not a new Android boot. Record only
    // the boot number, never a channel preference. Do not wait for disk I/O before startForeground.
    private static boolean firstPublication(Service service) {
        try {
            int boot =
                    Settings.Global.getInt(
                            service.getContentResolver(), Settings.Global.BOOT_COUNT, -1);

            if (boot < 0) {
                return received;
            }

            SharedPreferences state = service.getSharedPreferences(GROUP, Context.MODE_PRIVATE);

            if (state.getInt("published", -1) == boot) {
                return false;
            }

            state.edit().putInt("published", boot).apply();

            return true;
        } catch (RuntimeException unavailable) {
            // checkstyle-allow IllegalCatch: storage and settings failures must not delay the FGS
            return received;
        }
    }

    // Keep the same localized running-app notice and details action as ServiceRecord.
    private static void foregroundContent(Service service, Notification.Builder notice) {
        try {
            Resources system = Resources.getSystem();
            int title = system.getIdentifier("app_running_notification_title", "string", "android");
            int text = system.getIdentifier("app_running_notification_text", "string", "android");
            int accent =
                    system.getIdentifier("system_notification_accent_color", "color", "android");

            if (title == 0 || text == 0 || accent == 0) {
                return;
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

            notice.setColor(color)
                    .setContentTitle(heading)
                    .setContentText(description)
                    .setContentIntent(action);
        } catch (RuntimeException unavailable) {
            // checkstyle-allow IllegalCatch: keep the valid quiet FGS even without details
        }
    }
}
