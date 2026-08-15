# TalkFade

TalkFade keeps media quiet whenever Windows reports an active microphone capture session. The output fades smoothly, compatible media sessions pause, and only sessions paused by TalkFade resume afterward.

Designed and built by DevReCon Softwares Pvt. Ltd.

## Main features

1. Detects active capture streams across every enabled microphone device
2. Keeps microphone detection separate from volume animation
3. Fades active output devices before pausing media when Fade transitions is On
4. Uses one fade duration for pause and play from 100 milliseconds to 3000 milliseconds
5. Pauses every player connected to Windows media controls
6. Restores the original output volume after microphone activity ends
7. Adjusts the complete window when moving between monitors with different display scaling
8. Includes rounded controls with clear On and Off colors
9. Confirms every saved change inside the main window
10. Runs from the system tray with optional Windows startup
11. Includes light and dark appearance modes
12. Stores settings locally in the Windows registry
13. Keeps monitoring active in the system tray after the main window closes

## Install

Download `TalkFade-1.2.0-windows-installer.exe` from GitHub Releases and open the file. Normal operation needs no administrator access.

Inside the source package, the same installer appears in the `release` folder.

Monitoring, Windows startup, and Fade transitions are enabled automatically on the first run. Every change is saved immediately and confirmed inside the window. Every selected setting remains unchanged after the window closes or TalkFade restarts. Closing the main window keeps TalkFade active in the system tray. Use Exit from the tray menu to stop the application.

Windows SmartScreen can show a warning for an unsigned community build. Release hashes are provided in `SHA256SUMS.txt`.

## Compatibility

TalkFade supports x64 editions of Windows 10 version 1809 and later. Brave, Chrome, Edge, Firefox, Spotify, and other players using Windows media controls can pause and resume directly.

With Fade transitions On, media without Windows media control support still becomes silent during microphone activity, but playback progress can continue. With Fade transitions Off, only compatible Windows media sessions pause.

Applications that keep a capture stream open remain detected until that stream closes. This matches the microphone usage state reported by Windows.

## Privacy and security

No microphone samples are opened, read, stored, or transmitted. No network code, account, cloud service, telemetry, analytics, or external API exists in the application. Settings and recovery data remain under the current Windows account.

## Development

[Local build instructions](BUILD.md)

## License

MIT. Third party notices appear in [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).
