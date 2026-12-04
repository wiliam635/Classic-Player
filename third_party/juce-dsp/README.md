# JUCE DSP modules

Vendored JUCE 8.0.6 (`juce_core`, `juce_audio_basics`, `juce_audio_formats`, `juce_dsp`), unmodified, with its upstream LICENSE.md. Source: the existing local JUCE checkout at `2026-11-27/crie-para-mim-um-app-para/work/build/_deps/juce-src`.

The desktop project currently requests JUCE 9.0.0. That checkout was unavailable locally and the network could not resolve codeload.github.com. Numerical tests compile the original desktop DSP source against these **same 8.0.6 primitives**; they do not prove equivalence against the packaged Mac app / JUCE 9.0.0.

Only the B3 and desktop layer wrapper link this copy. Their `juce` namespace is renamed at compilation to `classic_b3_juce` to avoid an ABI/ODR collision with the Nord decoder's minimal compatibility types. No graphics/UI/audio-device JUCE module is linked. Audio I/O remains Oboe.
