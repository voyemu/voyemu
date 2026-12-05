package android.media;

public class AudioManager {
    public final int[] volume = new int[12];
    public int writes;

    public int getStreamVolume(int stream) {
        return volume[stream];
    }

    public void setStreamVolume(int stream, int value, int flags) {
        writes++;
        volume[stream] = value;
    }
}
