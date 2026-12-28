# What mobile has of the desktop's settings

Made by `tools/parity.py` from `RtxOptions.md` and the mobile runtime. Do not edit it by hand.

The desktop has 1853 settings. 641 of them act on mobile, with the same names. Many of the others belong to parts that only exist on Windows, on NVIDIA's GPUs or in Direct3D 9.

| Group | On mobile | Notes |
| :-- | :-- | :-- |
| `rtx.atmosphere` | 301 of 301 | The Numos sky, with its settings on the Sky page. |
| `rtx` | 82 of 413 |  |
| `rtx.particles` | 53 of 54 |  |
| `rtx.volumetrics` | 20 of 53 |  |
| `rtx.debugView` | 17 of 24 | 100 of the desktop's views, see DebugViews.md. The value of a pixel is not printed. |
| `rtx.freeCam` | 17 of 41 |  |
| `rtx.dust` | 16 of 17 |  |
| `rtx.dof` | 15 of 18 |  |
| `rtx.autoExposure` | 13 of 17 |  |
| `rtx.legacyMaterial` | 11 of 15 |  |
| `rtx.lights` | 11 of 15 |  |
| `rtx.postfx` | 11 of 28 |  |
| `rtx.underwater` | 8 of 8 |  |
| `rtx.opaqueMaterial` | 7 of 18 |  |
| `rtx.antiCulling` | 5 of 13 |  |
| `rtx.camera` | 5 of 7 |  |
| `rtx.glow` | 5 of 6 |  |
| `rtx.shader` | 5 of 9 |  |
| `rtx.sharc` | 5 of 17 | An own light cache with the same idea. Settings that have no meaning in it are left out. |
| `rtx.bloom` | 4 of 4 |  |
| `rtx.eye` | 4 of 9 | For textures that are marked as eyes. Direct3D's texture generation, by which the desktop finds them, does not exist in OpenGL ES. |
| `rtx.tonemap` | 4 of 12 |  |
| `rtx.translucentMaterial` | 4 of 10 |  |
| `rtx.hexTiling` | 3 of 6 |  |
| `rtx.pipelineCache` | 3 of 3 |  |
| `rtx.initializer` | 2 of 3 |  |
| `rtx.playerModel` | 2 of 9 |  |
| `rtx.terrainBaker` | 2 of 25 | Terrain is not baked. Tagged layers are painted onto what lies under them, with the baker's roughness and metal. |
| `rtx.viewDistance` | 2 of 6 |  |
| `rtx.viewModel` | 2 of 7 |  |
| `rtx.weather` | 2 of 9 | The presets of the Numos sky are there. Files with own presets are not. |
| `rtx.accel` | 0 of 9 | The wrapper builds its trees in its own way. |
| `rtx.alphaBake` | 0 of 11 | See rtx.opacityMicromap. |
| `rtx.d3d9v2` | 0 of 5 | For Direct3D. |
| `rtx.di` | 0 of 26 | Not there. Each surface asks one light of each kind, chosen at random. |
| `rtx.displacement` | 0 of 71 | Not there. Parallax occlusion needs height maps, and many reads of them for every ray. |
| `rtx.dlfg` | 0 of 3 | NVIDIA only. `rtx.frameGenerationType` switches on frames that the wrapper makes itself. |
| `rtx.dlss` | 0 of 1 | NVIDIA only. Remix Plus SR and Snapdragon GSR take its place, with the quality modes of `rtx.qualityDLSS`. |
| `rtx.fsr` | 0 of 2 | Not there, see DLSS. |
| `rtx.fsrfg` | 0 of 2 | See rtx.dlfg. |
| `rtx.graph` | 0 of 4 | Remix Logic is not there. |
| `rtx.hostCalibration` | 0 of 4 | For Direct3D. |
| `rtx.hostImport` | 0 of 12 | For Direct3D. |
| `rtx.io` | 0 of 4 | RTX IO is NVIDIA only. Mods load on a thread in the background. |
| `rtx.neeCache` | 0 of 24 | Not there. Glowing surfaces give light when a ray happens to meet them. |
| `rtx.neuralRadianceCache` | 0 of 37 | NVIDIA only. The light cache (`rtx.sharc.indirectFromCache`) takes its place. |
| `rtx.neuralUplift` | 0 of 13 | NVIDIA only. |
| `rtx.nsight` | 0 of 6 | NVIDIA only. |
| `rtx.ntsc` | 0 of 9 | Not there. |
| `rtx.opacityMicromap` | 0 of 46 | Phones have none. The solid parts of cutouts are made solid for the hardware instead. |
| `rtx.present` | 0 of 13 | For Windows. `rtx.frameRateLimit` and `rtx.reflexMode` have replacements. |
| `rtx.ptPerformance` | 0 of 28 | The load control of mobile takes its place: `mobile.autoResolution`. |
| `rtx.rayreconstruction` | 0 of 13 | NVIDIA only. The own noise filter takes its place: `mobile.denoisePasses` and `mobile.maxHistory`. |
| `rtx.restirGI` | 0 of 40 | Not there. The light cache and the noise filter do its work. |
| `rtx.shaderLights` | 0 of 13 | The wrapper has `mobile.gameLights` for that. |
| `rtx.sparseRendering` | 0 of 17 | Not there. |
| `rtx.subsurface` | 0 of 13 | Not there. |
| `rtx.texturemanager` | 0 of 9 | See rtx.vramBudget. |
| `rtx.vertexColorLights` | 0 of 9 | Not there. |
| `rtx.vramBudget` | 0 of 28 | The driver shares the memory with the game. Meshes and textures go after some time without use, and `mobile.replacementMemoryMB` limits mods. |
| `rtx.worldSpaceCapture` | 0 of 39 | For games with their own shaders on Direct3D. The wrapper reads the shaders of OpenGL ES and Vulkan games in its own way, see `mobile.matrix.*`. |
| `rtx.xess` | 0 of 5 | Intel only, see DLSS. |

