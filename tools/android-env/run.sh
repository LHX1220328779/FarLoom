#!/usr/bin/env bash
# Linux x86_64. Build a copy of the fork; never write build output into android/source.
set -euo pipefail
umask 077
root=$(cd -- "$(dirname -- "$0")/../.." && pwd -P)
state=${FARLOOM_ANDROID_STATE:-"$root/build/android-env"}
state=$(realpath -m -- "$state")
local_jdk="$state/toolchains/temurin-17"
gradle="$state/toolchains/gradle-9.7.1/bin/gradle"
sdk=${ANDROID_HOME:-${ANDROID_SDK_ROOT:-"$state/sdk"}}
ndk=29.0.14206865
bt=36.0.0

usage() {
    printf '%s\n' \
        'bash tools/android-env/run.sh prepare                  # verified JDK 17 / Gradle 9.7.1 only' \
        'bash tools/android-env/run.sh doctor                   # local component inventory' \
        'bash tools/android-env/run.sh sdk-list                 # query exact Google repository packages, no install' \
        'bash tools/android-env/run.sh sdk-user                 # user-only interactive SDK install' \
        'bash tools/android-env/run.sh build [GRADLE_PROJECT]   # signed non-root debug APK, not release' \
        'Use make android-build to embed the shared workbench in a debug build.' \
        'bash tools/android-env/run.sh release-unsigned         # optimized, unsigned input for owner signing' \
        'bash tools/android-env/run.sh release-abis             # four standalone unsigned APKs and universal fallback' \
        'Use make android-release or android-release-abis to embed the current shared workbench.' \
        'Use make android-release-native for the compatibility native UI without shared workbench assets.' \
        'Set FARLOOM_ANDROID_OFFLINE=1 on a build to require a local source, provisioned tools and cached Gradle dependencies.' \
        'Set FARLOOM_ANDROID_KEEP_INTERMEDIATES=1 to keep generated compiler files after a verified build; failed builds keep them.' \
        '' \
        'To use an existing provisioned SDK, export ANDROID_HOME and skip sdk-user.' \
        'Otherwise run sdk-user personally. It uses the Google Maven SDK manager and prompts you' \
        'to review required SDK terms. Only approved packages are installed in the local state.' \
        'No command copies license hashes, accepts terms for you, or changes your account settings.' \
        "State: $state (override with FARLOOM_ANDROID_STATE). Source default: $root/android/source."
}
die() { printf 'ERROR: %s\n' "$*" >&2; exit 1; }
check_digest() { local digest; digest=$(sha256sum -- "$1"); [[ ${digest%% *} == "$2" ]]; }
fetch() {
    local url=$1 archive=$2 sha=$3 part
    mkdir -p -- "$(dirname -- "$archive")"
    if [[ ! -f $archive ]]; then
        part=$(mktemp -- "$archive.XXXXXXXX")
        if ! curl --proto '=https' --proto-redir '=https' -fsSL --retry 3 --connect-timeout 15 \
            --max-time 1200 -o "$part" "$url" || ! check_digest "$part" "$sha"; then
            rm -f -- "$part"; die "Download or SHA-256 verification failed: $url"
        fi
        mv -T -- "$part" "$archive"
    fi
    check_digest "$archive" "$sha" || die "Cached archive has the wrong SHA-256: $archive"
}
prepare() {
    local tmp archive
    mkdir -p -- "$state/toolchains" "$state/home" "$state/android-user" "$state/gradle-home"
    if [[ -z ${JAVA_HOME:-} ]]; then
        [[ $(uname -sm) == 'Linux x86_64' ]] || die 'Set JAVA_HOME to a JDK 17 on this host.'
        if [[ ! -x $local_jdk/bin/javac ]]; then
            archive="$state/downloads/jdk/temurin-17.0.21.1-2.tar.gz"
            fetch 'https://github.com/adoptium/temurin17-binaries/releases/download/jdk-17.0.21.1%2B2/OpenJDK17U-jdk_x64_linux_hotspot_17.0.21.1_2.tar.gz' \
                "$archive" 0b0ac5eab6db6abaec68c9913bcddb31321e5da411c45073d520d9c125e6f7b4
            tmp=$(mktemp -d -- "$state/toolchains/.jdk.XXXXXXXX")
            tar --no-same-owner -xzf "$archive" --strip-components=1 -C "$tmp"
            mv -T -- "$tmp" "$local_jdk"
        fi
        export JAVA_HOME="$local_jdk"
    fi
    [[ -x $JAVA_HOME/bin/javac ]] || die "No javac in JAVA_HOME=$JAVA_HOME"
    [[ $("$JAVA_HOME/bin/javac" -version 2>&1) == 'javac 17.'* ]] || die 'Use a JDK 17 for this pinned build.'
    if [[ ! -x $gradle ]]; then
        archive="$state/downloads/gradle/gradle-9.7.1-bin.zip"
        fetch 'https://services.gradle.org/distributions/gradle-9.7.1-bin.zip' "$archive" \
            acd53f1edaf02f1a8ff99879f8a34b302661a057d9b063ae9e35b552f804d20a
        tmp=$(mktemp -d -- "$state/toolchains/.gradle.XXXXXXXX")
        unzip -q "$archive" -d "$tmp"
        mv -T -- "$tmp/gradle-9.7.1" "$state/toolchains/gradle-9.7.1"
        rmdir -- "$tmp"
    fi
    export PATH="$JAVA_HOME/bin:$PATH" GRADLE_USER_HOME="$state/gradle-home" ANDROID_USER_HOME="$state/android-user"
    export HOME="$state/home" ANDROID_HOME="$sdk" ANDROID_SDK_ROOT="$sdk"
}
doctor() {
    local missing=0 item jdk=${JAVA_HOME:-$local_jdk}
    for item in "$jdk/bin/javac" "$gradle" "$sdk/build-tools/$bt/aapt" "$sdk/build-tools/$bt/apksigner" \
        "$sdk/build-tools/$bt/zipalign" "$sdk/ndk/$ndk/ndk-build"; do
        if [[ -x $item ]]; then printf 'OK       %s\n' "$item"; else printf 'MISSING  %s\n' "$item"; missing=1; fi
    done
    if [[ -f $sdk/platforms/android-37.0/android.jar || -f $sdk/platforms/android-37/android.jar ]]; then
        printf 'OK       Android API 37 platform\n'
    else printf 'MISSING  platforms;android-37.0 in %s\n' "$sdk"; missing=1; fi
    if [[ $missing != 0 ]]; then printf 'Run prepare and provide a provisioned SDK; see --help.\n'; fi
    return "$missing"
}
sdk_manager() {
    local cp manager_project="$state/manager-project"
    mkdir -p -- "$manager_project"
    cp -- "$root/tools/android-env/sdk-manager/"{build,settings}.gradle "$manager_project/"
    cp=$("$gradle" --project-dir "$manager_project" --project-cache-dir "$state/manager-cache" \
        --no-daemon --console=plain -q "-Duser.home=$HOME" classpath </dev/null)
    "$JAVA_HOME/bin/java" "-Duser.home=$HOME" -cp "$cp" com.android.sdklib.tool.sdkmanager.SdkManagerCli \
        --sdk_root="$sdk" "$@"
}
sdk_list() {
    sdk="$state/sdk-query"; prepare; mkdir -p -- "$sdk"
    sdk_manager --list >"$state/available-sdk-packages.txt" </dev/null
    grep -E '^ *(platforms;android-37\.0|build-tools;36\.0\.0|ndk;29\.0\.14206865|platform-tools) +\|' \
        "$state/available-sdk-packages.txt"
}
sdk_user() {
    [[ $# == 0 && -t 0 && -t 1 ]] || die 'SDK setup requires a person at an interactive terminal (no arguments).'
    sdk="$state/sdk"; prepare; mkdir -p -- "$sdk"
    printf 'Review SDK terms yourself. Decline or interrupt to cancel. Installing only in %s\n' "$sdk"
    sdk_manager 'platforms;android-37.0' "build-tools;$bt" "ndk;$ndk" 'platform-tools'
    doctor
}
prune_verified_intermediates() {
    local generated="$1/project/app/build"
    [[ ${FARLOOM_ANDROID_KEEP_INTERMEDIATES:-0} == 0 ]] || return 0
    if [[ $(realpath -e -- "$generated") != "$generated" ]]; then
        printf 'Skipping cleanup of a redirected build directory: %s\n' "$generated" >&2
        return 0
    fi
    rm -rf --one-file-system -- "$generated/intermediates" "$generated/generated" "$generated/tmp"
}
build() {
    local kind=$1; shift
    local source=${1:-"$root/android/source"} work project log apk name out abi task appid variant input_hash patch_hash output_hash
    local ui_assets=${FARLOOM_ANDROID_WORKBENCH_ASSETS:-} ui_hash="" ui_notices_hash=""
    local -a extra=()
    local -a gradle_options=()
    if [[ $kind == release || $kind == release-abis ]]; then
        task=:app:assembleNonRootRelease; appid=dev.farloom.android.unofficial; variant=release
        name=farloom-nonroot-release-unsigned.apk
        if [[ $kind == release-abis ]]; then extra+=(-PfarloomAbiApks=true); fi
    else
        task=:app:assembleNonRootDebug; appid=dev.farloom.android.debug; variant=debug
        name=farloom-nonroot-debug.apk
    fi
    [[ $# -le 1 ]] || die 'build accepts at most one source directory.'
    case ${FARLOOM_ANDROID_KEEP_INTERMEDIATES:-0} in 0|1) ;; *) die 'FARLOOM_ANDROID_KEEP_INTERMEDIATES must be 0 or 1.' ;; esac
    case "${FARLOOM_ANDROID_OFFLINE:-0}" in
        0) ;;
        1)
            [[ -d $source && -x ${JAVA_HOME:-$local_jdk}/bin/javac && -x $gradle ]] ||
                die 'Offline builds require an existing source, JDK 17 and Gradle 9.7.1; nothing was downloaded.'
            gradle_options+=(--offline --max-workers=2)
            ;;
        *) die 'FARLOOM_ANDROID_OFFLINE must be 0 or 1.' ;;
    esac
    prepare
    if [[ ${#gradle_options[@]} -gt 0 ]]; then doctor || die 'Offline Android SDK prerequisites are missing.'; fi
    work=$(mktemp -d -- "$state/build.XXXXXXXX"); project="$work/project"; log="$work/gradle.log"
    if [[ -d $source ]]; then
        mkdir -- "$project"
        rsync -a --exclude=.git --exclude=.gradle --exclude=.cxx --exclude=local.properties \
            --exclude=/build/ --exclude=/app/build/ -- "$source/" "$project/"
    elif [[ $# == 0 && -f $root/android/prepare.sh ]]; then
        bash "$root/android/prepare.sh" "$project"
    else die "Cannot find Gradle project: $source"; fi
    grep -Fq 'gradle-9.7.1-bin.zip' "$project/gradle/wrapper/gradle-wrapper.properties" || die 'Unexpected wrapper version.'
    # Bind evidence to the isolated snapshot before Gradle writes its own files.
    input_hash=$(LC_ALL=C tar -C "$project" --format=gnu --sort=name --mtime=@0 --owner=0 --group=0 \
        --numeric-owner --mode='u=rwX,go=rX' --exclude=.git -cf - . | sha256sum)
    input_hash=${input_hash%% *}; patch_hash=$(sha256sum -- "$root/android/farloom.patch"); patch_hash=${patch_hash%% *}
    if [[ $# == 0 && $input_hash != "$(<"$root/android/source-tree.sha256")" ]]; then
        die 'Default build snapshot does not match the pinned Android source.'
    fi
    if [[ -n $ui_assets ]]; then
        ui_assets=$(realpath -e -- "$ui_assets")
        mkdir -p -- "$work/ui-assets/workbench"
        for asset in index.html THIRD-PARTY-NOTICES.txt; do
            [[ -f $ui_assets/workbench/$asset && ! -L $ui_assets/workbench/$asset ]] || die "Missing shared workbench asset: $asset"
            cp -- "$ui_assets/workbench/$asset" "$work/ui-assets/workbench/"
        done
        ui_hash=$(sha256sum -- "$work/ui-assets/workbench/index.html"); ui_hash=${ui_hash%% *}
        ui_notices_hash=$(sha256sum -- "$work/ui-assets/workbench/THIRD-PARTY-NOTICES.txt"); ui_notices_hash=${ui_notices_hash%% *}
        extra+=("-PfarloomWorkbenchAssets=$work/ui-assets")
    fi
    printf 'Building %s. Full log: %s\n' "$task" "$log"
    if ! "$gradle" --project-dir "$project" --no-daemon --console=plain "${gradle_options[@]}" \
        "-Duser.home=$HOME" -Pandroid.builder.sdkDownload=false "${extra[@]}" "$task" >"$log" 2>&1 </dev/null; then
        tail -n 32 -- "$log" >&2; die "No new APK published. Check $log"
    fi
    out="$state/artifacts/${work##*/}"
    if [[ $kind == release-abis ]]; then
        [[ -s $project/app/build/outputs/mapping/nonRootRelease/mapping.txt ]] || die 'R8 map missing.'
        python3 -I "$root/tools/android-env/abi_apks.py" "$project/app/build/outputs/apk/nonRoot/release" \
            "$sdk/build-tools/$bt" "$out" "$input_hash" "$patch_hash" "$ui_hash" "$ui_notices_hash"
        prune_verified_intermediates "$work"
        printf 'Verified unsigned APK set: %s\n' "$out"
        return
    fi
    apk="$project/app/build/outputs/apk/nonRoot/$variant/app-nonRoot-$variant.apk"
    if [[ $kind == release ]]; then apk="${apk%.apk}-unsigned.apk"; fi
    [[ -s $apk ]] || die "Gradle succeeded but no expected APK: $apk"
    "$sdk/build-tools/$bt/zipalign" -c -P 16 4 "$apk"
    "$sdk/build-tools/$bt/aapt" dump badging "$apk" >"$work/badging.txt"
    grep -qF "package: name='$appid'" "$work/badging.txt" || die 'Unexpected fork application ID.'
    if [[ $kind == release ]]; then
        if grep -q '^application-debuggable' "$work/badging.txt"; then die 'Release must not be debuggable'; fi
        if "$sdk/build-tools/$bt/apksigner" verify --verbose "$apk" >"$work/signature.txt" 2>&1; then
            die 'Unexpected signed build: never publish with an unrequested release identity.'
        fi
        [[ -s $project/app/build/outputs/mapping/nonRootRelease/mapping.txt ]] || die 'R8 map missing.'
    else
        "$sdk/build-tools/$bt/apksigner" verify --verbose --print-certs "$apk" >"$work/signature.txt"
        grep -q '^application-debuggable' "$work/badging.txt" || die 'Expected Android debuggable flag.'
    fi
    unzip -Z1 "$apk" >"$work/apk-entries.txt"
    grep -qxF 'classes.dex' "$work/apk-entries.txt" || die 'No compiled dex payload.'
    if [[ -n $ui_hash ]]; then
        local embedded_hash
        embedded_hash=$(unzip -p "$apk" assets/workbench/index.html | sha256sum)
        [[ ${embedded_hash%% *} == "$ui_hash" ]] || die 'APK workbench asset does not match the build input.'
        grep -qxF 'assets/workbench/THIRD-PARTY-NOTICES.txt' "$work/apk-entries.txt" || die 'Workbench notices are missing.'
        embedded_hash=$(unzip -p "$apk" assets/workbench/THIRD-PARTY-NOTICES.txt | sha256sum)
        [[ ${embedded_hash%% *} == "$ui_notices_hash" ]] || die 'APK workbench notices do not match the build input.'
    elif grep -q '^assets/workbench/' "$work/apk-entries.txt"; then
        die 'Unexpected workbench assets in the native compatibility build.'
    fi
    for abi in arm64-v8a armeabi-v7a x86 x86_64; do
        grep -qxF "lib/$abi/libmoonlight-core.so" "$work/apk-entries.txt" || die "No native streaming library for $abi."
    done
    mkdir -p -- "$state/artifacts"
    mkdir -- "$out"; cp -- "$apk" "$out/$name"
    (cd -- "$out" && sha256sum "$name" >SHA256SUMS)
    output_hash=$(sha256sum -- "$out/$name"); output_hash=${output_hash%% *}
    {
        printf '{"variant":"%s","signed":%s,"source_tree_sha256":"%s","patch_sha256":"%s","apk_sha256":"%s"' \
            "$variant" "$([[ $kind == debug ]] && printf true || printf false)" "$input_hash" "$patch_hash" "$output_hash"
        if [[ -n $ui_hash ]]; then printf ',"workbench_sha256":"%s","workbench_notices_sha256":"%s"' "$ui_hash" "$ui_notices_hash"; fi
        printf '}\n'
    } >"$out/provenance.json"
    prune_verified_intermediates "$work"
    printf 'Verified %s build: %s/%s\n' "$kind" "$out" "$name"
}
case ${1:---help} in
    prepare) prepare; "$JAVA_HOME/bin/javac" -version; "$gradle" --version ;;
    doctor) doctor ;;
    sdk-list) sdk_list ;;
    sdk-user) shift; sdk_user "$@" ;;
    build) shift; build debug "$@" ;;
    release-unsigned) shift; build release "$@" ;;
    release-abis) shift; build release-abis "$@" ;;
    -h|--help|help) usage ;;
    *) usage >&2; exit 2 ;;
esac
