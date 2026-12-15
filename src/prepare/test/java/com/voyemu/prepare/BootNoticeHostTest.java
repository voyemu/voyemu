package com.voyemu.prepare;

import java.net.URL;
import java.net.URLClassLoader;
import java.nio.file.Files;
import java.nio.file.Path;
import java.util.ArrayList;
import java.util.List;

import javax.tools.ToolProvider;

/** Host Android doubles: each scenario starts with a fresh process's static state. */
public final class BootNoticeHostTest {
    private final List<String> args = new ArrayList<>();
    private final Path dir;

    private BootNoticeHostTest(Path dir) {
        this.dir = dir;
    }

    private void fixture(String name, String body) throws Exception {
        Path path = dir.resolve(name.replace('.', '/') + ".java");

        Files.createDirectories(path.getParent());
        String pkg = name.substring(0, name.lastIndexOf('.'));
        String type = name.substring(pkg.length() + 1);
        String interfaces = type.equals("Cursor") ? " implements AutoCloseable" : "";
        Files.writeString(
                path, "package " + pkg + "; public class " + type + interfaces + " {" + body + "}");
        args.add(path.toString());
    }

    public static void main(String[] args) throws Exception {
        new BootNoticeHostTest(Files.createDirectory(Path.of(args[0]))).run(args[1]);
    }

    private void prepareFixtures(String source) throws Exception {
        args.addAll(List.of("-d", dir.toString(), "-g:none", "-proc:none", source));
        fixture(
                "android.os.Process",
                "public static final int SYSTEM_UID=1000; public static int uid=1000; public static"
                        + " int myUid(){return uid;}");
        fixture("android.os.Looper", "public static Looper getMainLooper(){return new Looper();}");
        fixture(
                "android.os.Handler",
                "public Handler(Looper l){} public static Runnable end; public boolean"
                        + " post(Runnable r){end=r;return true;}");
        fixture(
                "android.content.Intent",
                "public static final String"
                    + " ACTION_BOOT_COMPLETED=\"android.intent.action.BOOT_COMPLETED\"; String"
                    + " action; public Intent(String a){action=a;} public void"
                    + " setData(android.net.Uri data){} public String getAction(){return action;}");
        fixture(
                "android.net.Uri",
                "public String scheme=\"content\", authority=\"media\","
                    + " path=\"/internal/audio/media/123\"; public static Uri fromParts(String"
                    + " a,String b,String c){return new Uri();} public String getScheme(){return"
                    + " scheme;} public String getAuthority(){return authority;} public String"
                    + " getPath(){return path;}");
        fixture(
                "android.content.res.Resources",
                "public static int id=42; public static Resources getSystem(){return new"
                    + " Resources();} public int getIdentifier(String a,String b,String c){return"
                    + " id;}");
        fixture(
                "android.app.PendingIntent",
                "public static boolean fail; public static final int FLAG_IMMUTABLE=1; public"
                        + " static PendingIntent getActivity(Service s,int n,android.content.Intent"
                        + " intent,int flags){if(fail)throw new SecurityException();return new"
                        + " PendingIntent();}");
        fixture(
                "android.provider.Settings",
                "public static final String ACTION_APPLICATION_DETAILS_SETTINGS=\"details\"; public"
                        + " static class System {public static final android.net.Uri"
                        + " DEFAULT_NOTIFICATION_URI = new android.net.Uri();}");
        fixture(
                "android.provider.MediaStore",
                "public static class Audio {public static class Media {public static final String"
                        + " DISPLAY_NAME=\"_display_name\",IS_NOTIFICATION=\"is_notification\";}}");
        fixture(
                "android.media.RingtoneManager",
                "public static final int TYPE_NOTIFICATION=2; public static android.net.Uri uri=new"
                    + " android.net.Uri(); public static android.net.Uri"
                    + " getActualDefaultRingtoneUri(android.app.Service s,int t){if(t!=2)throw new"
                    + " AssertionError();return uri;}");
        fixture(
                "android.database.Cursor",
                """
                    public int count=1,notification=1; public String name="pixiedust.ogg"; public boolean closed;
                    public int getCount(){return count;} public boolean moveToFirst(){return count>0;}
                    public String getString(int n){if(n!=0)throw new AssertionError();return name;}
                    public int getInt(int n){if(n!=1)throw new AssertionError();return notification;}
                    public void close(){closed=true;}
                """);
        fixture(
                "android.content.ContentResolver",
                """
                    public android.database.Cursor cursor=new android.database.Cursor(); public boolean deny; public int reads;
                    public android.database.Cursor query(android.net.Uri uri,String[] cols,String a,String[] b,String c){
                        reads++; if (deny) throw new SecurityException();
                        if(uri!=android.media.RingtoneManager.uri||!java.util.Arrays.equals(cols,new String[]{"_display_name","is_notification"}))throw new AssertionError();
                        return cursor;}
                """);
        fixture(
                "android.app.Notification",
                """
                    public static final int GROUP_ALERT_SUMMARY=1;
                    public static class Builder { public String group; public int alert;
                        public int icon; public PendingIntent action; public Builder setColor(int color){return this;} public Builder setSmallIcon(int v){icon=v;return this;}
                        public Builder setContentTitle(String s){return this;} public Builder setContentText(String s){return this;} public Builder setContentIntent(PendingIntent a){action=a;return this;}
                        public Builder setGroup(String v){group=v;return this;} public Builder setGroupAlertBehavior(int v){alert=v;return this;}}
                """);
        fixture(
                "android.app.NotificationChannel",
                """
                    public boolean user,important,vibrate,light;public int importance=3; public android.net.Uri sound=android.provider.Settings.System.DEFAULT_NOTIFICATION_URI;
                    public boolean hasUserSetSound(){return user;} public boolean hasUserSetImportance(){return important;}
                    public int getImportance(){return importance;} public boolean shouldVibrate(){return vibrate;} public boolean shouldShowLights(){return light;}
                    public android.net.Uri getSound(){return sound;}
                """);
        fixture(
                "android.app.NotificationManager",
                "public static final int IMPORTANCE_DEFAULT=3; public NotificationChannel"
                        + " channel=new NotificationChannel(); public NotificationChannel"
                        + " getNotificationChannel(String id){if(!id.equals(\"40\"))throw new"
                        + " AssertionError();return channel;}");
        fixture(
                "android.app.Service",
                "public int icon=99; public Service getApplicationInfo(){return this;} public"
                    + " CharSequence loadLabel(Object pm){return getPackageName();} public Object"
                    + " getPackageManager(){return null;} public String getPackageName(){return"
                    + " \"test\";} public String getString(int id,CharSequence s){return"
                    + " s.toString();} public int getColor(int id){return id;} public"
                    + " NotificationManager manager=new NotificationManager(); public"
                    + " android.content.ContentResolver resolver=new"
                    + " android.content.ContentResolver(); public <T> T getSystemService(Class<T>"
                    + " t){return t.cast(manager);} public android.content.ContentResolver"
                    + " getContentResolver(){return resolver;}");
    }

