#include "StarReverb.hpp"

#include <algorithm>
#include <cmath>

namespace Star {

namespace {
  // Delay line lengths in samples at 44.1kHz, from Freeverb.
  const unsigned CombTuning[8] = {1116, 1188, 1277, 1356, 1422, 1491, 1557, 1617};
  const unsigned AllPassTuning[4] = {556, 441, 341, 225};
  const unsigned StereoSpread = 23;

  const float FixedGain = 0.015f;
  const float ScaleRoom = 0.58f;
  const float OffsetRoom = 0.4f;
  const float ScaleDamp = 0.4f;
  const float AllPassFeedback = 0.5f;
  const float MaxPreDelay = 0.25f;
  // Keeps the recursive filters out of denormal range when the input goes
  // silent.
  const float AntiDenormal = 1.0e-18f;

  size_t scaledLength(unsigned tuning, unsigned sampleRate) {
    return std::max<size_t>(1, (size_t)((double)tuning * sampleRate / 44100.0));
  }
}

float Reverb::Comb::process(float input, float feedback, float damp1, float damp2) {
  float output = buffer[index];
  filterStore = output * damp2 + filterStore * damp1 + AntiDenormal;
  buffer[index] = input + filterStore * feedback;
  if (++index >= buffer.size())
    index = 0;
  return output;
}

float Reverb::AllPass::process(float input) {
  float buffered = buffer[index];
  float output = buffered - input;
  buffer[index] = input + buffered * AllPassFeedback + AntiDenormal;
  if (++index >= buffer.size())
    index = 0;
  return output;
}

Reverb::Reverb(unsigned sampleRate) {
  m_sampleRate = std::max(sampleRate, 1u);

  for (size_t side = 0; side < 2; ++side) {
    unsigned spread = side == 0 ? 0 : StereoSpread;
    for (size_t i = 0; i < NumCombs; ++i)
      m_combs[side][i].buffer.assign(scaledLength(CombTuning[i] + spread, m_sampleRate), 0.0f);
    for (size_t i = 0; i < NumAllPasses; ++i)
      m_allPasses[side][i].buffer.assign(scaledLength(AllPassTuning[i] + spread, m_sampleRate), 0.0f);
  }

  m_preDelay.assign((size_t)(MaxPreDelay * m_sampleRate) + 1, 0.0f);
  m_preDelayIndex = 0;
  m_preDelayLength = 0;

  setRoomSize(0.5f);
  setDamping(0.5f);
}

void Reverb::setRoomSize(float roomSize) {
  m_feedback = std::clamp(roomSize, 0.0f, 1.0f) * ScaleRoom + OffsetRoom;
}

void Reverb::setDamping(float damping) {
  m_damp = std::clamp(damping, 0.0f, 1.0f) * ScaleDamp;
}

void Reverb::setPreDelay(float seconds) {
  m_preDelayLength = (size_t)(std::clamp(seconds, 0.0f, MaxPreDelay) * m_sampleRate);
  m_preDelayLength = std::min(m_preDelayLength, m_preDelay.size() - 1);
}

void Reverb::clear() {
  for (size_t side = 0; side < 2; ++side) {
    for (auto& comb : m_combs[side]) {
      std::fill(comb.buffer.begin(), comb.buffer.end(), 0.0f);
      comb.filterStore = 0.0f;
    }
    for (auto& allPass : m_allPasses[side])
      std::fill(allPass.buffer.begin(), allPass.buffer.end(), 0.0f);
  }
  std::fill(m_preDelay.begin(), m_preDelay.end(), 0.0f);
}

void Reverb::process(float const* in, float* outLeft, float* outRight, size_t frames) {
  float const feedback = m_feedback;
  float const damp1 = m_damp;
  float const damp2 = 1.0f - m_damp;
  size_t const preDelaySize = m_preDelay.size();

  for (size_t f = 0; f < frames; ++f) {
    m_preDelay[m_preDelayIndex] = in[f];
    size_t readIndex = m_preDelayIndex >= m_preDelayLength
        ? m_preDelayIndex - m_preDelayLength
        : m_preDelayIndex + preDelaySize - m_preDelayLength;
    if (++m_preDelayIndex >= preDelaySize)
      m_preDelayIndex = 0;

    float input = m_preDelay[readIndex] * FixedGain;

    float left = 0.0f;
    float right = 0.0f;
    for (size_t i = 0; i < NumCombs; ++i) {
      left += m_combs[0][i].process(input, feedback, damp1, damp2);
      right += m_combs[1][i].process(input, feedback, damp1, damp2);
    }
    for (size_t i = 0; i < NumAllPasses; ++i) {
      left = m_allPasses[0][i].process(left);
      right = m_allPasses[1][i].process(right);
    }

    outLeft[f] = left;
    outRight[f] = right;
  }
}

}
