#!/usr/bin/python3
"""Run actual Game input-area lifecycle methods with queued UI/IME test doubles."""
from pathlib import Path
import os
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]
SOURCE = Path(sys.argv[1]).resolve() if len(sys.argv) > 1 else ROOT / "android/source/app/src/main/java/com/limelight"


def method(source, signature):
    start = source.index(signature)
    opening = source.index("{", start)
    depth = 1
    cursor = opening + 1
    while depth:
        depth += (source[cursor] == "{") - (source[cursor] == "}")
        cursor += 1
    return source[start:cursor]


def main():
    source = (SOURCE / "Game.java").read_text()
    harness = r'''
import java.util.ArrayDeque;
import com.limelight.ui.FarLoomGestures;
import com.limelight.ui.FarLoomInputViewport;
public final class InputAreaLifecycleTest {
  static final class Rect {
    int left, top, right, bottom;
    Rect(int l, int t, int r, int b) { set(l,t,r,b); }
    void set(int l, int t, int r, int b) { left=l; top=t; right=r; bottom=b; }
    boolean isEmpty() { return right<=left || bottom<=top; }
    void offset(int x, int y) { left+=x;right+=x;top+=y;bottom+=y; }
  }
  static final class View { static final int VISIBLE=0, GONE=8; }
  static final class Build {
    static final class VERSION { static int SDK_INT=30; }
    static final class VERSION_CODES { static final int R=30; }
  }
  static final class R { static final class string { static final int flk_finish_input_composition=1; } }
  static final class Toast {
    static final int LENGTH_SHORT=0;
    static int count;
    static Toast makeText(Object context, int text, int duration) { return new Toast(); }
    void show() { ++count; }
  }
  static final class WindowInsets { static final class Type { static int ime() { return 1; } } }
  static final class WindowInsetsController {
    int shows, hides;
    void show(int type) { ++shows; }
    void hide(int type) { ++hides; }
  }
  static final class InputMethodManager {
    int restarts, shows, hides;
    void restartInput(Object stream) { ++restarts; }
    void showSoftInput(Object stream, int flags) { ++shows; }
    void hideSoftInputFromWindow(Object token, int flags) { ++hides; }
  }
  final class Stream {
    boolean composing;
    int dismisses, focuses;
    float x, y, scale;
    final WindowInsetsController insets=new WindowInsetsController();
    int getWidth() { return 1920; } int getHeight() { return 1080; }
    int getLeft() { return 0; } int getTop() { return 0; }
    int getPendingKeyModifiers() { return 0; }
    boolean hasComposingText() { return composing; }
    void post(Runnable run) { queue.add(run); }
    void requestFocus() { ++focuses; }
    void dismissTextInput() { ++dismisses; composing=false; }
    Object getWindowToken() { return this; }
    WindowInsetsController getWindowInsetsController() { return insets; }
    void setPivotX(float value) {} void setPivotY(float value) {}
    void setScaleX(float value) { scale=value; } void setScaleY(float value) {}
    void setTranslationX(float value) { x=value; } void setTranslationY(float value) { y=value; }
  }
  static final class KeyBar {
    boolean keyboard;
    int visibility=8;
    void setModifiers(int value) {}
    void setKeyboardMode(boolean value) { keyboard=value; }
    void setVisibility(int value) { visibility=value; }
  }
  static final class Layout {
    int bottom=1080;
    int getWidth() { return 1920; }
    Rect getVisibleVideoRect() { return new Rect(0,0,1920,bottom); }
    void setOcclusion(boolean visible,int l,int t,int r,int b) { bottom=1080-b; }
  }
  static final String INPUT_METHOD_SERVICE="input";
  final ArrayDeque<Runnable> queue=new ArrayDeque<>();
  final Stream streamView=new Stream();
  final KeyBar keyboardControls=new KeyBar();
  final Layout sessionLayout=new Layout();
  final InputMethodManager manager=new InputMethodManager();
  final FarLoomInputViewport inputViewport=new FarLoomInputViewport();
  final FarLoomGestures.Viewport viewport=new FarLoomGestures.Viewport();
  boolean inputAreaOpen, keyboardInputMode=true, inputEditorNeedsRestart=true;
  boolean inputViewportPosted, inputModeHidePending, showKeyboardAfterSheet, imeVisible;
  boolean connected=true,isHidingOverlays,finishing,focused=true,foreground=true,sessionViewOnly;
  final Object conn=new Object();
  Object sessionMenu;
  int cancels;
  void cancelFingerInput() { ++cancels; inputViewport.cancelTap(); }
  boolean isFinishing() { return finishing; }
  boolean hasWindowFocus() { return focused; }
  Object getSystemService(String name) { return manager; }
  void runOnUiThread(Runnable run) { run.run(); }
  void drain() {
    int count=0;
    while (!queue.isEmpty()) {
      if (++count>30) throw new AssertionError("unexpected perpetual UI work");
      queue.remove().run();
    }
  }
'''
    for signature in (
            "private void openSessionInput(", "private boolean changeSessionInputMode(",
            "private Rect inputVisibleRect(", "private void scheduleInputViewport(",
            "private void showKeyboardWhenFocused(", "private void updateKeyboardInsets(",
            "private void updateKeyboardControls(", "private void hideSessionKeyboard(",
            "private void hideSystemKeyboard(", "private void applyViewport(",
            "public boolean textInputAvailable("):
        harness += method(source, signature) + "\n"
    harness += r'''
  static int checks;
  static void check(boolean value,String message) {
    ++checks;
    if (!value) throw new AssertionError(message);
  }
  public static void main(String[] args) {
    InputAreaLifecycleTest test=new InputAreaLifecycleTest();
    test.viewport.scale=2.25f; test.viewport.tx=-430.25f; test.viewport.ty=-517.5f;
    test.inputViewport.recordTap(960,950,1920,1080);
    test.showKeyboardAfterSheet=true;
    test.showKeyboardWhenFocused();
    check(!test.inputAreaOpen,"focus request waits for queued UI before capturing view");
    test.drain();
    check(test.inputAreaOpen && test.keyboardInputMode,"first show opens text input area");
    check(test.manager.restarts==1 && test.streamView.insets.shows==1,"first editor initialized once");
    check(test.keyboardControls.visibility==View.VISIBLE && test.keyboardControls.keyboard,
          "dock visible while initial keyboard show is pending");
    test.updateKeyboardInsets(true,0,0,0,660);
    test.scheduleInputViewport();
    test.drain();
    check(test.viewport.scale==2.25f && test.viewport.ty!=-517.5f,"local focus preserves useful previous zoom");
    test.streamView.composing=true;
    int cancels=test.cancels;
    check(!test.changeSessionInputMode(false),"composition rejects switching to shortcuts");
    check(test.streamView.composing && test.streamView.dismisses==0 && test.cancels==cancels,
          "rejected mode switch keeps candidate/editor and current input state");
    check(Toast.count==1 && test.keyboardInputMode,"rejection reports the reason and preserves selected mode");
    test.streamView.composing=false;
    check(test.changeSessionInputMode(false),"committed text permits shortcuts mode");
    check(test.inputAreaOpen && !test.keyboardInputMode && test.inputModeHidePending,
          "shortcuts transition retains input-area ownership while IME hides");
    test.updateKeyboardInsets(false,0,0,0,0);
    check(test.inputAreaOpen && !test.inputModeHidePending && test.streamView.dismisses==0,
          "mode-caused IME hide neither dismisses editor nor restores viewport");
    check(test.keyboardControls.visibility==View.VISIBLE && !test.keyboardControls.keyboard,
          "shortcuts dock remains visible independently of IME");
    check(test.changeSessionInputMode(true),"keyboard can return");
    test.drain();
    check(test.manager.restarts==1 && test.streamView.dismisses==0,
          "mode return reuses editor without cancel/restart");
    test.updateKeyboardInsets(true,0,0,0,660);
    check(test.inputAreaOpen,"IME becoming visible preserves session");

    check(test.changeSessionInputMode(false) && test.changeSessionInputMode(true),
          "rapid shortcut-to-text reversal accepted");
    test.drain();
    int shows=test.streamView.insets.shows;
    test.updateKeyboardInsets(false,0,0,0,0);
    test.drain();
    check(test.inputAreaOpen && test.keyboardInputMode && test.streamView.insets.shows==shows+1,
          "late hide from rapid reversal requests keyboard again, never final-dismisses");
    check(test.manager.restarts==1 && test.streamView.dismisses==0,
          "rapid reversal preserves same editor");
    test.updateKeyboardInsets(true,0,0,0,660);
    test.updateKeyboardInsets(false,0,0,0,0);
    check(!test.inputAreaOpen && test.streamView.dismisses==1,"system keyboard dismissal closes whole input area");
    check(test.viewport.scale==2.25f && test.viewport.tx==-430.25f && test.viewport.ty==-517.5f,
          "final dismissal restores exact original fractional view");
    check(test.keyboardControls.visibility==View.GONE,"final dismissal hides dock");

    test.showKeyboardAfterSheet=true;
    test.showKeyboardWhenFocused();
    test.drain();
    check(test.manager.restarts==2,"new input session initializes its own editor");
    test.updateKeyboardInsets(true,0,0,0,660);
    check(test.changeSessionInputMode(false),"second session shortcuts");
    test.updateKeyboardInsets(false,0,0,0,0);
    test.hideSessionKeyboard();
    check(!test.inputAreaOpen && test.viewport.tx==-430.25f && test.viewport.ty==-517.5f,
          "closing shortcuts restores the pre-session view too");
    test.showKeyboardAfterSheet=true;
    test.showKeyboardWhenFocused();
    test.hideSessionKeyboard();
    test.drain();
    check(!test.inputAreaOpen && !test.showKeyboardAfterSheet,"late queued show cannot reopen a dismissed area");

    int restarts=test.manager.restarts;
    shows=test.streamView.insets.shows;
    test.showKeyboardAfterSheet=true;
    test.showKeyboardWhenFocused();
    test.sessionViewOnly=true;
    test.drain();
    check(!test.textInputAvailable() && !test.inputAreaOpen && !test.showKeyboardAfterSheet,
          "view-only entered before a queued keyboard request prevents opening the input area");
    check(test.manager.restarts==restarts && test.streamView.insets.shows==shows &&
          test.keyboardControls.visibility==View.GONE,"view-only request leaves the editor and dock closed");
    test.sessionViewOnly=false;
    test.showKeyboardAfterSheet=true;
    test.showKeyboardWhenFocused();
    test.drain();
    check(test.textInputAvailable() && test.inputAreaOpen && test.manager.restarts==restarts+1,
          "a fresh request opens the editor when input is available again");
    test.hideSessionKeyboard();
    System.out.println("Actual Game input-area lifecycle checks passed: "+checks);
  }
}
'''
    with tempfile.TemporaryDirectory(prefix="input-area.") as temporary:
        work = Path(temporary)
        fixture = work / "InputAreaLifecycleTest.java"
        fixture.write_text(harness)
        java_home = os.environ.get("JAVA_HOME")
        javac = str(Path(java_home) / "bin/javac") if java_home else "javac"
        java = str(Path(java_home) / "bin/java") if java_home else "java"
        subprocess.run([javac, "--release", "17", "-encoding", "UTF-8", "-d", str(work),
                        str(ROOT / "android/tests/fixtures/android/view/MotionEvent.java"),
                        str(SOURCE / "ui/FarLoomGestures.java"), str(SOURCE / "ui/FarLoomInputViewport.java"),
                        str(fixture)], check=True)
        subprocess.run([java, "-ea", "-cp", str(work), "InputAreaLifecycleTest"], check=True)


if __name__ == "__main__":
    main()
