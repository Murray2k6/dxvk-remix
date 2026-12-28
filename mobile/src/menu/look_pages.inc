// Sections for the lens, color grades, water, the game's own materials, hands and players, the light debug view and frame pacing.

int buttonRow(std::initializer_list<std::pair<const char*, bool>> names, int primary = -1);

void focusSection() {
  if (!section("Depth of field")) {
    return;
  }
  dim(!toggleRow("rtx.dof.dofEnable", "Blur what is out of focus"));
  gap(4);
  const int k = buttonRow({ { "For playing", true }, { "For pictures", true } });
  if (k >= 0) {                                                         // the two presets of the desktop's menu
    set("rtx.dof.focalLength", k ? 100.0f : 35.0f);
    set("rtx.dof.fNumber", k ? 2.8f : 5.6f);
    set("rtx.dof.autoFocusEnable", true);
    set("rtx.dof.autoFocusTau", k ? 0.6f : 0.15f);
  }
  dim(toggleRow("rtx.dof.autoFocusEnable", "Focus by itself"));
  valueRow("rtx.dof.focusDistance", "Distance in focus", "%.1f units", 0.1f, 1000, 0.1f);
  undim();
  valueRow("rtx.dof.focalLength", "Lens", "%.0f mm", 10, 300, 1);
  valueRow("rtx.dof.fNumber", "Aperture", "f/%.1f", 0.7f, 32, 0.1f);
  valueRow("rtx.dof.maxBlurRadius", "Largest blur", "%.0f px", 0, 64, 1);
  valueRow("rtx.dof.bokehMinIntensity", "Middle of a blur disk", "%.2f", 0, 1, 0.01f);
  toggleRow("rtx.dof.excludeViewModel", "Keep hands and weapons sharp");
  if (section("Focus settings")) {
    valueRow("rtx.dof.autoFocusPointX", "Point, left to right", "%.2f", 0, 1, 0.01f);
    valueRow("rtx.dof.autoFocusPointY", "Point, top to bottom", "%.2f", 0, 1, 0.01f);
    valueRow("rtx.dof.autoFocusRegionRadius", "Size of the point", "%.3f", 0, 0.2f, 0.001f);
    valueRow("rtx.dof.autoFocusOffset", "Offset", "%+.1f units", -100, 100, 0.1f);
    valueRow("rtx.dof.autoFocusTau", "Time to focus", "%.2f s", 0, 3, 0.01f);
    valueRow("rtx.dof.autoFocusFarTauScale", "Slower to far away", "%.1f times", 0, 10, 0.1f);
    valueRow("rtx.dof.autoFocusDeadZone", "Ignores changes below", "%.2f", 0, 0.5f, 0.01f);
    endSection();
  }
  undim();
  endSection();
}

void gradeSection() {
  if (!section("Color grade")) {
    return;
  }
  static std::vector<std::string> names;
  static double read = -1;
  if (names.empty() || ImGui::GetTime() - read > 3) {
    names = g_host->grades();
    read = ImGui::GetTime();
  }
  std::vector<const char*> shown;
  std::string now;
  g_host->get("rtx.tonemap.gradePreset", now);
  int at = 0;
  for (size_t k = 0; k < names.size(); ++k) {
    shown.push_back(names[k].c_str());
    at = names[k] == now ? int(k) : at;
  }
  if (int k = options("Grade", shown.data(), int(shown.size()), at); k >= 0) {
    g_host->set("rtx.tonemap.gradePreset", names[size_t(k)]);
  }
  valueRow("rtx.tonemap.gradeBlendSeconds", "Blends over", "%.1f s", 0, 10, 0.1f);
  note("Files with the desktop's grades go into rtx-remix > colorgrade.");
  endSection();
}

