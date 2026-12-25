# ffmpeg-android

`ffmpeg` and `ffprobe` for FetchJet's Android app, built from source with the Android NDK for
`arm64-v8a`, `armeabi-v7a`, `x86_64` and `x86`. They are named `libffmpeg.so` / `libffprobe.so` so the
APK installer unpacks them next to the app's native libraries (Android 10 and later only runs programs
that came with the APK, so the app cannot download them at run time: FetchJet's build puts them in the APK).

Since build 2 the FFmpeg libraries are built once as shared libraries (`libavcodec.so`, `libavformat.so`...,
list in `config.sh`) and both programs use them, instead of each program carrying its own copy. On
Android FFmpeg names them without a version number, so the APK can hold them; `build.sh` fails if a
library asks for a name the APK cannot hold. FetchJet's `fetchFfmpeg` task copies every `lib*.so` of the zip.

The build enables compatible native codecs, formats, parsers and filters, with required components listed in `config.sh`. External codecs are explicitly selected, hardware acceleration and device support are disabled, and network protocols remain restricted to the allowlist (`http`, `https`, `tls` through Mbed TLS, `hls`, and the required local/stream transports). This avoids feature-specific failures from missing native components while keeping the existing LGPL configuration.

```
ANDROID_NDK_ROOT=<ndk 28.2.13676358> ffmpeg-android/build.sh dist
```

Clip validation requires the rawvideo and wrapped_avframe encoders, framehash/framecrc/framemd5 muxers, PCM audio and a software AV1 decoder (dav1d). The build checks these, plus the MPEG-4 fallback encoder, for every ABI.
The separate `check-clip-boundary.py` runs the packaged binary on an Android device against synthetic H.264 and AV1 fixtures.

Every source archive is checked against `sources.sha256` before it is unpacked. The result is
`dist/ffmpeg-android-<ffmpeg version>.zip` (one folder per ABI) and its `.sha256`.

Release tag `ffmpeg-android-<ffmpeg version>-<build>` (workflow `ffmpeg-android.yml`). After publishing,
put the tag and the sha256 in FetchJet's `tools-pins/ffmpeg-android.txt`.

Before a build is pinned, run every kind of ffmpeg / ffprobe command FetchJet and yt-dlp use on a phone over
adb (the test media is made by a full ffmpeg on the computer):

```
HOST_FFMPEG=<full ffmpeg> ffmpeg-android/check-device.sh dist/ffmpeg-android-<version>.zip arm64-v8a
```
