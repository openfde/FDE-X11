package com.fde.x11.input;

import static org.junit.Assert.assertEquals;

import com.fde.fusionwindowmanager.WindowAttribute;

import org.junit.Test;

public class InputEventSenderTest {
    @Test
    public void wheelUsesInjectorEvenWhenWindowEventInterfaceIsAvailable() {
        RecordingStub injector = new RecordingStub(new WindowAttribute(7, 0, 0));
        RecordingStub windowEvents = new RecordingStub(null);
        InputEventSender sender = new InputEventSender(injector);
        sender.setEventInterface(windowEvents);

        sender.sendMouseWheelEvent(12.5f, -24f);

        assertEquals(0, windowEvents.legacyWheelEventCount);
        injector.assertWheelEvent(12.5f, -24f);
    }

    @Test
    public void wheelUsesInjectorWithoutWindowEventInterface() {
        RecordingStub injector = new RecordingStub(new WindowAttribute(3, 0, 0));
        InputEventSender sender = new InputEventSender(injector);

        sender.sendMouseWheelEvent(-8f, 16f);

        injector.assertWheelEvent(-8f, 16f);
    }

    private static class RecordingStub implements InputStub {
        private final WindowAttribute attribute;
        private int mouseEventCount;
        private int legacyWheelEventCount;
        private float wheelX;
        private float wheelY;

        RecordingStub(WindowAttribute attribute) {
            this.attribute = attribute;
        }

        @Override
        public void sendMouseEvent(float x, float y, int whichButton, boolean buttonDown,
                                   boolean relative, int index) {
            mouseEventCount++;
        }

        @Override
        public void sendMouseWheelEvent(float deltaX, float deltaY) {
            legacyWheelEventCount++;
            wheelX = deltaX;
            wheelY = deltaY;
        }

        @Override
        public boolean sendKeyEvent(int scanCode, int keyCode, boolean keyDown) {
            return false;
        }

        @Override
        public void sendTextEvent(byte[] utf8Bytes) {}

        @Override
        public void sendUnicodeEvent(int code) {}

        @Override
        public void sendTouchEvent(int action, int pointerId, int x, int y) {}

        @Override
        public WindowAttribute getAttribute() {
            return attribute;
        }

        void assertWheelEvent(float expectedX, float expectedY) {
            assertEquals(1, legacyWheelEventCount);
            assertEquals(0, mouseEventCount);
            assertEquals(expectedX, wheelX, 0.0001f);
            assertEquals(expectedY, wheelY, 0.0001f);
        }
    }
}
