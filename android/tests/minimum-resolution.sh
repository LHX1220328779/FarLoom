#!/usr/bin/env bash
# Focused, device-free JVM contract check. Platform/media stubs are test-only.
set -euo pipefail
here=$(cd -- "$(dirname -- "$0")" && pwd -P)
src="$here/../source/app/src/main/java/com/limelight"
out=$(mktemp -d)
trap 'rm -rf -- "$out"' EXIT
mapfile -d '' -t fixtures < <(find "$here/minimum-fixtures" -type f -name '*.java' -print0)
"${JAVA_HOME:+$JAVA_HOME/bin/}javac" --release 17 -encoding UTF-8 -d "$out" \
    "${fixtures[@]}" "$src/preferences/PreferenceConfiguration.java" \
    "$src/preferences/GlPreferences.java" "$src/preferences/FarLoomVideoOptions.java" \
    "$src/preferences/FarLoomStoredVideo.java" "$src/preferences/FarLoomVideoMode.java" \
    "$src/preferences/FarLoomStreamDraft.java" "$src/preferences/FarLoomResolutionChoice.java" \
    "$src/nvstream/FarLoomVideoContract.java" "$src/nvstream/StreamConfiguration.java" \
    "$here/FarLoomResolutionChoiceTest.java" "$here/FarLoomMinimumResolutionTest.java"
"${JAVA_HOME:+$JAVA_HOME/bin/}java" -ea -cp "$out" com.limelight.preferences.FarLoomMinimumResolutionTest
"${JAVA_HOME:+$JAVA_HOME/bin/}java" -ea -cp "$out" com.limelight.preferences.FarLoomResolutionChoiceTest
