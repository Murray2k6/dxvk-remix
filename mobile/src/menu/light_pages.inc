// Rows for single settings, and the sections for lights, light in the air and dust.

void valueRow(const char* key, const char* name, const char* shown, float low, float high, float step) {
  float v = number(key);
  char t[48];
  shownNumber(t, sizeof(t), shown, v);
  if (wideSlider(name, t, low, high, step, v)) {
    set(key, step >= 1 ? std::round(v) : v);
  }
}
// Returns whether the setting is on, before a tap changes it.
bool toggleRow(const char* key, const char* name) {
  const bool on = flag(key);
  if (toggle(name, on)) {
    set(key, !on);
  }
  return on;
}
// A setting with several numbers, with a slider for each of them.
void numbersRow(const char* key, std::initializer_list<const char*> names, const char* shown, float low, float high, float step) {
  float v[3] = {};
  if (!vector3(key, v)) {
    return;
  }
  bool changed = false;
  int k = 0;
  ImGui::PushID(key);
  for (const char* name : names) {
    char t[48];
    shownNumber(t, sizeof(t), shown, v[k]);
    changed |= wideSlider(name, t, low, high, step, v[k++]);
  }
  ImGui::PopID();
  if (changed) {
    set(key, v);
  }
}
void colorSection(const char* key, const char* name, float high = 1) {
  float v[3] = {};
  if (vector3(key, v) && section(name, v)) {
    numbersRow(key, { "Red", "Green", "Blue" }, "%.2f", 0, high, 0.01f);
    endSection();
  }
}
void choiceRow(const char* key, const char* name, std::initializer_list<const char*> names) {
  if (int k = options(name, names.begin(), int(names.size()), int(number(key))); k >= 0) {
    set(key, k);
  }
}

void fallbackLightSection() {
  if (!section("Fallback light")) {
    return;
  }
  note("A light for scenes in which the game has none.");
  choiceRow("rtx.fallbackLightMode", "When", { "Never", "Without other lights", "Always" });
  dim(int(number("rtx.fallbackLightMode")) == 0);
  choiceRow("rtx.fallbackLightType", "Kind", { "Distant", "Sphere" });
  const bool sphere = int(number("rtx.fallbackLightType")) == 1;
  float radiance[3] = {};
  if (vector3("rtx.fallbackLightRadiance", radiance)) {
    // One slider for the strength, and the colors keep their shares.
    const float now = std::max({ radiance[0], radiance[1], radiance[2] });
    float power = now;
    if (wideSlider("Strength", format("%.2f", double(power)), 0, 1000, 0.05f, power)) {
      for (float& c : radiance) {
        c = now > 0 ? c * power / now : power;
      }
      set("rtx.fallbackLightRadiance", radiance);
    }
    colorSection("rtx.fallbackLightRadiance", "Radiance", 100);
  }
  if (!sphere) {
    numbersRow("rtx.fallbackLightDirection", { "Direction X", "Direction Y", "Direction Z" }, "%.2f", -1, 1, 0.01f);
    valueRow("rtx.fallbackLightAngle", "Size in the sky", "%.1f\xC2\xB0", 0, 90, 0.1f);
    if (int(number("rtx.skyMode")) == 1 && g_host->stats().sky == 2) {
      note("With the Numos sky, a distant light without other lights makes room for the sky's sun.");
    }
  } else {
    valueRow("rtx.fallbackLightRadius", "Radius", "%.1f", 0.1f, 1000, 0.1f);
    numbersRow("rtx.fallbackLightPositionOffset", { "Offset X", "Offset Y", "Offset Z" }, "%.0f", -10000, 10000, 1);
    note("The sphere stays at this distance from the camera, in units of the scene scale.");
    if (toggleRow("rtx.enableFallbackLightShaping", "Shine in a cone")) {
      if (!toggleRow("rtx.enableFallbackLightViewPrimaryAxis", "Along the view")) {
        numbersRow("rtx.fallbackLightPrimaryAxis", { "Cone X", "Cone Y", "Cone Z" }, "%.2f", -1, 1, 0.01f);
      }
      valueRow("rtx.fallbackLightConeAngle", "Cone angle", "%.0f\xC2\xB0", 0, 180, 1);
      valueRow("rtx.fallbackLightConeSoftness", "Cone softness", "%.2f", 0, 1, 0.01f);
      valueRow("rtx.fallbackLightFocusExponent", "Focus", "%.2f", 0, 100, 0.05f);
    }
  }
  valueRow("rtx.fallbackLightVolumetricRadianceScale", "Share in the air", "%.2f", 0, 100, 0.05f);
  undim();
  endSection();
}

