import java.io.IOException;
import java.nio.file.Files;
import java.nio.file.Path;

class ProfileVinTest {
    private static final String ALPHABET = "0123456789ABCDEFGHJKLMNPRSTUVWXYZ";
    private static final String VALUES = "012345678912345678123457923456789";
    private static final int[] WEIGHTS = {8, 7, 6, 5, 4, 3, 2, 10, 0, 9, 8, 7, 6, 5, 4, 3, 2};

    private static String vin(Path file) throws IOException {
        var entries =
                Files.readAllLines(file).stream().filter(line -> line.startsWith("21=")).toList();

        if (entries.size() != 1) {
            throw new AssertionError("Expected one key 21 in " + file);
        }

        return entries.getFirst().substring(3);
    }

    public static void main(String[] args) throws IOException {
        Path files = Path.of(args[0]);
        String value = vin(files.resolve("nvram.txt"));

        if (!value.equals(vin(files.resolve("nvram-active.txt")))) {
            throw new AssertionError("NVRAM samples disagree on key 21");
        }

        if (value.length() != WEIGHTS.length) {
            throw new AssertionError("Invalid VIN length");
        }

        int sum = 0;

        for (int i = 0; i < value.length(); i++) {
            int index = ALPHABET.indexOf(value.charAt(i));

            if (index < 0) {
                throw new AssertionError("Invalid VIN character");
            }

            sum += (VALUES.charAt(index) - '0') * WEIGHTS[i];
        }

        if (value.charAt(8) != "0123456789X".charAt(sum % 11)) {
            throw new AssertionError("Invalid ISO 3779 check digit");
        }
    }
}
