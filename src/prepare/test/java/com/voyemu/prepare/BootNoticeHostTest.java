package com.voyemu.prepare;

import java.net.URL;
import java.net.URLClassLoader;
import java.nio.file.Files;
import java.nio.file.Path;
import java.util.ArrayList;
import java.util.List;

import javax.tools.ToolProvider;

/** Host Android doubles: only the private boot receipt survives a fresh process. */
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
        Files.writeString(path, "package " + pkg + "; public class " + type + " {" + body + "}");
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
        fixture(
                "android.R",
                "public static class drawable {public static final int sym_def_app_icon=7;}");
        fixture("android.content.Context", "public static final int MODE_PRIVATE=0;");
        fixture(
                "android.content.Intent",
                "public static final String"
                    + " ACTION_BOOT_COMPLETED=\"android.intent.action.BOOT_COMPLETED\"; String"
                    + " action; public Intent(String a){action=a;} public void"
                    + " setData(android.net.Uri data){} public String getAction(){return action;}");
        fixture(
                "android.net.Uri",
                "public static Uri fromParts(String a,String b,String c){return new Uri();}");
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
                """
                    public static final String ACTION_APPLICATION_DETAILS_SETTINGS="details";
                    public static class Global {
                        public static final String BOOT_COUNT="boot_count";
                        public static int boot;
                        public static int getInt(android.content.ContentResolver r,String key,int fallback){
                            if(!BOOT_COUNT.equals(key))throw new AssertionError();
                            if(r.deny)throw new SecurityException();
                            return boot<0?fallback:boot;
                        }
                    }
                """);
        fixture("android.content.ContentResolver", "public boolean deny;");
        fixture(
                "android.content.SharedPreferences",
                """
                    public static int[] disk;
                    public int getInt(String key,int fallback){return disk[0]<0?fallback:disk[0];}
                    public SharedPreferences edit(){return this;}
                    private int pending;
                    public SharedPreferences putInt(String key,int value){pending=value;return this;}
                    public void apply(){disk[0]=pending; disk[1]++;}
                """);
        fixture(
                "android.app.Notification",
                """
                    public static final int GROUP_ALERT_SUMMARY=1;
                    public static class Builder { public String group; public int alert; public boolean once;
                        public int icon; public PendingIntent action; public Builder setColor(int color){return this;} public Builder setSmallIcon(int v){icon=v;return this;}
                        public Builder setContentTitle(String s){return this;} public Builder setContentText(String s){return this;} public Builder setContentIntent(PendingIntent a){action=a;return this;}
                        public Builder setOnlyAlertOnce(boolean value){once=value;return this;}
                        public Builder setGroup(String v){group=v;return this;} public Builder setGroupAlertBehavior(int v){alert=v;return this;}}
                """);
        fixture(
                "android.app.Service",
                """
                    public int icon=99; public Service getApplicationInfo(){return this;}
                    public CharSequence loadLabel(Object pm){return getPackageName();}
                    public Object getPackageManager(){return null;} public String getPackageName(){return "test";}
                    public String getString(int id,CharSequence s){return s.toString();} public int getColor(int id){return id;}
                    public android.content.ContentResolver resolver=new android.content.ContentResolver();
                    public android.content.ContentResolver getContentResolver(){return resolver;}
                    public boolean fail;
                    public android.content.SharedPreferences getSharedPreferences(String name,int mode){
                        if(mode!=0||!"com.voyemu.ivoka.boot".equals(name))throw new AssertionError();
                        if(fail)throw new IllegalStateException();
                        return new android.content.SharedPreferences();
                    }
                """);
    }

    private void run(String source) throws Exception {
        prepareFixtures(source);
        fixture(
                "android.app.Run",
                """
                    static void check(Service s, boolean quiet) {
                        Notification.Builder b = new Notification.Builder();
                        com.voyemu.ivoka.BootNotice.prepare(s,b);
                        if (quiet) {
                            if(!"com.voyemu.ivoka.boot".equals(b.group)||b.alert!=1||!b.once||b.icon!=(s.icon==0?7:99))throw new AssertionError("not quiet");
                            if(!PendingIntent.fail&&android.content.res.Resources.id!=0&&b.action==null)throw new AssertionError("no details");
                        } else if(b.group!=null||b.alert!=0||b.once||b.icon!=0||b.action!=null)throw new AssertionError("not stock");
                    }
                    public static void run(String mode,int count,int[] disk,boolean quiet) {
                        android.content.SharedPreferences.disk=disk;
                        android.provider.Settings.Global.boot=count;
                        var boot=new android.content.Intent(android.content.Intent.ACTION_BOOT_COMPLETED);
                        Service s=new Service();
                        if(!mode.equals("restore"))com.voyemu.ivoka.BootNotice.requested();
                        switch(mode){
                            case "launcher", "manual", "restore" -> {}
                            case "other" -> com.voyemu.ivoka.BootNotice.received(new android.content.Intent("other"));
                            case "null" -> com.voyemu.ivoka.BootNotice.received(null);
                            default -> com.voyemu.ivoka.BootNotice.received(boot);
                        }
                        com.voyemu.ivoka.BootNotice.created(s);
                        switch(mode){
                            case "icon" -> s.icon=0;
                            case "resource" -> android.content.res.Resources.id=0;
                            case "action" -> PendingIntent.fail=true;
                            case "uid" -> android.os.Process.uid=101000;
                            case "denied" -> s.resolver.deny=true;
                            case "storage" -> s.fail=true;
                            case "duplicate" -> com.voyemu.ivoka.BootNotice.received(boot);
                        }
                        check(new Service(),false);
                        check(s,quiet);
                        check(s,quiet);
                        if(mode.equals("launcher")){
                            com.voyemu.ivoka.BootNotice.received(null);
                            com.voyemu.ivoka.BootNotice.received(new android.content.Intent("other"));
                            Service before=s;
                            s=new Service();
                            com.voyemu.ivoka.BootNotice.created(s);
                            check(before,false);
                            check(s,true);
                            com.voyemu.ivoka.BootNotice.received(boot);
                        }
                        check(s,quiet);
                        Service restarted=new Service();
                        com.voyemu.ivoka.BootNotice.created(restarted);
                        check(restarted,false);
                        check(s,false);
                    }
                """);

        if (ToolProvider.getSystemJavaCompiler().run(null, null, null, args.toArray(String[]::new))
                != 0) {
            throw new IllegalStateException();
        }

        for (String first : List.of("launcher", "boot")) {
            int[] disk = {-1, 0};

            for (int count = 1; count <= 3; count++) {
                process(first, count, disk, true);

                for (String later : List.of("manual", "restore", "other", "null", "duplicate")) {
                    process(later, count, disk, false);
                }

                if (disk[0] != count || disk[1] != count) {
                    throw new AssertionError("Wrong receipt or redundant write");
                }
            }
        }

        for (String mode :
                List.of("icon", "resource", "action", "denied", "storage", "duplicate")) {
            process(mode, 4, new int[] {3, 0}, true);
        }

        process("boot", -1, new int[] {3, 0}, true);
        process("manual", -1, new int[] {3, 0}, false);
        process("uid", 4, new int[] {3, 0}, false);
        process("restore", 4, new int[] {3, 0}, false);
    }

    private void process(String scenario, int boot, int[] disk, boolean quiet) throws Exception {
        try (var loader =
                new URLClassLoader(
                        new URL[] {dir.toUri().toURL()}, ClassLoader.getPlatformClassLoader())) {
            loader.loadClass("android.app.Run")
                    .getMethod("run", String.class, int.class, int[].class, boolean.class)
                    .invoke(null, scenario, boot, disk, quiet);
        } catch (ReflectiveOperationException e) {
            throw new LinkageError(scenario + " boot=" + boot, e);
        }
    }
}