void waterSection() {
  if (!section("Water")) {
    return;
  }
  note("For textures that are marked as Water Texture.");
  dim(!toggleRow("rtx.translucentMaterial.animatedWaterEnable", "Waves"));
  valueRow("rtx.translucentMaterial.normalIntensity", "Height of the waves", "%.2f", 0, 5, 0.01f);
  valueRow("rtx.translucentMaterial.animatedWaterSecondaryNormalScale", "How many waves", "%.2f", 0.1f, 8, 0.01f);
  float motion[2] = { 0.05f, 0.05f };
  std::string text;
  if (g_host->get("rtx.translucentMaterial.animatedWaterPrimaryNormalMotion", text)) {
    std::sscanf(text.c_str(), "%f , %f", &motion[0], &motion[1]);
  }
  float speed = std::sqrt(motion[0] * motion[0] + motion[1] * motion[1]) / 0.0707107f;
  if (wideSlider("Speed of the waves", format("%.2f", double(speed)), 0, 5, 0.01f, speed)) {
    g_host->set("rtx.translucentMaterial.animatedWaterPrimaryNormalMotion", format("%.4g, %.4g", double(speed) * 0.05, double(speed) * 0.05));
  }
  undim();
  dim(!toggleRow("rtx.underwater.enable", "Look of what is under water"));
  note("The ground under water gets darker with the depth and has moving patterns of light.");
  valueRow("rtx.underwater.sunScale", "Sunlight under water", "%.2f", 0, 1, 0.01f);
  valueRow("rtx.underwater.causticStrength", "Light patterns", "%.2f", 0, 5, 0.01f);
  valueRow("rtx.underwater.causticScale", "Fineness of the patterns", "%.2f", 0.05f, 10, 0.01f);
  valueRow("rtx.underwater.causticSpeed", "Speed of the patterns", "%.2f", 0, 5, 0.01f);
  numbersRow("rtx.underwater.murkAbsorption", { "Red taken by a meter", "Green taken by a meter", "Blue taken by a meter" }, "%.2f", 0, 2, 0.01f);
  valueRow("rtx.underwater.surfaceHeight", "Height of the surface", "%.1f units", -1000, 1000, 0.1f);
  const rpm::CameraStatus camera = g_host->camera();
  if (button("The surface is as high as the camera", rowWidth())) {
    set("rtx.underwater.surfaceHeight", camera.eyeHeight);
  }
  note("Only needed when the camera dives. Looking into the water from above works without it.");
  valueRow("rtx.underwater.unitsPerMeter", "Units per meter, 0: from the scale", "%.1f", 0, 200, 0.1f);
  undim();
  endSection();
}

// Rows for the materials of the game itself, those that no mod replaces.
void gameMaterialSection() {
  if (!section("The game's own materials")) {
    return;
  }
  note("For everything that no mod replaces.");
  valueRow("rtx.legacyMaterial.roughnessConstant", "Roughness", "%.2f", 0, 1, 0.01f);
  valueRow("rtx.legacyMaterial.metallicConstant", "Metal", "%.2f", 0, 1, 0.01f);
  valueRow("rtx.legacyMaterial.specularLevel", "Reflection", "%.2f", 0, 1, 0.01f);
  valueRow("rtx.legacyMaterial.fresnelGrazing", "Reflection at a flat angle", "%.2f", 0, 1, 0.01f);
  valueRow("rtx.legacyMaterial.opacityConstant", "Opacity", "%.2f", 0, 1, 0.01f);
  valueRow("rtx.opaqueMaterial.normalIntensity", "Strength of normal maps", "%.2f", 0, 5, 0.01f);
  toggleRow("rtx.legacyMaterial.useAlbedoTextureIfPresent", "Use the game's textures");
  toggleRow("rtx.legacyMaterial.ignoreAlphaChannel", "Ignore see-through parts");
  colorSection("rtx.legacyMaterial.albedoConstant", "Color");
  dim(!toggleRow("rtx.legacyMaterial.enableEmissive", "Everything glows"));
  valueRow("rtx.legacyMaterial.emissiveIntensity", "Strength of the glow", "%.2f", 0, 20, 0.01f);
  colorSection("rtx.legacyMaterial.emissiveColorConstant", "Color of the glow");
  undim();
  endSection();
}

void modelSection() {
  if (!section("Hands, weapons and players")) {
    return;
  }
  dim(!toggleRow("rtx.viewModel.enable", "Treat hands and weapons on their own"));
  note("They cast no shadow and show in no mirror. Mark them as View Model Texture if the game's way of drawing them is not recognized.");
  valueRow("rtx.viewModel.scale", "Size", "%.2f", 0.01f, 2, 0.01f);
  undim();
  toggleRow("rtx.playerModel.enableInPrimarySpace", "Show the player's own model");
  toggleRow("rtx.playerModel.enablePrimaryShadows", "The player's model casts shadows");
  note("For textures that are marked as Player Model Texture.");
  endSection();
}

void cullingSection() {
  if (!section("Anti-Culling")) {
    return;
  }
  dim(!toggleRow("rtx.antiCulling.object.enable", "Keep objects outside of the view"));
  note("A game stops drawing what its camera does not see. Such objects then cast no shadows, show in no mirror, and are missing with the free camera. This keeps them, which takes more memory.");
  valueRow("rtx.antiCulling.object.fovScale", "Size of the game's view", "%.2f", 0.1f, 2, 0.01f);
  note("Lower it when objects at the edge of the picture still disappear.");
  valueRow("rtx.antiCulling.object.numObjectsToKeep", "Most objects to keep", "%.0f", 100, 50000, 100);
  undim();
  endSection();
}

