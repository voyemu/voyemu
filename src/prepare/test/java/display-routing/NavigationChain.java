package com.voyemu.output;

import static com.voyemu.output.NavigationOwnerHostTest.FOOTER;
import static com.voyemu.output.NavigationOwnerHostTest.HEADER;
import static com.voyemu.output.NavigationOwnerHostTest.REAR;
import static com.voyemu.output.NavigationOwnerHostTest.SECOND;
import static com.voyemu.output.NavigationOwnerHostTest.check;
import static com.voyemu.output.NavigationOwnerHostTest.display;
import static com.voyemu.output.NavigationOwnerHostTest.resumed;
import static com.voyemu.output.NavigationOwnerHostTest.serve;

import android.content.Context;
import android.os.Handler;
import android.os.ParcelFileDescriptor;
import android.os.ServiceManager;
import android.view.Display;
import android.view.View;
import android.view.WindowManager;
import android.view.WindowManager.LayoutParams;

import org.jf.dexlib2.Opcodes;
import org.jf.dexlib2.dexbacked.DexBackedDexFile;
import org.jf.dexlib2.iface.Method;
import org.jf.dexlib2.iface.instruction.Instruction;
import org.jf.dexlib2.iface.instruction.NarrowLiteralInstruction;
import org.jf.dexlib2.iface.instruction.OffsetInstruction;
import org.jf.dexlib2.iface.instruction.OneRegisterInstruction;
import org.jf.dexlib2.iface.instruction.ReferenceInstruction;
import org.jf.dexlib2.iface.instruction.ThreeRegisterInstruction;
import org.jf.dexlib2.iface.instruction.TwoRegisterInstruction;
import org.jf.dexlib2.iface.instruction.formats.Instruction35c;
import org.jf.dexlib2.iface.reference.FieldReference;
import org.jf.dexlib2.iface.reference.MethodReference;

import java.nio.charset.StandardCharsets;
import java.util.HashMap;
import java.util.List;
import java.util.Map;
import java.util.Objects;
import java.util.concurrent.atomic.AtomicInteger;

/** Run the pinned Launcher instructions through to the Android window boundary. */
public final class NavigationChain {
    private static final String MODEL = "Lcom/qinggan/app/launcher/LauncherModel";
    private static final String BAR = "Lcom/qinggan/mainlauncher/navigation/NavigationBar";
    private static final String VIDEO = "com.qinggan.app.video";
    private static final String ACTIVITY = VIDEO + ".activities.VideoMainActivity";
    private final Context app = new Context("com.qinggan.app.launcher", 0);
    private final Map<String, Method> methods = new HashMap<>();
    private final Item model = new Item(MODEL + ";");
    private final List<Integer> retries = new java.util.ArrayList<>();
    private int queries;

    private void handleUpdateSecondNavigationBar(String pkg, String activity, boolean visible)
            throws Exception {
        call(model.type, "handleUpdateSecondNavigationBar", model, pkg, activity, visible ? 1 : 0);
    }

    private void handleUpdateMainNavigationBar(String pkg, String activity, boolean visible)
            throws Exception {
        call(model.type, "handleUpdateMainNavigationBar", model, pkg, activity, visible ? 1 : 0);
    }

    private static final class Item extends HashMap<String, Object> {
        final String type;

        Item(String type) {
            this.type = type;
        }
    }

    private final class Animator {
        Item update, end;
        int[] values;
        boolean running;

        void finish() throws Exception {
            if (!running) {
                return;
            }

            running = false;
            call(update.type, "onAnimationUpdate", update, values[1]);
            call(end.type, "onAnimationEnd", end, this);
        }
    }

    private NavigationChain(byte[] dex) throws Exception {
        for (var c : new DexBackedDexFile(Opcodes.forApi(30), dex).getClasses()) {
            String t = c.getType();

            if (t.startsWith(MODEL) || t.startsWith(BAR)) {
                for (var m : c.getMethods()) {
                    methods.put(t + m.getName(), m);
                }
            }
        }

        model.put("mContext", app);
        model.put("mSecondBarRetryTimes", 0);
        call(model.type, "initNavigationBar", model);
    }

