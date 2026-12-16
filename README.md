# Skatter

**Free, open source phase disperser by Skeptik Audio.**
Delays some frequencies more than others, without changing how loud they are. Use it to smear, soften or dirty up the attack of a sound, from a subtle softening to long laser-like zaps.

Made by [Skeptik Audio](https://www.skeptikaudio.com), the hard-dance brand of producer Pittboy. More info: [skeptikaudio.com/plugins/skatter](https://www.skeptikaudio.com/plugins/skatter)

![Skatter](Artwork/Skatter-hires-screenshot.png)

- **Frequency** – where the effect is centred; drag the marker in the display or type a value
- **Amount** – how many all-pass stages the sound runs through (up to 32)
- **Stretch** – makes the whole smear last longer or shorter, with the same shape
- **Tilt** – spreads the stages towards the highs or the lows
- **Pinch** – how tightly the delay is focused around the frequency
- Live display: delay curve, peak delay and your input's spectrum
- No added latency, click-free bypass, GUI size from 75% to 150%

Formats: **VST3** on Windows 10/11 (64-bit); **VST3 and AU** on macOS 11 or newer (Intel and Apple Silicon).

## Download and install

Get the latest version from the [Releases page](https://github.com/SkeptikAudio/Skatter/releases),
then follow [INSTALL.md](INSTALL.md).

## Build from source

Requirements: CMake 3.22 or newer and, on Windows, Visual Studio 2022 or newer
(C++ desktop workload) with the Microsoft Edge WebView2 Runtime; on macOS,
Xcode. JUCE 8.0.14 is downloaded automatically during configuration.

```
cmake -S . -B Build
cmake --build Build --config Release
ctest --test-dir Build -C Release
```

The plugin ends up in `Build/Skatter_artefacts/Release/`.

## Quality checks

Each Windows release is checked with [pluginval](https://github.com/Tracktion/pluginval)
at strictness level 10 and with Steinberg's VST3 validator, besides the tests
in [`Tests/`](Tests). The macOS build is checked with Apple's `auval` and
pluginval (strictness level 5).

## License

Skatter is free software: you can redistribute it and/or modify it under the
terms of the **GNU Affero General Public License v3.0**, as published by the
Free Software Foundation. See [LICENSE](LICENSE).

Skatter is distributed in the hope that it will be useful, but **without any
warranty**; without even the implied warranty of merchantability or fitness
for a particular purpose.

Anything you make *with* Skatter (your music, mixes, audio) is entirely yours.
The license only applies to the plugin's code.

Third-party components and their licenses are listed in
[THIRD_PARTY_NOTICES.txt](THIRD_PARTY_NOTICES.txt).

## Trademarks

"Skatter" and "Skeptik Audio" are trademarks of Skeptik Audio. The license
covers the code, not these names: if you distribute a modified version, give it
a different name and don't present it as an official Skeptik Audio product.

© 2026 Skeptik Audio
