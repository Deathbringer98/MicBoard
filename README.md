# MicBoard

A small Windows soundboard that plays sound clips into your microphone, so people in Discord or a game hear them along with your voice.

It is a single native exe written in C++ with no third-party libraries.

![The MicBoard window with a list of sounds and their hotkeys](docs/screenshot.png)

## How it works

MicBoard does not install a driver. It uses a virtual audio cable that is already on your PC:

1. It records your real microphone.
2. It mixes in any sound clips you trigger.
3. It sends the mix to the playback side of a virtual cable.
4. Other apps use the recording side of that cable as their microphone.

Clips also play on your own speakers so you can hear them. That can be switched off.

## What you need

- Windows 10 or 11.
- A virtual audio cable. Either of these works:
  - The "Steam Streaming Microphone" devices that Steam installs.
  - [VB-CABLE](https://vb-audio.com/Cable/).

## Using it

1. Run `MicBoard.exe`.
2. Pick your microphone and the virtual cable in the two boxes at the top. MicBoard chooses sensible defaults on first run.
3. Add sounds with the Add sounds button, or drag files onto the window.
4. Double-click a sound to play it.
5. To give a sound a global hotkey, select it and press the key combination in the hotkey box.
6. In Discord or your game, choose the cable's microphone as the input device. For the Steam cable that is "Microphone (Steam Streaming Microphone)". For VB-CABLE it is "CABLE Output".

Supported files are whatever Windows can decode: MP3, WAV, M4A, AAC, FLAC, WMA and the audio track of MP4. OGG and Opus are not supported yet.

Settings and the sound list are saved in `MicBoard.cfg` next to the exe.

## If sounds come out slow or low pitched

Some virtual cables pass audio through untouched, so both ends must use the same format. MicBoard shows a warning in its status line when they differ.

To fix it, open the classic sound panel (`mmsys.cpl`), open each end of the cable, go to Advanced, and set the same Default Format on both, for example 2 channel, 48000 Hz.

## Building

You need a MinGW-w64 toolchain with `g++` and `windres` on your PATH, for example [WinLibs](https://winlibs.com/). Then run:

```
build.bat
```

The exe is written to `dist\MicBoard.exe`.

## Self-test

```
dist\MicBoard.exe --selftest result.txt
```

This decodes a Windows system sound, plays a 440 Hz tone into the virtual cable, records it from the cable's microphone side, and writes PASS or FAIL lines to the file. It does not play anything on your speakers.

## Status

Early version. Working: microphone pass-through, clip playback, volume controls, global hotkeys, a stop-all hotkey, and saved settings.

Not built yet: recording, clip trimming, categories, text to speech, holding a push-to-talk key while a clip plays, and a tray icon. Hotkeys may not fire inside some fullscreen games.

## License

MIT. See [LICENSE](LICENSE).

Made by Matthew Menchinton, [Circuit Specter Studio](https://www.circuitspecter.org/).
