package com.qinggan.bluetooth.internal.ivt8;

import java.util.ArrayList;
import java.util.Collections;
import java.util.List;
import java.util.concurrent.atomic.AtomicLong;

/** Finite in-memory fixture; never owns a physical radio or an external call. */
public final class SyntheticPhonePeer {
    public static final int ACTIVE = 128, DIALING = 129, INCOMING = 130, TERMINATED = 131;
    public static final String ADDRESS = "02:00:00:00:00:01";

    public static final class Contact {
        public final String name, number;

        public Contact(String name, String number) {
            validateLabel(name, 80, 128);
            validateNumber(number);
            this.name = name;
            this.number = number;
        }
    }

    /**
     * One synthetic call log entry; the direction and date keep the API wire shape and the adapter
     * owns the donor {@code BTCallLogItem} conversion.
     */
    public static final class CallLogEntry {
        // Donor BTConst direction codes: CALLLOG_TYPE_OUTGOING, _INCOMING and _MISSED.
        public static final long DATE_EPOCH_MS_MAXIMUM = 4102444800000L;

        public final String number;
        public final int direction;
        public final long dateEpochMs;

        public CallLogEntry(String number, int direction, long dateEpochMs) {
            validateNumber(number);

            if (direction != 80 && direction != 81 && direction != 82) {
                throw new IllegalArgumentException("PHONE_CALL_LOG_DIRECTION");
            }

            if (dateEpochMs < 0 || dateEpochMs > DATE_EPOCH_MS_MAXIMUM) {
                throw new IllegalArgumentException("PHONE_CALL_LOG_DATE");
            }

            this.number = number;
            this.direction = direction;
            this.dateEpochMs = dateEpochMs;
        }
    }

    private volatile List<Contact> contacts = Collections.emptyList();
    private volatile List<CallLogEntry> callLog = Collections.emptyList();
    private final List<String> outgoing = new ArrayList<>(), journal = new ArrayList<>();
    private volatile boolean connected, outgoingCall;
    private volatile int state = TERMINATED;
    private volatile String number = "", peerName = "Voyemu Phone";
    private final AtomicLong sequence = new AtomicLong();

    public static void validateNumber(String value) {
        if (value == null || !value.matches("\\+?[0-9]{3,20}")) {
            throw new IllegalArgumentException("PHONE_SYNTHETIC_NUMBER");
        }
    }

    private static void validateLabel(String value, int units, int bytes) {
        if (value == null || value.trim().isEmpty() || value.length() > units) {
            throw new IllegalArgumentException("PHONE_LABEL");
        }

        for (int i = 0; i < value.length(); i++) {
            char c = value.charAt(i);

            if (c < 32 || c == 127) {
                throw new IllegalArgumentException("PHONE_LABEL_CONTROL");
            }

            if (Character.isHighSurrogate(c)) {
                if (++i >= value.length() || !Character.isLowSurrogate(value.charAt(i))) {
                    throw new IllegalArgumentException("PHONE_LABEL_UTF16");
                }
            } else if (Character.isLowSurrogate(c)) {
                throw new IllegalArgumentException("PHONE_LABEL_UTF16");
            }
        }

        if (value.getBytes(java.nio.charset.StandardCharsets.UTF_8).length > bytes) {
            throw new IllegalArgumentException("PHONE_LABEL_BYTES");
        }
    }

    public void configure(String name, List<Contact> values) {
        if (connected || state != TERMINATED) {
            throw new IllegalStateException("PHONE_CONNECTED");
        }

        validateLabel(name, 64, 64);

        if (values == null
                || values.size() != 2
                || values.get(0) == null
                || values.get(1) == null
                || values.get(0).number.equals(values.get(1).number)) {
            throw new IllegalArgumentException("PHONE_TWO_DISTINCT_CONTACTS");
        }

        contacts = Collections.unmodifiableList(new ArrayList<>(values));
        peerName = name;
        record("configure");
    }

    /** Replaces the whole configured call log; an empty list clears it. */
    public void configureCallLog(List<CallLogEntry> values) {
        if (connected || state != TERMINATED) {
            throw new IllegalStateException("PHONE_CONNECTED");
        }

        if (values == null || values.size() > 16) {
            throw new IllegalArgumentException("PHONE_CALL_LOG_ENTRIES");
        }

        for (CallLogEntry entry : values) {
            if (entry == null) {
                throw new IllegalArgumentException("PHONE_CALL_LOG_ENTRY");
            }
        }

        callLog = Collections.unmodifiableList(new ArrayList<>(values));
        record("call_log");
    }

