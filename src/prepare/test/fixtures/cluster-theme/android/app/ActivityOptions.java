package android.app;

public class ActivityOptions {
    private final android.os.Bundle options = new android.os.Bundle();

    public static ActivityOptions makeBasic() {
        return new ActivityOptions();
    }

    public ActivityOptions setLaunchDisplayId(int id) {
        options.put("display", id);

        return this;
    }

    public android.os.Bundle toBundle() {
        return options;
    }
}
