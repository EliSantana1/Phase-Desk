# FFmpeg as static libraries, prebuilt per platform and kept in this repository
# (third-party/ffmpeg-prebuilt), each pinned by its SHA-256 below.
#
# They were built by the build-deps project (LizardByte, with Vibepollo's encoder additions on
# x86_64 Linux and Windows) from FFmpeg with x264, x265, SVT-AV1, AMD AMF, NVIDIA codec headers
# and the Vulkan headers; see CREDITS.md for those projects and their licenses:
#   Linux x86_64     Nonary/build-deps     v2026.516.30821-nonary.1, commit 05a7b19772789e5231ec3849b0c02b0ab1fb1d5b
#   Windows AMD64    Nonary/build-deps     v2026.516.30821-nonary.1, commit df4c19e82853e4168ffde8b9cab435449929db5f
#   Windows ARM64    LizardByte/build-deps v2026.516.30821,          commit fce763bb09c73b5952ccdcbc90efb8ba8f53a7de
#
# Other platforms are not packaged by Phase Desk; build them with FFMPEG_PREPARED_BINARIES
# pointing at an FFmpeg build of your own.
get_filename_component(FFMPEG_PREBUILT_DIR "${CMAKE_CURRENT_LIST_DIR}/../../third-party/ffmpeg-prebuilt" ABSOLUTE)
set(FFMPEG_RELEASE_TAG "v2026.516.30821")
set(FFMPEG_RELEASE_URL "file://${FFMPEG_PREBUILT_DIR}")

set(FFMPEG_SHA256_Linux_x86_64 "c38e1e87d819560aecbc6e3906702c6e49ef71d3a7d26b3a9e24a69f1819536a")
set(FFMPEG_SHA256_Windows_AMD64 "6afb6b7b913ed608dd8c965569d4e1d7b389fa30b83f52b911afdb400433b791")
set(FFMPEG_SHA256_Windows_ARM64 "0675898a1c7175e133b8f0e9cdb737038c53b9bd86d1a5b63fe2ea88a974d2e6")