void eyeRows() {
  valueRow("rtx.eye.irisRadius", "Size of the iris", "%.3f", 0.01f, 0.5f, 0.001f);
  valueRow("rtx.eye.irisDepth", "Depth of the iris", "%.3f", 0, 0.3f, 0.001f);
  valueRow("rtx.eye.eyeWhitesAlbedoScale", "Brightness of the white", "%.2f", 0, 2, 0.01f);
  valueRow("rtx.eye.baseReflectivity", "Reflection", "%.3f", 0, 1, 0.001f);
}

void gameLightSection() {
  if (!section("Lights of the game")) {
    return;
  }
  if (!flag("mobile.gameLights")) {
    note("Needs \"Lights of the game\" under Stats, How this game draws.");
  }
  valueRow("rtx.lightConversionIntensityFactor", "Strength", "%.2f", 0, 10, 0.01f);
  toggleRow("rtx.ignoreGameDirectionalLights", "Ignore suns");
  toggleRow("rtx.ignoreGamePointLights", "Ignore lamps");
  endSection();
}

void lightViewSection() {
  if (!section("Show the lights")) {
    return;
  }
  dim(!toggleRow("rtx.lights.enableDebugMode", "Draw every light over the picture"));
  toggleRow("rtx.lights.debugShowSphereLights", "Spheres");
  toggleRow("rtx.lights.debugShowSpotLights", "Spot lights");
  toggleRow("rtx.lights.debugShowRectLights", "Rectangles");
  toggleRow("rtx.lights.debugShowDiskLights", "Disks");
  toggleRow("rtx.lights.debugShowCones", "Cones");
  toggleRow("rtx.lights.debugShowDistantAndDome", "Direction of distant lights");
  dim(!toggleRow("rtx.lights.debugShowRange", "How far they reach"));
  valueRow("rtx.lights.debugRangeThreshold", "Until this brightness", "%.3f", 0.001f, 1, 0.001f);
  undim();
  valueRow("rtx.lights.debugMaxLights", "Most lights", "%.0f", 1, 1024, 1);
  valueRow("rtx.lights.debugMaxDrawDistance", "Farthest, 0: all", "%.0f units", 0, 10000, 1);
  undim();
  endSection();
}

void pacingSection() {
  if (!section("Frame pacing")) {
    return;
  }
  valueRow("rtx.frameRateLimit", "Most frames per second, 0: no limit", "%.0f", 0, 144, 1);
  note("A steady lower rate feels smoother than one that changes, and keeps the phone cooler.");
  if (toggle("Frame generation", number("rtx.frameGenerationType") > 0)) {
    set("rtx.frameGenerationType", number("rtx.frameGenerationType") > 0 ? 0 : 2);
  }
  note("Shows one more frame between two frames of the game, made from both. Motion looks smoother, and touches show a little later. OpenGL ES games only.");
  choiceRow("rtx.reflexMode", "Low latency", { "Off", "On" });
  note("The game does not run ahead of the GPU, so touches show earlier. It can cost a few frames per second. OpenGL ES games only.");
  endSection();
}

void drawLights(ImDrawList* d, float W, float H) {
  int suns = 0;
  for (const rpm::LightLine& l : g_host->lights()) {
    static const ImU32 kinds[] = { IM_COL32(255, 214, 90, 230), IM_COL32(120, 220, 255, 230), IM_COL32(150, 255, 150, 230), IM_COL32(255, 150, 220, 230), IM_COL32(255, 255, 255, 230), IM_COL32(255, 255, 255, 110) };
    ImVec2 from = { l.x0 * W, l.y0 * H }, to = { l.x1 * W, l.y1 * H };
    if (l.kind == 4) {                                                  // in the lower left corner, one after the other
      const ImVec2 middle = { dp(48 + 76.0f * float(suns++)), H - dp(48) };
      const float reach = dp(28);
      from = middle - ImVec2(l.x1 * reach, l.y1 * reach);
      to = middle + ImVec2(l.x1 * reach, l.y1 * reach);
      d->AddCircleFilled(middle, dp(36), IM_COL32(19, 21, 26, 170));
      const ImVec2 side = { -l.y1 * dp(7), l.x1 * dp(7) }, back = to - ImVec2(l.x1 * dp(12), l.y1 * dp(12));
      d->AddTriangleFilled(to, back + side, back - side, IM_COL32(int(l.color[0] * 255), int(l.color[1] * 255), int(l.color[2] * 255), 255));
    }
    d->AddLine(from, to, IM_COL32(0, 0, 0, 120), dp(3));
    d->AddLine(from, to, kinds[std::min(l.kind, 5u)], dp(1.5f));
  }
}
