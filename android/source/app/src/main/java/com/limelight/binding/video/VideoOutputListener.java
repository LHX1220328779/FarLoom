package com.limelight.binding.video;

public interface VideoOutputListener {
    void onPerfUpdate(String text);
    void onVideoSizeChanged(int width, int height);
}