    private static boolean zero(Object v) {
        return v == null || Integer.valueOf(0).equals(v);
    }

    private record Registers(int a, int b, int c) {
        Registers(Instruction i) {
            this(
                    i instanceof OneRegisterInstruction one ? one.getRegisterA() : -1,
                    i instanceof TwoRegisterInstruction two ? two.getRegisterB() : -1,
                    i instanceof ThreeRegisterInstruction three ? three.getRegisterC() : -1);
        }
    }

    private Object call(String type, String name, Object... args) throws Exception {
        Method method = Objects.requireNonNull(methods.get(type + name), type + name);
        var body = method.getImplementation();
        Object[] r = new Object[body.getRegisterCount()];

        System.arraycopy(args, 0, r, r.length - args.length, args.length);
        var code = new HashMap<Integer, Instruction>();
        int offset = 0;

        for (var i : body.getInstructions()) {
            code.put(offset, i);
            offset += i.getCodeUnits();
        }

        Object result = null;

        for (int pc = 0, budget = 500; budget > 0; budget--) {
            Instruction i = code.get(pc);
            var registers = new Registers(i);
            int a = registers.a(), b = registers.b(), c = registers.c();
            var ref = i instanceof ReferenceInstruction ri ? ri.getReference() : null;
            String field = ref instanceof FieldReference f ? f.getName() : null;
            boolean jump = false;

            switch (i.getOpcode()) {
                case CONST_4, CONST_16, CONST, CONST_HIGH16 ->
                        r[a] = ((NarrowLiteralInstruction) i).getNarrowLiteral();
                case CONST_STRING -> r[a] = ref.toString();
                case NEW_INSTANCE ->
                        r[a] =
                                ref.toString().equals("Landroid/view/WindowManager$LayoutParams;")
                                        ? new LayoutParams()
                                        : new Item(ref.toString());
                case IGET, IGET_OBJECT, IGET_BOOLEAN ->
                        r[a] =
                                r[b] instanceof Item item
                                        ? item.get(field)
                                        : LayoutParams.class.getField(field).get(r[b]);
                case IPUT, IPUT_OBJECT, IPUT_BOOLEAN -> {
                    if (r[b] instanceof Item item) {
                        item.put(field, r[a]);

                        if (item == model && "mSecondBarRetryTimes".equals(field)) {
                            retries.add((int) r[a]);
                        }
                    } else {
                        LayoutParams.class.getField(field).set(r[b], r[a]);
                    }
                }
                case NEG_INT -> r[a] = -(int) r[b];
                case OR_INT_2ADDR -> r[a] = (int) r[a] | (int) r[b];
                case ADD_INT_2ADDR -> r[a] = (int) r[a] + (int) r[b];
                case NEW_ARRAY -> r[a] = new int[(int) r[b]];
                case APUT -> ((int[]) r[b])[(int) r[c]] = (int) r[a];
                case AGET_OBJECT -> r[a] = ((String[]) r[b])[(int) r[c]];
                case MOVE_RESULT, MOVE_RESULT_OBJECT -> r[a] = result;
                case IF_NEZ -> jump = !zero(r[a]);
                case IF_EQZ -> jump = zero(r[a]);
                case IF_EQ -> jump = Objects.equals(r[a], r[b]);
                case IF_NE -> jump = !Objects.equals(r[a], r[b]);
                case IF_GE -> jump = (int) r[a] >= (int) r[b];
                case GOTO, GOTO_16 -> jump = true;
                case INVOKE_DIRECT, INVOKE_STATIC, INVOKE_VIRTUAL, INVOKE_INTERFACE -> {
                    var op = (Instruction35c) i;
                    int[] indexes = {
                        op.getRegisterC(),
                        op.getRegisterD(),
                        op.getRegisterE(),
                        op.getRegisterF(),
                        op.getRegisterG()
                    };
                    Object[] inputs = new Object[op.getRegisterCount()];

                    for (int j = 0; j < inputs.length; j++) {
                        inputs[j] = r[indexes[j]];
                    }

                    result = invoke((MethodReference) ref, inputs);
                }
                case RETURN_VOID -> {
                    return null;
                }
                case RETURN, RETURN_OBJECT -> {
                    return r[a];
                }
                case SGET_OBJECT -> r[a] = ref.toString();
                case CHECK_CAST,
                        SGET,
                        CONST_WIDE_16,
                        INT_TO_FLOAT,
                        MUL_FLOAT_2ADDR,
                        DIV_FLOAT_2ADDR,
                        FLOAT_TO_LONG,
                        NOP -> {
                    /* resource ids and animation timing */
                }
                default -> throw new AssertionError(method + " " + pc + " " + i.getOpcode());
            }

            pc += jump ? ((OffsetInstruction) i).getCodeOffset() : i.getCodeUnits();
        }

        throw new AssertionError(method);
    }

