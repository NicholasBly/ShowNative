#pragma once

namespace KytyShim::HitchSampler {

// KYTY_HITCH_SAMPLES=<file>: samples the title's submitting thread every millisecond and its other threads in turn, and
// writes, once <file>.go exists, the samples of presented frames that took at least KYTY_HITCH_MS (200) milliseconds.
void NoteSubmitter() noexcept;
void NotePresent() noexcept;

}
