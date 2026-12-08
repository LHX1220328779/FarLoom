package android.content;
import java.util.HashMap;
import java.util.Map;
/** Test-only in-memory preferences; never packaged with the application. */
public final class SharedPreferences {
    private final Map<String,Object> values = new HashMap<>();
    public Map<String,?> getAll() { return new HashMap<>(values); }
    public boolean contains(String key) { return values.containsKey(key); }
    public String getString(String key,String fallback) { return (String)values.getOrDefault(key,fallback); }
    public int getInt(String key,int fallback) { return (Integer)values.getOrDefault(key,fallback); }
    public boolean getBoolean(String key,boolean fallback) { return (Boolean)values.getOrDefault(key,fallback); }
    public Editor edit() { return new Editor(); }
    public final class Editor {
        private final Map<String,Object> pending = new HashMap<>();
        public Editor putString(String key,String value) { pending.put(key,value);return this; }
        public Editor putInt(String key,int value) { pending.put(key,value);return this; }
        public Editor putBoolean(String key,boolean value) { pending.put(key,value);return this; }
        public Editor remove(String key) { pending.put(key,null);return this; }
        public void apply() { commit(); }
        public boolean commit() { pending.forEach((key,value)->{if(value==null)values.remove(key);else values.put(key,value);});return true; }
    }
}
