#ifndef STAR_REVERB_HPP
#define STAR_REVERB_HPP

#include <cstddef>
#include <vector>

namespace Star {

// Schroeder / Moorer style reverberator (the well known public domain
// "Freeverb" topology: eight parallel damped comb filters into four series
// allpass filters per output channel), with a pre-delay line in front.  Takes
// a mono send bus and produces a decorrelated stereo wet signal.
//
// Not thread safe, intended to be owned and driven by the Mixer read thread.
class Reverb {
public:
  Reverb(unsigned sampleRate);

  // 0.0 - 1.0, larger values give a longer decay.
  void setRoomSize(float roomSize);
  // 0.0 - 1.0, larger values absorb high frequencies faster.
  void setDamping(float damping);
  // Seconds of silence before the reverb tail starts, clamped to 0.25s.
  void setPreDelay(float seconds);

  // Wipes all of the delay lines.
  void clear();

  // Reads `frames` mono input samples and writes (not adds) `frames` wet
  // samples to each of outLeft and outRight.
  void process(float const* in, float* outLeft, float* outRight, size_t frames);

private:
  struct Comb {
    std::vector<float> buffer;
    size_t index = 0;
    float filterStore = 0.0f;

    float process(float input, float feedback, float damp1, float damp2);
  };

  struct AllPass {
    std::vector<float> buffer;
    size_t index = 0;

    float process(float input);
  };

  static const size_t NumCombs = 8;
  static const size_t NumAllPasses = 4;

  unsigned m_sampleRate;
  float m_feedback;
  float m_damp;

  Comb m_combs[2][NumCombs];
  AllPass m_allPasses[2][NumAllPasses];

  std::vector<float> m_preDelay;
  size_t m_preDelayIndex;
  size_t m_preDelayLength;
};

}

#endif
