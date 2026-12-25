# Sound output

`rimes::audio::Output` (CMake target `RimesAudio`) plays what a render function makes, for plug-ins such as 电音演奏 and 摩斯电码. It uses GStreamer, which the package already depends on.

- The device is opened by the first `Play()` and closed by `Stop()` or after `idle` of silence. `Play()` and `Stop()` never block and may come from any thread.
- The render function runs on the audio thread in blocks of 5 ms. It must not lock, allocate or wait. The device keeps 25 ms.
- `Changed` runs on the GLib main context that was the default when the object was made. `Failed` carries a sentence for people. The next `Play()` tries again.
- `autoaudiosink` hides a missing device behind a silent one and only warns. That warning counts as a failure here.
- PipeWire plays through its PulseAudio service (`pipewire-pulse`), because GStreamer never chooses its own PipeWire sink by itself.

`tests/audio_output_tests.cpp` captures the samples in a file at the speed of a device. A container has no sound device, so real latency has to be checked on a desktop.