    public void connect() {
        if (connected) {
            throw new IllegalStateException("PHONE_ALREADY_CONNECTED");
        }

        connected = true;
        record("connect");
    }

    public void disconnect() {
        requireConnected();
        connected = false;
        state = TERMINATED;
        number = "";
        record("disconnect");
    }

    public void incoming(String value) {
        begin(value, INCOMING, false);
    }

    public void dial(String value) {
        begin(value, DIALING, true);
        outgoing.add(value);

        if (outgoing.size() > 32) {
            outgoing.remove(0);
        }
    }

    private void begin(String value, int next, boolean out) {
        validateNumber(value);
        requireConnected();

        if (state != TERMINATED) {
            throw new IllegalStateException("PHONE_CALL_ACTIVE");
        }

        number = value;
        state = next;
        outgoingCall = out;
        record(out ? "dial" : "incoming");
    }

    public void answer() {
        requireConnected();

        if (state != INCOMING && state != DIALING) {
            throw new IllegalStateException("PHONE_NOT_RINGING_OR_DIALING");
        }

        state = ACTIVE;
        record("answer");
    }

    public void hangup() {
        requireConnected();

        if (state == TERMINATED) {
            throw new IllegalStateException("PHONE_NO_CALL");
        }

        state = TERMINATED;
        record("hangup");
    }

    public synchronized void record(String event) {
        journal.add(sequence.incrementAndGet() + ":" + event);

        if (journal.size() > 64) {
            journal.remove(0);
        }
    }

    private void requireConnected() {
        if (!connected) {
            throw new IllegalStateException("PHONE_DISCONNECTED");
        }
    }

    /** The mirrored call state of one remote snapshot: state, number and direction. */
    static final class RemoteCall {
        final int state;

        final String number;

        final boolean outgoing;

        RemoteCall(int state, String number, boolean outgoing) {
            this.state = state;
            this.number = number;
            this.outgoing = outgoing;
        }
    }

    /** Immutable remote snapshots are views; only the Phone authority executes transitions. */
    void mirror(
            String name,
            List<Contact> values,
            boolean connected,
            RemoteCall call,
            long revision,
            List<CallLogEntry> entries) {
        int state = call.state;

        validateLabel(name, 64, 64);

        if (values == null
                || (!values.isEmpty() && values.size() != 2)
                || (values.size() == 2 && values.get(0).number.equals(values.get(1).number))
                || revision < 0
                || !(state == ACTIVE
                        || state == DIALING
                        || state == INCOMING
                        || state == TERMINATED)
                || (!connected && state != TERMINATED)) {
            throw new IllegalArgumentException("PHONE_PEER_STATE");
        }

        if (!call.number.isEmpty()) {
            validateNumber(call.number);
        }

        if (state != TERMINATED && call.number.isEmpty()) {
            throw new IllegalArgumentException("PHONE_PEER_CALL");
        }

        if (entries == null || entries.size() > 16) {
            throw new IllegalArgumentException("PHONE_PEER_CALL_LOG");
        }

        for (CallLogEntry entry : entries) {
            if (entry == null) {
                throw new IllegalArgumentException("PHONE_PEER_CALL_LOG");
            }
        }

        this.contacts = Collections.unmodifiableList(new ArrayList<>(values));
        this.callLog = Collections.unmodifiableList(new ArrayList<>(entries));
        this.peerName = name;
        this.connected = connected;
        this.state = call.state;
        this.number = call.number;
        this.outgoingCall = call.outgoing;
        this.sequence.set(revision);
    }

    void unavailable() {
        connected = false;
        state = TERMINATED;
        number = "";
        outgoingCall = false;
    }

    public boolean connected() {
        return connected;
    }

    public boolean outgoingCall() {
        return outgoingCall;
    }

    public int state() {
        return state;
    }

    public String number() {
        return number;
    }

    public String name() {
        return peerName;
    }

    public long sequence() {
        return sequence.get();
    }

    public List<Contact> contacts() {
        return contacts;
    }

    public List<CallLogEntry> callLog() {
        return callLog;
    }

    public List<String> outgoing() {
        return new ArrayList<>(outgoing);
    }

    public synchronized List<String> journal() {
        return new ArrayList<>(journal);
    }
}
