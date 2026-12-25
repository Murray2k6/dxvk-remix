// The Numos tabs of the desktop's Remix menu (src/dxvk/rtx_render/rtx_numos_ui.cpp), for touch. Included by menu.cpp.
const char* const kSky = "rtx.atmosphere.";
std::string skyValue(const char* key) { std::string v; g_host->get((std::string(kSky) + key).c_str(), v); return v; }
bool boolValue(const char* key) { return skyValue(key) == "True"; }
float floatValue(const char* key) { return std::strtof(skyValue(key).c_str(), nullptr); }
int intValue(const char* key) { return int(floatValue(key)); }
void skySet(const char* key, const std::string& v) { g_host->set((std::string(kSky) + key).c_str(), v); }

void setting(const char* key, const char* name) { if (toggle(name, boolValue(key))) skySet(key, boolValue(key) ? "False" : "True"); }
// `shown` is a printf format for one float. Without it the number has as many decimals as the step.
void setting(const char* key, const char* name, float step, float low, float high, const char* shown = nullptr) {
  const char* format = shown ? shown : step >= 1 ? "%.0f" : step >= 0.1f ? "%.1f" : "%.2f"; std::string text = skyValue(key); if (text.empty()) return;
  float v[3]; char number[64]; const int n = std::sscanf(text.c_str(), "%f , %f , %f", &v[0], &v[1], &v[2]); static const char* const axes[3] = { "X", "Y", "Z" }; bool changed = false;
  for (int k = 0; k < std::min(n, 3); ++k) {
    std::string row = n == 3 ? std::string(name) + " " + axes[k] : name; shownNumber(number, sizeof(number), format, v[k]);
    const bool even = high - low >= 24 && (std::strstr(format, "deg") || std::strstr(format, " h")); // angles and hours are as interesting at one end as at the other
    changed |= even ? slider(row.c_str(), number, low, high, std::max(step, high - low <= 24 ? 0.1f : 0.5f), v[k]) : wideSlider(row.c_str(), number, low, high, step, v[k]);
  }
  if (!changed) return;
  const bool whole = text.find('.') == std::string::npos && text.find('e') == std::string::npos && n == 1 && step >= 0.1f && !shown; // an integer setting takes no fraction
  skySet(key, n == 3 ? rpm_menu::format("%.6g, %.6g, %.6g", double(v[0]), double(v[1]), double(v[2])) : whole ? rpm_menu::format("%.0f", double(v[0])) : rpm_menu::format("%.7g", double(v[0])));
}
void speedMs(const char* key, const char* name, float step, float low, float high) { // stored in kilometers per second
  float v = floatValue(key) * 1000; if (wideSlider(name, format("%.1f m/s", double(v)), low, high, step, v)) skySet(key, format("%.7g", double(v) * 0.001));
}
void colour(const char* key, const char* name) {
  float v[3]; if (std::sscanf(skyValue(key).c_str(), "%f , %f , %f", &v[0], &v[1], &v[2]) != 3) return;
  if (!section(name, v)) return;
  static const char* const parts[3] = { "Red", "Green", "Blue" }; bool changed = false; const float high = std::max({ 1.0f, v[0], v[1], v[2] });
  for (int k = 0; k < 3; ++k) changed |= slider(parts[k], format("%.2f", double(v[k])), 0, high, 0.01f, v[k]);
  if (changed) skySet(key, format("%.4g, %.4g, %.4g", double(v[0]), double(v[1]), double(v[2])));
  endSection();
}
void choice(const char* key, const char* name, const int* values, const char* const* names, int count) {
  int at = -1; const int now = intValue(key); for (int k = 0; k < count; ++k) if (values[k] == now) at = k;
  if (int k = options(name, names, count, at); k >= 0) skySet(key, std::to_string(values[k]));
}

