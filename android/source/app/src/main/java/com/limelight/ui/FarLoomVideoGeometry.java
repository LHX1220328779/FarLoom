package com.limelight.ui;

final class FarLoomVideoGeometry {
    interface BufferSize { void set(int width, int height); }

    private int videoWidth, videoHeight;
    int viewWidth, viewHeight;

    float aspectRatio() {
        return videoWidth > 0 && videoHeight > 0 ? (float) videoWidth / videoHeight : 16f / 9f;
    }

    boolean setVideoSize(int width, int height, BufferSize buffer) {
        if (width <= 0 || height <= 0 || (width == videoWidth && height == videoHeight)) return false;
        videoWidth = width;
        videoHeight = height;
        buffer.set(width, height);
        return true;
    }

    void fit(int availableWidth, int availableHeight) {
        viewWidth = availableWidth;
        viewHeight = availableHeight;
        if (videoWidth <= 0 || videoHeight <= 0 || availableWidth <= 0 || availableHeight <= 0) return;
        if ((long) availableWidth * videoHeight > (long) availableHeight * videoWidth) {
            viewWidth = Math.max(1, (int) ((long) availableHeight * videoWidth / videoHeight));
        } else {
            viewHeight = Math.max(1, (int) ((long) availableWidth * videoHeight / videoWidth));
        }
    }

}
