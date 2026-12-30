#ifndef STAR_MAIN_MIXER_HPP
#define STAR_MAIN_MIXER_HPP

#include "StarMixer.hpp"
#include "StarGameTypes.hpp"
#include "StarJson.hpp"

namespace Star {

STAR_CLASS(UniverseClient);
STAR_CLASS(WorldClient);
STAR_CLASS(WorldPainter);
STAR_CLASS(MainMixer);

class MainMixer {
public:
  MainMixer(unsigned sampleRate, unsigned channels);

  void setUniverseClient(UniverseClientPtr universeClient);
  void setWorldPainter(WorldPainterPtr worldPainter);

  void update(float dt, bool muteSfx = false, bool muteMusic = false, bool muteInstruments = false);

  MixerPtr mixer() const;

  void setSpeed(float speed);
  void setVolume(float volume, float rampTime = 0.0f);
  void read(int16_t* sampleData, size_t frameCount, Mixer::ExtraMixFunction = {});

private:
  // Looks at the tiles around the listener and works out what sort of space
  // they are standing in, to drive the environmental reverb.
  MixerReverbSettings probeEnvironment(WorldClientPtr const& world, Vec2F const& listener, Json const& config) const;

  UniverseClientPtr m_universeClient;
  WorldPainterPtr m_worldPainter;
  MixerPtr m_mixer;
  Set<MixerGroup> m_mutedGroups;
  Map<MixerGroup, float> m_groupVolumes;
  float m_environmentProbeTimer;
};

}

#endif