void showSkyTab() {
  setting("sunIntensity", "Sun Intensity", 0.01f, 0.0f, 100.0f, "%.2f");

  const bool timeCycle = boolValue("timeCycleEnable");
  dim(timeCycle);
  setting("sunElevation", "Sun Elevation", 0.01f, -90.0f, 90.0f, "%.2f deg");
  setting("sunRotation", "Sun Rotation", 0.01f, 0.0f, 360.0f, "%.1f deg");
  undim();
  if (timeCycle) {
    note("The day and night cycle below moves the sun.");
  }

  if (section("Sun size & shadows")) {
    dim(floatValue("sunShadowSoftnessDeg") > 0.0f);
    setting("sunSize", "Sun Size", 0.01f, 0.0f, 10.0f, "%.3f deg");
    undim();
    setting("sunShadowSoftnessDeg", "Shadow Softness", 0.01f, 0.0f, 10.0f, "%.3f deg");
    endSection();
  }

  if (section("Day / night cycle")) {
    setting("timeCycleEnable", "Enable Time Cycle");
    setting("timeOfDayHours", "Time Of Day", 0.01f, 0.0f, 24.0f, "%.2f h");
    setting("dayLengthMinutes", "Day Length", 0.1f, 0.01f, 600.0f, "%.2f min");
    setting("northOffsetDegrees", "North Offset", 0.1f, -360.0f, 360.0f, "%.1f deg");
    if (section("Season & location")) {
      setting("latitudeDegrees", "Latitude", 0.1f, -90.0f, 90.0f, "%.1f deg");
      setting("dayOfYear", "Day Of Year", 1.0f, 1.0f, 365.0f);
      setting("calendarYear", "Year", 1.0f, 1900.0f, 2100.0f);
      endSection();
    }
    endSection();
  }

  if (section("Sky color & brightness")) {
    setting("airDensity", "Air", 0.01f, 0.0f, 100.0f, "%.2f");
    colour("airTint", "Air Tint");
    setting("aerosolDensity", "Dust", 0.01f, 0.0f, 100.0f, "%.2f");
    colour("aerosolTint", "Dust Tint");
    setting("ozoneDensity", "Ozone", 0.01f, 0.0f, 100.0f, "%.2f");
    setting("skyIndirectRadianceScale", "Sky Indirect Scale", 0.01f, 0.0f, 20.0f, "%.2f");
    setting("groundAlbedo", "Ground Albedo", 0.01f, 0.0f, 1.0f, "%.2f");
    endSection();
  }

  if (section("Atmosphere model (advanced)")) {
    setting("planetRadius", "Planet Radius", 10.0f, 1000.0f, 10000.0f, "%.0f km");
    setting("atmosphereThickness", "Atmosphere Thickness", 1.0f, 10.0f, 500.0f, "%.0f km");
    setting("mieAnisotropy", "Mie Anisotropy", 0.01f, -1.0f, 1.0f, "%.2f");
    colour("sunIlluminance", "Sun Illuminance");
    colour("sunGroundColor", "Sunlight on the Ground");
    setting("rayleighScattering", "Air Scattering", 0.0005f, 0.0f, 0.1f, "%.4f /km");
    setting("mieScattering", "Dust Scattering", 0.0005f, 0.0f, 0.05f, "%.4f /km");
    setting("mieAbsorption", "Dust Absorption", 0.0005f, 0.0f, 0.05f, "%.4f /km");
    setting("ozoneAbsorption", "Ozone Absorption", 0.0001f, 0.0f, 0.05f, "%.5f /km");
    setting("ozoneLayerAltitude", "Ozone Layer Altitude", 0.5f, 0.0f, 50.0f, "%.1f km");
    setting("ozoneLayerWidth", "Ozone Layer Width", 0.5f, 1.0f, 30.0f, "%.1f km");
    setting("multiScatterPhysicalStrength", "Multiscatter Physical Strength", 0.01f, 0.0f, 1.0f, "%.2f");
    setting("directionalLightRadianceScale", "Sun / Moon Light Scale", 0.01f, 0.0f, 10.0f, "%.2f");
    setting("radianceAutoScale", "Night Precision (Pre-exposure)");
    endSection();
  }
}

