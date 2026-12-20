// The stock parts' effect tables, by level (0 none), as the original builds
// them on Vehicle::ApplyTuning's and Vehicle::SetUp's frames from .rdata
// constants. The native code (game/vehicle_setup.cpp, game/vehicle.cpp) and
// the parts catalog (launcher/part_addons.h, the stock rows) read these.

#pragma once

#include <cstdint>

namespace launcher::parts::stock {

constexpr float kTurboStages[10] = {1.0f, 1.05f, 1.05f, 1.1f, 1.1f, 1.15f, 1.15f, 1.2f, 1.2f, 1.25f};
constexpr float kNaturalStages[10] = {1.0f, 1.05f, 1.05f, 1.1f, 1.1f, 1.1f, 1.15f, 1.15f, 1.3f, 1.4f};
constexpr float kStageIdleRise[10] = {0, 0, 0, 100, 100, 100, 150, 150, 200, 200};
constexpr float kStageInertia[10] = {1.0f, 0.9f, 0.81f, 0.73f, 0.66f, 0.6f, 0.55f, 0.51f, 0.48f, 0.46f};
constexpr float kExhaustMass[7] = {0, 10, 11, 12, 13, 14, 15};
constexpr float kComputerTurboTorque[7] = {1.0f, 1.01f, 1.02f, 1.03f, 1.04f, 1.05f, 1.06f};
constexpr float kComputerNaturalTorque[7] = {1.0f, 1.005f, 1.01f, 1.015f, 1.02f, 1.025f, 1.03f};
constexpr float kComputerMass[7] = {1.0f, 0.8f, 0.75f, 0.7f, 0.65f, 0.6f, 0.5f};
constexpr float kIntakeTurboTorque[7] = {1.0f, 1.01f, 1.015f, 1.02f, 1.025f, 1.03f, 1.035f};
constexpr float kIntakeNaturalTorque[7] = {1.0f, 1.005f, 1.01f, 1.015f, 1.02f, 1.025f, 1.03f};
constexpr float kIntakeTurboMass[7] = {1.0f, 0.8f, 0.8f, 0.9f, 0.9f, 0.9f, 0.9f};
constexpr float kIntakeNaturalMass[7] = {1.0f, 0.8f, 0.8f, 0.85f, 0.85f, 0.9f, 0.9f};
constexpr float kTransmissionMass[7] = {1.0f, 0.8f, 0.8f, 0.85f, 0.85f, 0.9f, 0.9f};
constexpr float kShiftTimes[7] = {0.4f, 0.35f, 0.3f, 0.25f, 0.2f, 0.15f, 0.1f};
constexpr float kDrivetrainGearRise[7] = {0.0f, 0.005f, 0.01f, 0.015f, 0.02f, 0.025f, 0.025f};
constexpr float kDrivetrainMass[7] = {1.0f, 0.8f, 0.8f, 0.85f, 0.85f, 0.9f, 0.9f};
constexpr float kDrivetrainBraking[7] = {0.0f, 0.01f, 0.015f, 0.02f, 0.025f, 0.03f, 0.04f};
constexpr float kDrivetrainInertia[7] = {1.0f, 0.95f, 0.9f, 0.85f, 0.8f, 0.7f, 0.5f};
constexpr float kSuspensionMass[7] = {1.0f, 0.95f, 0.9f, 0.85f, 0.85f, 0.85f, 0.8f};
constexpr float kSuspensionStiffness[7] = {1.0f, 1.1f, 1.2f, 1.3f, 1.4f, 1.5f, 1.6f};
constexpr float kBrakeHeat[7] = {0, 30, 75, 120, 180, 240, 240};
constexpr float kBrakeStrength[7] = {1.0f, 1.08f, 1.18f, 1.28f, 1.38f, 1.5f, 1.65f};
constexpr float kBrakeMass[7] = {1.0f, 0.95f, 1.0f, 1.05f, 1.1f, 1.15f, 1.0f};
constexpr float kWeightBraking[7] = {0.0f, 0.01f, 0.02f, 0.03f, 0.04f, 0.05f, 0.06f};
constexpr float kWeightMass[7] = {1.0f, 0.95f, 0.9f, 0.875f, 0.85f, 0.83f, 0.8f};
constexpr float kWeightRideHeight[7] = {0.0f, -0.005f, -0.01f, -0.012f, -0.015f, -0.02f, -0.02f};
constexpr float kDifferentialLocking[4] = {1.0f, 1.0f, 1.5f, 2.0f};

// By the nitrous level.
constexpr int kNitrousLevels = 7;
constexpr int32_t kNitrousAmounts[kNitrousLevels] = {0, 300, 360, 420, 480, 540, 600};
constexpr float kNitrousFactors[kNitrousLevels] = {1.0f, 1.5f, 1.55f, 1.6f, 1.65f, 1.7f, 1.75f};

// The exhaust (computer) level raises the torque curve by 1 + level x this.
constexpr float kCurveRisePerLevel = 0.05f;

}  // namespace launcher::parts::stock
