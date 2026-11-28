package mega.car.hardware;

public class CarPropertyConfig<T> {
    private final int propertyId;
    private final Class<T> type;

    public CarPropertyConfig(int propertyId, Class<T> type) {
        this.propertyId = propertyId;
        this.type = type;
    }

    public int getPropertyId() {
        return propertyId;
    }

    public Class<T> getPropertyType() {
        return type;
    }
}
