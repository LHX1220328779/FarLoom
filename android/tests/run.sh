#!/usr/bin/env bash
set -euo pipefail
here=$(cd -- "$(dirname -- "$0")" && pwd -P)
main="${1:-$here/../source}/app/src/main"
src="$main/java/com/limelight"
out=$(mktemp -d)
trap 'rm -rf -- "$out"' EXIT
# Nested drawables may be inflated without a Theme, even when their View has one.
shopt -s nullglob
if grep -lEz "android:drawable[[:space:]]*=[[:space:]]*['\"]\?" "$main"/res/drawable*/fl*.xml; then
    printf 'FarLoom drawable item depends on a runtime theme\n' >&2
    exit 1
fi
if ! grep -q 'android:background="@android:color/transparent"' "$main/res/layout/fl_device_list.xml" ||
   ! grep -q 'android:background="@drawable/fl_group"' "$main/res/layout/fl_device_row.xml"; then
    printf 'FarLoom device surface must follow row height, not the list viewport\n' >&2
    exit 1
fi
printf 'FarLoom drawable and row-surface resource guards passed\n'
if grep -Eq 'registerForContextMenu|onCreateContextMenu' "$src/PcView.java" ||
   ! grep -Fq 'setOnItemLongClickListener' "$src/PcView.java" ||
   ! grep -Fq 'style="@style/FlGroupAction"' "$main/res/layout/fl_sheet_row_action.xml" ||
   ! grep -Fq 'style="@style/FlAction"' "$main/res/layout/fl_sheet_header_action.xml" ||
   ! grep -Fq 'android:background="@drawable/fl_session_control"' "$main/res/layout/fl_sheet_row_action.xml" ||
   ! grep -Fq 'android:background="@drawable/fl_sheet_action_bg"' "$main/res/layout/fl_sheet_header_action.xml"; then
    printf 'FarLoom device actions and sheet controls must use the native styled sheet\n' >&2
    exit 1
fi
printf 'FarLoom native menu and styled sheet resource guards passed\n'
if ! grep -Fq 'getHolder()::setFixedSize' "$src/ui/StreamView.java" ||
   ! grep -Fq 'streamView.setVideoSize(prefConfig.width, prefConfig.height)' "$src/Game.java" ||
   grep -Eq 'prefConfig\.stretchVideo|SCALE_TO_FIT_WITH_CROPPING' "$src/Game.java" "$src/binding/video/MediaCodecDecoderRenderer.java"; then
    printf 'Desktop must always fit; the native surface buffer must track the video, not the phone layout\n' >&2
    exit 1
fi
if ! grep -Fq '<string name="fl_start">进入桌面</string>' "$main/res/values/farloom.xml" ||
   ! grep -Fq 'case START: return R.string.fl_start;' "$src/grid/PcGridAdapter.java"; then
    printf 'FarLoom ready-state action must be labeled Enter Desktop\n' >&2
    exit 1
fi
mapfile -d '' -t fixtures < <(find "$here/fixtures" -type f -name '*.java' -print0)
"${JAVA_HOME:+$JAVA_HOME/bin/}javac" --release 17 -encoding UTF-8 -sourcepath "$here/fixtures" -d "$out" \
    "${fixtures[@]}" "$src/LimeLog.java" "$src/nvstream/http/NvApp.java" "$src/nvstream/FarLoomLaunch.java" \
    "$src/ui/FarLoomGestures.java" "$src/ui/FarLoomDeviceAction.java" "$src/ui/FarLoomRecent.java" \
    "$src/ui/FarLoomHistory.java" "$src/ui/FarLoomQuickApps.java" \
    "$src/nvstream/input/MouseButtonPacket.java" "$src/binding/input/touch/"*.java "$here/FarLoomTest.java" "$here/FarLoomNativeTouchTest.java" \
    "$src/binding/input/FarLoomRemoteKeys.java" "$src/nvstream/FarLoomConnectionGate.java" \
    "$src/preferences/FarLoomStreamDraft.java" "$src/preferences/FarLoomVideoMode.java" "$src/nvstream/FarLoomVideoContract.java" "$here/FarLoomSessionTest.java" \
    "$src/preferences/FarLoomResolutionChoice.java" "$here/FarLoomResolutionChoiceTest.java" \
    "$src/preferences/FarLoomManualAddress.java" "$here/FarLoomManualAddressTest.java" \
    "$src/nvstream/http/ComputerDetails.java" "$src/nvstream/mdns/MdnsComputer.java" "$src/computers/PeerDetails.java" "$here/PeerDetailsTest.java" \
    "$src/nvstream/http/FarLoomHostIdentity.java" "$here/FarLoomHostIdentityTest.java" \
    "$src/nvstream/wol/WakeOnLanSender.java" "$here/FarLoomWakeOnLanTest.java" \
    "$src/ui/FarLoomVideoGeometry.java" "$here/FarLoomVideoGeometryTest.java" \
    "$src/nvstream/http/FarLoomDisplays.java" "$src/ui/FarLoomRailSwipe.java" "$here/FarLoomDisplaysTest.java" \
    "$here/FarLoomZoomPanTest.java" "$src/ui/FarLoomInputViewport.java" "$here/FarLoomInputViewportTest.java"
"${JAVA_HOME:+$JAVA_HOME/bin/}java" -ea -cp "$out" FarLoomTest
"${JAVA_HOME:+$JAVA_HOME/bin/}java" -ea -cp "$out" FarLoomNativeTouchTest
"${JAVA_HOME:+$JAVA_HOME/bin/}java" -ea -cp "$out" FarLoomSessionTest
"${JAVA_HOME:+$JAVA_HOME/bin/}java" -ea -cp "$out" com.limelight.preferences.FarLoomResolutionChoiceTest
"${JAVA_HOME:+$JAVA_HOME/bin/}java" -ea -cp "$out" com.limelight.preferences.FarLoomManualAddressTest
"${JAVA_HOME:+$JAVA_HOME/bin/}java" -ea -cp "$out" com.limelight.computers.PeerDetailsTest
"${JAVA_HOME:+$JAVA_HOME/bin/}java" -ea -cp "$out" com.limelight.nvstream.http.FarLoomHostIdentityTest
"${JAVA_HOME:+$JAVA_HOME/bin/}java" -ea -cp "$out" com.limelight.nvstream.wol.FarLoomWakeOnLanTest
"${JAVA_HOME:+$JAVA_HOME/bin/}java" -ea -cp "$out" com.limelight.ui.FarLoomVideoGeometryTest
"${JAVA_HOME:+$JAVA_HOME/bin/}java" -ea -cp "$out" FarLoomDisplaysTest
"${JAVA_HOME:+$JAVA_HOME/bin/}java" -ea -cp "$out" FarLoomZoomPanTest
"${JAVA_HOME:+$JAVA_HOME/bin/}java" -ea -cp "$out" FarLoomInputViewportTest
python3 "$here/input_area_lifecycle.py" "$src"
