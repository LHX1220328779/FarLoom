package com.limelight.nvstream.http;

import org.xml.sax.Attributes;
import org.xml.sax.InputSource;
import org.xml.sax.SAXException;
import org.xml.sax.helpers.DefaultHandler;

import java.io.IOException;
import java.io.StringReader;
import java.util.ArrayList;
import java.util.Collections;
import java.util.HashSet;
import java.util.List;
import java.util.Set;

import javax.xml.parsers.SAXParserFactory;

/** Bounded, versioned display inventory from the paired host's authenticated serverinfo. */
public final class FarLoomDisplays {
    public static final int MAX_DISPLAYS = 12;
    public static final int MAX_RESPONSE = 65536;
    public static final byte SELECT_SLOT_FLAG = 0x40;

    public static short selectSlotKey(int index) {
        return index >= 0 && index < MAX_DISPLAYS ? (short) (0x4600 + index) : 0;
    }

    public static final class Display {
        public final String id, name;
        public final int index, width, height;
        public final boolean current;

        private Display(String id, String name, int index, int width, int height, boolean current) {
            this.id = id; this.name = name; this.index = index;
            this.width = width; this.height = height; this.current = current;
        }
    }

    public final boolean supported;
    public final List<Display> displays;

    private FarLoomDisplays(boolean supported, List<Display> displays) {
        this.supported = supported;
        this.displays = Collections.unmodifiableList(new ArrayList<>(displays));
    }

    public Display current() {
        for (Display display : displays) if (display.current) return display;
        return null;
    }

    public Display find(String id) {
        for (Display display : displays) if (display.id.equals(id)) return display;
        return null;
    }

    public Display adjacent(int direction) {
        Display current = current();
        if (current == null || displays.size() < 2 || direction == 0) return null;
        int position = displays.indexOf(current);
        return displays.get((position + (direction > 0 ? 1 : displays.size() - 1)) % displays.size());
    }

    public static FarLoomDisplays parse(String xml, String expectedUuid, int expectedAppId) throws IOException {
        if (xml == null || xml.length() > MAX_RESPONSE || xml.contains("<!DOCTYPE") || xml.contains("<!ENTITY")) {
            throw new IOException("Invalid display response");
        }
        Parser parser = new Parser();
        try {
            SAXParserFactory factory = SAXParserFactory.newInstance();
            factory.setNamespaceAware(false);
            factory.newSAXParser().parse(new InputSource(new StringReader(xml)), parser);
        } catch (Exception error) {
            throw new IOException("Invalid display inventory", error);
        }
        if (!parser.finished || expectedUuid == null || !expectedUuid.equals(parser.uuid) ||
                !"1".equals(parser.paired) || parser.appId != expectedAppId ||
                parser.state == null || !parser.state.endsWith("_SERVER_BUSY")) {
            throw new IOException("Host or session changed");
        }
        return new FarLoomDisplays(parser.versionOne && parser.stableSelector, parser.displays);
    }

    private static final class Parser extends DefaultHandler {
        final List<Display> displays = new ArrayList<>();
        final Set<String> ids = new HashSet<>();
        final Set<Integer> indices = new HashSet<>();
        final Set<String> fields = new HashSet<>();
        final StringBuilder text = new StringBuilder();
        int depth, extensionDepth, displayDepth, currentCount;
        boolean finished, seenExtension, versionOne, stableSelector;
        String uuid, paired, state, id, name;
        int appId = -1, index, width, height;
        boolean current;

        @Override public InputSource resolveEntity(String publicId, String systemId) throws SAXException {
            throw new SAXException("External entities are not supported");
        }

        @Override public void startElement(String uri, String localName, String tag, Attributes attrs) throws SAXException {
            depth++;
            if (depth > 5) throw new SAXException("Display response is too deeply nested");
            text.setLength(0);
            if (depth == 1) {
                if (!"root".equals(tag) || !"200".equals(attrs.getValue("status_code"))) throw new SAXException("Host rejected request");
            } else if ("FarLoomDisplays".equals(tag)) {
                if (depth != 2 || seenExtension) throw new SAXException("Duplicate display inventory");
                seenExtension = true; extensionDepth = depth;
                versionOne = "1".equals(attrs.getValue("version"));
                stableSelector = "stable-slot".equals(attrs.getValue("selector"));
            } else if (extensionDepth > 0 && versionOne) {
                if (depth == extensionDepth + 1 && "Display".equals(tag)) {
                    if (displays.size() >= MAX_DISPLAYS) throw new SAXException("Too many displays");
                    displayDepth = depth; fields.clear(); id = name = null; index = width = height = -1; current = false;
                } else if (displayDepth == 0 || depth != displayDepth + 1 ||
                        !("id".equals(tag) || "index".equals(tag) || "name".equals(tag) ||
                                "width".equals(tag) || "height".equals(tag) || "current".equals(tag)) || !fields.add(tag)) {
                    throw new SAXException("Invalid display field");
                }
            }
        }

        @Override public void characters(char[] chars, int start, int length) throws SAXException {
            if (text.length() + length > 1024) throw new SAXException("Display field too long");
            text.append(chars, start, length);
        }

        @Override public void endElement(String uri, String localName, String tag) throws SAXException {
            String value = text.toString().trim();
            if (displayDepth > 0 && depth == displayDepth + 1) {
                switch (tag) {
                    case "id": id = label(value); break;
                    case "name": name = label(value); break;
                    case "index": index = number(value, 0, MAX_DISPLAYS - 1); break;
                    case "width": width = number(value, 1, 32768); break;
                    case "height": height = number(value, 1, 32768); break;
                    case "current": current = number(value, 0, 1) == 1; break;
                }
            } else if (displayDepth > 0 && depth == displayDepth) {
                if (fields.size() != 6 || !ids.add(id) || !indices.add(index) || (current && ++currentCount > 1)) {
                    throw new SAXException("Invalid or duplicate display");
                }
                displays.add(new Display(id, name, index, width, height, current));
                displayDepth = 0;
            } else if (depth == 2) {
                switch (tag) {
                    case "uniqueid":
                        if (uuid != null) throw new SAXException("Duplicate host identity");
                        uuid = value; break;
                    case "PairStatus":
                        if (paired != null) throw new SAXException("Duplicate pairing state");
                        paired = value; break;
                    case "state":
                        if (state != null) throw new SAXException("Duplicate session state");
                        state = value; break;
                    case "currentgame":
                        if (appId != -1) throw new SAXException("Duplicate app identity");
                        appId = number(value, 0, Integer.MAX_VALUE); break;
                    case "FarLoomDisplays": extensionDepth = 0; break;
                }
            } else if (depth == 1) finished = true;
            depth--;
            text.setLength(0);
        }

        private static int number(String value, int minimum, int maximum) throws SAXException {
            try {
                if (!value.matches("[0-9]+")) throw new NumberFormatException();
                int result = Integer.parseInt(value);
                if (result < minimum || result > maximum) throw new NumberFormatException();
                return result;
            } catch (NumberFormatException error) {
                throw new SAXException("Invalid display number");
            }
        }

        private static String label(String value) throws SAXException {
            if (value.isEmpty() || value.length() > 128) throw new SAXException("Invalid display label");
            for (int i = 0; i < value.length(); i++) if (Character.isISOControl(value.charAt(i))) throw new SAXException("Invalid display label");
            return value;
        }
    }
}
