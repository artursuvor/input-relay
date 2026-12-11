# Input Relay

Switch what people hear in a call, or what a recorder picks up, between your microphone and the audio playing on your PC. Your calling or recording app uses the same input throughout.

Input Relay is a portable Windows x64 app. It uses WASAPI and runs locally. Audio stays in memory. The app starts stopped and closes both audio streams when you stop or quit.

## Set up once

1. Install a virtual audio cable such as [VB-CABLE](https://vb-audio.com/Cable/) and follow the driver's restart instructions. If you already use a virtual cable with a playback and recording endpoint, use that pair.
2. Keep your usual speakers or headphones selected as the Windows playback device.
3. Download **InputRelay.exe** from the repository's **Releases** section and open it. The executable runs on Windows 10 version 1703 or later and Windows 11.
4. In Input Relay, select your microphone, the speakers or headphones you want to capture, and **CABLE Input** as the destination.
5. In Discord, a game, or your recorder, select **CABLE Output** as the microphone. If the app only uses the system default, choose **CABLE Output** as the default Windows recording device.

VB-CABLE names its endpoints from the cable's perspective. Input Relay sends audio into **CABLE Input**. Your call receives it from **CABLE Output**.

## Switch sources

| Control | What the listener or recorder hears |
| --- | --- |
| **Microphone** | The selected microphone |
| **Computer audio** | Everything playing on the selected speakers or headphones |
| **Stop** | Input Relay stops sending audio to the cable |

While a source is live, **Ctrl + Alt + F9** switches to the other source, including while the window is minimized. Changing a device or refreshing the list stops the stream so you can select the next source deliberately.

To check the setup, make a short recording. Speak in **Microphone** mode, switch to **Computer audio**, and play a clip. The recording should change from your voice to the clip at the switch.

## Troubleshooting

- **The destination is empty.** Install or enable the cable and click **Refresh devices**. Select the playback side of the cable. Keep physical speakers and headphones in the computer audio source field.
- **The call is silent.** Check the input meter for **CABLE Output** in Windows Sound settings. If the meter moves, check the selected input and push-to-talk setting in the calling app. For music, try disabling voice-only filtering or noise suppression.
- **Call participants hear themselves.** Computer audio includes incoming voices played on the captured device. Send the call's speaker output to a different playback device to keep it out of the capture.
- **The microphone cannot open.** Enable microphone access for desktop apps in Windows privacy settings. After unplugging or reconnecting devices, click **Refresh devices**.

## Build

Use Visual Studio 2022 or newer with **Desktop development with C++** and a Windows SDK. From an **x64 Native Tools Command Prompt**, run `build.cmd` in the repository root. The result is `build\InputRelay.exe`. The C++ runtime is linked statically.

## License

[MIT](LICENSE)
