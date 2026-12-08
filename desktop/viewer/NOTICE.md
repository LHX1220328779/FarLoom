# Sources and licenses

New adapter code is GPL-3.0-or-later, consistent with FarLoom. Upstream components retain their own notices; the copies in `licenses/` are carried with this candidate and must accompany any redistribution, along with applicable source and dependency notices. No proprietary Apple fonts, new icon library, or visual design system is included.

| Component | Existing source / reuse | Retained notice |
| --- | --- | --- |
| Moonlight common C | Published dev413 `vendor/moonlight-common-c`, originally fixed at `f900dd4767759c7b9d0e93bcea666b55c69ea62f`; compiled directly with ENet and nanors, not rewritten | `licenses/moonlight-common-c-GPL-3.0.txt`, `enet-LICENSE.txt`, `nanors-LICENSE.txt`; upstream source notices remain in place |
| Moonlight Qt source reference | Existing fixed `de2467e433821664cdd2224aad8c89a625be1ad9` checkout: physical keyboard mapping follows `app/streaming/input/keyboard.cpp`; tests copy only two byte-array definitions from `ffmpeg_videosamples.cpp`. Qt UI/session/audio/render classes are read for behavior, not linked. | `licenses/moonlight-qt-GPL-3.0.txt` |
| SDL2 | Existing extracted native dependency. Direct window, event, texture and audio APIs. | `licenses/SDL2-copyright.txt` (original package notices, including subcomponents) |
| XCB | Existing system/native host dependency, used directly for bounded X11 clipboard selection handling on a dedicated connection. No new framework or background service. | `licenses/XCB-copyright.txt` |
| FFmpeg | Existing extracted libavcodec/libavutil shared libraries. libswresample metadata retained for pkg-config dependency closure. | `licenses/FFmpeg-copyright.txt` (actual package build includes GPL and LGPL components; not relabeled as purely LGPL) |
| Opus | Existing extracted multistream decoder library. | `licenses/Opus-copyright.txt` |
| OpenSSL | Existing extracted crypto library required by common C. | `licenses/OpenSSL-copyright.txt` |
| nlohmann JSON | Published dev413 `vendor/nlohmann-json/single_include`; header-only parser, no added downloaded dependency. | `licenses/nlohmann-json-MIT.txt` |

The CMake product target uses the published vendored common-C sources, independently of any Qt top-level project. The optional test fixture generation copies only fixed H264/HEVC compressed byte arrays, retaining the source license. Actual software presentation tests also CPU-encode synthetic color quadrants through the existing FFmpeg libx264 encoder, then feed the resulting compressed bytes through the product decoder and renderer. Full output dependencies are checked by `ldd`; a successful check does not audit every future packaging/runtime loader path.

The existing UI UX Pro Max skill and its focused keyboard/focus/cancel guidance were read for input interaction semantics. No new application page or visual system is designed here. Existing r4 XEmbed modality/input-release behavior was read as a migration reference; XEmbed itself is not implemented or advertised by this slice.
