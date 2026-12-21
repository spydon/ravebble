# Ravebble

Generative rave visualizations for the Pebble Round 2 (`gabbro`, 260x260 round) and the Pebble Time 2 (`emery`, 200x228 rectangular).

<p align="center"><img src="store/gabbro_disco.gif" width="260" alt="Disco visualization"></p>

![All visualizations](screenshots/all.png)

## Visualizations

Thirteen visualizations and a BPM counter, all driven by a beat clock (128 BPM by default), each rendering at 30 fps on the Pebble Round 2:

| Screenshot                                          | Name      | What it is                                                            |
| --------------------------------------------------- | --------- | --------------------------------------------------------------------- |
| <img src="screenshots/plasma.png" width="120">      | Plasma    | Dithered sine plasma                                                  |
| <img src="screenshots/tunnel.png" width="120">      | Tunnel    | Infinite spiral checker tunnel                                        |
| <img src="screenshots/disco.png" width="120">       | Disco     | Spinning mirror ball with sparkles, light wedges and reflection spots |
| <img src="screenshots/kaleido.png" width="120">     | Kaleido   | Eight-fold kaleidoscope                                               |
| <img src="screenshots/inferno.png" width="120">     | Inferno   | Polar fire simulation bursting outward like a sun corona              |
| <img src="screenshots/moire.png" width="120">       | Moire     | Interfering zone plates                                               |
| <img src="screenshots/metaballs.png" width="120">   | Metaballs | Lava lamp blobs with white-hot rims                                   |
| <img src="screenshots/lasers.png" width="120">      | Lasers    | Sweeping laser fans                                                   |
| <img src="screenshots/voronoi.png" width="120">     | Voronoi   | Shifting neon crystal cells, one lights up on every beat              |
| <img src="screenshots/warp.png" width="120">        | Warp      | Hyperspace starfield                                                  |
| <img src="screenshots/tesseract.png" width="120">   | Tesseract | 4D hypercube rotating through four planes                             |
| <img src="screenshots/rings.png" width="120">       | Rings     | Beat rings, rotating hexagram and a chasing light                     |
| <img src="screenshots/spectrum.png" width="120">    | Spectrum  | Radial equalizer with bass kicks and falling peaks                    |
|                                                     | BPM       | The tempo in big digits, a ring that kicks on each beat and the four beats of the bar, with where the tempo comes from: `LISTENING`, `FINDING BEAT`, `NO MUSIC` or `TAP TEMPO`. Auto mode never switches to it, and stays on it once you choose it |

## How to use it

### Buttons

| Button                         | Press                                    | Hold (half a second)                     |
| ------------------------------ | ---------------------------------------- | ---------------------------------------- |
| Up (top right)                 | Previous visualization                   |                                          |
| Select (middle right)          | Next color palette                       | Turn auto mode on or off                 |
| Down (bottom right)            | Next visualization                       | Turn the microphone on or off            |
| Back (left)                    | Exit the app                             |                                          |

A label in the middle of the screen briefly shows the name of the new visualization, palette or setting.

### Touch screen

- **Tap** anywhere to send a shockwave out from that spot.
- **Tap along to the music** to sync the visuals to it. After three or more taps in a row, the tempo is set to match your taps and is shown as `BPM`. Every tap also lines the beat up with that moment, so a single tap on a downbeat fixes the timing without changing the tempo.
- **Drag** your finger to leave a trail of shockwaves.

### Microphone

Ravebble listens to the music around you through the watch microphone, on the watch itself (nothing is sent to the phone). While it listens it:

- finds the tempo by itself and locks the beat to the kicks, so every visualization moves in time with the music
- makes the beat pulse follow the loudness, so quiet parts are calm and drops hit hard
- shows the real frequency spectrum in Spectrum, bass at the top
- goes quiet when there is no music: colors fade to 30%, motion slows to a tenth and beat effects stop. Music counts once it has been loud for about a second, so a voice or a clap doesn't wake it. When music starts it flashes, sends out a shockwave and strobes for two beats, so you can see it caught on

How it works: a 256-point FFT every 20 ms gives 24 log-spaced bands with automatic gain. Whether there is sound at all comes from the power of the whole spectrum against its own noise floor (it falls fast in pauses and rises 3 dB a minute, so a song is never learned as noise); summed over the whole spectrum the mic's self-noise barely fluctuates, unlike any single band. Onsets come from spectral flux (the rise of each band over its recent level, bass counted double) against an adaptive threshold. The tempo is the strongest period in the autocorrelation of the onset strength over the last 4 seconds, with a comb and a prior around 128 BPM against octave errors. Through a speaker with little bass the snare on 2 and 4 makes half time look strongest, so it takes the faster octave (up to 176 BPM) when that is at least half as strong, and it keeps the current tempo through short fills; the beat clock then nudges its phase toward onsets near a beat.

The first time, allow the microphone on the app's page in the Pebble phone app. Until then the app shows `ALLOW MIC` and runs on its own beat clock, as it does with the microphone off. Hold Down to turn the microphone off or on; tap tempo still works either way.

### Shake

Flick or shake your wrist to trigger a **drop**: 8 beats of strobe, double speed and thicker beams, with a short vibration.

### Auto mode

Auto mode is on by default. Every 15 seconds it switches to the next visualization and palette, on the first beat after the 15 seconds are up. Changing the visualization yourself restarts the 15 seconds. Hold Select to turn it off and stay on the visualization you like. Up, Down and Select still work while auto mode is on.

### Settings

The visualization, palette, tempo, auto mode and microphone setting are saved when you exit and restored the next time you open the app. The backlight stays on while the app is open.

## Build and run

```sh
uv tool install pebble-tool --python 3.13
pebble sdk install latest
pebble build
pebble install --emulator gabbro
pebble install --emulator emery
pebble emu-mic --emulator emery --file music.wav   # feed the emulator microphone
```

Check the beat tracker on the computer: `cc -Isrc/c test/audio_test.c src/c/audio.c -lm && ./a.out`.

To install on a watch, turn on the developer connection in the Pebble phone app and run `pebble install --phone <phone ip>`.

## Publishing

The listing assets live in `store/`: the icons, the screenshots (named with the `gabbro_` or `emery_` platform prefix the store requires) and the description. Bump `version` in `package.json` before each new release, then run:

```sh
pebble login
pebble publish --release-notes "What changed"
```