    private Object invoke(MethodReference ref, Object[] v) throws Exception {
        String t = ref.getDefiningClass(), n = ref.getName();

        if (t.startsWith(MODEL) || t.startsWith(BAR)) {
            if (n.equals("initScreenUpViews") || n.equals("initScreenDownViews")) {
                return null;
            }

            return call(t, n, v);
        }

        if (t.equals("Lcom/voyemu/output/NavigationOwner;")) {
            if (n.equals("main") || n.equals("second")) {
                if (v[1] != model || v[0] != app) {
                    throw new AssertionError("wrong model or context");
                }

                v[1] = this;
                v[4] = !zero(v[4]);
            }

            for (var m : NavigationOwner.class.getMethods()) {
                if (m.getName().equals(n)) {
                    return m.invoke(null, v);
                }
            }

            throw new AssertionError(ref);
        }

        return platform(n, v);
    }

    private Object platform(String n, Object[] v) throws Exception {
        Object first = v.length == 0 ? null : v[0];

        switch (n) {
            case "getApplicationContext":
                return app;
            case "getSystemService":
                return ((Context) first).getSystemService((String) v[1]);
            case "hasSecondScreen":
                return 1;
            case "inflate":
                return new View(app);
            case "getDimensionPixelOffset":
                return 145;
            case "getTopAppInfo":
                if ((int) v[2] == 4) {
                    check((int) v[1] == 1, "wrong OEM slot");
                    queries++;
                }

                // API 30 lacks the OEM owner lookup. The later format-2 lookup in show()
                // only configures buttons, after the first addView.
                return null;
            case "setTitle":
                ((LayoutParams) first).setTitle((String) v[1]);
                break;
            case "getParent":
                return ((View) first).getParent();
            case "runOnUiThread":
                return call(((Item) v[1]).type, "run", v[1]);
            case "split":
                return ((String) first).split((String) v[1]);
            case "isEmpty":
                return first == null || first.equals("") ? 1 : 0;
            case "equals":
                return Objects.equals(first, v[1]) ? 1 : 0;
            case "addView":
                ((WindowManager) first).addView((View) v[1], (LayoutParams) v[2]);
                break;
            case "updateViewLayout":
                ((WindowManager) first).updateViewLayout((View) v[1], (LayoutParams) v[2]);
                break;
            case "removeView":
                ((WindowManager) first).removeView((View) v[1]);
                break;
            case "ofInt":
                Animator anim = new Animator();
                anim.values = (int[]) first;

                return anim;
            case "setIntValues":
                ((Animator) first).values = (int[]) v[1];
                break;
            case "addUpdateListener":
                ((Animator) first).update = (Item) v[1];
                break;
            case "addListener":
                ((Animator) first).end = (Item) v[1];
                break;
            case "start":
                Animator current = (Animator) first;
                current.running = true;
                call(current.end.type, "onAnimationStart", current.end, current);
                break;
            case "end":
                ((Animator) first).finish();
                break;
            case "isStarted":
                return ((Animator) first).running ? 1 : 0;
            case "getAnimatedValue", "intValue":
                return first;
            default:
                break;
        }

        return null;
    }

    private void post(int type, boolean visible) throws Exception {
        call(
                model.type,
                "updateNavigationBarVisible",
                model,
                VIDEO,
                ACTIVITY,
                visible ? 1 : 0,
                type);
    }