No group of settings that is missing above acts on mobile: `rtx.accumulation`, `rtx.aliasing`, `rtx.apiRecord`, `rtx.automation`, `rtx.cameraSequence`, `rtx.capture`, `rtx.coreMaterial`, `rtx.debug`, `rtx.demodulate`, `rtx.denoiser`, `rtx.diagnostics`, `rtx.faultNotice`, `rtx.foliageRays`, `rtx.frameFeatures`, `rtx.geometry`, `rtx.gui`, `rtx.hashCollisionDetection`, `rtx.integrateIndirect`, `rtx.lightSampling`, `rtx.log`, `rtx.numos`, `rtx.photometer`, `rtx.pipeline`, `rtx.pointInstancer`, `rtx.preExposure`, `rtx.profile`, `rtx.profiler`, `rtx.raytracedRenderTarget`, `rtx.scene`, `rtx.screenshot`, `rtx.shaderEmission`, `rtx.shadowRays`, `rtx.shadowTerminator`, `rtx.sharpening`, `rtx.skyProvider`, `rtx.specularOcclusion`, `rtx.srgbDither`, `rtx.sweep`, `rtx.temporalAA`, `rtx.terrain`, `rtx.usd`, `rtx.worldOrigin`.

## Large parts that are not there yet

- Remix Logic (graphs in mods) and RemixFX (effect files).
- ReSTIR for direct and indirect light.
- Baking of terrain, displacement, subsurface scattering and thin films.
- Files with own weather presets, and gamepads and screenshots for the free camera.
- Frame generation and low latency in Vulkan games.

## The settings that act

