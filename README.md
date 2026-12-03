# Ancient Glitch

**Ancient plugins:** [Ancient Synth](https://github.com/mrivotti/ancient-synth) · [Ancient FX](https://github.com/mrivotti/ancient-fx) · [Ancient Glitch](https://github.com/mrivotti/ancient-glitch)

Improvements and new presets are more than welcome: open an issue or a pull request.

A glitch drum sampler plugin (VST3, AU and Standalone) built with JUCE. Load a sample on each of 16 pads, play them from MIDI, and mangle them with stutter, pitch, bitcrush, reverse and chaos.

![The Ancient Glitch window](docs/screenshot.png)

## Using it

**Pads.** The 16 pads map to MIDI notes C1 (36) through D#2 (51), with the lowest pad at the bottom-left of the grid. Each note plays its pad's sample as a one-shot. Note-offs are ignored, and hits can overlap (up to 16 voices, oldest voice stolen when full).

**Playing pads.** Click a pad to select it and play it (a click plays at velocity 0.8). The on-screen keys play pads too.

**Loading and removing samples.**
- Right-click a pad and choose **Load sample...** to pick a file.
- Drag a file onto a pad to load it there, or drop it anywhere else in the window to load it into the selected pad.
- Right-click a pad and choose **Remove sample** to empty it.
- Supported formats: `.wav`, `.aif`, `.aiff`, `.flac`, `.mp3`, `.ogg`.

The pad shows its note and file name. The waveform panel shows the selected pad's sample.

**Glitch controls** (shared by all pads):

| Section | Control | What it does |
|---|---|---|
| MAIN | Gain | Output level, shown in dB (0 to +6 dB at the top; unity is 0.0 dB) |
| MAIN | Pitch | ±24 semitones |
| MAIN | Decay | Time to fade out by 60 dB (10 ms to 4 s) |
| MAIN | Reverse | Plays the sample backwards |
| STUTTER | Slice | Length of the window that gets repeated (5 to 500 ms) |
| STUTTER | Repeats | How many times that window loops before playback continues (0 to 32) |
| STUTTER | Start | Where in the sample playback begins |
| CRUSH | Bits | Bit-depth reduction (1 to 16) |
| CRUSH | Rate Div | Sample-and-hold downsampling (1 to 32) |
| CHAOS | Chaos | Random pitch detune on every hit, up to ±1 octave at full |
| MIX | Mix | Blends each hit between the clean sample (0%) and the glitched one (100%, the default). Decay, Gain and velocity apply to both |

You can type a value into any knob's readout (double-click it). Units are optional: `-6` in Gain is -6 dB, `1.5 s` or `250` in Decay is 1.5 s or 250 ms, `25` in Start is 25%.

**Presets.** The dropdown in the top right loads one of nine presets: Init, Stutter Kick, Crushed Snare, Reverse Hat, Chaos Tom, Bitrot, Stutter Burst, Pitch Drop and Glitch Clap. Presets only set the knobs, with Mix back at 100%. They don't change the loaded samples.

**Banks.** A bank is the set of samples on the 16 pads, saved to one `.agbank` file with the audio inside. **NEW BANK** empties the pads to start afresh; **SAVE BANK** writes one and **LOAD BANK** opens one; the `<` and `>` buttons beside the bank name step through the banks in the same folder, by name (before any is loaded or saved, the plugin's own `Banks` folder in your application data, where saving starts out). Loading a bank replaces all the pads, empty ones included, and asks first if they hold unsaved changes. Banks don't change the knobs: that is what presets do.

**Saving.** A project stores its samples inside it (as lossless FLAC), together with the parameters and selected preset, so it opens on another machine or after you move the original files. Each sample can be at most 60 seconds long. Projects saved by older builds, which only stored file paths, still open: their samples are loaded from those paths, and once saved again they are embedded.

If a pad's file can't be found (an older project whose file has moved), the pad is marked **MISSING** and keeps the file's path. Right-click the pad and choose **Load sample...** to pick the file again.

## License

Copyright (C) 2026 Ancient Bug.

Ancient Glitch is free software, licensed under the **GNU Affero General Public License, version 3** (AGPLv3). The full text is in [`LICENSE`](LICENSE).

In short: you may use, study, change and share it, including commercially, as long as anything you distribute that is based on it is also released under the AGPLv3, with its complete source code available to the people who receive it. If you run a modified version as a network service, the same applies to the people who use that service.

It is built with the [JUCE](https://juce.com) framework, which is itself dual-licensed under the AGPLv3 and a commercial licence. Ancient Glitch uses JUCE under the AGPLv3, which is why it is released under it. Other software that JUCE bundles has its own licences, which JUCE lists in its repository.

VST is a registered trademark of Steinberg Media Technologies GmbH.

## Building

Requirements: CMake 3.22 or later, and Xcode command-line tools (macOS). JUCE 8.0.4 is fetched automatically on the first configure, so you need git and an internet connection then.

```sh
cmake -S . -B build                       # Release is the default build type
cmake --build build --target AncientGlitch_VST3 AncientGlitch_Standalone -j 8
```

Outputs:
- VST3: `build/AncientGlitch_artefacts/Release/VST3/Ancient Glitch.vst3`
- Standalone app: `build/AncientGlitch_artefacts/Release/Standalone/Ancient Glitch.app`
- AU: `build/AncientGlitch_artefacts/Release/AU/` (built with the `AncientGlitch_AU` target; not tested yet)

The build adds a file after signing, which breaks the bundle signature. Re-sign the VST3 after each build:

```sh
codesign --force --deep --sign - "build/AncientGlitch_artefacts/Release/VST3/Ancient Glitch.vst3"
```

## Testing

The offline tests drive the real processor with synthetic samples (a DC level, sines, a kick) and check the output: tone purity after resampling, clicks at note onsets, loop points, voice steals and sample ends, gain automation, headroom, every preset, tail length, mono folding, repeatable chaos, that the audio thread never frees a sample, and saving and loading projects (embedded samples, older formats, missing files, corrupt data, background loading).

```sh
cmake --build build --target AncientGlitchTests
build/AncientGlitchTests_artefacts/Release/AncientGlitchTests
build/AncientGlitchTests_artefacts/Release/AncientGlitchTests --dump-wavs=out   # also write WAVs to listen to
```

### Host validation

`Tests/run-pluginval.sh` runs [pluginval](https://github.com/Tracktion/pluginval) on the built VST3 at strictness 10 with three random seeds (macOS only; it downloads pluginval into `build/` on first use). It opens and closes the editor, sets every parameter to extremes, saves and restores state, and plays audio at several sample rates and buffer sizes.

```sh
cmake --build build --target AncientGlitch_VST3
Tests/run-pluginval.sh              # SKIP_GUI_TESTS=1 for machines with no display
```

## Installing

You don't need to copy the plugin anywhere. Add the build folder as a plugin location in your DAW:

- Bitwig: add `build/AncientGlitch_artefacts/Release/VST3` as a plugin folder, then rescan.
- Other DAWs: point the VST3 search path at the same folder, or copy the `.vst3` bundle to `~/Library/Audio/Plug-Ins/VST3/`.

If the plugin doesn't appear, rescan. If it still doesn't show, check the DAW's log for "could not read metadata" or a plugin-host crash.

## Known limitations

- Pad clicks always play at velocity 0.8.
- Pads have a fixed MIDI mapping. You can't change a pad's note yet.
- Glitch controls apply to every pad. There are no per-pad settings.
- Embedded samples make projects bigger (roughly half the size of the 24-bit audio). Float samples above full scale are clipped when saved.
- Pitching up (or playing a high-rate sample) is low-passed at the output's Nyquist so it doesn't alias. Beyond roughly four times the playback rate the filter is gentler, so very extreme shifts can still let a little through.
- Presets are a UI dropdown. They don't appear in the DAW's own preset list.
- Only the first file is used when several are dropped.
- The AU target builds, but it hasn't been tested in a host.

## Roadmap

- Multi-file drop: fill consecutive pads from one drop
- Per-pad glitch settings
- Remappable pad notes
- Tempo-synced stutter divisions
- Filter and delay glitch effects
- Drag a pad's sample out to Finder or another app