    private void send(int type, boolean visible) throws Exception {
        post(type, visible);
        Handler.next();
        Handler.next();
    }

    private static String role(int type) {
        return type == 2 ? "Main" : "Second";
    }

    private static String window(int type) {
        return type == 2
                ? ":0:2110:MainScreenNavigationBar:1"
                : ":1:2110:SecondScreenNavigationBar:2";
    }

    private void hide(int type) throws Exception {
        send(type, false);
        finish(role(type));
        expect("update" + window(type), "remove:" + (type - 2));
    }

    private void detach(int type) throws Exception {
        send(type, true);
        finish(role(type));
        Context.DISPLAYS.remove(type - 2);
        expect("add" + window(type), "update" + window(type), "remove:" + (type - 2));
    }

    private static void reattach(int type) {
        if (type == 2) {
            Context.DISPLAYS.add(new Display(0, "Built-in Screen"));
        } else {
            display(1, SECOND);
        }
    }

    private void pressure(int type, boolean restore) throws Exception {
        int otherType = 5 - type;
        String role = role(type), other = role(otherType);
        String target = window(type), source = window(otherType);

        if (restore) {
            detach(type);
        }

        // All 16 arrive before the first UI reply. The other role must get the next turn,
        // even if it is restoring an already verified panel rather than handling a show.
        for (int i = 0; i < 16; i++) {
            post(otherType, true);
        }

        if (!restore) {
            post(type, true);
        } else {
            reattach(type);
        }

        for (int i = 0; i < 4; i++) {
            Handler.next();
        }

        expect("add" + source, "add" + target);
        finish(other);
        finish(role);

        if (restore) {
            expect("update" + source);
        } else {
            expect("update" + source, "update" + target);
        }

        // The in-flight read predates the burst. Only one trailing command survives it.
        Handler.next();
        Handler.next();
        finish(other);
        expect("update" + source);

        hide(type);
        hide(otherType);
    }

    private static final String BOTH_VIDEO =
            HEADER
                    + resumed(1, VIDEO + "/" + ACTIVITY)
                    + resumed(0, VIDEO + "/" + ACTIVITY).replace("123abc", "abcde")
                    + FOOTER;

    private void foreignBurst(int type, int count, boolean show, boolean restore) throws Exception {
        int id = type - 2, other = 1 - id;
        String launcher = "com.qinggan.app.launcher";
        String home =
                other == 0
                        ? launcher + ".activity.MainActivity"
                        : "com.qinggan.secondlauncher.activity.SecondMainActivity";

        serve(
                HEADER
                        + resumed(id, VIDEO + "/" + ACTIVITY)
                        + resumed(other, launcher + "/" + home).replace("123abc", "abcde")
                        + FOOTER);

        if (restore) {
            detach(type);
            reattach(type);
        } else {
            post(type, !show);
        }

        post(type, show);

        // Launcher owns the other display. Its type-1 requests also reach Video's queue
        // before even the first owner callback can run.
        for (int i = 0; i < count; i++) {
            call(
                    model.type,
                    "updateNavigationBarVisible",
                    model,
                    launcher,
                    home,
                    i % 2 == 0 ? 1 : 0,
                    1);
        }

        // Both Video transitions need confirmation, as does each retained Launcher command
        // on its own display. The six remaining foreign commands must fail on the first read.
        for (int i = 0; i < 4 + 2 * Math.min(count, 8) + 6; i++) {
            Handler.next();
            finish(role(type));
            finish(role(5 - type));
        }

        checkBurst(type, count, show, restore);
        serve(BOTH_VIDEO);

        if (show) {
            hide(type);
        }

        if (count % 2 != 0) {
            hide(5 - type);
        }
    }

