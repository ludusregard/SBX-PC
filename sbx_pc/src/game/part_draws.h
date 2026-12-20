// The car scene's part draws: Model::Draw and
// CarPart::Draw, and the point tables' draws for the body's parts, the
// cockpit, the interior, the traffic cars and the light kits.

#pragma once

#include "game/guest_types.h"
#include "game/math.h"
#include "game/model.h"
#include "game/render_services.h"
#include "game/scene_points.h"

namespace game {

using guest::f32_be;
using guest::u16_be;
using guest::u32_be;

struct CameraPass;  // race_camera.h

// CommandChunkHeader and RecordedObject: render_services.h.

// Model::Draw (sub_820D02A8): the shape's two material groups, and with
// `depth_pass` its depth-only draw too.
void ModelDraw(guest::Guest& g, Model* model, Matrix* view_projection, Matrix* world,
               uint32_t shape, uint32_t depth_pass);
// CarPart::Draw (sub_820D04B0): the record's shape in its part model, if it
// was found; `depth_only` draws only its depth.
void CarPartDraw(guest::Guest& g, PointRecord* record, Matrix* view_projection, Matrix* world,
                 uint32_t depth_pass, uint32_t depth_only);

struct SceneModel;  // scene_models.h

// The headlight beams: SceneModel::BeamColor (sub_820DA700), Beam
// (sub_820DA790) and BeamShape (sub_820DA7D8). Each returns `out`.
Vector* SceneModelBeamColor(Vector* out, SceneModel* model);
Vector* SceneModelBeam(Vector* out, SceneModel* model);
Vector* SceneModelBeamShape(Vector* out, SceneModel* model);

struct SceneInterior;  // scene_points.h
struct SceneCockpit;

// CarLighting::Gather's result: which of the ten nearest lights shine on
// the car from above, and each one's projection.
struct CarLighting {
  u32_be lit[10];
  uint8_t unknown_40[8];
  Matrix projections[10];
};
GUEST_OFFSET(CarLighting, projections, 48);
GUEST_SIZE(CarLighting, 688);

// CarLighting::Gather (sub_820C8F10): the course lights near the car at
// `world`; with `projected` their projections and the shader's weights.
void CarLightingGather(guest::Guest& g, CarLighting* lighting, const Matrix* world,
                       uint32_t projected);
// Projector::Matrices (sub_820D1B00): a lamp's glow scale and projection;
// false when it faces away from the camera.
bool LampProjection(guest::Guest& g, CameraPass* camera, Matrix* lamp, Matrix* scale,
                    Matrix* projection, Vector* point, uint32_t headlights);
// SceneInterior::Draw (sub_820E4FE0)
void SceneInteriorDraw(guest::Guest& g, SceneInterior* interior, SceneModelBlock* block);

// sub_820DA820: whether a car at `position` (world) casts shadows in camera
// pass `pass`'s view: not when the viewing racer's car is more than 5 units
// above or below it.
bool CarShadowsInView(guest::Guest& g, uint32_t pass, const Vector* position);
// SceneModel::DrawUpdate (Car::DrawUpdate, sub_820DA930; wrapped by
// subtick): the car's per-view update and draws.
void SceneModelDrawUpdate(guest::Guest& g, SceneModel* model);

// LightPoints::AdvanceBlinks (BlinkTimers::Advance, sub_820DC5C8; wrapped by
// subtick, which skips it on render-only passes).
void LightPointsAdvanceBlinks(guest::Guest& g, LightPoints* lights);
// InteriorDials::DrawNeedles (sub_820E3EB0) and InteriorMeters::DrawNeedles
// (sub_820E4178; wrapped by subtick, which holds the gauges between ticks).
void InteriorDialsDrawNeedles(guest::Guest& g, InteriorDials* dials, SceneModelBlock* block,
                              CameraPass* pass);
void InteriorMetersDrawNeedles(guest::Guest& g, InteriorMeters* meters, SceneModelBlock* block,
                               CameraPass* pass);
// SceneWheels::Draw (sub_820ECA60; wrapped by the parking area's hook, which
// may run it as set a).
void SceneWheelsDraw(guest::Guest& g, SceneWheels* wheels, SceneModelBlock* block);

}  // namespace game
