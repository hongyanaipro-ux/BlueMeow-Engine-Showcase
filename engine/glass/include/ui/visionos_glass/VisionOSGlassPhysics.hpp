#pragma once

#include "ui/visionos_glass/VisionOSGlassTypes.hpp"

#include <array>
#include <vector>

namespace bluemeow::engine::glass {

inline constexpr float kPi = 3.14159265358979323846f;
inline constexpr float kGazeSpotlightRadiusPx = 120.0f;
inline constexpr float kGazeSpotlightPeakI0 = 0.35f;
inline constexpr float kGazeDecayDurationSec = 0.180f;
inline constexpr float kPoissonRatioNu = 0.35f;
inline constexpr float kMaxCompressionKz = 0.15f;
inline constexpr float kPinchNormalSteepening = 1.28f;
inline constexpr float kTorsionalStiffnessKTilt = 850.0f;
inline constexpr float kOverDragMaxCapPx = 28.0f;
inline constexpr float kSpringNaturalFreqHz = 3.2f;
inline constexpr float kSpringDampingRatio = 0.68f;
inline constexpr float kHoverExitSpringK = 320.0f;
inline constexpr float kHoverExitSpringC = 32.0f;

// Optical Reference Math (SPECIFICATION.md §2)
float ComputeAbbeNumber(float nd, float nF, float nC) noexcept;
void  ComputeCauchyCoefficients(float nC, float lambdaC_um, float nF, float lambdaF_um, float& outA, float& outB) noexcept;
float ComputeCauchyIOR(float A, float B, float lambda_um) noexcept;
void  ComputeCauchyDispersionRGB(float baseIOR, float dispersionStrength, float& outR, float& outG, float& outB) noexcept;
float ComputeSchlickF0(float ior) noexcept;
float ComputeCriticalAngleDeg(float ior) noexcept;
float ComputeFresnelExact(float cosThetaI, float n1, float n2) noexcept;
float ComputeFresnelSchlick(float cosThetaI, float F0) noexcept;
float ComputeFresnelSchlickRoughness(float cosTheta, float F0, float roughness) noexcept;
float ComputeDistributionGGX(float NdotH, float roughness) noexcept;
float ComputeGeometrySmithHeightCorrelated(float NdotV, float NdotL, float roughness) noexcept;
float ComputeTIRIntensity(float incidentAngleRad, float criticalAngleRad) noexcept;
Vec3  ComputeBeerLambertTransmittance(const Vec4& tintColor, float slabThicknessPx, float normalZ) noexcept;

// Geometry & Dual-Kawase Reference Math (SPECIFICATION.md §2.5, §3.1)
float EvaluateSuperellipseSDF(Vec2 p, Vec2 halfSize, float radius, float exponent) noexcept;
Vec2  ComputeSuperellipseGradient(Vec2 p, Vec2 halfSize, float radius, float exponent) noexcept;
Vec3  ComputeBevelNormal(Vec2 localPos, Vec2 halfSize, float radius, float exponent, float bevelWidthPx,
                         float bevelSign = 1.0f, float normalSteepening = 1.0f) noexcept;
std::array<float, 9> GetKawaseUpsampleKernelWeights() noexcept;

// Interaction Physics Equations (SPECIFICATION.md §4)
float EvaluateGazeSpotlight(float distancePx, float radiusPx = kGazeSpotlightRadiusPx, float peakI0 = kGazeSpotlightPeakI0) noexcept;
Vec3  ComputeEffectiveGazeLightDir(Vec3 ambientLightDir, Vec2 fragPosPx, Vec2 gazePosPx, float radiusPx = kGazeSpotlightRadiusPx) noexcept;
float EvaluatePoissonTransverseStrain(float kz, float nu = kPoissonRatioNu) noexcept;
float EvaluatePoissonVolumeScale(float kz) noexcept;
Vec2  EvaluateAsymmetricFlex(Vec2 p, Vec2 pTouch, float radiusR) noexcept;
Vec2  EvaluateTorqueTilt(Vec2 force, Vec2 rTouch, float kTilt = kTorsionalStiffnessKTilt) noexcept;
float EvaluateRubberBandOverDrag(float x, float xMax, float dMax = kOverDragMaxCapPx) noexcept;
Vec2  EvaluateRubberBandOverDrag2D(Vec2 pos, float maxRadius, float dMax = kOverDragMaxCapPx) noexcept;

void  EvaluateDampedHarmonicSpring(float x0, float v0, float tSec, float& outX, float& outV,
                                   float f0Hz = kSpringNaturalFreqHz, float zeta = kSpringDampingRatio) noexcept;
void  EvaluateHoverExitSpringStep(float& zPosMm, float& zVelMmPerSec, float targetZMm, float dtSec) noexcept;

// Presets & Scene Hierarchy (SPECIFICATION.md §5.1, §6)
const MaterialPreset& GetMaterialPreset(MaterialPresetId id) noexcept;
const std::array<MaterialPreset, static_cast<size_t>(MaterialPresetId::Count)>& GetAllMaterialPresets() noexcept;
float ComputeConcentricInnerRadius(float outerRadiusPx, float paddingPx) noexcept;
std::vector<SpatialPanelDescriptor> BuildVisionOSSpatialHierarchy(float canvasWidth = 1280.0f, float canvasHeight = 800.0f);

const char* InteractionStateToString(InteractionState state) noexcept;

// 6-State Deterministic Interaction FSM + Continuous Physics Driver
class LiquidGlassFSM {
public:
    explicit LiquidGlassFSM(MaterialPresetId preset = MaterialPresetId::StandardButtonGlass,
                            float maxDragRadiusPx = 48.0f);

