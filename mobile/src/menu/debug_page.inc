// The debug views, with the desktop's names and numbers, and how their values become colors.

struct DebugView { int number; const char* name; float high = 1; int pseudo = 0; bool gamma = false; };
struct DebugGroup { const char* name; std::vector<DebugView> views; };

const std::vector<DebugGroup>& debugGroups() {
  static const std::vector<DebugGroup> groups = {
    { "Geometry", { { 1, "Primitive Index", 1000, 2 }, { 276, "Primitive Index Hash" }, { 277, "Geometry Hash" }, { 10, "Custom Index" }, { 2, "Barycentric Coordinates" }, { 3, "Is Front Hit" }, { 4, "Is Static" },
      { 11, "Position", 200 }, { 14, "Triangle Normal" }, { 24, "Interpolated Vertex Normal" }, { 15, "Geometry Normal" }, { 272, "Geometry Tangent" }, { 273, "Geometry Bitangent" }, { 16, "Shading Normal" },
      { 17, "Virtual Shading Normal" }, { 39, "Surface Area", 100, 2 }, { 36, "Virtual Hit Distance", 1000, 2 }, { 271, "Primary Depth", 1000, 2 }, { 21, "Screen-Space Motion Vector" }, { 13, "Virtual Motion Vector" }, { 220, "View Model: Final Output" } } },
    { "Textures and vertex data", { { 12, "Texture Coordinates" }, { 55, "Texture Coordinates Gradient X" }, { 56, "Texture Coordinates Gradient Y" }, { 18, "Vertex Color" }, { 19, "Vertex Alpha" },
      { 33, "Raw Albedo + Texture Resolution Checkers" }, { 34, "Normal + Texture Resolution Checkers" }, { 35, "Roughness + Texture Resolution Checkers" }, { 600, "Terrain: Is Terrain" }, { 820, "Raytraced Render Target" } } },
    { "Materials", { { 22, "Material Type" }, { 23, "Diffuse Albedo", 1, 0, true }, { 32, "Diffuse Raw Albedo", 1, 0, true }, { 921, "Primary Albedo Guide", 1, 0, true }, { 89, "Primary Perceptual Roughness" }, { 25, "Isotropic Roughness" },
      { 94, "Base Reflectivity" }, { 95, "Base Reflectivity, Adjusted" }, { 90, "Primary Specular Albedo" }, { 29, "Opacity" }, { 5, "Is Opaque" }, { 7, "Is Emissive Blend" }, { 180, "Is Emissive" }, { 181, "Is Particle" },
      { 30, "Emissive Radiance", 1, 0, true }, { 38, "Emissive Triangle Intensity", 1, 2 }, { 40, "Emissive Particle", 1, 0, true }, { 52, "Eye Regions" } } },
    { "Light before the noise filter", { { 157, "Primary Radiance", 1, 0, true }, { 155, "Primary Direct Radiance", 1, 0, true }, { 156, "Primary Indirect Radiance", 1, 0, true }, { 100, "Primary Direct Diffuse", 1, 0, true }, { 101, "Primary Direct Specular", 1, 0, true },
      { 102, "Primary Direct Diffuse, Demodulated", 1, 0, true }, { 103, "Primary Direct Specular, Demodulated", 1, 0, true }, { 104, "Primary Direct Diffuse Hit Distance", 1000, 2 }, { 105, "Primary Direct Specular Hit Distance", 1000, 2 },
      { 106, "Primary Indirect Diffuse", 1, 0, true }, { 107, "Primary Indirect Specular", 1, 0, true }, { 108, "Primary Indirect Diffuse, Demodulated", 1, 0, true }, { 109, "Primary Indirect Specular, Demodulated", 1, 0, true },
      { 110, "Primary Indirect Diffuse Hit Distance", 1000, 2 }, { 111, "Primary Indirect Specular Hit Distance", 1000, 2 } } },
    { "Results", { { 120, "Primary Light, Denoised", 1, 0, true }, { 202, "Composite Output", 1, 0, true }, { 200, "Final Output (Pre Tonemap)", 1, 0, true }, { 201, "Final Output" }, { 260, "NaN and Inf" } } },
    { "Rays", { { 8, "View Direction" }, { 9, "Cone Radius", 1, 2 }, { 60, "Primary Ray Interactions", 16, 2 }, { 64, "Primary Unordered Ray Interactions", 16, 2 }, { 66, "Primary Ray Interactions (+Unordered)", 16, 2 }, { 61, "Secondary Ray Interactions", 16, 2 },
      { 63, "Secondary Ray Bounces", 4, 2 }, { 26, "Indirect First Hit Perceptual Roughness" }, { 525, "Secondary Perceptual Roughness" }, { 92, "Secondary Albedo", 1, 0, true }, { 96, "Secondary Base Reflectivity, Adjusted" },
      { 300, "First Sampled Lobe Is Specular" }, { 521, "Indirect First Ray Throughput" }, { 522, "Indirect First Sampled Lobe Pdf" } } },
    { "See-through layers", { { 163, "Alpha Blend Color", 1, 0, true }, { 164, "Alpha Blend Normal" }, { 165, "Alpha Blend Geometry Hash" }, { 166, "Alpha Blend Background Transparency" } } },
    { "Light in the air", { { 48, "Volume Radiance Depth Layers", 1, 0, true }, { 49, "Surface Volume Radiance", 1, 0, true }, { 51, "Volume Transmittance" } } },
    { "Light cache", { { 580, "Query Outcome (green hit, red miss, gray too few samples)" }, { 582, "Cached Radiance", 1, 0, true }, { 584, "Grid Cells" }, { 585, "Samples of a Cell", 1, 2 } } },
    { "Noise and patterns", { { 41, "White Noise" }, { 42, "Blue Noise" }, { 43, "Value Noise" }, { 44, "Fractal Value Noise" }, { 47, "Pixel Checkerboard" }, { 270, "Scrolling Line" } } },
  };
  return groups;
}