    private void checkBurst(int type, int count, boolean show, boolean restore) {
        int id = type - 2, other = 1 - id;
        String target = window(type), peer = window(5 - type);
        var events =
                WindowManager.EVENTS.stream()
                        .filter(e -> !e.endsWith(peer) && !e.equals("remove:" + other))
                        .toList();
        var expected = new java.util.ArrayList<String>();

        expected.add("add" + target);

        if (!restore) {
            expected.add("update" + target);
        }

        if (!show) {
            expected.add("update" + target);
            expected.add("remove:" + id);
        }

        check(events.equals(expected), "Video after " + count + " foreign requests: " + events);
        View view = (View) bar(role(5 - type)).get("mRootView");
        check(
                count % 2 == 0
                        ? view.parent == null
                        : view.parent != null && view.parent.id == other,
                "lost Launcher transition");
        WindowManager.EVENTS.clear();
    }

    private void delayedEof(int type) throws Exception {
        for (String next :
                List.of(
                        BOTH_VIDEO.replace(ACTIVITY, VIDEO + ".Other"),
                        BOTH_VIDEO.replace("123abc", "deed").replace("abcde", "beef"),
                        BOTH_VIDEO)) {
            var calls = new AtomicInteger();
            ServiceManager.service =
                    (fd, args) -> {
                        ParcelFileDescriptor.write(fd, BOTH_VIDEO.getBytes(StandardCharsets.UTF_8));

                        if (calls.incrementAndGet() == 2) {
                            serve(next);
                            Thread.sleep(150);
                        }
                    };
            send(type, true);
            expect();
            Handler.next();
            finish(role(type));

            if (next.equals(BOTH_VIDEO)) {
                expect("add" + window(type), "update" + window(type));
                hide(type);
            } else {
                expect();
            }
        }
    }

    private void delayed(int type) throws Exception {
        String role = role(type), target = window(type);

        post(type, true);
        Handler.next();
        Handler.delayed();
        Handler.delayed();
        expect();
        Handler.next();
        finish(role);
        expect("add" + target, "update" + target);

        // A fresh reply for another instance of the same activity cannot dismiss this bar.
        post(type, false);
        Handler.next();
        Handler.delayed();
        Runnable late = Handler.take();
        serve(BOTH_VIDEO.replace("123abc", "deed").replace("abcde", "beef"));
        Thread.sleep(50);
        late.run();
        Handler.next();
        finish(role);
        expect();
        serve(BOTH_VIDEO);
        hide(type);
    }

    private Item bar(String role) {
        return (Item) model.get("m" + role + "ScreenNavigationBar");
    }

    private void finish(String role) throws Exception {
        ((Animator) bar(role).get("mMoveWindowAnimator")).finish();
    }

    private static void expect(String... events) {
        if (!WindowManager.EVENTS.equals(List.of(events))) {
            throw new AssertionError(WindowManager.EVENTS + " != " + List.of(events));
        }

        WindowManager.EVENTS.clear();
    }

    // The main bar predates Video. Model the observed transition, not delivery of the tap:
    // secondary Launcher -> Video, then Video's display-1 request (type 3).
    private static final String HOME =
            resumed(0, "com.qinggan.app.launcher/.activity.MainActivity");

    private View beforeVideo() throws Exception {

        serve(
                HEADER
                        + HOME
                        + resumed(
                                1,
                                "com.qinggan.app.launcher/com.qinggan.secondlauncher.activity.SecondMainActivity")
                        + FOOTER);
        Item main = bar("Main");
        call(main.type, "show", main);
        finish("Main");
        expect("add:0:2110:MainScreenNavigationBar:1", "update:0:2110:MainScreenNavigationBar:1");
        View left = (View) main.get("mRootView");
        View right = (View) bar("Second").get("mRootView");
        check(left.parent.id == 0 && right.parent == null, "expected main alone before Video");

        return left;
    }