    void SetPreset(MaterialPresetId preset) noexcept;
    void SetMaxDragRadius(float maxRadiusPx) noexcept { max_drag_radius_px_ = maxRadiusPx; }
    void SetPointerOver(bool over) noexcept { pointer_over_ = over; }

    void DispatchEvent(const PointerEvent& ev);
    void Tick(float dtSec);
    void Reset() noexcept;

    InteractionState GetState() const noexcept { return state_; }
    MaterialPresetId GetPresetId() const noexcept { return preset_id_; }
    bool IsPointerOver() const noexcept { return pointer_over_; }

    // Current physical & optical outputs
    Vec2  GetDragOffsetPx() const noexcept { return current_drag_offset_px_; }
    Vec2  GetDragVelocityPx() const noexcept { return spring_velocity_px_; }
    float GetZOffsetMm() const noexcept { return z_offset_mm_; }
    float GetCompressionKz() const noexcept { return compression_kz_; }
    float GetExpansionScale() const noexcept { return expansion_scale_; }
    float GetNormalSteepening() const noexcept { return normal_steepening_; }
    float GetGazeIntensity() const noexcept { return gaze_spotlight_i0_; }
    Vec2  GetGazeLocalPx() const noexcept { return gaze_local_px_; }
    Vec2  GetPinchLocalPx() const noexcept { return pinch_local_px_; }
    Vec2  GetTiltPitchYawRad() const noexcept { return tilt_pitch_yaw_rad_; }
    float GetEffectiveFrostedLOD() const noexcept { return effective_frosted_lod_; }
    float GetEffectiveDispersion() const noexcept { return effective_dispersion_; }
    float GetEffectiveLightMultiplier() const noexcept { return effective_light_mult_; }
    float GetEffectiveRimAlpha() const noexcept { return effective_rim_alpha_; }
    float GetAlphaMultiplier() const noexcept { return alpha_multiplier_; }
    float GetRimFlashTimerSec() const noexcept { return rim_flash_timer_sec_; }

    // Build GPU UBOs for a specific panel & screen resolution
    void BuildUniformBlocks(const SpatialPanelDescriptor& panel,
                            Vec2 screenResolution,
                            OpticalBlockUBO& outOptical,
                            LightingBlockUBO& outLighting,
                            PanelParamsUBO& outParams,
                            PanelVertexPushConstants& outVertexPush) const noexcept;

private:
    void TransitionTo(InteractionState next) noexcept;
    void RefreshImmediateTargets() noexcept;

    MaterialPresetId preset_id_{MaterialPresetId::StandardButtonGlass};
    InteractionState state_{InteractionState::Idle};
    bool             pointer_over_{false};
    float            max_drag_radius_px_{48.0f};

    // Gaze & spotlight state
    Vec2  gaze_local_px_{0.0f, 0.0f};
    float gaze_spotlight_i0_{0.0f};
    float gaze_decay_timer_sec_{0.0f};
    float gaze_decay_start_i0_{0.0f};

    // Pinch & flex state
    Vec2  pinch_local_px_{0.0f, 0.0f};
    Vec2  raw_drag_px_{0.0f, 0.0f};
    Vec2  current_drag_offset_px_{0.0f, 0.0f};
    Vec2  tilt_pitch_yaw_rad_{0.0f, 0.0f};
    float compression_kz_{0.0f};
    float expansion_scale_{1.0f};
    float normal_steepening_{1.0f};

    // Damped release harmonic spring state (analytic trajectory from release snapshot)
    Vec2  release_start_offset_px_{0.0f, 0.0f};
    Vec2  release_start_velocity_px_{0.0f, 0.0f};
    Vec2  spring_velocity_px_{0.0f, 0.0f};
    Vec2  last_drag_sample_px_{0.0f, 0.0f};
    float release_elapsed_sec_{0.0f};

    // Z elevation & hover-exit spring
    float z_offset_mm_{0.0f};
    float z_velocity_mm_s_{0.0f};
    float target_z_mm_{0.0f};

    // Optical overrides driven by FSM
    float effective_frosted_lod_{1.85f};
    float effective_dispersion_{0.25f};
    float effective_light_mult_{1.0f};
    float effective_rim_alpha_{0.75f};
    float alpha_multiplier_{1.0f};
    float rim_flash_timer_sec_{0.0f};
};

} // namespace bluemeow::engine::glass