void volumetricSection() {
  if (!section("Volumetric light")) {
    return;
  }
  const bool on = toggleRow("rtx.volumetrics.enable", "Light in the air");
  note("Fog, haze and dust that lights shine through. It costs GPU time.");
  if (g_host->building()) {
    note("Preparing its shaders\xE2\x80\xA6 This happens once.");
  }
  dim(!on);
  struct Preset { const char* name; float color[3], distance, albedo[3], anisotropy; };
  static const Preset presets[] = {
    { "Clear", { 0.999f, 0.999f, 0.999f }, 200, { 0.999f, 0.999f, 0.999f }, 0 }, { "Heavy fog", { 0.85f, 0.85f, 0.85f }, 5, { 0.9f, 0.9f, 0.9f }, -0.2f },
    { "Light fog", { 0.93f, 0.93f, 0.93f }, 15, { 0.95f, 0.95f, 0.95f }, -0.1f }, { "Mist", { 0.96f, 0.96f, 0.96f }, 50, { 0.98f, 0.98f, 0.98f }, 0.1f },
    { "Haze", { 0.9f, 0.85f, 0.75f }, 70, { 0.8f, 0.8f, 0.8f }, 0.2f }, { "Dust", { 0.87f, 0.73f, 0.5f }, 60, { 0.85f, 0.75f, 0.65f }, 0.4f },
    { "Smoke", { 0.87f, 0.73f, 0.5f }, 20, { 0.85f, 0.75f, 0.65f }, 0.6f } };
  const char* names[std::size(presets)];
  int now = -1;
  float color[3] = {}, albedo[3] = {};
  vector3("rtx.volumetrics.transmittanceColor", color);
  vector3("rtx.volumetrics.singleScatteringAlbedo", albedo);
  const float distance = number("rtx.volumetrics.transmittanceMeasurementDistanceMeters"), anisotropy = number("rtx.volumetrics.anisotropy");
  for (size_t k = 0; k < std::size(presets); ++k) {
    const Preset& p = presets[k];
    names[k] = p.name;
    bool same = std::fabs(p.distance - distance) < 0.01f && std::fabs(p.anisotropy - anisotropy) < 0.001f;
    for (int c = 0; c < 3; ++c) {
      same &= std::fabs(p.color[c] - color[c]) < 0.0006f && std::fabs(p.albedo[c] - albedo[c]) < 0.0006f;
    }
    if (same) {
      now = int(k);
    }
  }
  if (int k = options("Preset", names, int(std::size(presets)), now); k >= 0) {
    const Preset& p = presets[k];
    set("rtx.volumetrics.transmittanceColor", p.color);
    set("rtx.volumetrics.transmittanceMeasurementDistanceMeters", p.distance);
    set("rtx.volumetrics.singleScatteringAlbedo", p.albedo);
    set("rtx.volumetrics.anisotropy", p.anisotropy);
  }
  valueRow("rtx.volumetrics.transmittanceMeasurementDistanceMeters", "Clear distance", "%.1f m", 0.1f, 10000, 0.1f);
  note("Over this distance, the air takes on the color below. Shorter is thicker.");
  colorSection("rtx.volumetrics.transmittanceColor", "Color of what passes");
  colorSection("rtx.volumetrics.singleScatteringAlbedo", "Color of what scatters");
  valueRow("rtx.volumetrics.anisotropy", "Direction", "%+.2f", -0.98f, 0.98f, 0.01f);
  note("Above zero, the air glows around lights. Below zero, it glows away from them.");
  valueRow("rtx.volumetrics.fogSunVisibilityGain", "Sun in the air", "%.2f", 0, 20, 0.05f);
  if (section("Uneven fog")) {
    const bool uneven = toggleRow("rtx.volumetrics.enableHeterogeneousFog", "Uneven fog");
    dim(!uneven);
    valueRow("rtx.volumetrics.noiseFieldTimeScale", "Drift", "%.2f", 0, 10, 0.01f);
    valueRow("rtx.volumetrics.noiseFieldDensityScale", "Density", "%.2f", 0, 20, 0.05f);
    valueRow("rtx.volumetrics.noiseFieldDensityExponent", "Contrast", "%.2f", 0, 10, 0.05f);
    valueRow("rtx.volumetrics.noiseFieldOctaves", "Layers of detail", "%.0f", 1, 8, 1);
    valueRow("rtx.volumetrics.noiseFieldInitialFrequencyPerMeter", "Patches per meter", "%.3f", 0, 5, 0.001f);
    valueRow("rtx.volumetrics.noiseFieldLacunarity", "Growth of the detail", "%.2f", 0, 10, 0.05f);
    valueRow("rtx.volumetrics.noiseFieldGain", "Strength of the detail", "%.2f", 0, 1, 0.01f);
    undim();
    endSection();
  }
  if (section("Atmosphere")) {
    const bool air = toggleRow("rtx.volumetrics.enableAtmosphere", "End the air at a height");
    dim(!air);
    valueRow("rtx.volumetrics.atmosphereHeightMeters", "Height", "%.0f m", 1, 100000, 1);
    toggleRow("rtx.volumetrics.atmosphereInverted", "Upside down");
    undim();
    endSection();
  }
  if (section("Reach and quality")) {
    valueRow("rtx.volumetrics.froxelMaxDistanceMeters", "Reach", "%.0f m", 1, 2000, 1);
    valueRow("rtx.volumetrics.froxelDepthSliceDistributionExponent", "Detail near the camera", "%.2f", 0.5f, 6, 0.05f);
    valueRow("rtx.volumetrics.maxAccumulationFrames", "Frames to smooth over", "%.0f", 1, 32, 1);
    endSection();
  }
  undim();
  endSection();
}

