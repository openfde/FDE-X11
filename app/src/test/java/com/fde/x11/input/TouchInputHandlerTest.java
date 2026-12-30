package com.fde.x11.input;

import static org.junit.Assert.assertEquals;

import org.junit.Test;

public class TouchInputHandlerTest {
    @Test
    public void zeroGestureDistanceProducesNoScroll() {
        assertEquals(0, TouchInputHandler.gestureDistanceToWheelDelta(0), 0);
    }

    @Test
    public void smallGestureDistanceKeepsContinuousScale() {
        assertEquals(1.781684f, TouchInputHandler.gestureDistanceToWheelDelta(0.7126736f), 0.0001);
        assertEquals(-1.781684f, TouchInputHandler.gestureDistanceToWheelDelta(-0.7126736f), 0.0001);
    }

    @Test
    public void mediumGestureDistanceKeepsContinuousScale() {
        assertEquals(12.5f, TouchInputHandler.gestureDistanceToWheelDelta(5), 0.0001);
        assertEquals(-12.5f, TouchInputHandler.gestureDistanceToWheelDelta(-5), 0.0001);
    }

    @Test
    public void largeGestureDistanceIsNotCapped() {
        assertEquals(240f, TouchInputHandler.gestureDistanceToWheelDelta(96), 0.0001);
        assertEquals(-240f, TouchInputHandler.gestureDistanceToWheelDelta(-96), 0.0001);
    }
}
