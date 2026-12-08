package android.content;
import android.content.pm.PackageManager;
import android.content.res.Resources;
import java.util.HashMap;
public final class Context {
    private final HashMap<String,SharedPreferences> stores = new HashMap<>();
    public SharedPreferences getSharedPreferences(String name,int mode) { return stores.computeIfAbsent(name,k->new SharedPreferences()); }
    public PackageManager getPackageManager() { return new PackageManager(); }
    public Resources getResources() { return new Resources(); }
}
