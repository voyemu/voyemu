package com.voyemu.prepare;

import org.jf.dexlib2.Opcodes;
import org.jf.dexlib2.dexbacked.DexBackedDexFile;

import java.util.HashMap;
import java.util.List;
import java.util.Map;

/** Only a null Car branch and a manager type guard may be added to the signed DEX. */
final class SignedLoginStrTest {
    private static final String RECEIVE =
            "Lcom/qinggan/app/loginstr/LoginStrReceiver;->onReceive(Landroid/content/Context;Landroid/content/Intent;)V";
    private static final String MANAGER = "Landroid/car/hardware/power/CarPowerManager;";

    static byte[] expected(byte[] original) throws Exception {
        var archive = new HashMap<>(Map.of("classes11.dex", original));
        var dex = new DexClasses(archive, List.of("classes11.dex"), 30);
        var guard =
                DexEdits.Edit.after(
                        List.of(
                                "const-string v1, \"power\"",
                                "invoke-virtual {v0, v1},"
                                    + " Landroid/car/Car;->getCarManager(Ljava/lang/String;)Ljava/lang/Object;",
                                "move-result-object v1"),
                        List.of("instance-of v2, v1, " + MANAGER, "if-eqz v2, :cond_2c"));

        var car =
                DexEdits.Edit.before(
                        List.of("const-string v1, \"power\""), List.of("if-eqz v0, :cond_2c"));

        dex.edit(List.of(new DexEdits.MethodEdit(RECEIVE, null, List.of(car, guard))));
        dex.write(archive);

        return archive.get("classes11.dex");
    }

    static void verify(byte[] signed) {
        for (var type : new DexBackedDexFile(Opcodes.forApi(30), signed).getClasses()) {
            for (var method : type.getVirtualMethods()) {
                if (!DexEdits.descriptor(method).equals(RECEIVE)) {
                    continue;
                }

                var body = method.getImplementation();
                var frame = new DexText.Frame(body.getRegisterCount(), 3);
                var code = new HashMap<Integer, String>();
                int address = 0;

                for (var instruction : body.getInstructions()) {
                    code.put(address, DexText.render(instruction, address, frame));
                    address += instruction.getCodeUnits();
                }

                if (body.getRegisterCount() != 7
                        || !body.getTryBlocks().isEmpty()
                        || !"const-string v1, \"com.qinggan.login.str\"".equals(code.get(11))
                        || !"if-eqz v0, :cond_32".equals(code.get(17))
                        || !"move-result-object v0".equals(code.get(27))
                        || !"if-eqz v0, :cond_32".equals(code.get(28))
                        || !"return-void".equals(code.get(50))) {
                    throw new AssertionError("Other action or null Car must skip the power query");
                }

                if (!"move-result-object v1".equals(code.get(35))
                        || !("instance-of v2, v1, " + MANAGER).equals(code.get(36))
                        || !"if-eqz v2, :cond_32".equals(code.get(38))) {
                    throw new AssertionError("Null and plain Object must return before the cast");
                }

                if (!("check-cast v1, " + MANAGER).equals(code.get(40))
                        || !code.get(42).startsWith("new-instance v2, ")
                        || !code.get(44).startsWith("invoke-direct {v2, p1}, ")
                        || !code.get(47)
                                .startsWith(
                                        "invoke-virtual {v1, v2}, " + MANAGER + "->setListener(")) {
                    throw new AssertionError("Typed manager must retain the OEM listener");
                }

                return;
            }
        }

        throw new AssertionError(RECEIVE);
    }
}