void showCloudQuality() {
  {
    static const int values[] = { 0, 1, 2 };
    static const char* names[] = { "High", "Medium", "Low" };
    choice("qualityLevel", "Sky Quality Level", values, names, 3);
  }
  {
    static const int values[] = { 0, 1 };
    static const char* names[] = { "Quality", "Performance" };
    choice("cloudPerformancePreset", "Performance Preset", values, names, 2);
  }
  setting("cloudSecondaryLutEnable", "Fast Cloud Reflections");
  {
    static const int values[] = { 0, 1, 2, 3 };
    static const char* names[] = { "Auto", "Full", "Quarter", "Sixteenth" };
    choice("cloudMarchRate", "March Rate", values, names, 4);
  }
  setting("cloudTemporalHistoryWeight", "Temporal History", 0.005f, 0.0f, 0.98f, "%.3f");
  {
    static const int values[] = { 0, 2, 1, 3 };
    static const char* names[] = { "One Pass", "Split", "Split, Cross-Tile", "Split, Cross-Tile, Full Precision" };
    choice("cloudQuarterMarchSchedule", "Quarter March Schedule", values, names, 4);
  }
  setting("cloudEmptyPixelSkip", "Skip Empty Pixels");
  setting("cloudMarchRayBudgetMillions", "March Ray Budget (Millions)", 0.05f, 0.0f, 8.0f, "%.2f");
  setting("cloudMarchEarlyExit", "Early Exit in Thick Cloud");
  setting("cloudTemporalStillSamples", "Still History (samples)", 0.5f, 1.0f, 1024.0f);
  setting("cloudSpatialDenoise", "Spatial Denoise", 0.01f, 0.0f, 1.0f, "%.2f");
  setting("cloudHistoryDepthTolerance", "Screen Reuse Depth Tolerance", 0.005f, 0.0f, 1.0f, "%.3f");
  {
    static const int values[] = { 0, 1, 2 };
    static const char* names[] = { "Every frame", "Half per frame", "Quarter per frame" };
    choice("cloudSecondaryLutInterleaveMode", "Cloud Reflection Interleave", values, names, 3);
  }
  {
    static const int values[] = { 0, 2 };
    static const char* names[] = { "Off", "Always" };
    choice("cloudDetailLodMode", "Cloud Detail LOD", values, names, 2);
  }
  setting("cloudDetailLodBias", "Detail LOD Bias", 0.05f, -3.0f, 3.0f, "%.2f");
  setting("cloudViewStepKm", "Cloud Sample Spacing", 0.01f, 0.0f, 4.0f, "%.2f km");
  setting("cloudViewSamplesMax", "Max Cloud Samples", 1.0f, 2.0f, 256.0f);
  setting("cloudViewSamples", "Base Cloud Samples", 1.0f, 1.0f, 32.0f);
  setting("nubis3AdaptiveStepKm", "Adaptive Step Floor", 0.001f, 0.0f, 0.2f, "%.3f km");
  setting("nvdfStepScale", "SDF Step Scale", 0.01f, 0.1f, 2.0f, "%.2f");
  setting("cloudLightingLodThreshold", "Lighting LOD", 0.002f, 0.0f, 0.25f, "%.3f");
  setting("cloudLightingLodByDistance", "Lighting LOD by Distance");
  setting("nubis3JitterAnimateKm", "Jitter Animation Distance", 1.0f, 0.0f, 1.0e9f, "%.0f km");
  setting("cloudVoxelGridRebakeGranularityKm", "Lighting Grid Re-bake Step", 0.01f, 0.0f, 10.0f, "%.2f km");
}

