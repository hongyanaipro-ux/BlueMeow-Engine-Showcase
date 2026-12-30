#include "ui/visionos_glass/VisionOSGlassPhysics.hpp"

#include <algorithm>
#include <cmath>

namespace bluemeow::engine::glass {

namespace {

float Length2(Vec2 v) noexcept {
    return std::sqrt(v.x * v.x + v.y * v.y);
}

float Dot2(Vec2 a, Vec2 b) noexcept {
    return a.x * b.x + a.y * b.y;
}

Vec3 Normalize3(Vec3 v) noexcept {
    const float len = std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
    if (len < 1e-6f) {
        return {0.0f, 0.0f, 1.0f};
    }
    const float inv = 1.0f / len;
    return {v.x * inv, v.y * inv, v.z * inv};
}

[[maybe_unused]] float Smoothstep(float edge0, float edge1, float x) noexcept {
    const float t = std::clamp((x - edge0) / std::max(edge1 - edge0, 1e-6f), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

} // namespace

float ComputeAbbeNumber(float nd, float nF, float nC) noexcept {
    const float denom = std::max(std::abs(nF - nC), 1e-6f);
    return (nd - 1.0f) / denom;
}

void ComputeCauchyCoefficients(float nC, float lambdaC_um, float nF, float lambdaF_um, float& outA, float& outB) noexcept {
    const float lambdaC = std::max(lambdaC_um, 0.1f);
    const float lambdaF = std::max(lambdaF_um, 0.1f);
    const float invF2 = 1.0f / (lambdaF * lambdaF);
    const float invC2 = 1.0f / (lambdaC * lambdaC);
    outB = (nF - nC) / std::max(invF2 - invC2, 1e-6f);
    outA = nC - outB * invC2;
}

float ComputeCauchyIOR(float A, float B, float lambda_um) noexcept {
    const float lam = std::max(lambda_um, 0.1f);
    return A + B / (lam * lam);
}

void ComputeCauchyDispersionRGB(float baseIOR, float dispersionStrength, float& outR, float& outG, float& outB) noexcept {
    outR = std::max(baseIOR - dispersionStrength * 0.40f, 1.0f);
    outG = std::max(baseIOR, 1.0f);
    outB = std::max(baseIOR + dispersionStrength * 0.65f, 1.0f);
}

float ComputeSchlickF0(float ior) noexcept {
    const float num = ior - 1.0f;
    const float den = ior + 1.0f;
    if (std::abs(den) < 1e-6f) return 0.0f;
    const float ratio = num / den;
    return ratio * ratio;
}

float ComputeCriticalAngleDeg(float ior) noexcept {
    const float sinTheta = std::clamp(1.0f / std::max(ior, 1.0f), 0.0f, 1.0f);
    return std::asin(sinTheta) * (180.0f / kPi);
}

float ComputeFresnelExact(float cosThetaI, float n1, float n2) noexcept {
    const float cosI = std::clamp(cosThetaI, 0.0f, 1.0f);
    const float sinI2 = std::max(0.0f, 1.0f - cosI * cosI);
    const float ratio = n1 / std::max(n2, 1e-5f);
    const float sinT2 = ratio * ratio * sinI2;
    if (sinT2 >= 1.0f) {
        return 1.0f;
    }
    const float cosT = std::sqrt(std::max(0.0f, 1.0f - sinT2));
    const float rsDen = std::max(n1 * cosI + n2 * cosT, 1e-6f);
    const float rs = (n1 * cosI - n2 * cosT) / rsDen;
    const float rpDen = std::max(n2 * cosI + n1 * cosT, 1e-6f);
    const float rp = (n2 * cosI - n1 * cosT) / rpDen;
    return 0.5f * (rs * rs + rp * rp);
}

float ComputeFresnelSchlick(float cosThetaI, float F0) noexcept {
    const float cosClamped = std::clamp(cosThetaI, 0.0f, 1.0f);
    return F0 + (1.0f - F0) * std::pow(1.0f - cosClamped, 5.0f);
}

float ComputeFresnelSchlickRoughness(float cosTheta, float F0, float roughness) noexcept {
    const float cosClamped = std::clamp(cosTheta, 0.0f, 1.0f);
    const float maxF = std::max(1.0f - roughness, F0);
    return F0 + (maxF - F0) * std::pow(1.0f - cosClamped, 5.0f);
}

float ComputeDistributionGGX(float NdotH, float roughness) noexcept {
    const float a = roughness * roughness;
    const float a2 = a * a;
    const float nh = std::max(NdotH, 0.0f);
    const float denom = (nh * nh * (a2 - 1.0f) + 1.0f);
    return a2 / std::max(kPi * denom * denom, 1e-6f);
}

float ComputeGeometrySmithHeightCorrelated(float NdotV, float NdotL, float roughness) noexcept {
    const float a = roughness * roughness;
    const float a2 = a * a;
    const float nv = std::max(NdotV, 0.0f);
    const float nl = std::max(NdotL, 0.0f);
    const float ggxV = nl * std::sqrt(nv * nv * (1.0f - a2) + a2);
    const float ggxL = nv * std::sqrt(nl * nl * (1.0f - a2) + a2);
    return 0.5f / std::max(ggxV + ggxL, 1e-5f);
}

float ComputeTIRIntensity(float incidentAngleRad, float criticalAngleRad) noexcept {
    if (incidentAngleRad >= criticalAngleRad) {
        return 1.0f;
    }
    const float num = std::sin(incidentAngleRad - criticalAngleRad);
    const float den = std::max(std::cos(criticalAngleRad), 1e-4f);
    const float ratio = std::clamp(num / den, -1.0f, 1.0f);
    const float p2 = ratio * ratio;
    return p2 * p2;
}

Vec3 ComputeBeerLambertTransmittance(const Vec4& tintColor, float slabThicknessPx, float normalZ) noexcept {
    const float rayPathLength = std::max(slabThicknessPx, 1.0f) / std::max(normalZ, 0.2f);
    const float invThick = tintColor.w / std::max(slabThicknessPx, 1.0f);
    const float extR = -std::log(std::max(tintColor.x, 0.01f)) * invThick;
    const float extG = -std::log(std::max(tintColor.y, 0.01f)) * invThick;
    const float extB = -std::log(std::max(tintColor.z, 0.01f)) * invThick;
    return {
        std::exp(-extR * rayPathLength),
        std::exp(-extG * rayPathLength),
        std::exp(-extB * rayPathLength)
    };
}

float EvaluateSuperellipseSDF(Vec2 p, Vec2 halfSize, float radius, float exponent) noexcept {
    const float rad = std::clamp(radius, 0.0f, std::min(halfSize.x, halfSize.y));
    const float innerX = std::max(halfSize.x - rad, 0.0f);
    const float innerY = std::max(halfSize.y - rad, 0.0f);
    const float qx = std::abs(p.x) - innerX;
    const float qy = std::abs(p.y) - innerY;
    if (qx > 0.0f && qy > 0.0f && rad > 1e-4f) {
        const float nx = qx / rad;
        const float ny = qy / rad;
        const float expN = std::max(exponent, 1.0f);
        const float pNorm = std::pow(std::pow(nx, expN) + std::pow(ny, expN), 1.0f / expN);
        return (pNorm - 1.0f) * rad;
    }
    return std::max(qx, qy) - rad;
}

Vec2 ComputeSuperellipseGradient(Vec2 p, Vec2 halfSize, float radius, float exponent) noexcept {
    constexpr float eps = 0.5f;
    const float dx = EvaluateSuperellipseSDF({p.x + eps, p.y}, halfSize, radius, exponent) -
                     EvaluateSuperellipseSDF({p.x - eps, p.y}, halfSize, radius, exponent);
    const float dy = EvaluateSuperellipseSDF({p.x, p.y + eps}, halfSize, radius, exponent) -
                     EvaluateSuperellipseSDF({p.x, p.y - eps}, halfSize, radius, exponent);
    return {dx / (2.0f * eps), dy / (2.0f * eps)};
}

Vec3 ComputeBevelNormal(Vec2 localPos, Vec2 halfSize, float radius, float exponent, float bevelWidthPx,
                        float bevelSign, float normalSteepening) noexcept {
    const float distPx = EvaluateSuperellipseSDF(localPos, halfSize, radius, exponent);
    const Vec2 grad = ComputeSuperellipseGradient(localPos, halfSize, radius, exponent);
    const float gradLen = std::max(Length2(grad), 1e-5f);
    const Vec2 normGrad{grad.x / gradLen, grad.y / gradLen};
    const float tBevel = std::clamp(-distPx / std::max(bevelWidthPx, 1.0f), 0.0f, 1.0f);
    const float bevelHeight = std::sqrt(std::max(1.0f - tBevel * tBevel, 0.0f));
    const float lateralScale = (1.0f - tBevel) * bevelSign * normalSteepening;
    return Normalize3({normGrad.x * lateralScale, normGrad.y * lateralScale, bevelHeight + 0.15f});
}

std::array<float, 9> GetKawaseUpsampleKernelWeights() noexcept {
    return {
        1.0f / 16.0f, 2.0f / 16.0f, 1.0f / 16.0f,
        2.0f / 16.0f, 4.0f / 16.0f, 2.0f / 16.0f,
        1.0f / 16.0f, 2.0f / 16.0f, 1.0f / 16.0f
    };
}

float EvaluateGazeSpotlight(float distancePx, float radiusPx, float peakI0) noexcept {
    if (radiusPx <= 1e-4f || distancePx >= radiusPx) {
        return 0.0f;
    }
    const float normDist = std::max(distancePx, 0.0f) / radiusPx;
    const float quad = 1.0f - normDist * normDist;
    return peakI0 * quad * quad;
}

Vec3 ComputeEffectiveGazeLightDir(Vec3 ambientLightDir, Vec2 fragPosPx, Vec2 gazePosPx, float radiusPx) noexcept {
    const float r = std::max(radiusPx, 1.0f);
    const Vec3 delta{
        -((fragPosPx.x - gazePosPx.x) / r) * 0.65f,
        -((fragPosPx.y - gazePosPx.y) / r) * 0.65f,
        0.40f
    };
    return Normalize3({
        ambientLightDir.x + delta.x,
        ambientLightDir.y + delta.y,
        ambientLightDir.z + delta.z
    });
}

float EvaluatePoissonTransverseStrain(float kz, float nu) noexcept {
    const float clampedKz = std::clamp(kz, 0.0f, kMaxCompressionKz);
    return nu * clampedKz;
}

float EvaluatePoissonVolumeScale(float kz) noexcept {
    const float clampedKz = std::clamp(kz, 0.0f, kMaxCompressionKz);
    return 1.0f / std::sqrt(std::max(1.0f - clampedKz, 1e-4f));
}

Vec2 EvaluateAsymmetricFlex(Vec2 p, Vec2 pTouch, float radiusR) noexcept {
    const float touchLen = Length2(pTouch);
    if (touchLen < 1e-4f) {
        return {0.0f, 0.0f};
    }
    const float R = std::max(radiusR, 1.0f);
    const Vec2 dNear{(p.x - pTouch.x) / R, (p.y - pTouch.y) / R};
    const Vec2 dFar{(p.x + pTouch.x) / R, (p.y + pTouch.y) / R};
    const float wNear = std::exp(-Dot2(dNear, dNear) / 0.75f);
    const float wFar  = std::exp(-Dot2(dFar, dFar) / 1.10f);
    const float mag = wNear * 2.8f - wFar * 0.78f;
    return {
        -(pTouch.x / touchLen) * mag,
        -(pTouch.y / touchLen) * mag
    };
}

Vec2 EvaluateTorqueTilt(Vec2 force, Vec2 rTouch, float kTilt) noexcept {
    const float stiffness = std::max(kTilt, 1.0f);
    // Torque = F x r components around X (pitch) and Y (yaw)
    const float pitch = std::atan((force.y * rTouch.y) / stiffness);
    const float yaw   = std::atan((force.x * rTouch.x) / stiffness);
    return {pitch, yaw};
}

float EvaluateRubberBandOverDrag(float x, float xMax, float dMax) noexcept {
    const float cap = std::max(dMax, 1e-4f);
    if (x > xMax) {
        return xMax + cap * std::tanh((x - xMax) / cap);
    }
    if (x < -xMax) {
        return -xMax - cap * std::tanh((-xMax - x) / cap);
    }
    return x;
}

Vec2 EvaluateRubberBandOverDrag2D(Vec2 pos, float maxRadius, float dMax) noexcept {
    const float len = Length2(pos);
    if (len <= maxRadius || len < 1e-5f) {
        return pos;
    }
    const float dampedLen = EvaluateRubberBandOverDrag(len, maxRadius, dMax);
    const float scale = dampedLen / len;
    return {pos.x * scale, pos.y * scale};
}

void EvaluateDampedHarmonicSpring(float x0, float v0, float tSec, float& outX, float& outV,
                                  float f0Hz, float zeta) noexcept {
    const float t = std::max(tSec, 0.0f);
    const float omega0 = 2.0f * kPi * f0Hz;
    const float clampedZeta = std::clamp(zeta, 0.0f, 0.999f);
    const float omegaD = omega0 * std::sqrt(1.0f - clampedZeta * clampedZeta);
    const float decay = std::exp(-clampedZeta * omega0 * t);
    const float c = std::cos(omegaD * t);
    const float s = std::sin(omegaD * t);
    const float A = x0;
    const float B = (v0 + clampedZeta * omega0 * x0) / std::max(omegaD, 1e-5f);
    outX = decay * (A * c + B * s);
    outV = decay * ((B * omegaD - clampedZeta * omega0 * A) * c -
                    (A * omegaD + clampedZeta * omega0 * B) * s);
}

void EvaluateHoverExitSpringStep(float& zPosMm, float& zVelMmPerSec, float targetZMm, float dtSec) noexcept {
    const float dt = std::clamp(dtSec, 0.0f, 0.05f);
    const int substeps = 4;
    const float subDt = dt / static_cast<float>(substeps);
    for (int i = 0; i < substeps; ++i) {
        const float disp = zPosMm - targetZMm;
        const float accel = -kHoverExitSpringK * disp - kHoverExitSpringC * zVelMmPerSec;
        zVelMmPerSec += accel * subDt;
        zPosMm += zVelMmPerSec * subDt;
    }
}

const std::array<MaterialPreset, static_cast<size_t>(MaterialPresetId::Count)>& GetAllMaterialPresets() noexcept {
    static const std::array<MaterialPreset, static_cast<size_t>(MaterialPresetId::Count)> kPresets{{
        // 1. Spatial Window Frost
        {
            MaterialPresetId::SpatialWindowFrost,
            "Spatial Window Frost",
            1.12f, 0.02f, 2.65f, 3.5f, 4.00f, 22.0f, 28.0f, 0.22f, 0.45f, 1.0f, 0.0f, 0.0f,
            {0.94f, 0.96f, 0.99f, 0.16f}
        },
        // 2. Floating Ornament Glass
        {
            MaterialPresetId::FloatingOrnamentGlass,
            "Floating Ornament Glass",
            1.54f, 0.45f, 1.20f, 18.0f, 2.40f, 12.0f, 32.0f, 0.06f, 0.85f, 1.0f, 0.0f, 0.0f,
            {0.98f, 0.99f, 1.00f, 0.08f}
        },
        // 3. Standard Button (.glass)
        {
            MaterialPresetId::StandardButtonGlass,
            "Standard Button (.glass)",
            1.48f, 0.25f, 1.85f, 4.5f, 2.40f, 8.0f, 22.0f, 0.10f, 0.70f, 1.0f, 0.0f, 0.0f,
            {0.96f, 0.98f, 1.00f, 0.14f}
        },
        // 4. Prominent Sapphire Button (#0A84FF)
        {
            MaterialPresetId::ProminentSapphire,
            "Prominent Sapphire Button",
            1.52f, 0.35f, 1.60f, 4.5f, 2.40f, 8.0f, 22.0f, 0.08f, 0.85f, 1.0f, 0.0f, 0.0f,
            {0.0392f, 0.5176f, 1.0000f, 0.85f}
        },
        // 5. Selected Pearl White (96% opaque white dielectric backplate)
        {
            MaterialPresetId::SelectedPearlWhite,
            "Selected Pearl White",
            1.02f, 0.00f, 0.20f, 3.0f, 2.40f, 6.0f, 22.0f, 0.14f, 0.65f, 1.0f, 0.0f, 0.96f,
            {0.97f, 0.98f, 0.99f, 0.96f}
        },
        // 6. Liquid Lens Droplet
        {
            MaterialPresetId::LiquidLensDroplet,
            "Liquid Lens Droplet",
            1.58f, 0.94f, 0.02f, 22.0f, 2.00f, 16.0f, 36.0f, 0.03f, 0.95f, 1.0f, 0.0f, 0.0f,
            {1.00f, 1.00f, 1.00f, 0.02f}
        },
        // 7. Recessed Control Cavity
        {
            MaterialPresetId::RecessedControlCavity,
            "Recessed Control Cavity",
            1.05f, 0.00f, 2.20f, 2.5f, 3.50f, 4.0f, 16.0f, 0.28f, 0.25f, -1.0f, 0.35f, 0.0f,
            {0.08f, 0.10f, 0.14f, 0.45f}
        }
    }};
    return kPresets;
}

const MaterialPreset& GetMaterialPreset(MaterialPresetId id) noexcept {
    const auto& all = GetAllMaterialPresets();
    const size_t idx = static_cast<size_t>(id);
    return all[idx < all.size() ? idx : 0];
}

float ComputeConcentricInnerRadius(float outerRadiusPx, float paddingPx) noexcept {
    return std::max(outerRadiusPx - paddingPx, 0.0f);
}

std::vector<SpatialPanelDescriptor> BuildVisionOSSpatialHierarchy(float canvasWidth, float canvasHeight) {
    const float cx = canvasWidth * 0.5f;
    const float cy = canvasHeight * 0.5f;

    // 4-Tier Structural Hierarchy (SPECIFICATION.md §5.1)
    std::vector<SpatialPanelDescriptor> panels;
    panels.push_back({
        "window_canvas",
        "visionOS Spatial Window",
        HierarchyTier::SpatialWindowCanvas,
        MaterialPresetId::SpatialWindowFrost,
        {cx, cy + 14.0f},
        {520.0f, 295.0f},
        28.0f,
        0.0f,
        24.0f,
        false
    });

    // Tier 3: Interactive Glass Cards inside concentric inner bounds (R_inner = 28 - 14 = 14px or card radius 18px)
    const float cardRadius = ComputeConcentricInnerRadius(28.0f, 10.0f);
    panels.push_back({
        "card_frost",
        "Glass Card (.glass)",
        HierarchyTier::InteractiveGlassCard,
        MaterialPresetId::StandardButtonGlass,
        {cx - 310.0f, cy - 35.0f},
        {148.0f, 118.0f},
        cardRadius,
        4.0f,
        42.0f,
        true
    });

    panels.push_back({
        "card_sapphire",
        "Prominent Sapphire",
        HierarchyTier::InteractiveGlassCard,
        MaterialPresetId::ProminentSapphire,
        {cx, cy - 35.0f},
        {148.0f, 118.0f},
        cardRadius,
        8.0f,
        42.0f,
        true
    });

    panels.push_back({
        "card_cavity",
        "Recessed Cavity",
        HierarchyTier::InteractiveGlassCard,
        MaterialPresetId::RecessedControlCavity,
        {cx + 310.0f, cy - 35.0f},
        {148.0f, 118.0f},
        cardRadius,
        -4.0f,
        36.0f,
        true
    });

    // Lower action row inside window canvas: Pearl White pill + Liquid Lens Droplet
    panels.push_back({
        "pill_pearl",
        "Selected Pearl White",
        HierarchyTier::InteractiveGlassCard,
        MaterialPresetId::SelectedPearlWhite,
        {cx - 165.0f, cy + 165.0f},
        {135.0f, 40.0f},
        24.0f,
        6.0f,
        48.0f,
        true
    });

    panels.push_back({
        "droplet_lens",
        "Liquid Lens Droplet",
        HierarchyTier::FloatingDockTooltip,
        MaterialPresetId::LiquidLensDroplet,
        {cx + 165.0f, cy + 165.0f},
        {135.0f, 40.0f},
        36.0f,
        14.0f,
        60.0f,
        true
    });

    // Tier 2: Floating Ornamental Glass Navbar (z = +24 mm, capsule n = 2.4)
    panels.push_back({
        "ornament_navbar",
        "Floating Ornamental Navbar",
        HierarchyTier::FloatingOrnamentNavbar,
        MaterialPresetId::FloatingOrnamentGlass,
        {cx, cy - 295.0f},
        {290.0f, 34.0f},
        32.0f,
        24.0f,
        40.0f,
        true
    });

    // Tier 4: Floating Dock & Tooltip Droplet at bottom
    panels.push_back({
        "floating_dock",
        "Floating Dock",
        HierarchyTier::FloatingDockTooltip,
        MaterialPresetId::LiquidLensDroplet,
        {cx, cy + 332.0f},
        {210.0f, 26.0f},
        26.0f,
        18.0f,
        48.0f,
        true
    });

    return panels;
}

const char* InteractionStateToString(InteractionState state) noexcept {
    switch (state) {
    case InteractionState::Idle:          return "Idle";
    case InteractionState::GazeHover:     return "GazeHover";
    case InteractionState::DirectPinch:   return "DirectPinch";
    case InteractionState::OverDrag:      return "OverDrag";
    case InteractionState::DampedRelease: return "DampedRelease";
    case InteractionState::Disabled:      return "Disabled";
    }
    return "Unknown";
}

LiquidGlassFSM::LiquidGlassFSM(MaterialPresetId preset, float maxDragRadiusPx)
    : preset_id_(preset), max_drag_radius_px_(maxDragRadiusPx) {
    RefreshImmediateTargets();
}

void LiquidGlassFSM::SetPreset(MaterialPresetId preset) noexcept {
    preset_id_ = preset;
    RefreshImmediateTargets();
}

void LiquidGlassFSM::Reset() noexcept {
    state_ = InteractionState::Idle;
    pointer_over_ = false;
    gaze_local_px_ = {0.0f, 0.0f};
    gaze_spotlight_i0_ = 0.0f;
    gaze_decay_timer_sec_ = 0.0f;
    gaze_decay_start_i0_ = 0.0f;
    pinch_local_px_ = {0.0f, 0.0f};
    raw_drag_px_ = {0.0f, 0.0f};
    current_drag_offset_px_ = {0.0f, 0.0f};
    tilt_pitch_yaw_rad_ = {0.0f, 0.0f};
    compression_kz_ = 0.0f;
    expansion_scale_ = 1.0f;
    normal_steepening_ = 1.0f;
    release_start_offset_px_ = {0.0f, 0.0f};
    release_start_velocity_px_ = {0.0f, 0.0f};
    spring_velocity_px_ = {0.0f, 0.0f};
    last_drag_sample_px_ = {0.0f, 0.0f};
    release_elapsed_sec_ = 0.0f;
    z_offset_mm_ = 0.0f;
    z_velocity_mm_s_ = 0.0f;
    target_z_mm_ = 0.0f;
    rim_flash_timer_sec_ = 0.0f;
    RefreshImmediateTargets();
}

void LiquidGlassFSM::TransitionTo(InteractionState next) noexcept {
    const InteractionState prev = state_;
    state_ = next;

    switch (next) {
    case InteractionState::Idle:
        target_z_mm_ = 0.0f;
        compression_kz_ = 0.0f;
        expansion_scale_ = 1.0f;
        normal_steepening_ = 1.0f;
        tilt_pitch_yaw_rad_ = {0.0f, 0.0f};
        if (prev == InteractionState::GazeHover) {
            gaze_decay_timer_sec_ = kGazeDecayDurationSec;
            gaze_decay_start_i0_ = gaze_spotlight_i0_;
        } else {
            gaze_spotlight_i0_ = 0.0f;
            gaze_decay_timer_sec_ = 0.0f;
        }
        break;

    case InteractionState::GazeHover:
        target_z_mm_ = 4.0f;
        gaze_spotlight_i0_ = kGazeSpotlightPeakI0;
        gaze_decay_timer_sec_ = 0.0f;
        compression_kz_ = 0.0f;
        expansion_scale_ = 1.0f;
        normal_steepening_ = 1.0f;
        tilt_pitch_yaw_rad_ = {0.0f, 0.0f};
        break;

    case InteractionState::DirectPinch:
        gaze_spotlight_i0_ = kGazeSpotlightPeakI0;
        gaze_decay_timer_sec_ = 0.0f;
        compression_kz_ = kMaxCompressionKz;
        expansion_scale_ = EvaluatePoissonVolumeScale(compression_kz_);
        normal_steepening_ = kPinchNormalSteepening;
        target_z_mm_ = 2.0f;
        break;

    case InteractionState::OverDrag:
        gaze_spotlight_i0_ = kGazeSpotlightPeakI0;
        compression_kz_ = kMaxCompressionKz;
        expansion_scale_ = EvaluatePoissonVolumeScale(compression_kz_);
        normal_steepening_ = kPinchNormalSteepening;
        break;

    case InteractionState::DampedRelease:
        release_start_offset_px_ = current_drag_offset_px_;
        release_start_velocity_px_ = spring_velocity_px_;
        release_elapsed_sec_ = 0.0f;
        compression_kz_ = 0.0f;
        expansion_scale_ = 1.0f;
        normal_steepening_ = 1.0f;
        tilt_pitch_yaw_rad_ = {0.0f, 0.0f};
        if (prev == InteractionState::OverDrag) {
            rim_flash_timer_sec_ = 0.120f;
        }
        target_z_mm_ = pointer_over_ ? 4.0f : 0.0f;
        break;

    case InteractionState::Disabled:
        pointer_over_ = false;
        gaze_spotlight_i0_ = 0.0f;
        gaze_decay_timer_sec_ = 0.0f;
        compression_kz_ = 0.0f;
        expansion_scale_ = 1.0f;
        normal_steepening_ = 0.0f;
        tilt_pitch_yaw_rad_ = {0.0f, 0.0f};
        current_drag_offset_px_ = {0.0f, 0.0f};
        raw_drag_px_ = {0.0f, 0.0f};
        spring_velocity_px_ = {0.0f, 0.0f};
        target_z_mm_ = 0.0f;
        break;
    }
    RefreshImmediateTargets();
}

void LiquidGlassFSM::RefreshImmediateTargets() noexcept {
    const auto& preset = GetMaterialPreset(preset_id_);
    effective_frosted_lod_ = preset.frosted_blur_lod;
    effective_dispersion_ = preset.dispersion_strength;
    effective_light_mult_ = 1.0f;
    effective_rim_alpha_ = preset.rim_hairline_alpha;
    alpha_multiplier_ = 1.0f;

    switch (state_) {
    case InteractionState::Idle:
        break;
    case InteractionState::GazeHover:
        effective_light_mult_ = 1.40f; // +40% specular intensity
        break;
    case InteractionState::DirectPinch:
        effective_light_mult_ = 1.40f;
        effective_rim_alpha_ = 1.0f;
        normal_steepening_ = kPinchNormalSteepening;
        break;
    case InteractionState::OverDrag:
        effective_frosted_lod_ = 0.02f; // pure fluid transmission
        effective_dispersion_ = std::max(preset.dispersion_strength, 0.94f);
        effective_light_mult_ = 1.50f;
        effective_rim_alpha_ = 1.0f;
        normal_steepening_ = kPinchNormalSteepening;
        break;
    case InteractionState::DampedRelease:
        if (rim_flash_timer_sec_ > 0.0f) {
            const float flashT = std::clamp(rim_flash_timer_sec_ / 0.120f, 0.0f, 1.0f);
            effective_rim_alpha_ = preset.rim_hairline_alpha + (1.45f - preset.rim_hairline_alpha) * flashT;
        }
        break;
    case InteractionState::Disabled:
        effective_frosted_lod_ = 3.5f;
        alpha_multiplier_ = 0.5f;
        normal_steepening_ = 0.0f;
        effective_rim_alpha_ = 0.15f;
        break;
    }
}

void LiquidGlassFSM::DispatchEvent(const PointerEvent& ev) {
    if (ev.type == PointerEventType::SetDisabled) {
        if (ev.disabled_flag) {
            if (state_ != InteractionState::Disabled) {
                TransitionTo(InteractionState::Disabled);
            }
        } else {
            if (state_ == InteractionState::Disabled) {
                TransitionTo(pointer_over_ ? InteractionState::GazeHover : InteractionState::Idle);
            }
        }
        return;
    }

    if (state_ == InteractionState::Disabled) {
        return; // Ignore all pointer raycast/pinch events when Disabled
    }

    switch (ev.type) {
    case PointerEventType::PointerEnter:
        pointer_over_ = true;
        gaze_local_px_ = ev.local_pos_px;
        if (state_ == InteractionState::Idle) {
            TransitionTo(InteractionState::GazeHover);
        }
        break;

    case PointerEventType::PointerLeave:
        pointer_over_ = false;
        if (state_ == InteractionState::GazeHover) {
            TransitionTo(InteractionState::Idle);
        }
        break;

    case PointerEventType::PointerDown:
        pointer_over_ = true;
        gaze_local_px_ = ev.local_pos_px;
        pinch_local_px_ = ev.local_pos_px;
        raw_drag_px_ = {0.0f, 0.0f};
        last_drag_sample_px_ = {0.0f, 0.0f};
        spring_velocity_px_ = {0.0f, 0.0f};
        tilt_pitch_yaw_rad_ = EvaluateTorqueTilt({18.0f, 18.0f}, pinch_local_px_);
        TransitionTo(InteractionState::DirectPinch);
        break;

    case PointerEventType::PointerMove:
        gaze_local_px_ = ev.local_pos_px;
        if (state_ == InteractionState::DirectPinch || state_ == InteractionState::OverDrag) {
            raw_drag_px_.x += ev.drag_delta_px.x;
            raw_drag_px_.y += ev.drag_delta_px.y;
            const float rawLen = Length2(raw_drag_px_);
            const Vec2 prevOffset = current_drag_offset_px_;
            current_drag_offset_px_ = EvaluateRubberBandOverDrag2D(raw_drag_px_, max_drag_radius_px_, kOverDragMaxCapPx);
            // Approximate release velocity in px/sec (assuming ~60Hz pointer cadence)
            spring_velocity_px_ = {
                (current_drag_offset_px_.x - prevOffset.x) * 60.0f,
                (current_drag_offset_px_.y - prevOffset.y) * 60.0f
            };
            tilt_pitch_yaw_rad_ = EvaluateTorqueTilt({raw_drag_px_.x * 0.4f + 12.0f, raw_drag_px_.y * 0.4f + 12.0f},
                                                     pinch_local_px_);
            if (rawLen > max_drag_radius_px_) {
                if (state_ != InteractionState::OverDrag) {
                    TransitionTo(InteractionState::OverDrag);
                }
            } else {
                if (state_ != InteractionState::DirectPinch) {
                    TransitionTo(InteractionState::DirectPinch);
                }
            }
        }
        break;

    case PointerEventType::PointerUp:
        if (state_ == InteractionState::DirectPinch || state_ == InteractionState::OverDrag) {
            TransitionTo(InteractionState::DampedRelease);
        }
        break;

    case PointerEventType::SetDisabled:
        break;
    }
}

void LiquidGlassFSM::Tick(float dtSec) {
    const float dt = std::isfinite(dtSec) ? std::max(dtSec, 0.0f) : 0.0f;
    if (state_ == InteractionState::Disabled) {
        RefreshImmediateTargets();
        return;
    }

    // 180 ms linear decay of gaze spotlight after leaving GazeHover -> Idle
    if (state_ == InteractionState::Idle && gaze_decay_timer_sec_ > 0.0f) {
        gaze_decay_timer_sec_ = std::max(0.0f, gaze_decay_timer_sec_ - dt);
        gaze_spotlight_i0_ = gaze_decay_start_i0_ * (gaze_decay_timer_sec_ / kGazeDecayDurationSec);
    }

    if (rim_flash_timer_sec_ > 0.0f) {
        rim_flash_timer_sec_ = std::max(0.0f, rim_flash_timer_sec_ - dt);
    }

    // Hover-exit / target Z spring (k = 320, c = 32)
    EvaluateHoverExitSpringStep(z_offset_mm_, z_velocity_mm_s_, target_z_mm_, dt);

    if (state_ == InteractionState::DampedRelease) {
        release_elapsed_sec_ += dt;
        float xOut = 0.0f, vxOut = 0.0f;
        float yOut = 0.0f, vyOut = 0.0f;
        EvaluateDampedHarmonicSpring(release_start_offset_px_.x, release_start_velocity_px_.x,
                                     release_elapsed_sec_, xOut, vxOut);
        EvaluateDampedHarmonicSpring(release_start_offset_px_.y, release_start_velocity_px_.y,
                                     release_elapsed_sec_, yOut, vyOut);
        current_drag_offset_px_ = {xOut, yOut};
        spring_velocity_px_ = {vxOut, vyOut};
        raw_drag_px_ = current_drag_offset_px_;

        if (std::abs(xOut) < 0.001f && std::abs(yOut) < 0.001f &&
            std::abs(vxOut) < 0.001f && std::abs(vyOut) < 0.001f) {
            current_drag_offset_px_ = {0.0f, 0.0f};
            spring_velocity_px_ = {0.0f, 0.0f};
            raw_drag_px_ = {0.0f, 0.0f};
            TransitionTo(pointer_over_ ? InteractionState::GazeHover : InteractionState::Idle);
            return;
        }
    }

    RefreshImmediateTargets();
}

void LiquidGlassFSM::BuildUniformBlocks(const SpatialPanelDescriptor& panel,
                                        Vec2 screenResolution,
                                        OpticalBlockUBO& outOptical,
                                        LightingBlockUBO& outLighting,
                                        PanelParamsUBO& outParams,
                                        PanelVertexPushConstants& outVertexPush) const noexcept {
    const auto& preset = GetMaterialPreset(preset_id_);
    const float radius = (panel.corner_radius_px > 0.0f) ? panel.corner_radius_px : preset.corner_radius_px;
    const Vec2 expandedHalf{
        panel.half_size_px.x * expansion_scale_,
        panel.half_size_px.y * expansion_scale_
    };

    // Desaturate tint when Disabled
    Vec4 tint = preset.tint_color;
    if (state_ == InteractionState::Disabled) {
        const float luma = tint.x * 0.2126f + tint.y * 0.7152f + tint.z * 0.0722f;
        tint.x = luma;
        tint.y = luma;
        tint.z = luma;
    }

    outOptical.screen_resolution = screenResolution;
    outOptical.panel_half_size_px = expandedHalf;
    outOptical.corner_radius_px = radius * expansion_scale_;
    outOptical.squircle_exponent = preset.squircle_exponent;
    outOptical.bevel_width_px = preset.bevel_width_px;
    outOptical.slab_thickness_px = preset.slab_thickness_px;
    outOptical.base_ior = preset.base_ior;
    outOptical.dispersion_strength = effective_dispersion_;
    outOptical.frosted_blur_lod = effective_frosted_lod_;
    outOptical._pad0 = 0.0f;
    outOptical.glass_tint_color = tint;

    const float gazeScale = (kGazeSpotlightPeakI0 > 1e-5f) ? (gaze_spotlight_i0_ / kGazeSpotlightPeakI0) : 0.0f;
    const float activeGazeRadius = kGazeSpotlightRadiusPx * std::clamp(gazeScale, 0.0f, 1.0f);

    outLighting.light_position_3d = {160.0f + gaze_local_px_.x * 0.35f, -240.0f + gaze_local_px_.y * 0.35f, 380.0f};
    outLighting.light_intensity = 1.15f * effective_light_mult_;
    outLighting.gaze_focus_center_px = {gaze_local_px_.x, gaze_local_px_.y, activeGazeRadius};
    outLighting.roughness = preset.roughness;
    outLighting.specular_f0 = ComputeSchlickF0(preset.base_ior);
    outLighting.rim_hairline_alpha = effective_rim_alpha_;
    outLighting.tir_critical_angle_deg = ComputeCriticalAngleDeg(preset.base_ior);
    outLighting.bevel_width_px = preset.bevel_width_px;

    outParams.geo_half_size_px = expandedHalf;
    outParams.geo_corner_radius_px = radius * expansion_scale_;
    outParams.geo_squircle_exponent = preset.squircle_exponent;
    outParams.bevel_sign = preset.bevel_sign;
    outParams.normal_steepening = normal_steepening_;
    outParams.cavity_ao_strength = preset.cavity_ao_strength;
    outParams.alpha_multiplier = alpha_multiplier_;
    outParams.flex_touch_local_px = pinch_local_px_;
    outParams.flex_active = (state_ == InteractionState::DirectPinch || state_ == InteractionState::OverDrag) ? 1.0f : 0.0f;
    outParams.opaque_scatter_mix = (state_ == InteractionState::Disabled) ? (preset.opaque_scatter_mix * 0.65f) : preset.opaque_scatter_mix;

    outVertexPush.screen_resolution = screenResolution;
    outVertexPush.panel_center_px = panel.center_px;
    outVertexPush.panel_half_size_px = panel.half_size_px;
    outVertexPush.aa_margin_px = 2.5f;
    outVertexPush.expansion_scale = expansion_scale_;
    outVertexPush.drag_offset_px = current_drag_offset_px_;
    outVertexPush.tilt_pitch_yaw_rad = tilt_pitch_yaw_rad_;
}

} // namespace bluemeow::engine::glass
