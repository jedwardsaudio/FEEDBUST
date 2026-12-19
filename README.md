# FeedBust

A live-sound feedback suppressor plugin (AUv3 for iPad, AU/VST3 for Mac, VST3 for Windows/Linux) with knobs drawn as cartoon breasts. Everything runs on-device; nothing goes to the cloud.

![FeedBust](docs-screenshot.png)

## What it does

| Stage | How | Latency |
|---|---|---|
| **Feedback suppression** (always on) | Checks its own output about 94 times a second for narrow peaks that stand far above their neighbours, keep ringing, and aren't part of a harmonic series, so held vocal notes are mostly left alone. Each gets a deep, narrow notch (Q 30, down to −36 dB). A ring that keeps getting louder is caught 3× faster. It has 24 notches, and idle ones release after 4 s. | **0 ms** |
| **AI Clean: Live** (default) | RNNoise, a small recurrent neural network, runs *beside* the signal and decides how far to turn down each of 32 bands. Four staggered copies give a fresh decision every 2.5 ms. The gains are applied to the live signal through a 128-point STFT. A fast detector opens all affected bands the moment a word starts across several regions at once, so first syllables aren't clipped while the network catches up. | **2.7 ms** |
| **AI Clean: Studio** | RNNoise's own output: the strongest cleaning, with 10 ms each of frame buffering, window overlap and lookahead. | **30 ms** |

AI Clean needs a 48 kHz session. Use **Live** for wedges and in-ears. Use **Studio** for streaming, recording, or FOH speech where 30 ms doesn't matter.

### AI Clean test (`Tests/CleanTest.cpp`, `clean-test.txt`)
Spoken sentences (espeak-ng) plus fan noise, low rumble and 120 Hz hum:

| Input SNR | Mode | Delay | Noise removed | Speech quality gain | Word starts kept |
|---|---|---|---|---|---|
| 0 dB | Studio | 30 ms | 40.3 dB | +9.0 dB | −3.4 dB |
| 0 dB | **Live** | **2.7 ms** | 22.0 dB | +5.4 dB | −3.1 dB |
| 5 dB | Studio | 30 ms | 36.6 dB | +6.8 dB | −2.5 dB |
| 5 dB | **Live** | **2.7 ms** | 22.0 dB | +4.1 dB | −2.8 dB |
| 20 dB | Studio | 30 ms | 18.2 dB | −2.3 dB | −0.9 dB |
| 20 dB | **Live** | **2.7 ms** | 15.2 dB | +1.6 dB | −0.3 dB |

Live removes less noise than Studio, but it keeps word starts just as well and is 11× faster. On a close-miked vocal (about 20 dB SNR) it alters the voice *less* than Studio does. CPU: about 7% of one core per mic channel for Live and 1.5% for Studio, measured on a cloud x86 server (`Tests/CpuTest.cpp`). Run it on a **mono** channel to halve that.

## Controls

- **Strength**: the main control (the pair). Higher means it catches rings sooner, at a smaller margin, and cuts deeper. 0% does nothing.
- **Clean**: AI Clean wet/dry mix.
- **Output**: −24 to +12 dB.
- **AI Clean**, **Live 2.7 ms / Studio 30 ms**, **Bypass** and **Clear notches** buttons.
- Drag up/down, arrow keys when focused, double-tap/double-click to reset.

## Feedback test (`Tests/LoopTest.cpp`, `loop-test.txt`)

A synthetic voice runs through the plugin into a simulated speaker → room (4 resonant modes) → mic loop. The test raises the loop gain until it howls, averaged over 3 voice takes:

| | Mic still | Mic moving ~10 cm/s |
|---|---|---|
| Strength 50% | +3.7 dB | +3.0 dB |
| **Strength 100%** | **+10.7 dB** | **+9.7 dB** |
| v1 (12 notches, no growth detection) | +7.7 dB | +5.3 dB |

That's extra gain before feedback compared with the plugin off. With the mic still it's at the ceiling for notching in this room (about 11 dB, the height of its resonances). Beyond that the whole spectrum feeds back at once, and no notch filter can fix that.

Known cost: the test voice is unnaturally steady in pitch, and with no feedback present it gets about 8 brief false notches in 12 s (−2.8 dB of level, recovered within a few seconds). Real voices move in pitch more, so expect fewer. These are simulated numbers, so ring out your system as usual and use this as a safety net.

**Experimental:** the `experimental-afc` branch has an adaptive feedback canceller with a frequency shifter. It isn't in the plugin: in the simulation it was inconsistent with voice input and a moving mic, and it cost 2–3 dB of voice.

## Getting it on an iPad

The **Build** GitHub Action produces `FeedBust-iPad-unsigned-ipa` on every push (Actions tab → latest run → Artifacts).
iOS only installs signed apps, so sign it with your own Apple ID:

1. Install **Sideloadly** (Mac/PC) or **AltStore**.
2. Plug in the iPad, drop `FeedBust-unsigned.ipa` into Sideloadly, sign in with your Apple ID, then Start.
3. On the iPad: Settings → General → VPN & Device Management → trust your Apple ID.
4. Open FeedBust once. Then in **AUM**, **Loopy Pro**, Cubasis etc., add it as an *Audio Unit effect* on your mic channel.

A free Apple ID signature expires after 7 days (just re-sign). A paid developer account ($99/yr) lasts a year and allows TestFlight.

**Building it yourself on a Mac with Xcode:**
```
cmake -B build-ios -G Xcode -DCMAKE_SYSTEM_NAME=iOS -DCMAKE_OSX_DEPLOYMENT_TARGET=15.0
open build-ios/FeedBust.xcodeproj   # set your Team on FeedBust_Standalone and FeedBust_AUv3, run on the iPad
```

## Desktop builds
```
cmake -B build -DCMAKE_BUILD_TYPE=Release && cmake --build build --config Release
```

## Licences
- JUCE 8 (fetched at build time): AGPLv3 or a commercial JUCE licence. Fine for personal use; selling or distributing closed-source needs a JUCE licence.
- RNNoise (`external/rnnoise`): BSD-3-Clause, © Xiph.Org, Mozilla, Jean-Marc Valin.
- FeedBust is an original design. It is not affiliated with Alpha Labs De-Feedback and uses none of its code or models.
