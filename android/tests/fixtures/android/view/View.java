package android.view;

import android.content.Context;
import android.content.SharedPreferences;

public final class View {
    private final Context context = new Context() {
        @Override
        public SharedPreferences getSharedPreferences(String name, int mode) {
            throw new UnsupportedOperationException();
        }
    };

    public int getWidth() { return 1280; }
    public int getHeight() { return 720; }
    public Context getContext() { return context; }
}