void showCloudsTab() {
  note("Shape the clouds here. Use placement to move the layer without shrinking its clouds.");
  setting("cloudEnabled", "Enable Clouds");
  if (!boolValue("cloudEnabled")) {
    note("Clouds are off. You can still prepare their settings below.");
  }
  setting("cloudCoverageMean", "Coverage", 0.01f, 0.0f, 1.0f, "%.2f");
  setting("cloudTypeMean", "Cloud Type (wispy - billowy)", 0.01f, 0.0f, 1.0f, "%.2f");
  setting("cloudDensity", "Density", 0.1f, 0.0f, 200.0f, "%.1f");
  colour("cloudColor", "Cloud Color");

  if (section("Placement & scale")) {
    setting("cloudBaseHeightMeters", "Layer Base Height", 10.0f, 0.0f, 12000.0f, "%.0f m");
    setting("cloudDepthMeters", "Layer Thickness", 50.0f, 50.0f, 8000.0f, "%.0f m");
    setting("worldScale", "World Scale", 0.005f, 0.01f, 10.0f, "%.3f");
    setting("cloudVerticalOffsetWorldUnits", "Cloud Vertical Offset (world units)", 10.0f, -1.0e8f, 1.0e8f, "%.1f");
    endSection();
  }

  if (section("Shape & edges")) {
    setting("cloudCellSizeKm", "Cloud Cell Size", 0.05f, 0.5f, 6.0f, "%.2f km");
    setting("nvdfProfileDepthKm", "Profile Depth", 0.01f, 0.01f, 3.0f, "%.2f km");
    setting("nubis3ErosionStrength", "Erosion Strength", 0.02f, 0.0f, 2.0f, "%.2f");
    setting("cloudBodyBillowStrength", "Billow Strength", 0.02f, 0.0f, 3.0f, "%.2f");
    setting("cloudBodyBillowSizeKm", "Billow Size", 0.02f, 0.2f, 4.0f, "%.2f km");
    setting("cloudBodyBillowGain", "Billow Gain", 0.01f, 0.0f, 1.0f, "%.2f");
    setting("cloudCurlStrengthKm", "Curl Strength", 0.005f, 0.0f, 1.0f, "%.3f km");
    setting("cloudColumnTopVariation", "Top Variation", 0.01f, 0.0f, 1.0f, "%.2f");
    setting("cloudColumnTopShape", "Top Shape", 0.01f, 0.0f, 1.0f, "%.2f");
    setting("cloudColumnBaseVariation", "Base Variation", 0.01f, 0.0f, 1.0f, "%.2f");
    setting("cloudColumnFeather", "Column Feather", 0.01f, 0.0f, 1.0f, "%.2f");
    if (section("Coverage & type fields")) {
      setting("cloudCoverageSpread", "Coverage Spread", 0.01f, 0.0f, 1.0f, "%.2f");
      setting("cloudCoverageNoiseScale", "Coverage Noise Scale", 0.0001f, 0.0f, 0.1f, "%.5f");
      setting("cloudTypeSpread", "Type Spread", 0.01f, 0.0f, 1.0f, "%.2f");
      setting("cloudTypeNoiseScale", "Type Noise Scale", 0.0001f, 0.0f, 0.1f, "%.5f");
      setting("nvdfNominalCoverage", "Nominal Coverage", 0.01f, 0.0f, 1.0f, "%.2f");
      setting("nvdfCoverageOffsetKm", "Coverage Offset", 0.01f, 0.0f, 2.0f, "%.2f km");
      setting("cloudNoiseTileKm", "Noise Tile", 0.1f, 1.0f, 100.0f, "%.1f km");
      setting("cloudHexTilingEnable", "Hex Tiling");
      endSection();
    }
    endSection();
  }

  if (section("Lighting")) {
    setting("cloudPhaseG1", "Forward Scatter", 0.01f, 0.0f, 0.99f, "%.2f");
    setting("cloudMultiScatterOctaves", "Multi-Scatter Octaves", 0.1f, 1.0f, 8.0f);
    setting("cloudDiffuseSunStrength", "Diffuse Sun", 0.01f, 0.0f, 1.0f, "%.2f");
    setting("cloudSkyAmbientCloudOcclusionStrength", "Sky Ambient Occlusion", 0.01f, 0.0f, 1.0f, "%.2f");
    setting("cloudDiskAureole", "Sun / Moon Aureole");
    setting("cloudDropletDiameter", "Droplet Diameter", 0.1f, 5.0f, 50.0f, "%.1f um");
    if (section("Sun shadow octaves")) {
      setting("cloudSunOctaveCount", "Octave Count", 0.1f, 1.0f, 8.0f);
      setting("cloudSunOctaveA", "Octave A", 0.01f, 0.0f, 1.0f, "%.2f");
      setting("cloudSunOctaveB", "Octave B", 0.01f, 0.0f, 1.0f, "%.2f");
      setting("cloudSunOctaveC", "Octave C", 0.01f, 0.0f, 1.0f, "%.2f");
      endSection();
    }
    endSection();
  }

  if (section("Ground shadows")) {
    setting("cloudShadowStrength", "Ground Shadow", 0.01f, 0.0f, 1.0f, "%.2f");
    setting("cloudVoxelShadowsEnable", "Cloud Shadows on Surfaces");
    setting("cloudShadowMapEnable", "Shadow Map");
    setting("cloudShadowMapWindowKm", "Shadow Map Window", 0.1f, 1.0f, 50.0f, "%.1f km");
    setting("cloudShadowMapRebakeDegrees", "Shadow Map Re-bake Step", 0.01f, 0.0f, 10.0f, "%.2f deg");
    setting("cloudShadowMapBakeRowsPerFrame", "Shadow Map Rows Per Frame", 1.0f, 8.0f, 256.0f);
    setting("cloudShadowMapMaxLagDegrees", "Shadow Map Max Lag", 0.01f, 0.0f, 10.0f, "%.2f deg");
    endSection();
  }

  if (section("Wind & motion")) {
    speedMs("cloudWindSpeed", "Wind Speed", 0.5f, 0.0f, 1000.0f);
    setting("cloudWindDirection", "Wind Direction", 1.0f, 0.0f, 360.0f, "%.1f deg");
    gap(6);
    speedMs("cloudEvolutionSpeed", "Rise Speed", 0.1f, 0.0f, 50.0f);
    speedMs("cloudBoilSpeed", "Shear Speed", 0.1f, 0.0f, 50.0f);
    endSection();
  }


  if (section("Second cloud layer")) {
    setting("cloudLayer2Enable", "Enable Layer 2");
    dim(!boolValue("cloudLayer2Enable"));
    setting("cloudLayer2BaseHeightMeters", "Layer 2 Altitude", 50.0f, 0.0f, 20000.0f, "%.0f m");
    setting("cloudLayer2DepthMeters", "Layer 2 Depth", 10.0f, 10.0f, 6000.0f, "%.0f m");
    setting("cloudLayer2CoverageMean", "Layer 2 Coverage", 0.01f, 0.0f, 1.0f, "%.2f");
    setting("cloudLayer2TypeMean", "Layer 2 Cloud Type", 0.01f, 0.0f, 1.0f, "%.2f");
    setting("cloudLayer2TypeSpread", "Layer 2 Type Spread", 0.01f, 0.0f, 1.0f, "%.2f");
    setting("cloudLayer2DensityScale", "Layer 2 Density", 0.01f, 0.0f, 2.0f, "%.2f");
    colour("cloudLayer2Color", "Layer 2 Color");
    colour("cloudLayer2Albedo", "Layer 2 Albedo");
    setting("cloudLayer2FollowCamera", "Layer 2 Follows Camera");
    setting("cloudLayer2CameraOffsetMeters", "Layer 2 Camera Offset", 1.0f, -10000.0f, 10000.0f, "%.0f m");
    setting("cloudLayer2NoiseSeed", "Layer 2 Noise Seed", 1.0f, 0.0f, 100000.0f, "%.0f");
    undim();
    endSection();
  }

  if (section("Cirrus")) {
    setting("cloudCirrusEnable", "Enable Cirrus");
    dim(!boolValue("cloudCirrusEnable"));
    setting("cloudCirrusBaseHeightMeters", "Cirrus Altitude", 50.0f, 0.0f, 20000.0f, "%.0f m");
    setting("cloudCirrusCoverageMean", "Cirrus Coverage", 0.01f, 0.0f, 1.0f, "%.2f");
    setting("cloudCirrusOpticalDepth", "Cirrus Optical Depth", 0.01f, 0.0f, 3.0f, "%.2f");
    setting("cloudCirrusStreakDirection", "Streak Direction", 1.0f, 0.0f, 360.0f, "%.0f deg");
    setting("cloudCirrusWindScale", "Cirrus Wind Scale", 0.05f, 0.0f, 10.0f, "%.2f");
    setting("cloudCirrusHaloStrength", "22 Degree Halo", 0.05f, 0.0f, 4.0f, "%.2f");
    setting("cloudCirrusNoiseSeed", "Cirrus Noise Seed", 1.0f, 0.0f, 100000.0f, "%.0f");
    undim();
    endSection();
  }

  if (section("Quality & performance")) {
    showCloudQuality();
    endSection();
  }
}