    // Reproduce the original six null queries, the unchecked show and the actual overlap.
    // The signed handler must not even attempt a show if AMS cannot establish ownership.
    public static void nullOwner(byte[] dex, boolean stock) throws Exception {
        Context.DISPLAYS.add(new Display(0, "Built-in Screen"));
        display(1, SECOND);
        var test = new NavigationChain(dex);
        View left = test.beforeVideo();
        View right = (View) test.bar("Second").get("mRootView");
        serve(HEADER + HOME + FOOTER);
        test.call(test.model.type, "updateNavigationBarVisible", test.model, VIDEO, ACTIVITY, 1, 3);

        if (stock) {
            check(
                    test.queries == 6 && test.retries.equals(List.of(1, 2, 3, 4, 5, 0)),
                    "OEM retry path: " + test.retries);
            LayoutParams params = (LayoutParams) test.bar("Second").get("mLp");
            check(params.x == -145 && params.width == 145, "OEM start frame");
            test.finish("Second");
            expect(
                    "add:0:2110:SecondScreenNavigationBar:2",
                    "update:0:2110:SecondScreenNavigationBar:2");
            check(right.parent.id == 0 && params.x == 0, "OEM overlap");
        } else {
            Handler.next();
            expect();
            check(
                    test.queries == 0 && test.retries.isEmpty() && right.parent == null,
                    "unchecked null fallback");
        }

        check(left.parent.id == 0, "lost main bar");
        System.out.println(
                stock
                        ? "OEM null: retries 1..5, show, second 2110 on display 0, x=-145..0"
                        : "Signed null: no recursive retry or fallback, existing main 2110"
                                + " preserved");
    }

    private View openVideo(Method original) throws Exception {
        View left = beforeVideo();
        View right = (View) bar("Second").get("mRootView");

        // Both roles use the same method. Mutate it only after establishing the main window.
        if (original != null) {
            methods.put(original.getDefiningClass() + original.getName(), original);
        }

        serve(HEADER + resumed(1, VIDEO + "/" + ACTIVITY) + HOME + FOOTER);
        send(3, true);
        check(left.parent.id == 0 && right.parent != null, "missing navigation after Video");

        return right;
    }

    // Revert only one add instruction (the sole delta in each method). Both originals must
    // reproduce the actual bad attachment, not just trip a static whitelist or throw.
    public static void omittedAdd(byte[] dex, Method original) throws Exception {
        Context.DISPLAYS.add(new Display(0, "Built-in Screen"));
        display(1, SECOND);
        var test = new NavigationChain(dex);
        View right = test.openVideo(original);

        if (original.getName().equals("onAnimationEnd")) {
            expect("add:1:2110:SecondScreenNavigationBar:2");
            Context.DISPLAYS.remove(1);
            expect("remove:1");
            test.finish("Second");
        }

        expect("add:0:2110:SecondScreenNavigationBar:2");
        check(right.parent.id == 0, "original second bar did not overlap main");
    }

    private void rejectForeign() throws Exception {
        for (boolean visible : List.of(true, false)) {
            handleUpdateSecondNavigationBar("rear", ACTIVITY, visible);
            Handler.next();
            handleUpdateSecondNavigationBar(VIDEO, "", visible);
            handleUpdateSecondNavigationBar(VIDEO, null, visible);
            handleUpdateSecondNavigationBar(VIDEO, "other.Activity", visible);
            Handler.next();
            handleUpdateMainNavigationBar(VIDEO, ACTIVITY, visible);
            Handler.next();
            handleUpdateMainNavigationBar("home", "home.Alias", visible);
            Handler.next();
            handleUpdateMainNavigationBar("home", "", visible);
            handleUpdateMainNavigationBar("home", null, visible);
            expect();
        }
    }

