# Raiseri

Riser plugin. Audio Unit, macOS, Apple silicon. Catches the first moment of a sound, turns it
into a long reversed reverb, and plays it so that it ends exactly where the sound starts.

![Raiseri](docs/raiseri.png)

## Install

1. Run `Raiseri-1.1.0.pkg`. macOS blocks it the first time: *System Settings → Privacy &
   Security → Open Anyway*.
2. Restart DAW. Insert **Raiseri** on the track with the sound.

Needs macOS 12 or later.

Remove: `sudo rm -r /Library/Audio/Plug-Ins/Components/Raiseri.component`

## Use

1. **Capture**, then play from just before the sound. Recording starts by itself and takes one bar.
2. Play from a few bars earlier. The riser is in place.

Every capture adds a riser. Each riser has its own knob settings.

| Knob | |
| --- | --- |
| Length | 1 beat to 8 bars |
| Space | Size of the reverb. Small rushes in at the end, large fills the whole riser |
| Tone | Where the filter sweep starts, 100 Hz to 20 kHz. It is fully open at the landing |
| Curve | Rises early or late |
| Grab | How much of the sound feeds the reverb, 1/32 to 1/2 note |
| Level | -24 to +6 dB |

The key between Tone and Curve links them: the filter then opens along Curve instead of in a
straight line.

**Timeline**: drag a riser to move it by bars, with Shift by beats, with Command by 1/16 notes.
Arrow keys move it, Delete removes it. Pinch to zoom.

**Listen** plays the riser and its sound without the DAW. **Drag to track** gives you the riser as
a WAV file, also kept in `Music/Raiseri`.

If the riser does not play because the track is empty before the sound, use Drag to track.

## Build

Needs Xcode Command Line Tools and CMake.

```bash
cmake -B build -DCMAKE_BUILD_TYPE=Release && cmake --build build -j8
tests/run_parallel.sh build/raiseri-test-host
installer/build_pkg.sh build dist
```

Built with [JUCE](https://github.com/juce-framework/JUCE). Licenses: [THIRD_PARTY.md](THIRD_PARTY.md).