void showHazeTab() {
  note("Aerial perspective adds haze and depth to distant terrain, buildings, and clouds.");
  setting("aerialPerspective", "Enable Distance Haze");
  if (!boolValue("aerialPerspective")) {
    return;
  }
  setting("hazeWorldScale", "Haze World Scale", 0.005f, 0.01f, 10.0f, "%.3f");

  if (section("Haze renderer")) {
    {
      static const int values[] = { 0, 1, 2 };
      static const char* names[] = { "Legacy", "V3", "Reference" };
      choice("hazeMode", "Haze Renderer", values, names, 3);
    }
    dim(intValue("hazeMode") == 0);
    setting("hazeGroundFromCamera", "Ground From Eye Height");
    setting("hazeEyeHeightWorldUnits", "Eye Height", 1.0f, 0.0f, 10000.0f, "%.0f units");
    undim();
    dim(intValue("hazeMode") != 1);
    setting("hazeGlowTileMaxCount", "Lamp Glow Lights Per Tile", 1.0f, 0.0f, 64.0f);
    setting("hazeGlowWindowFroxels", "Lamp Glow Reach", 0.05f, 1.5f, 8.0f, "%.2f froxels");
    undim();
    dim(intValue("hazeMode") == 0);
    setting("hazeNearFadeMeters", "Haze Near Clear Zone", 1.0f, 0.0f, 1000.0f, "%.0f m");
    setting("hazeFogOctaves", "Fog Scattering Orders", 1.0f, 1.0f, 4.0f);
    setting("hazeFogOctaveScatter", "Order Strength", 0.01f, 0.0f, 1.0f, "%.2f");
    setting("hazeFogOctaveExtinction", "Order Fog Depth", 0.01f, 0.0f, 1.0f, "%.2f");
    setting("hazeFogOctaveAnisotropy", "Order Forward Scattering", 0.01f, 0.0f, 1.0f, "%.2f");
    setting("hazeFogDiffusion", "Fog Diffusion", 0.01f, 0.0f, 4.0f, "%.2f");
    setting("fogDropletSizeMicrons", "Fog Droplet Size", 0.1f, 0.0f, 50.0f, "%.1f um");
    if (section("Rolling fog")) {
      setting("hazeRollTurbulence", "Turbulence", 0.01f, 0.0f, 1.0f, "%.2f");
      setting("hazeRollWispGaps", "Wisp Gaps", 0.01f, 0.0f, 1.0f, "%.2f");
      setting("hazeRollPatchiness", "Patchiness", 0.01f, 0.0f, 1.0f, "%.2f");
      setting("hazeRollFeatureMeters", "Feature Size", 0.5f, 0.0f, 1000.0f, "%.1f m");
      note("Feature Size 0 sizes the wisps from the fog's visibility. Other values are at least 1 m.");
      setting("hazeRollWindSpeed", "Wind Speed", 0.05f, 0.0f, 50.0f, "%.1f m/s");
      setting("hazeRollWindDirection", "Wind Direction", 1.0f, -360.0f, 360.0f, "%.0f deg");
      setting("hazeRollFollowCloudWind", "Follow Cloud Wind");
      endSection();
    }
    if (section("Interior")) {
      setting("hazeInteriorFogVisibilityMeters", "Interior Fog Visibility", 1.0f, 0.0f, 10000.0f, "%.0f m");
      setting("hazeInteriorAmbient", "Interior Fog Light", 0.01f, 0.0f, 1.0f, "%.2f");
      endSection();
    }
    undim();
    dim(intValue("hazeMode") != 2);
    setting("hazeReferenceShadows", "Reference Shadow Rays");
    setting("hazeReferenceMaxBounces", "Reference Max Bounces", 1.0f, 1.0f, 64.0f);
    setting("hazeReferenceSteps", "Reference March Steps", 1.0f, 4.0f, 256.0f);
    setting("hazeReferenceLights", "Reference Lights", 1.0f, 0.0f, 2.0f);
    undim();
    endSection();
  }

  if (section("Ground fog")) {
    setting("fogVisibilityMeters", "Fog Visibility", 10.0f, 0.0f, 100000.0f, "%.0f m");
    setting("fogBaseHeightMeters", "Fog Base Height", 1.0f, -10000.0f, 10000.0f, "%.0f m");
    setting("fogHeightFalloffMeters", "Fog Height Falloff", 1.0f, 1.0f, 10000.0f, "%.0f m");
    setting("fogAlbedo", "Fog Albedo", 0.01f, 0.0f, 1.0f, "%.2f");
    colour("fogTint", "Fog Tint");
    setting("fogMultipleScattering", "Fog Multiple Scattering");
    setting("fogAnisotropy", "Fog Anisotropy", 0.01f, -0.95f, 0.95f, "%.2f");
    setting("fogNearFadeMeters", "Fog Near Clear Zone", 1.0f, 0.0f, 1000.0f, "%.0f m");
    endSection();
  }

  if (section("Sun shadows")) {
    setting("aerialPerspectiveSceneShadow", "Scene Shadows");
    setting("aerialPerspectiveFarCarryVisibility", "Shadow Beyond Froxel Range");
    endSection();
  }

  if (section("Local lights")) {
    setting("aerialPerspectiveLocalLights", "Local Lights");
    dim(!boolValue("aerialPerspectiveLocalLights"));
    setting("aerialPerspectiveLocalLightIntensity", "Local Light Intensity", 0.05f, 0.0f, 100.0f, "%.2f");
    setting("aerialPerspectiveLocalLightWindow", "Local Light Range Window");
    setting("aerialPerspectiveLocalLightShadows", "Local Light Shadows");
    setting("aerialPerspectiveLocalLightCutoff", "Local Light Cutoff", 0.0005f, 0.0f, 1.0f, "%.4f");
    setting("aerialPerspectiveLocalLightMaxCount", "Local Light Budget", 1.0f, 0.0f, 4096.0f);
    undim();
    endSection();
  }

  if (section("Quality & scattering limits")) {
    {
      static const int values[] = { 0, 1, 2 };
      static const char* names[] = { "High", "Medium", "Low" };
      choice("qualityLevel", "Sky Quality Level", values, names, 3);
    }
    setting("aerialPerspectiveFroxelRangeMeters", "Near Field Range", 10.0f, 10.0f, 50000.0f, "%.0f m");
    setting("aerialPerspectiveFroxelSizePixels", "Froxel Size (pixels)", 0.1f, 2.0f, 64.0f);
    setting("aerialPerspectiveFroxelDepthSlices", "Depth Slices", 1.0f, 16.0f, 256.0f);
    setting("aerialPerspectiveHistoryFrames", "History Frames", 1.0f, 1.0f, 255.0f);
    setting("aerialPerspectiveMieAnisotropyMax", "Forward Scatter Cap", 0.01f, -1.0f, 1.0f, "%.2f");
    endSection();
  }
}

