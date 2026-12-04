package com.limelight.binding.input;

import java.util.ArrayList;
import java.util.HashSet;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;
import java.util.Set;

/** Tracks only keys actually sent to this connection, so losing focus cannot leave keys held. */
public final class FarLoomRemoteKeys {
    public interface Sink { void send(short key, boolean down, byte modifiers, byte flags); }

    private final Sink sink;
    private final Map<Short, Byte> pressed = new LinkedHashMap<>();
    private final Map<Short, Byte> imeModifiers = new LinkedHashMap<>();
    private final Set<Short> sharedModifiers = new HashSet<>();
    private final Set<Long> tappedPhysicalKeys = new HashSet<>();

    public FarLoomRemoteKeys(Sink sink) { this.sink = sink; }

    public synchronized void event(short key, boolean down, byte modifiers, byte flags) {
        if (imeModifiers.containsKey(key)) {
            if (down) sharedModifiers.add(key);
            else sharedModifiers.remove(key);
            return;
        }
        send(key, down, modifiers, flags);
    }

    private void send(short key, boolean down, byte modifiers, byte flags) {
        if (key == 0) return;
        if (down) {
            if (pressed.containsKey(key)) return;
            pressed.put(key, flags);
        } else {
            Byte originalFlags = pressed.remove(key);
            if (originalFlags == null) return;
            flags = originalFlags;
        }
        sink.send(key, down, modifiers, flags);
    }

    public synchronized boolean isEmpty() { return pressed.isEmpty(); }

    public synchronized byte imeModifierFlags() {
        byte flags = 0;
        for (byte mask : imeModifiers.values()) flags |= mask;
        return flags;
    }

    public synchronized void imeModifier(short key, boolean down, byte mask, byte physicalFlags) {
        if (key == 0) return;
        if (down) {
            if (imeModifiers.put(key, mask) != null) return;
            if (pressed.containsKey(key)) { sharedModifiers.add(key); return; }
        } else {
            if (imeModifiers.remove(key) == null || sharedModifiers.remove(key)) return;
        }
        send(key, down, (byte) (imeModifierFlags() | physicalFlags), (byte) 0);
    }

    public synchronized void releaseImeModifiers(byte physicalFlags) {
        if (imeModifiers.isEmpty()) return;
        List<Short> keys = new ArrayList<>(imeModifiers.keySet());
        for (int index = keys.size() - 1; index >= 0; index--) imeModifier(keys.get(index), false, (byte) 0, physicalFlags);
    }

    public synchronized boolean tapForPhysicalKey(long sourceKey, short key, short[] modifiers, byte modifierFlags, byte flags) {
        if (!tappedPhysicalKeys.add(sourceKey)) return false;
        return tap(key, modifiers, modifierFlags, flags);
    }

    public synchronized boolean consumeTappedPhysicalKey(long sourceKey, boolean down) {
        return !tappedPhysicalKeys.isEmpty() && (down ? tappedPhysicalKeys.contains(sourceKey) : tappedPhysicalKeys.remove(sourceKey));
    }

    public synchronized boolean tap(short key, short[] modifiers, byte modifierFlags, byte flags) {
        if (key == 0 || pressed.containsKey(key)) return false;
        List<Short> added = new ArrayList<>();
        try {
            for (short modifier : modifiers) if (modifier != 0 && !pressed.containsKey(modifier)) {
                event(modifier, true, modifierFlags, (byte) 0);
                added.add(modifier);
            }
            event(key, true, modifierFlags, flags);
            event(key, false, modifierFlags, flags);
        } finally {
            for (int i = added.size() - 1; i >= 0; i--) event(added.get(i), false, (byte) 0, (byte) 0);
        }
        return true;
    }

    public synchronized void releaseAll() {
        tappedPhysicalKeys.clear();
        imeModifiers.clear();
        sharedModifiers.clear();
        List<Map.Entry<Short, Byte>> keys = new ArrayList<>(pressed.entrySet());
        pressed.clear();
        // Release a chord's ordinary keys before its modifiers, with no modifier reassertion.
        for (int i = keys.size() - 1; i >= 0; i--) {
            Map.Entry<Short, Byte> key = keys.get(i);
            sink.send(key.getKey(), false, (byte) 0, key.getValue());
        }
    }
}
