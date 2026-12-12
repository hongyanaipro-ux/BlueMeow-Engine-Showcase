#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

namespace bluemeow::engine::glass {

struct Vec2 {
    float x{0.0f};
    float y{0.0f};
};

struct Vec3 {
    float x{0.0f};
    float y{0.0f};
    float z{0.0f};
};

struct alignas(16) Vec4 {
    float x{0.0f};
    float y{0.0f};
    float z{0.0f};
    float w{0.0f};
};

// 7 Material Presets from SPECIFICATION.md §6
enum class MaterialPresetId : uint32_t {
    SpatialWindowFrost    = 0,
    FloatingOrnamentGlass = 1,
    StandardButtonGlass   = 2,
    ProminentSapphire     = 3,
    SelectedPearlWhite    = 4,
    LiquidLensDroplet     = 5,
    RecessedControlCavity = 6,
    Count                 = 7
};

struct MaterialPreset {
    MaterialPresetId id{MaterialPresetId::SpatialWindowFrost};
    std::string      name;
    float            base_ior{1.52f};
    float            dispersion_strength{0.25f};
    float            frosted_blur_lod{1.85f};
    float            bevel_width_px{4.5f};
    float            squircle_exponent{2.4f};
    float            slab_thickness_px{8.0f};
    float            corner_radius_px{20.0f};
    float            roughness{0.08f};
    float            rim_hairline_alpha{0.75f};
    float            bevel_sign{1.0f};
    float            cavity_ao_strength{0.0f};
    float            opaque_scatter_mix{0.0f};
    Vec4             tint_color{0.96f, 0.98f, 1.00f, 0.14f};
};

// 6-State Interaction FSM from SPECIFICATION.md §5.2
enum class InteractionState : uint32_t {
    Idle          = 0,
    GazeHover     = 1,
    DirectPinch   = 2,
    OverDrag      = 3,
    DampedRelease = 4,
    Disabled      = 5
};

enum class PointerEventType : uint32_t {
    PointerEnter = 0,
    PointerLeave = 1,
    PointerDown  = 2,
    PointerMove  = 3,
    PointerUp    = 4,
    SetDisabled  = 5
};

struct PointerEvent {
    PointerEventType type{PointerEventType::PointerMove};
    Vec2             local_pos_px{0.0f, 0.0f};
    Vec2             drag_delta_px{0.0f, 0.0f};
    bool             disabled_flag{false};
};

// Exact 64-byte std140 OpticalBlock matching refraction_dispersion.frag & SPECIFICATION.md §3.1
struct alignas(16) OpticalBlockUBO {
    Vec2  screen_resolution{1920.0f, 1080.0f}; // offset 0
    Vec2  panel_half_size_px{200.0f, 120.0f}; // offset 8
    float corner_radius_px{24.0f};            // offset 16
    float squircle_exponent{2.4f};            // offset 20
    float bevel_width_px{4.5f};               // offset 24
    float slab_thickness_px{8.0f};            // offset 28
    float base_ior{1.52f};                    // offset 32
    float dispersion_strength{0.35f};         // offset 36
    float frosted_blur_lod{1.60f};            // offset 40
    float _pad0{0.0f};                        // offset 44 (mandatory std140 4-byte pad)
    Vec4  glass_tint_color{0.96f, 0.98f, 1.0f, 0.14f}; // offset 48
};
static_assert(sizeof(OpticalBlockUBO) == 64, "OpticalBlockUBO must be exactly 64 bytes std140");
static_assert(offsetof(OpticalBlockUBO, _pad0) == 44, "OpticalBlockUBO::_pad0 must be at byte 44");
static_assert(offsetof(OpticalBlockUBO, glass_tint_color) == 48, "OpticalBlockUBO::glass_tint_color must be at byte 48");

// Exact 48-byte std140 LightingBlock matching pbr_specular_rim.frag & SPECIFICATION.md §3.3
struct alignas(16) LightingBlockUBO {
    Vec3  light_position_3d{140.0f, -220.0f, 360.0f}; // offset 0
    float light_intensity{1.15f};                     // offset 12
    Vec3  gaze_focus_center_px{0.0f, 0.0f, 0.0f};     // offset 16 (xy = local px, z = radius)
    float roughness{0.08f};                           // offset 28
    float specular_f0{0.0426f};                       // offset 32
    float rim_hairline_alpha{0.75f};                  // offset 36
    float tir_critical_angle_deg{41.14f};             // offset 40
    float bevel_width_px{4.5f};                       // offset 44
};
static_assert(sizeof(LightingBlockUBO) == 48, "LightingBlockUBO must be exactly 48 bytes std140");
static_assert(offsetof(LightingBlockUBO, light_intensity) == 12, "LightingBlockUBO::light_intensity offset");
static_assert(offsetof(LightingBlockUBO, gaze_focus_center_px) == 16, "LightingBlockUBO::gaze_focus_center_px offset");
static_assert(offsetof(LightingBlockUBO, specular_f0) == 32, "LightingBlockUBO::specular_f0 offset");
static_assert(offsetof(LightingBlockUBO, bevel_width_px) == 44, "LightingBlockUBO::bevel_width_px offset");

// Companion 48-byte std140 PanelParamsBlock for superellipse PBR + cavity + flex + scatter
struct alignas(16) PanelParamsUBO {
    Vec2  geo_half_size_px{200.0f, 120.0f}; // offset 0
    float geo_corner_radius_px{24.0f};      // offset 8
    float geo_squircle_exponent{2.4f};      // offset 12
    float bevel_sign{1.0f};                 // offset 16
    float normal_steepening{1.0f};          // offset 20
    float cavity_ao_strength{0.0f};         // offset 24
    float alpha_multiplier{1.0f};           // offset 28
    Vec2  flex_touch_local_px{0.0f, 0.0f};  // offset 32
    float flex_active{0.0f};                // offset 40
    float opaque_scatter_mix{0.0f};         // offset 44
};
static_assert(sizeof(PanelParamsUBO) == 48, "PanelParamsUBO must be exactly 48 bytes std140");

struct PanelVertexPushConstants {
    Vec2  screen_resolution{1920.0f, 1080.0f}; // offset 0
    Vec2  panel_center_px{960.0f, 540.0f};     // offset 8
    Vec2  panel_half_size_px{200.0f, 120.0f};  // offset 16
    float aa_margin_px{2.5f};                  // offset 24
    float expansion_scale{1.0f};               // offset 28
    Vec2  drag_offset_px{0.0f, 0.0f};          // offset 32
    Vec2  tilt_pitch_yaw_rad{0.0f, 0.0f};      // offset 40
};
static_assert(sizeof(PanelVertexPushConstants) == 48, "PanelVertexPushConstants must be 48 bytes");

struct DownsamplePushConstants {
    Vec2  inverse_source_resolution{1.0f / 1920.0f, 1.0f / 1080.0f}; // offset 0
    float anti_firefly_threshold{4.0f};                              // offset 8
    float _pad0{0.0f};                                               // offset 12
};
static_assert(sizeof(DownsamplePushConstants) == 16, "DownsamplePushConstants must be 16 bytes");

struct UpsamplePushConstants {
    Vec2  inverse_target_resolution{1.0f / 1920.0f, 1.0f / 1080.0f}; // offset 0
    float blur_expansion_radius{1.25f};                              // offset 8
    float _pad0{0.0f};                                               // offset 12
};
static_assert(sizeof(UpsamplePushConstants) == 16, "UpsamplePushConstants must be 16 bytes");

enum class HierarchyTier : uint32_t {
    SpatialWindowCanvas     = 0,
    FloatingOrnamentNavbar  = 1,
    InteractiveGlassCard    = 2,
    FloatingDockTooltip     = 3
};

struct SpatialPanelDescriptor {
    std::string      id;
    std::string      label;
    HierarchyTier    tier{HierarchyTier::InteractiveGlassCard};
    MaterialPresetId preset{MaterialPresetId::StandardButtonGlass};
    Vec2             center_px{640.0f, 400.0f};
    Vec2             half_size_px{120.0f, 44.0f};
    float            corner_radius_px{22.0f};
    float            base_z_mm{0.0f};
    float            max_drag_radius_px{48.0f};
    bool             interactive{true};
};

} // namespace bluemeow::engine::glass