void showMoon(uint32_t index) {
  char title[32];
  std::snprintf(title, sizeof(title), "Moon %u", index);
  if (!section(title)) {
    return;
  }
  char key[64];
  auto moonKey = [&](const char* name) {
    std::snprintf(key, sizeof(key), "moon%u.%s", index, name);
    return key;
  };
  setting(moonKey("enabled"), "Enabled");
  setting(moonKey("angularDiameter"), "Angular Diameter", 0.01f, 0.05f, 30.0f, "%.3f deg");
  colour(moonKey("color"), "Albedo Tint");
  setting(moonKey("elevation"), "Elevation", 0.1f, -90.0f, 90.0f, "%.1f deg");
  setting(moonKey("rotation"), "Rotation", 0.1f, 0.0f, 360.0f, "%.1f deg");
  setting(moonKey("phase"), "Phase", 0.005f, -1.0f, 1.0f, "%.3f");
  note("0 new, 0.25 first quarter, 0.5 full, 0.75 last quarter; negative = from the sun's place.");
  endSection();
}

void showNightTab() {
  note("The night has its physical brightness, times the gains below. Exposure decides how bright it looks.");
  setting("nightGainStops", "Night Gain", 0.05f, 0.0f, 16.0f, "%.2f stops");
  setting("starGainStops", "Star Gain", 0.05f, -16.0f, 16.0f, "%+.2f stops");
  setting("moonlightGainStops", "Moonlight Gain", 0.05f, -16.0f, 16.0f, "%+.2f stops");
  setting("moonDiscGainStops", "Moon Disc Gain", 0.05f, -16.0f, 16.0f, "%+.2f stops");
  if (section("Stars")) {
    setting("nightSkyStars", "Stars and Milky Way");
    setting("starScintillation", "Twinkle", 0.01f, 0.0f, 4.0f, "%.2f");
    endSection();
  }
  if (section("Moon")) {
    setting("realMoonEnabled", "Earth's Moon");
    setting("realMoonAngularDiameter", "Moon Size", 0.01f, 0.05f, 20.0f, "%.3f deg");
    note("Its place and phase follow the date: Sky > Day / night cycle > Season & location.");
    endSection();
  }
  if (section("Game moons")) {
    for (uint32_t i = 0; i < numos::kMaxMoons; ++i) {
      showMoon(i);
    }
    endSection();
  }
}