    public static void verify(byte[] dex) throws Exception {
        Context.DISPLAYS.add(new Display(0, "Built-in Screen"));
        display(1, SECOND);
        display(2, REAR);
        var test = new NavigationChain(dex);
        String right = ":2110:SecondScreenNavigationBar:2",
                left = ":2110:MainScreenNavigationBar:1";
        String video = VIDEO + "/" + ACTIVITY;
        serve(BOTH_VIDEO);

        for (int type : List.of(3, 2)) {
            test.delayed(type);
            test.pressure(type, false);
            test.pressure(type, true);
            test.delayedEof(type);

            for (int count : List.of(6, 7, 129)) {
                test.foreignBurst(type, count, true, false);
                test.foreignBurst(type, count, false, false);
                test.foreignBurst(type, count, false, true);
            }
        }

        System.out.println(
                "Launcher WM PASS: both roles, delayed Video and EOF, 6/7/129 foreign requests,"
                        + " reattach and hide");
        serve(HEADER + resumed(1, video) + resumed(0, "home/.Main") + FOOTER);
        test.rejectForeign();
        View view = test.openVideo(null);
        expect("add:1" + right);
        check(view.parent.id == 1, "second bar must not overlap main");
        test.finish("Second");
        test.send(3, true);
        test.send(3, false);
        test.finish("Second");
        expect("update:1" + right, "update:1" + right, "update:1" + right, "remove:1");
        test.send(3, true);
        Context.DISPLAYS.remove(1);
        display(1, REAR);
        test.finish("Second"); // The OEM $4 listener issues a second add even without a parent.
        expect("add:1" + right, "remove:1");
        serve(HEADER + resumed(17, video) + resumed(0, "home/.Main") + FOOTER);
        display(17, SECOND);
        Handler.next();
        Handler.next();
        expect("add:17" + right);
        check(view.parent.id == 17, "wrong display after restore");
        test.send(3, false);
        Context.DISPLAYS.remove(17);
        test.finish("Second");
        display(19, SECOND);
        expect("remove:17");
        serve(HEADER + resumed(19, video) + resumed(0, "home/.Main") + FOOTER);
        test.send(3, true);
        test.finish("Second");
        // Detachment just before onAnimationEnd must re-add through the selected manager.
        test.send(3, false);
        test.finish("Second");
        test.send(3, true);
        Animator animator = (Animator) test.bar("Second").get("mMoveWindowAnimator");
        check(animator.running, "no animation to detach");
        animator.running = false;
        test.call(animator.update.type, "onAnimationUpdate", animator.update, animator.values[1]);
        view.parent = null;
        test.call(animator.end.type, "onAnimationEnd", animator.end, animator);
        Handler.next();
        Handler.next();
        expect(
                "add:19" + right,
                "update:19" + right,
                "update:19" + right,
                "remove:19",
                "add:19" + right,
                "update:19" + right,
                "add:19" + right);
        // The OEM immediate path removes without starting the dismiss animator.
        LayoutParams params = (LayoutParams) test.bar("Second").get("mLp");
        params.x = -params.width;
        test.send(3, false);
        expect("remove:19");
        serve(HEADER + resumed(19, "home/.Second") + resumed(0, video) + FOOTER);
        test.send(2, true);
        test.finish("Main");
        test.send(2, false);
        test.finish("Main");
        expect("update:0" + left, "update:0" + left, "remove:0");
        test.model.put("mMainScreenMoving", 1);
        test.send(2, true);
        check(test.model.get("mMainNavigationBarVisibleRequest") != null, "pending move lost");
        test.model.put("mMainScreenMoving", 0);
        serve(HEADER + resumed(0, VIDEO + "/.Different") + FOOTER);
        test.handleUpdateMainNavigationBar(VIDEO, ACTIVITY, true);
        Handler.next();
        expect();
        // Type 1 fans out. Only the actual owner may affect its window; a rear owner is not enough.
        serve(
                HEADER
                        + resumed(0, VIDEO + "/.Different")
                        + resumed(19, video)
                        + resumed(2, video)
                        + FOOTER);
        test.send(1, true);
        Handler.next();
        test.finish("Second");
        expect("add:19" + right, "update:19" + right);
        serve(HEADER + resumed(0, video) + resumed(19, video) + FOOTER);
        test.send(2, true);
        test.finish("Main");
        expect("add:0" + left, "update:0" + left);
        View main = (View) test.bar("Main").get("mRootView");
        check(main.parent.id == 0 && view.parent.id == 19, "coexisting bars");
        Context.DISPLAYS.remove(19);
        serve(HEADER + resumed(21, "home/.Other") + resumed(2, video) + FOOTER);
        display(21, SECOND);
        Handler.next();
        expect("remove:19");
        check(view.parent == null, "restored a stale request into another owner");
        check(main.parent.id == 0, "secondary loss affected main");
        System.out.println(
                "Launcher DEX PASS: types 1/2/3, OEM show/dismiss, animation updates, re-add, loss,"
                        + " restore, movement and owner change");
    }
}