void debugSection() {
  const int now = int(number("rtx.debugView.debugViewIdx")), group = int(number("rtx.debugView.composite.compositeViewIdx"));
  const char* name = nullptr;
  for (const DebugGroup& g : debugGroups()) {
    for (const DebugView& v : g.views) {
      name = v.number == now ? v.name : name;
    }
  }
  if (!section(("Debug view" + (name ? ": " + std::string(name) : group ? std::string(": several") : std::string())).c_str(), nullptr, "debug view")) {
    return;
  }
  note("Shows one part of the picture in the traced resolution.");
  if ((now || group) && button("Off", rowWidth(), true)) {
    set("rtx.debugView.debugViewIdx", 0);
    set("rtx.debugView.composite.compositeViewIdx", 0);
  }
  choiceRow("rtx.debugView.composite.compositeViewIdx", "Several at once", { "Off", "Final Render + Material Properties", "Texture Resolution Checkers" });
  for (const DebugGroup& g : debugGroups()) {
    if (!section(g.name)) {
      continue;
    }
    for (const DebugView& v : g.views) {
      ImGui::PushID(v.number);
      if (button(v.name, rowWidth(), v.number == now)) {
        set("rtx.debugView.composite.compositeViewIdx", 0);
        set("rtx.debugView.debugViewIdx", v.number == now ? 0 : v.number);
        // A range that shows something in most games. The desktop leaves it as it was.
        set("rtx.debugView.minValue", 0.0f);
        set("rtx.debugView.maxValue", v.high);
        set("rtx.debugView.pseudoColorMode", v.pseudo);
        set("rtx.debugView.enableGammaCorrection", v.gamma);
      }
      ImGui::PopID();
      gap(4);
    }
    endSection();
  }
  if (section("Display")) {
    choiceRow("rtx.debugView.displayType", "Display Type", { "Standard", "BGR Exclusive Color", "EV100", "HDR Waveform" });
    const int type = int(number("rtx.debugView.displayType"));
    if (type == 2) {
      valueRow("rtx.debugView.evMinValue", "Min EV100 Value", "%.0f", -20, 20, 1);
      valueRow("rtx.debugView.evMaxValue", "Max EV100 Value", "%.0f", -20, 20, 1);
    } else if (type != 3) {
      valueRow("rtx.debugView.minValue", "Minimum Value", "%.3f", -1000, 1000, 0.001f);
      valueRow("rtx.debugView.maxValue", "Maximum Value", "%.3f", 0.001f, 100000, 0.001f);
    }
    if (type == 0) {
      choiceRow("rtx.debugView.pseudoColorMode", "Pseudo Color Mode", { "Disabled", "Luminance", "Red", "Green", "Blue", "Alpha" });
      toggleRow("rtx.debugView.enableGammaCorrection", "Gamma Correction");
    }
    dim(!toggleRow("rtx.debugView.enableInputQuantization", "Input Quantization"));
    valueRow("rtx.debugView.inverseQuantizationStepSize", "Steps per 1.0", "%.0f", 1, 1024, 1);
    undim();
    dim(!toggleRow("rtx.debugView.overlayOnTopOfRenderOutput", "Overlay on top of the picture"));
    valueRow("rtx.debugView.overlayOpacity", "Overlay Opacity", "%.2f", 0, 1, 0.01f);
    undim();
    endSection();
  }
  if (section("Accumulation")) {
    dim(!toggleRow("rtx.debugView.accumulation.enable", "Accumulate values"));
    choiceRow("rtx.debugView.accumulation.blendMode", "Blend Mode", { "Average", "Min", "Max" });
    valueRow("rtx.debugView.accumulation.numberOfFramesToAccumulate", "Number of Frames", "%.0f", 2, 4096, 1);
    toggleRow("rtx.debugView.accumulation.resetOnCameraTransformChange", "Start again when the camera moves");
    undim();
    endSection();
  }
  endSection();
}