void addedLightRows() {
  valueRow("rtx.effectLightIntensity", "Added light", "%.2f", 0, 100, 0.01f);
  valueRow("rtx.effectLightRadius", "Radius of the added light", "%.1f", 0.1f, 1000, 0.1f);
  if (!toggleRow("rtx.effectLightPlasmaBall", "Flicker like a plasma ball")) {
    colorSection("rtx.effectLightColor", "Color of the added light");
  }
}
void glowRows() {
  valueRow("rtx.glow.intensity", "Glow strength of textures", "%.2f", 0, 100, 0.05f);
  valueRow("rtx.glow.threshold", "Bright from", "%.2f", 0, 1, 0.01f);
  valueRow("rtx.glow.softness", "Soft edge", "%.2f", 0, 1, 0.01f);
  valueRow("rtx.glow.exponent", "Contrast of the glow", "%.2f", 0.1f, 8, 0.05f);
  valueRow("rtx.glow.warmth", "Only warm colors", "%.2f", 0, 1, 0.01f);
}
void lightTextureSection() {
  if (!section("Light textures")) {
    return;
  }
  note("For textures with the tag \"Add Light to Textures\". All of them share these.");
  addedLightRows();
  gap(6);
  note("For textures with the tag \"Glow Texture\".");
  glowRows();
  endSection();
}

void dustSection() {
  if (!section("Dust in the air")) {
    return;
  }
  const bool on = toggleRow("rtx.dust.enable", "Dust");
  note("Specks that float around the camera and catch the light.");
  dim(!on);
  valueRow("rtx.dust.numberOfParticles", "Most specks", "%.0f", 1, 20000, 1);
  valueRow("rtx.dust.opacity", "Opacity", "%.2f", 0, 1, 0.01f);
  valueRow("rtx.dust.minParticleSize", "Smallest", "%.1f pixels", 0.5f, 20, 0.1f);
  valueRow("rtx.dust.maxParticleSize", "Largest", "%.1f pixels", 0.5f, 20, 0.1f);
  valueRow("rtx.dust.minSpawnDistance", "Nearest", "%.0f", 1, 10000, 1);
  valueRow("rtx.dust.maxSpawnDistance", "Farthest", "%.0f", 1, 10000, 1);
  valueRow("rtx.dust.minParticleLife", "Shortest life", "%.1f s", 0.1f, 60, 0.1f);
  valueRow("rtx.dust.maxParticleLife", "Longest life", "%.1f s", 0.1f, 60, 0.1f);
  valueRow("rtx.dust.timeScale", "Speed of time", "%.2f", 0, 10, 0.01f);
  valueRow("rtx.dust.gravityForce", "Gravity", "%.2f", -10, 10, 0.05f);
  valueRow("rtx.dust.maxSpeed", "Top speed", "%.1f", 0, 100, 0.1f);
  dim(!toggleRow("rtx.dust.useTurbulence", "Turbulence"));
  valueRow("rtx.dust.turbulenceAmplitude", "Turbulence force", "%.1f", 0, 100, 0.1f);
  valueRow("rtx.dust.turbulenceFrequency", "Turbulence frequency", "%.3f", 0, 10, 0.001f);
  undim();
  valueRow("rtx.dust.rotationSpeed", "Tumble", "%.1f", 0, 50, 0.1f);
  undim();
  endSection();
}
