#include "StarMainMixer.hpp"
#include "StarJsonExtra.hpp"
#include "StarRoot.hpp"
#include "StarConfiguration.hpp"
#include "StarUniverseClient.hpp"
#include "StarPlayer.hpp"
#include "StarAssets.hpp"
#include "StarWorldClient.hpp"
#include "StarWorldPainter.hpp"
#include "StarVoice.hpp"
#include "StarMaterialTypes.hpp"
#include "StarWarping.hpp"

#if defined TRACY_ENABLE
  #include "tracy/Tracy.hpp"
#else
  #define ZoneScoped
  #define ZoneScopedN(name)
#endif

namespace Star {

namespace {
  // Tiles that sound does not pass through cleanly.  Platforms and unloaded
  // (Null) tiles are deliberately left out.
  bool blocksSound(CollisionKind kind) {
    return kind == CollisionKind::Block || kind == CollisionKind::Slippery || kind == CollisionKind::Dynamic;
  }

  MixerReverbSettings reverbSettingsFromJson(Json const& config, MixerReverbSettings const& def) {
    MixerReverbSettings settings;
    settings.wet = config.getFloat("wet", def.wet);
    settings.roomSize = config.getFloat("roomSize", def.roomSize);
    settings.damping = config.getFloat("damping", def.damping);
    settings.preDelay = config.getFloat("preDelay", def.preDelay);
    return settings;
  }
}

MainMixer::MainMixer(unsigned sampleRate, unsigned channels) {
  m_mixer = make_shared<Mixer>(sampleRate, channels);
  m_environmentProbeTimer = 0.0f;
}

void MainMixer::setUniverseClient(UniverseClientPtr universeClient) {
  m_universeClient = std::move(universeClient);
}

void MainMixer::setWorldPainter(WorldPainterPtr worldPainter) {
  m_worldPainter = std::move(worldPainter);
}

void MainMixer::update(float dt, bool muteSfx, bool muteMusic, bool muteInstruments) {
  ZoneScoped;

  auto assets = Root::singleton().assets();

  auto updateGroupVolume = [&](MixerGroup group, bool muted, String const& settingName) {
      if (m_mutedGroups.contains(group) != muted) {
        if (muted) {
          m_mutedGroups.add(group);
          m_mixer->setGroupVolume(group, 0, 1.0f);
        } else {
          m_mutedGroups.remove(group);
          m_mixer->setGroupVolume(group, m_groupVolumes[group], 1.0f);
        }
      } else if (!m_mutedGroups.contains(group)) {
        float volumeSetting = Root::singleton().configuration()->get(settingName).optFloat().value(100.0f) / 100.0f;
        if (!m_groupVolumes.contains(group) || volumeSetting != m_groupVolumes[group]) {
          m_mixer->setGroupVolume(group, volumeSetting);
          m_groupVolumes[group] = volumeSetting;
        }
      }
    };

  updateGroupVolume(MixerGroup::Effects, muteSfx, "sfxVol");
  updateGroupVolume(MixerGroup::Music, muteMusic, "musicVol");
  updateGroupVolume(MixerGroup::Cinematic, false, "sfxVol");
  updateGroupVolume(MixerGroup::Instruments, muteInstruments, "instrumentVol");

  WorldClientPtr currentWorld;
  if (m_universeClient)
    currentWorld = m_universeClient->worldClient();

  if (currentWorld) {
    for (auto audioInstance : currentWorld->pullPendingAudio()) {
      audioInstance->setMixerGroup(MixerGroup::Effects);
      m_mixer->play(audioInstance);
    }
    for (auto audioInstance : currentWorld->pullPendingInstrumentAudio()) {
      audioInstance->setMixerGroup(MixerGroup::Instruments);
      m_mixer->play(audioInstance);
    }
    for (auto audioInstance : currentWorld->pullPendingMusic()) {
      audioInstance->setMixerGroup(MixerGroup::Music);
      m_mixer->play(audioInstance);
    }

    if (m_universeClient && m_universeClient->mainPlayer()->underwater()) {
      if (!m_mixer->hasEffect("lowpass"))
        m_mixer->addEffect("lowpass", m_mixer->lowpass(32), 0.50f);
      if (!m_mixer->hasEffect("echo"))
        m_mixer->addEffect("echo", m_mixer->echo(0.2f, 0.6f, 0.4f), 0.50f);
    } else {
      if (m_mixer->hasEffect("lowpass"))
        m_mixer->removeEffect("lowpass", 0.5f);
      if (m_mixer->hasEffect("echo"))
        m_mixer->removeEffect("echo", 0.5f);
    }

    float baseMaxDistance = assets->json("/sfx.config:baseMaxDistance").toFloat();
    Vec2F stereoAdjustmentRange = jsonToVec2F(assets->json("/sfx.config:stereoAdjustmentRange"));
    float attenuationGamma = assets->json("/sfx.config:attenuationGamma").toFloat();
    auto playerPos = m_universeClient->mainPlayer()->position();
    auto cameraPos = m_worldPainter->camera().centerWorldPosition();
    auto worldGeometry = currentWorld->geometry();

    // Environmental audio: reverb that follows the space the player is
    // standing in, and muffling of sounds that have solid tiles between them
    // and the player.  Tuned through the "environmentalAudio" section of
    // /sfx.config, and switched with the "environmentalAudio" key of the
    // client configuration.
    Json environmentConfig = assets->json("/sfx.config").get("environmentalAudio", JsonObject());
    bool environmentEnabled = environmentConfig.getBool("enabled", true)
        && Root::singleton().configuration()->get("environmentalAudio").optBool().value(true);

    Json occlusionConfig = environmentConfig.get("occlusion", JsonObject());
    bool occlusionEnabled = environmentEnabled && occlusionConfig.getBool("enabled", true);
    float occlusionFullTiles = max(occlusionConfig.getFloat("tilesForFullOcclusion", 6.0f), 1.0f);
    float occlusionSourceClearance = occlusionConfig.getFloat("sourceClearance", 1.5f);
    float occlusionListenerClearance = occlusionConfig.getFloat("listenerClearance", 0.5f);

    Mixer::OcclusionFunction occlusionFunction;
    if (occlusionEnabled) {
      m_mixer->setOcclusionSettings({
          occlusionConfig.getFloat("cutoff", 500.0f),
          occlusionConfig.getFloat("gain", 0.5f),
          occlusionConfig.getFloat("rampTime", 0.2f)
        });

      occlusionFunction = [&](Vec2F pos) {
          Vec2F diff = worldGeometry.diff(pos, playerPos);
          float distance = diff.magnitude();
          // Sounds emitted by tiles themselves (digging, placing, doors) sit
          // inside or right up against a solid tile, so stop a little short
          // of the source.
          float begin = occlusionListenerClearance;
          float end = distance - occlusionSourceClearance;
          if (end <= begin || distance > baseMaxDistance * stereoAdjustmentRange[1] * 4.0f)
            return 0.0f;

          Vec2F direction = diff / distance;
          float solidTiles = 0.0f;
          Vec2I lastTile = Vec2I::floor(playerPos);
          for (float along = begin; along <= end; along += 0.5f) {
            Vec2I tile = Vec2I::floor(worldGeometry.xwrap(playerPos + direction * along));
            if (tile == lastTile)
              continue;
            lastTile = tile;
            if (blocksSound(currentWorld->tileCollisionKind(tile))) {
              solidTiles += 1.0f;
              if (solidTiles >= occlusionFullTiles)
                break;
            }
          }
          return solidTiles / occlusionFullTiles;
        };
    }

    m_environmentProbeTimer -= dt;
    if (m_environmentProbeTimer <= 0.0f) {
      m_environmentProbeTimer = environmentConfig.getFloat("probeInterval", 0.2f);
      MixerReverbSettings reverbSettings;
      if (environmentEnabled && environmentConfig.getBool("reverbEnabled", true))
        reverbSettings = probeEnvironment(currentWorld, playerPos, environmentConfig);
      m_mixer->setReverb(reverbSettings, environmentConfig.getFloat("reverbRampTime", 1.0f));
    }

    Mixer::PositionalAttenuationFunction attenuationFunction = [&](unsigned channel, Vec2F pos, float rangeMultiplier) {
      Vec2F playerDiff = worldGeometry.diff(pos, playerPos);
      Vec2F cameraDiff = worldGeometry.diff(pos, cameraPos);
      float playerMagSq = playerDiff.magnitudeSquared();
      float cameraMagSq = cameraDiff.magnitudeSquared();

      Vec2F diff;
      float diffMagnitude;
      if (playerMagSq < cameraMagSq) {
        diff = playerDiff;
        diffMagnitude = sqrt(playerMagSq);
      }
      else {
        diff = cameraDiff;
        diffMagnitude = sqrt(cameraMagSq);
      }

      if (diffMagnitude == 0.0f)
        return 0.0f;

      Vec2F diffNorm = diff / diffMagnitude;

      float stereoIncidence = channel == 0 ? -diffNorm[0] : diffNorm[0];

      float maxDistance = baseMaxDistance * rangeMultiplier * lerp((stereoIncidence + 1.0f) / 2.0f, stereoAdjustmentRange[0], stereoAdjustmentRange[1]);

      return pow(clamp(diffMagnitude / maxDistance, 0.0f, 1.0f), 1.0f / attenuationGamma);
    };

    if (Voice* voice = Voice::singletonPtr())
      voice->update(dt, attenuationFunction);

    m_mixer->update(dt, attenuationFunction, occlusionFunction);

  } else {
    m_environmentProbeTimer = 0.0f;
    if (m_mixer->reverb().wet != 0.0f)
      m_mixer->setReverb({}, 0.0f);

    if (m_mixer->hasEffect("lowpass"))
      m_mixer->removeEffect("lowpass", 0);
    if (m_mixer->hasEffect("echo"))
      m_mixer->removeEffect("echo", 0);

    if (Voice* voice = Voice::singletonPtr())
      voice->update(dt);

    m_mixer->update(dt);
  }
}

MixerReverbSettings MainMixer::probeEnvironment(WorldClientPtr const& world, Vec2F const& listener, Json const& config) const {
  if (!world->inWorld())
    return {};

  unsigned rays = clamp<int>(config.getInt("probeRays", 24), 4, 128);
  float maxDistance = clamp(config.getFloat("probeDistance", 40.0f), 4.0f, 100.0f);

  // Cast rays out in every direction.  The fraction of them that hit
  // something says how closed in the listener is, how far they get says how
  // big the space is, and the fraction of the open space that has a
  // background wall behind it tells a cave or a room apart from a canyon
  // under the open sky.
  auto geometry = world->geometry();
  unsigned hits = 0;
  float distanceSum = 0.0f;
  unsigned openSamples = 0;
  unsigned backedSamples = 0;
  for (unsigned r = 0; r < rays; ++r) {
    Vec2F direction = Vec2F::withAngle((float)r / rays * 2.0f * (float)Constants::pi);
    float distance = maxDistance;
    for (float along = 1.0f; along <= maxDistance; along += 1.0f) {
      Vec2I tile = Vec2I::floor(geometry.xwrap(listener + direction * along));
      if (blocksSound(world->tileCollisionKind(tile))) {
        ++hits;
        distance = along;
        break;
      }
      ++openSamples;
      if (isRealMaterial(world->material(tile, TileLayer::Background)))
        ++backedSamples;
    }
    distanceSum += distance;
  }

  float hitFraction = (float)hits / rays;
  float backedFraction = openSamples > 0 ? (float)backedSamples / openSamples : 1.0f;
  float meanDistance = distanceSum / rays;

  float backgroundInfluence = clamp(config.getFloat("backgroundInfluence", 0.6f), 0.0f, 1.0f);
  float enclosure = hitFraction * (1.0f - backgroundInfluence * (1.0f - backedFraction));

  float openEnclosure = config.getFloat("openEnclosure", 0.6f);
  float closedEnclosure = max(config.getFloat("closedEnclosure", 0.9f), openEnclosure + 0.01f);
  float amount = clamp((enclosure - openEnclosure) / (closedEnclosure - openEnclosure), 0.0f, 1.0f);
  amount = amount * amount * (3.0f - 2.0f * amount);
  if (amount <= 0.0f)
    return {};

  float smallDistance = config.getFloat("smallSpaceDistance", 3.0f);
  float largeDistance = max(config.getFloat("largeSpaceDistance", 25.0f), smallDistance + 0.01f);
  float size = clamp((meanDistance - smallDistance) / (largeDistance - smallDistance), 0.0f, 1.0f);

  // A world can name its own environment through the "environmentalAudio"
  // world property, otherwise ships get the "ship" environment and
  // everything else gets "default".
  Json environments = config.get("environments", JsonObject());
  String environmentName = "default";
  if (m_universeClient && m_universeClient->playerWorld().is<ClientShipWorldId>())
    environmentName = "ship";
  if (auto worldEnvironment = world->getProperty("environmentalAudio").optString())
    environmentName = *worldEnvironment;

  Json environment = environments.get(environmentName, Json());
  if (!environment.isType(Json::Type::Object))
    environment = environments.get("default", JsonObject());

  // Each environment is a pair of presets, one for the smallest space and
  // one for the largest, blended by the measured size.
  MixerReverbSettings small = reverbSettingsFromJson(environment.get("small", JsonObject()), {0.5f, 0.15f, 0.6f, 0.005f});
  MixerReverbSettings large = reverbSettingsFromJson(environment.get("large", JsonObject()), {0.75f, 0.9f, 0.35f, 0.04f});

  MixerReverbSettings settings;
  settings.wet = lerp(size, small.wet, large.wet) * amount;
  settings.roomSize = lerp(size, small.roomSize, large.roomSize);
  settings.damping = lerp(size, small.damping, large.damping);
  settings.preDelay = lerp(size, small.preDelay, large.preDelay);
  return settings;
}

MixerPtr MainMixer::mixer() const {
  return m_mixer;
}

void MainMixer::setSpeed(float speed) {
  m_mixer->setSpeed(max(speed, 0.0f));
}

void MainMixer::setVolume(float volume, float rampTime) {
  m_mixer->setVolume(volume, rampTime);
}

void MainMixer::read(int16_t* sampleData, size_t frameCount, Mixer::ExtraMixFunction extraMixFunction) {
  m_mixer->read(sampleData, frameCount, extraMixFunction);
}

}
