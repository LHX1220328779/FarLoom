# Minimum resolution source delta, 2026-12-08

`farloom.patch` and `farloom.patch.sha256` remain the unchanged historical baseline export. They do not by themselves reproduce this modified source tree.

`minimum-resolution.patch` is an incremental patch relative to the Android tree in `build/noqt-final-integration-20261208-01/source/android/source`, whose canonical GNU tar SHA-256 is `f4802d4022112b5e5107edf5655755e50fbd4ae99d4f3b501af1cb5ef4e40ace`. Apply it with `patch --batch --fuzz=0 -p1 < ../minimum-resolution.patch` from that source tree, then run `bash ../verify-source.sh`. `source-tree.sha256` records the resulting complete Android tree, using the canonicalization implemented by `verify-source.sh`. This patch contains no dependency, signing, or installed-device changes.

The enclosing product patch also carries these exact source changes, so do not apply the Android incremental patch a second time after the enclosing patch. Production Java/resource compilation and JVM preference tests are separate evidence; neither is an Android device, MediaCodec, APK installation, or 11-tier performance acceptance result.
