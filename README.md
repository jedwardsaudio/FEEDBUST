# FeedBust

A live-sound feedback suppressor plugin (AUv3 for iPad, AU/VST3 for Mac, VST3 for Windows/Linux) with knobs drawn as cartoon breasts. Everything runs on-device; nothing goes to the cloud.

![FeedBust](docs-screenshot.png)

## What it does

| Stage | How | Latency |
|---|---|---|
| **Feedback suppression** (always on) | Watches its own output 94 times a second for narrow peaks that stand far above their neighbours, keep ringing, and are not part of a harmonic series (so held vocal notes are mostly left alone). Each one gets a deep, narrow notch (Q 30, up to −36 dB). 12 notches; idle ones release after 4 s. | **0 ms** |
| **AI Clean** (optional, off by default) | RNNoise, a small recurrent neural network, removes background noise and room ambience from voice. Needs a 48 kHz session. | **30 ms** |

For wedges and in-ears, leave **AI Clean off**: 30 ms is audible as slapback. It's fine for FOH speech in large rooms, streaming and recording.

## Controls

- **Strength**: the main control (the pair). Higher means it catches rings sooner, at a smaller margin, and cuts deeper. 0% does nothing.
- **Clean**: AI Clean wet/dry mix.
- **Output**: −24 to +12 dB.
- **AI Clean / Bypass / Clear notches** buttons.
- Drag up/down, arrow keys when focused, double-tap/double-click to reset.

## Test results (`Tests/LoopTest.cpp`, simulated closed loop)

A synthetic voice runs through the plugin into a simulated speaker → room (4 resonant modes) → mic path:

- About **+6 dB more gain before feedback** at 100% Strength (the theoretical ceiling for this simulated room is about +11 dB).
- With no feedback present, 12 s of voice causes a few brief false notches.
- Results are in `loop-test.txt`; CI re-runs them on every push.

These numbers come from a simulation. Real rooms will differ, so ring out your system as usual and use this as a safety net.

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