void showLightning() {
  if (!section("Lightning")) {
    return;
  }
  setting("lightningEnable", "Enable Lightning");
  if (button("Test Strike", rowWidth(), false, boolValue("lightningEnable"))) g_host->set("mobile.lightningStrike", "1");
  setting("lightningStrikesPerMinute", "Strikes Per Minute", 0.1f, 0.0f, 60.0f, "%.1f");
  setting("lightningLuminousIntensity", "Flash Intensity", 1.0e6f, 0.0f, 1.0e11f, "%.3g cd");
  setting("lightningSceneLight", "Light the Scene");
  setting("lightningRangeKm", "Max Strike Distance", 0.1f, 1.1f, 50.0f, "%.1f km");
  colour("lightningColor", "Flash Color");
  endSection();
}

// "cloudCoverageMean" -> "Cloud coverage mean".
std::string labelFor(const std::string& name) {
  std::string out; for (size_t i = 0; i < name.size(); ++i) { const char c = name[i]; const bool big = c >= 'A' && c <= 'Z'; if (i && big && !(name[i - 1] >= 'A' && name[i - 1] <= 'Z')) out += ' '; out += i ? (big ? char(c + 32) : c) : char(c >= 'a' && c <= 'z' ? c - 32 : c); }
  return out;
}
// Every Numos setting, one letter at a time because there are more than two hundred.
void showAllSettings() {
  static const char* const groups[] = { "A", "C", "F-L", "M-R", "S-W" }; static const char* const from[] = { "a", "c", "f", "m", "s" }; static const char* const to[] = { "c", "f", "m", "s", "~" }; static int group = 0;
  if (int k = segments("letters", groups, 5, group); k >= 0) group = k;
  static std::map<std::string, std::string> labels;
  for (const numos::SettingInfo& i : numos::settingInfos()) {
    if (numos::isDeprecated(i) || i.key.compare(0, std::strlen(kSky), kSky)) continue;
    const char* key = i.key.c_str() + std::strlen(kSky); if (std::strcmp(key, from[group]) < 0 || std::strcmp(key, to[group]) >= 0) continue;
    std::string& name = labels[i.key]; if (name.empty()) name = labelFor(key);
    if (i.type == numos::SettingType::Bool) { setting(key, name.c_str()); continue; }
    const bool whole = i.type == numos::SettingType::Int || i.type == numos::SettingType::Uint; const float now = std::fabs(floatValue(key));
    const float low = i.minValue <= -1e8f ? -std::max(100.0f, now * 4) : i.minValue, high = i.maxValue >= 1e8f ? std::max(100.0f, now * 4) : i.maxValue;
    setting(key, name.c_str(), whole ? 1.0f : std::max((high - low) / 1000, 1e-5f), low, high, whole ? nullptr : "%.4g");
  }
}

