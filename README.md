# Zoom-ActiveSpeaker-NDI

A Windows app that joins a Zoom meeting, follows whoever is talking, and sends
their video plus the meeting audio as one NDI source (for OBS and other NDI
software).

## Build

Needs Windows 10/11 x64, Visual Studio 2022 (C++ workload), CMake 3.20+ and the
[Zoom Meeting SDK for Windows](https://developers.zoom.us/docs/meeting-sdk/windows/)
(not included).

1. Unzip the Zoom Meeting SDK and note its `x64` folder (the one with `h\`, `lib\` and `bin\`).
2. In PowerShell from this folder:

   ```powershell
   .\scripts\build.ps1 -ZoomSdk C:\path\to\zoom-sdk\x64
   ```

   Without `-ZoomSdk` it looks in `C:\sdk\zoom-sdk\x64`. The script also runs the unit tests.

3. The app is `build\Release\ZoomSpeakerNDI.exe`. Copy `.env.example` next to it
   as `.env` and fill in your Zoom app's Client ID and Client Secret.

Running it also needs the [NDI Runtime](https://ndi.video/tools/) 6.3 or later.

## License

MIT. See [LICENSE](LICENSE).

NDI® is a registered trademark of Vizrt NDI AB ([ndi.video](https://ndi.video)). Zoom is a trademark of
Zoom Communications, Inc. This project is not affiliated with either.
