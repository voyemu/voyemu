package mega.car.hardware;

public class CarPropertyConfig<T> implements android.os.Parcelable {
    public int getPropertyId() {
        return 0;
    }

    public Class<T> getPropertyType() {
        return null;
    }

    @Override
    public int describeContents() {
        return 0;
    }

    @Override
    public void writeToParcel(android.os.Parcel p0, int p1) {}
}