void showSetupTab() {
  float meter = number("rtx.sceneScale") * 100; // the setting counts game units per centimeter
  if (wideSlider("Game units per meter", format("%.3g", double(meter)), 0.01f, 1000, 0.01f, meter)) set("rtx.sceneScale", meter / 100);
  note("Clouds, haze and fog depend on it. 1 suits most Android games.");
  if (toggle("Up is the Z axis", flag("rtx.zUp"))) set("rtx.zUp", !flag("rtx.zUp"));
  setting("flipUpAxis", "Flip Up Axis");
  setting("worldScale", "World Scale", 0.005f, 0.01f, 10.0f, "%.3f");
  setting("hazeWorldScale", "Haze World Scale", 0.005f, 0.01f, 10.0f, "%.3f");
  setting("groundLevelAuto", "Ground Level: Auto");
  setting("groundSmoothingMeters", "Ground Smoothing", 50.0f, 100.0f, 50000.0f, "%.0f m");
  dim(boolValue("groundLevelAuto"));
  setting("groundLevelWorldUnits", "Ground Level (world units)", 1.0f, -10000.0f, 10000.0f, "%.1f");
  undim();
  if (section("All settings")) {
    showAllSettings();
    endSection();
  }
}

void showWeather() {
  std::string now; g_host->get("rtx.weather.preset", now); static const std::vector<std::string> labels = [] { std::vector<std::string> n{ "My settings" }; for (uint32_t k = 0; k < uint32_t(numos::WeatherPreset::Count); ++k) n.push_back(labelFor(numos::weatherPresetName(numos::WeatherPreset(k)))); return n; }();
  static const std::vector<const char*> names = [] { std::vector<const char*> n; for (const std::string& l : labels) n.push_back(l.c_str()); return n; }();
  int at = 0; numos::WeatherPreset p; if (!now.empty() && numos::weatherPresetFromName(now.c_str(), p)) at = int(p) + 1;
  if (int k = options("Weather", names.data(), int(names.size()), at); k >= 0) g_host->set("rtx.weather.preset", k ? numos::weatherPresetName(numos::WeatherPreset(k - 1)) : "");
  if (at) note("While a weather is chosen, it decides the clouds, the haze and the wind.");
  float seconds = number("rtx.weather.transitionSeconds"); if (slider("Change over", format("%.0f s", double(seconds)), 0, 120, 1, seconds)) set("rtx.weather.transitionSeconds", seconds);
  setting("timeOfDayHours", "Time Of Day", 0.05f, 0.0f, 24.0f, "%.2f h");
  if (!boolValue("timeCycleEnable")) note("The time of day counts once the time cycle on the Sky tab is on.");
  showLightning();
}

void skyPage() {
  static const char* const modes[2] = { "Simple sky", "Numos" }; const int mode = int(number("rtx.skyMode")); const Stats s = g_host->stats();
  if (int k = segments("mode", modes, 2, mode); k >= 0) set("rtx.skyMode", k);
  gap(4);
  if (mode != 1) {
    note("Numos is the sky of Remix Plus: a real atmosphere with clouds, haze, moon and stars. It costs a good part of the frame time."); gap(4);
    simpleSky(); return;
  }
  if (s.sky == 1) note(format("Preparing the sky: %u of %u. The simple sky shows until then.", s.skyDone, s.skyTotal));
  else if (s.sky == 3) note("This phone cannot draw Numos (" + s.skyProblem + "), so the simple sky stays.");
  gap(4); static const char* const tabs[6] = { "Weather", "Sky", "Clouds", "Haze", "Night", "Setup" }; static int tab = 0;
  if (int k = segments("tabs", tabs, 3, tab); k >= 0) tab = k;
  gap(4);
  if (int k = segments("tabs2", tabs + 3, 3, tab - 3); k >= 0) tab = k + 3;
  gap(6);
  ImGui::PushID(tab);
  switch (tab) { case 0: showWeather(); break; case 1: showSkyTab(); break; case 2: showCloudsTab(); break; case 3: showHazeTab(); break; case 4: showNightTab(); break; default: showSetupTab(); break; }
  ImGui::PopID();
}
