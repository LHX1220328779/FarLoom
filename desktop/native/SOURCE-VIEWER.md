# Build the Studio viewer from source (Jammy amd64)

`build-source-viewer.py` produces a new Moonlight executable with the FarLoom
patch, Jammy CUVID guard and desktop window presentation patch. The workbench
stream window is initially hidden; a decoder initialization event does not map
it. The first decoded frame of the requested size queues presentation on the
SDL thread. Non-stream commands use `QCoreApplication`. This is a component build, not the historical
side-by-side package assembler. It never starts the executable.

## Prepare inputs

- Obtain `moonlight-stream/moonlight-qt` at Git commit
  `de2467e433821664cdd2224aad8c89a625be1ad9` (v6.2.0). Initialize its
  submodules recursively at the recorded gitlinks. Use ordinary complete clones
  with self-contained object stores, not partial clones or external alternates.
  Only the six object databases are mounted. Uncommitted code, checkout refs,
  hooks, Git configuration and old compilation outputs are not mounted.
- Collect the 124 `.deb` files named in `dependencies.json` into a single
  archive directory. The manifest contains exact filenames, SHA-256 digests
  and public Ubuntu mirror URLs. For a superseded version, use an Ubuntu
  archive snapshot for the same package and verify the same digest.
- Separately obtain Ubuntu Jammy universe package `libffmpeg-nvenc-dev`,
  version `11.1.5.1-1`, architecture `all`. Ubuntu pool path:
  `pool/universe/n/nv-codec-headers/libffmpeg-nvenc-dev_11.1.5.1-1_all.deb`;
  SHA-256 `d342c8dd4f730c3f39ed30717b66e05644cfd3cb83e4da854c00ab7a255df79b`.
- Use a Jammy amd64 build host with Python 3, Git, GCC/G++, GNU make, binutils,
  pkg-config, GNU patch/tar, dpkg-deb and bubblewrap with unprivileged user
  namespaces. The host `/usr` supplies system tools, headers and libraries;
  this is not a hermetic toolchain image. No GPU or display is required.

## Build offline

Pass the initialized **upstream** checkout, the DEB directory, the header DEB,
and a **nonexistent** output directory under an existing parent:

```sh
python3 -IB desktop/native/build-source-viewer.py \
  "$MOONLIGHT_UPSTREAM" "$ARCHIVES" "$NVENC_HEADERS_DEB" "$NEW_OUTPUT" --jobs 2
```

Inside an unprivileged network namespace, the recipe exports the fixed Git
commits, verifies the five gitlinks, applies the patches and extracts the
checked DEBs into a fresh sysroot. It compiles the Release target with Qt
6.2.4, checks the expected codec/display build features, and strips the ELF.
`moonlight`, `build.log` and `provenance.json` are the only success outputs;
the build scratch directory is removed. Failure leaves the log when available.

The first isolated Jammy build with GCC 11.4.0 produced 138 new objects and
a 3,141,144-byte viewer with SHA-256
`163a6dafa698d25d9df81752179e21258a9eac3b26bc23a30569a294627e4eb0`.
This identifies that run; it is not a pin for other toolchains. It does
not match the historical Studio viewer binary. Do not replace the installed
viewer or bypass Studio's binary checks. Runtime decoding, GPU support on a
particular machine, network sessions and delivery packaging need separate tests.

## Opt-in CUDA-to-SDL candidate

Use a separate output directory and add `--cuda-sdl` to the command above.
The output provenance then has `variant: "cuda-sdl"` and pins the additional
`workbench-cuda-sdl.patch` after the ordinary Workbench patches. The base recipe
does not apply or require this patch. This overlay adapts the historical
`native-candidate-cuda-sdl-02` delta (`005d4c7e2888572e3db68383baafffad2da981169f70417a91c472210707bd6c`)
to the pinned Jammy headers and embedded Workbench window. It omits the
historical fault-injection switch. It needs the NVIDIA driver to activate,
not a CUDA Toolkit or a CUDA driver ELF startup dependency.

Only the exact runtime setting `FARLOOM_LAB_CUDA_SDL=1` tries device copy, for
8-bit H.264, HEVC Main, or AV1 Main8 CUVID CUDA/NV12 with current NVIDIA X11 desktop OpenGL
and a matching adapter. The H.264 path is unchanged by this switch. The
candidate reattaches any SDL window recreated by decoder reset to its
Workbench viewport, verifies the parent, and leaves the parent presentation
gate in place. Unsupported selection can use the existing renderer; a
recoverable copy failure uses checked readback. Unsafe driver or context
failures stop the candidate rather than presenting an unverified copy.

For a matched comparison, use the same candidate binary with this setting
unset and set to `1`; keep the codec, dimensions, frame rate, bitrate and
endpoint conditions fixed. A setting or a decoder probe is not proof that
device copy ran. The `FARLOOM_CUDA_SDL summary` records completed copies,
SDL present returns, fallback and cleanup counts. Retain only those bounded
numeric fields, not unrestricted process output. A present return is not
display scan-out; verify actual picture and capture the usual stream metrics
independently. This build recipe alone provides no on-device performance
or release evidence.
