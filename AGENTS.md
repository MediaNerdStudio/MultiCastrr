# MultiCastrr

Native Windows Icecast source client. C++20, Qt Widgets/Network, PortAudio 19.7.0 with the ASIO SDK, and external FFmpeg. No Node dependencies; package.json only wraps PowerShell commands.

## Commands

- `npm run build`: CMake/MSVC Release build and deploy Qt runtime beside the executable.
- `npm test`: build, then run CTest. FFmpeg and adjacent ffprobe.exe are required for codec verification.
- `npm run package`: build, test and create a local portable folder/ZIP under dist, including local FFmpeg.
- `npm start`: launch build-msvc/Release/MultiCastrr.exe.
- `build-msvc/Release/AudioProbe.exe`: enumerate input devices without opening streams.
- `build-msvc/Release/AudioProbe.exe --capture WASAPI`: briefly capture two sources sharing one device, stop and restart. Does not save or transmit audio.
- `build-msvc/Release/AudioProbe.exe --capture ASIO "device name" 64`: optional device-name filter and zero-based first-channel offset.

Visual Studio C++ tools, CMake 3.24+ and an MSVC x64 Qt 6.5+ SDK are required. Set QT_ROOT, or use tools/Qt/6.8.3/msvc2022_64. A local Qt 6.8.3 SDK was installed using the existing `python -m aqt install-qt windows desktop 6.8.3 win64_msvc2022_64 -O tools/Qt --archives qtbase qtsvg qttools qttranslations`. SDKs/builds/dist are ignored. Dependencies are pinned in CMakeLists.txt.

## Capture and transport

All PortAudio initialization/open/start/stop/close calls stay on the GUI thread for ASIO COM compatibility. One stream per device serves all channel sources. Only one ASIO device can be open; channel selectors constrain large virtual devices to the required channel range. Sample-rate negotiation tries the device default followed by common rates; ASIO can fall back to silent-output duplex. The callback writes only to preallocated single-producer/single-consumer frame rings. The GUI drains at 20 ms and fans out PCM to independent FFmpeg processes; no encoder, file or socket work occurs in the PortAudio callback. Slow encoders/network outputs have bounded pending queues and reconnect independently.

Sources stream over HTTP/1.1 PUT with `Expect: 100-continue` — Icecast 2.5 replies `100 Continue` and starts accepting audio; accepting only a `200` response deadlocks it into a source timeout. MP3 uses libmp3lame, AAC uses AAC-LC/ADTS, Vorbis and Opus use Ogg. AAC+ is not implemented. Credentials are sent by the Qt transport, never on FFmpeg's command line. TLS validates certificates through Qt's Windows Schannel backend. Unencrypted connections expose source credentials over the network. Never auto-connect to saved broadcast destinations while testing.

## Configuration and metadata

Configs are versioned JSON (*.mcast.json), atomically saved, with stable source IDs and API/device names rather than transient PortAudio indices. Source passwords are encrypted using Windows DPAPI for the saving user/machine. They cannot be moved to another account/machine without re-entering passwords. Configurations are ignored by git. QSettings under MediaNerdStudio/MultiCastrr stores the last configuration path and window geometry. Connections always start disconnected.

Now-playing titles can be manual, the first line of a UTF-8 file, or the first line of an HTTP(S) text response. External responses are capped at 64 KiB and do not receive Icecast credentials. Redirects are not followed. Live metadata uses Icecast /admin/metadata; support varies by server and format, particularly Ogg. Initial Ogg titles are embedded by FFmpeg.

## Verification

CastTests covers frame-ring wrap/overflow and concurrent transfer, config validation and DPAPI round-trip, encode/probe/decode of all four codecs, a local mock source handshake, rejected authentication, reconnect cancellation and external metadata. The optional realIcecast test launches an isolated server bound only to 127.0.0.1 and listens to all four concurrent streams. Set ICECAST_EXE or extract the official Windows Icecast distribution into tools/icecast (bin/icecast.exe); otherwise that test is skipped. Test-only passwords must never be reused for production.

WASAPI shared-device capture and stop/restart have been verified locally at 48 kHz. The installed VB-Matrix VASIO-512 driver opened at 44.1 kHz but delivered no callbacks during the probe; ASIO data-flow verification needs a running/available ASIO device. Do not change the user's virtual audio matrix or live hardware configuration to make tests pass.

Before public distribution, review and include required licenses/notices and source availability for Qt, PortAudio, the ASIO SDK and the actual FFmpeg build being bundled. The locally installed FFmpeg is GPL-enabled. Portable packaging is for local testing until redistribution obligations are addressed.
