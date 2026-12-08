package android.view;
public final class Display {
    public static final class Mode {
        public int getPhysicalWidth(){return 1920;}
        public int getPhysicalHeight(){return 1080;}
        public float getRefreshRate(){return 60;}
    }
    public Mode[] getSupportedModes(){return new Mode[]{getMode()};}
    public Mode getMode(){return new Mode();}
    public int getWidth(){return 1920;}
    public int getHeight(){return 1080;}
    public void getRealSize(android.graphics.Point p){p.x=1920;p.y=1080;}
    public float[] getSupportedRefreshRates(){return new float[]{60};}
}