    private void run(String source) throws Exception {
        prepareFixtures(source);
        fixture(
                "android.app.Run",
                """
                    static void check(Service s, boolean quiet) {
                        Notification.Builder b = new Notification.Builder();
                        com.voyemu.ivoka.BootNotice.prepare(s,b);
                        if(quiet ? !"com.voyemu.ivoka.boot".equals(b.group)||b.alert!=1||b.icon!=99||b.action==null : b.group!=null||b.alert!=0||b.icon!=0||b.action!=null)throw new AssertionError();
                    }
                    public static void run(String mode) {
                        Service s=new Service(); NotificationChannel c=s.manager.channel;
                        var boot=new android.content.Intent(android.content.Intent.ACTION_BOOT_COMPLETED);
                        if(!mode.equals("restore"))com.voyemu.ivoka.BootNotice.requested();
                        if(mode.equals("service-first"))com.voyemu.ivoka.BootNotice.created(s);
                        if(mode.equals("late"))android.os.Handler.end.run();
                        if(!mode.equals("manual"))com.voyemu.ivoka.BootNotice.received(mode.equals("wrong-action")?new android.content.Intent("other"):boot);
                        if(mode.equals("duplicate"))com.voyemu.ivoka.BootNotice.received(boot);
                        if(mode.equals("delayed"))android.os.Handler.end.run();
                        com.voyemu.ivoka.BootNotice.created(s);
                        switch(mode){
                            case "icon" -> s.icon=0;
                            case "resource" -> android.content.res.Resources.id=0;
                            case "action" -> PendingIntent.fail=true;
                            case "uid" -> android.os.Process.uid=101000;
                            case "instance" -> s=new Service();
                            case "service-twice" -> com.voyemu.ivoka.BootNotice.created(s);
                            case "no-channel" -> s.manager.channel=null;
                            case "silent" -> c.sound=null;
                            case "custom" -> c.sound=new android.net.Uri();
                            case "user" -> c.user=true;
                            case "importance" -> c.importance=4;
                            case "user-importance" -> c.important=true;
                            case "vibrate" -> c.vibrate=true;
                            case "light" -> c.light=true;
                            case "unknown" -> android.media.RingtoneManager.uri=null;
                            case "external" -> android.media.RingtoneManager.uri.path="/external/audio/media/123";
                            case "wrong-file" -> s.resolver.cursor.name="another.ogg";
                            case "music" -> s.resolver.cursor.notification=0;
                            case "ambiguous" -> s.resolver.cursor.count=2;
                            case "missing" -> s.resolver.cursor=null;
                            case "denied" -> s.resolver.deny=true;
                        }
                        check(s,mode.equals("boot"));
                        if(mode.equals("boot")&&!s.resolver.cursor.closed)throw new AssertionError();
                        check(s,false);
                        Service restarted=new Service();com.voyemu.ivoka.BootNotice.created(restarted);check(restarted,false);
                        if(!mode.equals("restore")){
                            com.voyemu.ivoka.BootNotice.requested();com.voyemu.ivoka.BootNotice.received(boot);
                            com.voyemu.ivoka.BootNotice.created(restarted);check(restarted,false);
                        }
                        if(restarted.resolver.reads!=0)throw new AssertionError();
                    }
                """);

        if (ToolProvider.getSystemJavaCompiler().run(null, null, null, args.toArray(String[]::new))
                != 0) {
            throw new IllegalStateException();
        }

        for (String scenario :
                new String[] {
                    "boot", "manual", "restore", "wrong-action", "service-first", "late",
                    "delayed", "duplicate", "uid", "instance", "service-twice", "no-channel",
                    "silent", "custom", "user", "importance", "user-importance", "vibrate",
                    "light", "unknown", "external", "wrong-file", "music", "ambiguous",
                    "missing", "denied", "icon", "resource", "action"
                }) {
            try (var loader =
                    new URLClassLoader(
                            new URL[] {dir.toUri().toURL()},
                            ClassLoader.getPlatformClassLoader())) {
                loader.loadClass("android.app.Run")
                        .getMethod("run", String.class)
                        .invoke(null, scenario);
            } catch (ReflectiveOperationException e) {
                throw new LinkageError(scenario, e);
            }
        }
    }
}