- **rtx:** `cameraAnimationAmplitude`, `cameraAnimationMode`, `cameraShakePeriod`, `effectLightColor`, `effectLightIntensity`, `effectLightPlasmaBall`, `effectLightRadius`, `emissiveIntensity`, `enableDirectLighting`, `enableFallbackLightShaping`, `enableFallbackLightViewPrimaryAxis`, `enableRaytracing`, `enableReplacementAssets`, `enableReplacementLights`, `enableReplacementMaterials`, `enableReplacementMeshes`, `enableRussianRoulette`, `enableSecondaryBounces`, `fallbackLightAngle`, `fallbackLightConeAngle`, `fallbackLightConeSoftness`, `fallbackLightDirection`, `fallbackLightFocusExponent`, `fallbackLightMode`, `fallbackLightPositionOffset`, `fallbackLightPrimaryAxis`, `fallbackLightRadiance`, `fallbackLightRadius`, `fallbackLightType`, `fallbackLightVolumetricRadianceScale`, `fireflyFilteringLuminanceThreshold`, `frameGenerationType`, `frameRateLimit`, `freeCameraInvertY`, `freeCameraSpeed`, `freeCameraTurningSpeed`, `ignoreAllVertexColorBakedLighting`, `ignoreGameDirectionalLights`, `ignoreGamePointLights`, `lightConversionIntensityFactor`, `particleSoftnessFactor`, `pathMaxBounces`, `pathMinBounces`, `qualityDLSS`, `reflexMode`, `resolutionScale`, `russianRouletteMaxContinueProbability`, `sceneScale`, `shakeCamera`, `skyBrightness`, `skyMode`, `useWhiteMaterialMode`, `vertexColorStrength`, `zUp`, `animatedWaterTextures`, `beamTextures`, `decalTextures`, `dynamicDecalTextures`, `glowTextures`, `hairCardTextures`, `hexTilingTextures`, `hideInstanceTextures`, `ignoreAlphaOnTextures`, `ignoreBakedLightingTextures`, `ignoreLights`, `ignoreTextures`, `lightConverter`, `lightmapTextures`, `nonOffsetDecalTextures`, `opacityMicromapIgnoreTextures`, `particleEmitterTextures`, `particleTextures`, `playerModelBodyTextures`, `playerModelTextures`, `raytracedRenderTargetTextures`, `singleOffsetDecalTextures`, `skyBoxTextures`, `smoothNormalsTextures`, `terrainTextures`, `uiTextures`, `worldSpaceUiBackgroundTextures`, `worldSpaceUiTextures`
- **rtx.antiCulling:** `enableWithFreeCamera`, `object.enable`, `object.fovScale`, `object.numObjectsToKeep`, `antiCullingTextures`
- **rtx.atmosphere:** `aerialPerspective`, `aerialPerspectiveDebugView`, `aerialPerspectiveDepthRangeMeters`, `aerialPerspectiveDisagreementWeight`, `aerialPerspectiveEdgeAwareFilter`, `aerialPerspectiveEdgeHistoryMargin`, `aerialPerspectiveFarCarryVisibility`, `aerialPerspectiveFastReveal`, `aerialPerspectiveFroxelDepthSlices`, `aerialPerspectiveFroxelRangeMeters`, `aerialPerspectiveFroxelSizePixels`, `aerialPerspectiveFroxelUnitsPerMeter`, `aerialPerspectiveHashedTurnPhase`, `aerialPerspectiveHistoryFrames`, `aerialPerspectiveIntegrateScan`, `aerialPerspectiveLocalLightCutoff`, `aerialPerspectiveLocalLightFilterRadius`, `aerialPerspectiveLocalLightIntensity`, `aerialPerspectiveLocalLightMaxCount`, `aerialPerspectiveLocalLightShadowRangeMeters`, `aerialPerspectiveLocalLightShadows`, `aerialPerspectiveLocalLightTileMaxCount`, `aerialPerspectiveLocalLightUnitsPerMeter`, `aerialPerspectiveLocalLightWindow`, `aerialPerspectiveLocalLights`, `aerialPerspectiveLutDepthSlices`, `aerialPerspectiveLutResolution`, `aerialPerspectiveMieAnisotropyMax`, `aerialPerspectiveNearFadeEndMeters`, `aerialPerspectiveNearFadeStartMeters`, `aerialPerspectivePenumbraEveryFrame`, `aerialPerspectiveRevealHistoryFrames`, `aerialPerspectiveScale`, `aerialPerspectiveSceneShadow`, `aerialPerspectiveSceneShadowDebug`, `aerialPerspectiveSceneShadowRangeMeters`, `aerialPerspectiveSeparateVisibility`, `aerialPerspectiveSilhouetteFix`, `aerialPerspectiveSkipHiddenFroxels`, `aerialPerspectiveSkyEveryFrameWithoutSun`, `aerialPerspectiveSkyFilterRadius`, `aerialPerspectiveSkyHistoryFrames`, `aerialPerspectiveUpsampleDepthTolerance`, `aerialPerspectiveVisibilityPerSlice`, `aerialPerspectiveVisibilityUpdatePeriod`, `aerialPerspectiveWorldCompression`, `aerosolDensity`, `aerosolTint`, `airDensity`, `airTint`, `altitudeScale`, `atmosphereThickness`, `calendarYear`, `cameraWorldOverride`, `cloudAltitude`, `cloudAnchorCutKm`, `cloudBaseHeightMeters`, `cloudBodyBillowGain`, `cloudBodyBillowSizeKm`, `cloudBodyBillowStrength`, `cloudBoilSpeed`, `cloudCellSizeKm`, `cloudCirrusBaseHeightMeters`, `cloudCirrusCoverageMean`, `cloudCirrusEnable`, `cloudCirrusHaloStrength`, `cloudCirrusNoiseSeed`, `cloudCirrusOpticalDepth`, `cloudCirrusStreakDirection`, `cloudCirrusWindScale`, `cloudColor`, `cloudColumnBaseVariation`, `cloudColumnFeather`, `cloudColumnTopShape`, `cloudColumnTopVariation`, `cloudCoverageMean`, `cloudCoverageNoiseScale`, `cloudCoverageSpread`, `cloudCrossTileFillShortHistory`, `cloudCurlStrengthKm`, `cloudDensity`, `cloudDepthMeters`, `cloudDetailLodBias`, `cloudDetailLodMode`, `cloudDiffuseSunStrength`, `cloudDiskAureole`, `cloudDropletDiameter`, `cloudEmptyPixelSkip`, `cloudEnabled`, `cloudEvolutionSpeed`, `cloudFullRateInsideCloud`, `cloudGroundAlbedo`, `cloudHexTilingEnable`, `cloudHistoryDepthTolerance`, `cloudLayer2Albedo`, `cloudLayer2Altitude`, `cloudLayer2BaseHeightMeters`, `cloudLayer2CameraOffsetMeters`, `cloudLayer2Color`, `cloudLayer2CoverageMean`, `cloudLayer2DensityScale`, `cloudLayer2DepthMeters`, `cloudLayer2Enable`, `cloudLayer2FollowCamera`, `cloudLayer2NoiseSeed`, `cloudLayer2StepFloor`, `cloudLayer2StepMax`, `cloudLayer2Thickness`, `cloudLayer2TypeMean`, `cloudLayer2TypeSpread`, `cloudLightingLodByDistance`, `cloudLightingLodThreshold`, `cloudMarchEarlyExit`, `cloudMarchRate`, `cloudMarchRayBudgetMillions`, `cloudMultiScatterOctaves`, `cloudNoiseTileKm`, `cloudPerformancePreset`, `cloudPhaseG1`, `cloudProfilingLog`, `cloudProfilingMode`, `cloudQuarterMarch`, `cloudQuarterMarchSchedule`, `cloudRenderRTEnable`, `cloudScale`, `cloudSecondaryLutEnable`, `cloudSecondaryLutInterleaveMode`, `cloudShadowFactorStrength`, `cloudShadowMapBakeRowsPerFrame`, `cloudShadowMapEnable`, `cloudShadowMapMaxLagDegrees`, `cloudShadowMapRebakeDegrees`, `cloudShadowMapWindowKm`, `cloudShadowMarchStrength`, `cloudShadowStrength`, `cloudSixteenthMarch`, `cloudSkyAmbientCloudOcclusionStrength`, `cloudSpatialDenoise`, `cloudSunOctaveA`, `cloudSunOctaveB`, `cloudSunOctaveC`, `cloudSunOctaveCount`, `cloudTemporalHistoryWeight`, `cloudTemporalInCloudMinFrames`, `cloudTemporalSmoothLagGradient`, `cloudTemporalStableDepth`, `cloudTemporalStillSamples`, `cloudThickness`, `cloudTypeMean`, `cloudTypeNoiseScale`, `cloudTypeSpread`, `cloudUnitsPerMeter`, `cloudVerticalOffsetWorldUnits`, `cloudViewSamples`, `cloudViewSamplesMax`, `cloudViewStepKm`, `cloudVoxelGridRebakeGranularityKm`, `cloudVoxelShadowsEnable`, `cloudWeatherJumpResetFrames`, `cloudWindDirection`, `cloudWindSpeed`, `cloudWorldCompression`, `dayLengthMinutes`, `dayOfYear`, `debugDispatchCloudRender`, `debugDispatchCloudSkyTransmittance`, `debugDispatchSkyLuts`, `debugEnableSkyMissShading`, `directionalLightRadianceScale`, `flipUpAxis`, `fogAlbedo`, `fogAnisotropy`, `fogBaseHeightMeters`, `fogDropletSizeMicrons`, `fogHeightFalloffMeters`, `fogMultipleScattering`, `fogNearFadeMeters`, `fogTint`, `fogVisibilityMeters`, `groundAlbedo`, `groundLevelAuto`, `groundLevelWorldUnits`, `groundSmoothingMeters`, `hazeEyeHeightWorldUnits`, `hazeFogDiffusion`, `hazeFogOctaveAnisotropy`, `hazeFogOctaveExtinction`, `hazeFogOctaveScatter`, `hazeFogOctaves`, `hazeGlowTileMaxCount`, `hazeGlowWindowFroxels`, `hazeGroundFromCamera`, `hazeInteriorAmbient`, `hazeInteriorFogVisibilityMeters`, `hazeMode`, `hazeNearFadeMeters`, `hazeReferenceLights`, `hazeReferenceMaxBounces`, `hazeReferenceShadows`, `hazeReferenceSteps`, `hazeRollFeatureMeters`, `hazeRollFollowCloudWind`, `hazeRollPatchiness`, `hazeRollTurbulence`, `hazeRollWindDirection`, `hazeRollWindSpeed`, `hazeRollWispGaps`, `hazeTestEmission`, `hazeTestMedium`, `hazeTestVolume`, `hazeTestVolumeBlend`, `hazeTestVolumeOffset`, `hazeTestVolumeSize`, `hazeTestVolumeSoftness`, `hazeTestVolumeVisibilityMeters`, `hazeWorldScale`, `latitudeDegrees`, `lightningColor`, `lightningEnable`, `lightningFlashIntensity`, `lightningLuminousIntensity`, `lightningRangeKm`, `lightningSceneLight`, `lightningSceneLightIntensity`, `lightningStrikesPerMinute`, `mieAbsorption`, `mieAnisotropy`, `mieScattering`, `moon0.angularDiameter`, `moon0.angularRadius`, `moon0.color`, `moon0.elevation`, `moon0.enabled`, `moon0.phase`, `moon0.rotation`, `moon1.angularDiameter`, `moon1.angularRadius`, `moon1.color`, `moon1.elevation`, `moon1.enabled`, `moon1.phase`, `moon1.rotation`, `moon2.angularDiameter`, `moon2.angularRadius`, `moon2.color`, `moon2.elevation`, `moon2.enabled`, `moon2.phase`, `moon2.rotation`, `moon3.angularDiameter`, `moon3.angularRadius`, `moon3.color`, `moon3.elevation`, `moon3.enabled`, `moon3.phase`, `moon3.rotation`, `moonDiscGainStops`, `moonlightGainStops`, `multiScatterPhysicalStrength`, `multiScatterStrength`, `nightGainStops`, `nightSkyStars`, `northOffsetDegrees`, `nubis3AdaptiveStepKm`, `nubis3ErosionStrength`, `nubis3JitterAnimateKm`, `nvdfCoverageOffsetKm`, `nvdfNominalCoverage`, `nvdfProfileDepthKm`, `nvdfStepScale`, `ozoneAbsorption`, `ozoneDensity`, `ozoneLayerAltitude`, `ozoneLayerWidth`, `planetRadius`, `qualityLevel`, `radianceAutoScale`, `rayleighScattering`, `realMoonAngularDiameter`, `realMoonEnabled`, `seaLevelWorldKm`, `skyIndirectRadianceScale`, `skyLutCacheKeySplitEnable`, `skyViewAltitudeRebakeGranularityKm`, `skyViewRebakeGranularityDeg`, `starGainStops`, `starScintillation`, `sunElevation`, `sunGroundColor`, `sunIlluminance`, `sunIntensity`, `sunRotation`, `sunShadowSoftnessDeg`, `sunSize`, `sunsetSaturation`, `timeCycleEnable`, `timeOfDayHours`, `unitsPerMeter`, `useCameraWorldOverride`, `viewAltitudeKm`, `worldScale`
- **rtx.autoExposure:** `enabled`, `halo.centreWeight`, `halo.compensationDayEv`, `halo.compensationNightEv`, `halo.compensationNightStops`, `halo.maxEv`, `halo.minCoverage`, `halo.minEv`, `halo.skyLumHigh`, `halo.skyLumLow`, `halo.skyWeightMax`, `halo.speed`, `halo.target`
- **rtx.bloom:** `burnIntensity`, `enable`, `luminanceThreshold`, `steps`
- **rtx.camera:** `enableFreeCamera`, `freeCameraPitch`, `freeCameraPosition`, `freeCameraYaw`, `lockFreeCamera`
- **rtx.debugView:** `accumulation.blendMode`, `accumulation.enable`, `accumulation.numberOfFramesToAccumulate`, `accumulation.resetOnCameraTransformChange`, `composite.compositeViewIdx`, `debugViewIdx`, `displayType`, `enableGammaCorrection`, `enableInputQuantization`, `evMaxValue`, `evMinValue`, `inverseQuantizationStepSize`, `maxValue`, `minValue`, `overlayOnTopOfRenderOutput`, `overlayOpacity`, `pseudoColorMode`
- **rtx.dof:** `autoFocusDeadZone`, `autoFocusEnable`, `autoFocusFarTauScale`, `autoFocusOffset`, `autoFocusPointX`, `autoFocusPointY`, `autoFocusRegionRadius`, `autoFocusTau`, `bokehMinIntensity`, `dofEnable`, `excludeViewModel`, `fNumber`, `focalLength`, `focusDistance`, `maxBlurRadius`
- **rtx.dust:** `enable`, `gravityForce`, `maxParticleLife`, `maxParticleSize`, `maxSpawnDistance`, `maxSpeed`, `minParticleLife`, `minParticleSize`, `minSpawnDistance`, `numberOfParticles`, `opacity`, `rotationSpeed`, `timeScale`, `turbulenceAmplitude`, `turbulenceFrequency`, `useTurbulence`
- **rtx.eye:** `baseReflectivity`, `eyeWhitesAlbedoScale`, `irisDepth`, `irisRadius`
- **rtx.freeCam:** `blendBackSeconds`, `followGameCamera`, `glideSeconds`, `guideCenter`, `guideFrameShape`, `guideSafeArea`, `guideThirds`, `hideViewModel`, `keepHorizonLevel`, `mouseSensitivity`, `moveForwardLevel`, `movementSmoothing`, `secondsBetweenKeys`, `showPathInWorld`, `turnSmoothing`, `worldUp`, `folder`
- **rtx.glow:** `exponent`, `intensity`, `softness`, `threshold`, `warmth`
- **rtx.hexTiling:** `blendSharpness`, `cellSize`, `enable`
- **rtx.initializer:** `asyncShaderFinalizing`, `asyncShaderPrewarming`
- **rtx.legacyMaterial:** `albedoConstant`, `emissiveColorConstant`, `emissiveIntensity`, `enableEmissive`, `fresnelGrazing`, `ignoreAlphaChannel`, `metallicConstant`, `opacityConstant`, `roughnessConstant`, `specularLevel`, `useAlbedoTextureIfPresent`
- **rtx.lights:** `debugMaxDrawDistance`, `debugMaxLights`, `debugRangeThreshold`, `debugShowCones`, `debugShowDiskLights`, `debugShowDistantAndDome`, `debugShowRange`, `debugShowRectLights`, `debugShowSphereLights`, `debugShowSpotLights`, `enableDebugMode`
- **rtx.opaqueMaterial:** `albedoBias`, `albedoScale`, `metallicBias`, `metallicScale`, `normalIntensity`, `roughnessBias`, `roughnessScale`
- **rtx.particles:** `discontinuityFactor`, `discontinuityFloor`, `enable`, `enableDiscontinuityGuard`, `enableSpawning`, `globalPreset.alignParticlesToVelocity`, `globalPreset.attractorForce`, `globalPreset.attractorPosition`, `globalPreset.attractorRadius`, `globalPreset.billboardType`, `globalPreset.collisionMode`, `globalPreset.collisionRestitution`, `globalPreset.collisionThickness`, `globalPreset.dragCoefficient`, `globalPreset.enableCollisionDetection`, `globalPreset.enableMotionTrail`, `globalPreset.gravityForce`, `globalPreset.initialRotationDeviationDegrees`, `globalPreset.initialVelocityConeAngleDegrees`, `globalPreset.initialVelocityFromMotion`, `globalPreset.initialVelocityFromNormal`, `globalPreset.maxParticleLife`, `globalPreset.maxSpawnColor`, `globalPreset.maxSpawnRotationSpeed`, `globalPreset.maxSpawnSize`, `globalPreset.maxSpawnVelocity`, `globalPreset.maxSpeed`, `globalPreset.maxTargetColor`, `globalPreset.maxTargetRotationSpeed`, `globalPreset.maxTargetSize`, `globalPreset.maxTargetVelocity`, `globalPreset.minParticleLife`, `globalPreset.minSpawnColor`, `globalPreset.minSpawnRotationSpeed`, `globalPreset.minSpawnSize`, `globalPreset.minTargetColor`, `globalPreset.minTargetRotationSpeed`, `globalPreset.minTargetSize`, `globalPreset.motionTrailMultiplier`, `globalPreset.numberOfParticlesPerMaterial`, `globalPreset.randomFlipAxis`, `globalPreset.restrictVelocityX`, `globalPreset.restrictVelocityY`, `globalPreset.restrictVelocityZ`, `globalPreset.spawnBurstDuration`, `globalPreset.spawnRatePerSecond`, `globalPreset.spriteSheetMode`, `globalPreset.turbulenceForce`, `globalPreset.turbulenceFrequency`, `globalPreset.useSpawnTexcoords`, `globalPreset.useTurbulence`, `minScreenSize`, `timeScale`
- **rtx.pipelineCache:** `keepAcrossBuilds`, `maxSizeMB`, `persist`
- **rtx.playerModel:** `enableInPrimarySpace`, `enablePrimaryShadows`
- **rtx.postfx:** `chromaticAberrationAmount`, `chromaticCenterAttenuationAmount`, `enable`, `enableChromaticAberration`, `enableMotionBlur`, `enableVignette`, `exposureFraction`, `vignetteIntensity`, `vignetteRadius`, `vignetteSoftness`, `motionBlurMaskOutTextures`
- **rtx.shader:** `asyncCompilationThrottleMilliseconds`, `blockUntilPrewarmed`, `enableAsyncCompilation`, `enableAsyncCompilationUI`, `prewarmAllVariants`
- **rtx.sharc:** `accumulationFrames`, `gridScale`, `indirectFromCache`, `minSampleCount`, `staleFrames`
- **rtx.terrainBaker:** `material.properties.metallicConstant`, `material.properties.roughnessConstant`
- **rtx.tonemap:** `exposureBias`, `gradeBlendSeconds`, `gradePreset`, `gradePresetDirectory`
- **rtx.translucentMaterial:** `animatedWaterEnable`, `animatedWaterPrimaryNormalMotion`, `animatedWaterSecondaryNormalScale`, `normalIntensity`
- **rtx.underwater:** `causticScale`, `causticSpeed`, `causticStrength`, `enable`, `murkAbsorption`, `sunScale`, `surfaceHeight`, `unitsPerMeter`
- **rtx.viewDistance:** `distanceMode`, `distanceThreshold`
- **rtx.viewModel:** `enable`, `scale`
- **rtx.volumetrics:** `anisotropy`, `atmosphereHeightMeters`, `atmosphereInverted`, `enable`, `enableAtmosphere`, `enableHeterogeneousFog`, `fogSunVisibilityGain`, `froxelDepthSliceDistributionExponent`, `froxelMaxDistanceMeters`, `maxAccumulationFrames`, `noiseFieldDensityExponent`, `noiseFieldDensityScale`, `noiseFieldGain`, `noiseFieldInitialFrequencyPerMeter`, `noiseFieldLacunarity`, `noiseFieldOctaves`, `noiseFieldTimeScale`, `singleScatteringAlbedo`, `transmittanceColor`, `transmittanceMeasurementDistanceMeters`
- **rtx.weather:** `transitionSeconds`, `preset`
