// Part model meshes and materials.

#pragma once

#include "game/guest_types.h"
#include "game/math.h"
#include "game/model_animation.h"

namespace game {

using guest::f32_be;
using guest::i32_be;
using guest::ptr;
using guest::u32_be;

// A vertex or index buffer header.
struct GpuBuffer {
  u32_be common;
  uint8_t unknown_4[20];
  u32_be address;
  u32_be unknown_28;
};
GUEST_SIZE(GpuBuffer, 32);

struct Material {
  static constexpr uint32_t kPairTextureAndVinyl = 1002;  // A shared_pair: texture and vinyl.

  Vector vertex_color;  // Vertex c13 (the material animation writes it).
  Vector color_16;      // Pixel c65 (w from color_80.z).
  Vector color_32;      // Pixel c66.
  uint8_t unknown_48[16];
  Vector color_64;      // Pixel c63.
  Vector color_80;      // Pixel c64 (the scenery's draw takes only x).
  u32_be shader_pair;   // The model's own pair.
  uint8_t unknown_100[4];
  u32_be flags;         // Bits 0x2 and 0x4: an environment texture.
  i32_be blend;         // Index into the blend table.
  u32_be render_state_100;
  uint8_t unknown_116[4];
  i32_be environment_texture;
  i32_be environment_xpr;
  i32_be texture_count;
  uint8_t unknown_132[12];
  u32_be texture_xprs[8];
  u32_be texture_ids[8];
  i32_be texture_colors[8];   // Into the model's float4 track values, or -1.
  f32_be texture_color_z[8];  // Used when there's no track value.
  u32_be sampler_state_0[8];
  u32_be sampler_state_4[8];
  uint8_t unknown_336[4];
  u32_be draw_word_8;
  u32_be cull_mode;
  u32_be draw_word_0;
  GpuBuffer index_buffer;  // Relocated to the model's vertex data by Mesh::Parse.
  u32_be unknown_384;      // Made an address in the header copy.
  u32_be has_alpha;        // Render state 96 for group 0.
  u32_be shared_pair;  // A shared shader pair (1000 on), or 0 for the model's own.
  i32_be animation;        // A material animation of the model's +364 set, or -1.
  uint8_t unknown_400[4];
  u32_be pass_mask;        // The depth record's materials by mask.
  i32_be category;         // A car part material's kind (3 the part's texture, 5 a render target).
  uint8_t unknown_412[100];
};
GUEST_SIZE(Material, 512);
GUEST_OFFSET(Material, shader_pair, 96);
GUEST_OFFSET(Material, environment_texture, 120);
GUEST_OFFSET(Material, texture_count, 128);
GUEST_OFFSET(Material, texture_xprs, 144);
GUEST_OFFSET(Material, texture_colors, 208);
GUEST_OFFSET(Material, sampler_state_4, 304);
GUEST_OFFSET(Material, draw_word_8, 340);
GUEST_OFFSET(Material, draw_word_0, 348);
GUEST_OFFSET(Material, index_buffer, 352);
GUEST_OFFSET(Material, has_alpha, 388);
GUEST_OFFSET(Material, shared_pair, 392);
GUEST_OFFSET(Material, animation, 396);
GUEST_OFFSET(Material, pass_mask, 404);
GUEST_OFFSET(Material, category, 408);

// Group 1's materials follow group 0's.
struct MaterialList {
  u32_be count;
  u32_be unknown_4;
  u32_be group_counts[2];
  Material materials[1];

  // Model::Material
  Material* InGroup(uint32_t index, uint32_t group) {
    return &materials[group == 0 ? index : group_counts[0] + index];
  }
};
GUEST_OFFSET(MaterialList, group_counts, 8);
GUEST_OFFSET(MaterialList, materials, 16);

// A skinned mesh's vertex weights: per-vertex counts, then the weights
// back to back (a Vector each, x, y, z used).
struct VertexWeights {
  u32_be vertex_count;
  u32_be unknown_4;
  u32_be counts;   // A u32_be a vertex.
  u32_be weights;  // A Vector a weight.
  u32_be bones;    // A u32_be bone index a weight.
  u32_be skin_job;  // The worker's skin or morph task, its draw waits on it; 0 for none.
};
GUEST_SIZE(VertexWeights, 24);
GUEST_OFFSET(VertexWeights, bones, 16);
GUEST_OFFSET(VertexWeights, skin_job, 20);

// Skinning's set-up: Model::SkinShape builds it, the worker's skin task keeps
// a copy. The posed vertices are the bind pose's through each weight's bone
// matrix, scaled by the weight and summed.
struct SkinningSetUp {
  u32_be weight_counts;  // A u32_be a vertex (0 counts as 1).
  u32_be weights;        // A Vector a weight.
  u32_be bones;          // A u32_be bone index a weight.
  u32_be source;         // The first stream's bind pose.
  u32_be destination;    // Its posed vertices.
  u32_be source_2;       // The second stream's (kind 5).
  u32_be destination_2;
  u32_be matrices;       // The bones' matrices.
  u32_be matrix_count;
  u32_be vertex_count;
  u32_be kind;    // The first stream's format: 5 (positions; a second stream), 9 or 10 (one stream).
  u32_be format;  // The second stream's: 6 (none), 7 or 8.
};
GUEST_SIZE(SkinningSetUp, 48);
GUEST_OFFSET(SkinningSetUp, matrices, 28);
GUEST_OFFSET(SkinningSetUp, kind, 40);

// A model's mesh (a shape).
struct Mesh {
  uint8_t unknown_0[96];
  Vector corners[8];  // The bounding box (Model::IsShapeVisible).
  uint8_t unknown_224[12];
  f32_be unknown_236;  // A set model is drawn only within the view's far distance of it.
  uint8_t unknown_240[4];
  u32_be stream_type_0;
  u32_be stream_stride_0;
  uint8_t unknown_252[8];
  u32_be stream_type_1;  // With 9 or 10 (or stream 2's type 6) the mesh has two streams.
  u32_be stream_stride_1;
  u32_be stream_size;  // Stream 1.
  uint8_t unknown_272[4];
  u32_be stream_type_2;
  u32_be stream_stride_2;
  u32_be stream2_size;
  GpuBuffer streams[3];
  u32_be vertex_data;       // Stream 0.
  u32_be stream_data;       // Stream 1.
  u32_be stream2_data;
  ptr<MaterialList> materials;
  u32_be unknown_400;  // Made an address in the header copy.
  u32_be unknown_404;  // Made an address in the header copy.
  ptr<VertexWeights> weights;
  u32_be skin_stream_1;  // A skinned mesh's streams 1 and 2: their vertex buffer headers
  u32_be skin_vertices_1;  // and posed vertices (DynamicVertices::Allocate), set each frame.
  u32_be skin_stream_2;
  u32_be skin_vertices_2;  // 0 for none.
  u32_be skinned;           // A skinned mesh has only stream 0's buffer.
  u32_be sampler_28_value;  // Sampler state 28 of samplers 0-3.
  u32_be sort_offset;  // Added to the draw order its draws are sorted by (Accessory::DrawShape).
  uint8_t unknown_440[104];
};
GUEST_SIZE(Mesh, 544);
GUEST_OFFSET(Mesh, sort_offset, 436);
GUEST_OFFSET(Mesh, corners, 96);
GUEST_OFFSET(Mesh, unknown_236, 236);
GUEST_OFFSET(Mesh, stream_type_0, 244);
GUEST_OFFSET(Mesh, stream_type_1, 260);
GUEST_OFFSET(Mesh, stream_size, 268);
GUEST_OFFSET(Mesh, stream_type_2, 276);
GUEST_OFFSET(Mesh, stream2_size, 284);
GUEST_OFFSET(Mesh, streams, 288);
GUEST_OFFSET(Mesh, vertex_data, 384);
GUEST_OFFSET(Mesh, stream_data, 388);
GUEST_OFFSET(Mesh, materials, 396);
GUEST_OFFSET(Mesh, weights, 408);
GUEST_OFFSET(Mesh, skin_stream_2, 420);
GUEST_OFFSET(Mesh, skinned, 428);
GUEST_OFFSET(Mesh, sampler_28_value, 432);

// An XPR: header copied to normal memory, data in physical memory.
struct XPR {
  u32_be header;
  u32_be header_size;
  u32_be data;
  u32_be data_size;
  u32_be records;  // An XPRRecord each, in the header.
  u32_be record_count;
};
GUEST_SIZE(XPR, 24);

// A named resource in an XPR header; offset from the XPR header.
struct XPRRecord {
  u32_be type;
  u32_be offset;
  u32_be unknown_8;
  u32_be name;
};
GUEST_SIZE(XPRRecord, 16);

// A guest std::vector of pointers.
struct PointerVector {
  u32_be allocator;  // Never read.
  u32_be first;
  u32_be last;
  u32_be end;

  // A signed shift of the byte distance, as the game does it.
  uint32_t Size() const { return first == 0 ? 0 : uint32_t(int32_t(last - first) >> 2); }
  uint32_t Capacity() const { return first == 0 ? 0 : uint32_t(int32_t(end - first) >> 2); }
};
GUEST_SIZE(PointerVector, 16);

// An axis-aligned box: its smallest and largest corners (w 1).
struct Box {
  Vector min;
  Vector max;
};
GUEST_SIZE(Box, 32);

// A guest std::vector of 16-byte items (vectors, boxes' corners).
struct VectorArray {
  static constexpr uint32_t kItemBytes = 16;

  u32_be allocator;  // Never read.
  u32_be first;
  u32_be last;
  u32_be end;

  // A signed shift of the byte distance, as the game does it.
  uint32_t Size() const { return first == 0 ? 0 : uint32_t(int32_t(last - first) >> 4); }
  uint32_t Capacity() const { return first == 0 ? 0 : uint32_t(int32_t(end - first) >> 4); }
};
GUEST_SIZE(VectorArray, 16);

// XPR objects by slot (XPRList::XPRList, sub_8257A150). Also the texture
// provider draws look textures up in: vtable slots 2 Reset, 4 Set, 5 and 6
// the textures.
struct XPRList {
  static constexpr uint32_t kVtable = 0x82069A94;
  // Its virtuals (a model's texture provider has the same slots).
  static constexpr uint32_t kResetSlot = 2;
  static constexpr uint32_t kGetSlot = 3;
  static constexpr uint32_t kSetSlot = 4;         // (slot, XPR)
  static constexpr uint32_t kTextureSlot = 5;     // (XPR index, texture index)
  static constexpr uint32_t kTexture2Slot = 6;    // The same lookup.

  u32_be vtable;
  PointerVector items;
};
GUEST_SIZE(XPRList, 20);
GUEST_OFFSET(XPRList, items, 4);

struct Model {
  u32_be vtable;
  uint8_t unknown_4[12];
  u32_be header_copy;   // In normal memory.
  u32_be vertex_data;   // In physical memory.
  u32_be shader_pairs;  // ShaderPairEntry array.
  u32_be header;        // MeshFileHeader; 0 before a load.
  u32_be header_sections[2];  // The header's +20 and +24.
  u32_be meshes;              // Mesh array.
  u32_be header_section_44;   // The header's +32.
  ptr<XPRList> texture_provider;  // Its own XPR list once loaded.
  uint8_t unknown_52[4];
  XPR xpr;
  XPRList xpr_list;  // Slot 0 the model's own.
  uint8_t unknown_100[12];
  uint8_t skeleton[192];  // SkeletonObject()
  TrackSet tracks[5];
  // MeshFileHeader::counts
  u32_be header_count_0;
  u32_be header_count_1;  // 0: no skeleton.
  u32_be shape_count;
  u32_be header_count_3;
  u32_be shader_pair_count;

  Mesh* MeshAt(uint32_t index) { return guest::Element<Mesh>(meshes, index); }
  Skeleton* SkeletonObject() { return reinterpret_cast<Skeleton*>(skeleton); }
};
GUEST_SIZE(Model, 424);
GUEST_OFFSET(Model, header_copy, 16);
GUEST_OFFSET(Model, shader_pairs, 24);
GUEST_OFFSET(Model, header, 28);
GUEST_OFFSET(Model, meshes, 40);
GUEST_OFFSET(Model, texture_provider, 48);
GUEST_OFFSET(Model, xpr, 56);
GUEST_OFFSET(Model, xpr_list, 80);
GUEST_OFFSET(Model, skeleton, 112);
GUEST_OFFSET(Model, tracks, 304);
GUEST_OFFSET(Model, header_count_0, 404);
GUEST_OFFSET(Model, shape_count, 412);
GUEST_OFFSET(Model, shader_pair_count, 420);
static_assert(sizeof(Skeleton) <= sizeof(Model::skeleton));

// The part of a mesh file copied to normal memory. Offsets are from itself.
struct MeshFileHeader {
  u32_be unknown_0;
  u32_be counts[4];          // To the model's +404 to +416 (+412 the shape count).
  u32_be section_offsets[4]; // +20 to +32: the model's +32, +36, +40 (the meshes), +44.
  uint8_t unknown_36[40];
  u32_be has_skeleton;  // +76: with it, the skeleton and the other track sets.
};
GUEST_OFFSET(MeshFileHeader, counts, 4);
GUEST_OFFSET(MeshFileHeader, section_offsets, 20);
GUEST_OFFSET(MeshFileHeader, has_skeleton, 76);

// A mesh (part) file. Offsets are from the header copy; the vertex data
// follows the header.
struct MeshFile {
  static constexpr uint32_t kVersion = 0x00150000;

  u32_be version;
  uint8_t unknown_4[32];
  u32_be skeleton;       // The node file.
  u32_be node_values;
  u32_be float4_tracks;  // The model's +304 track set.
  u32_be float_tracks[2];  // +324 and +344.
  u32_be tracks_32;        // +364.
  u32_be tracks_208;       // +384.
  u32_be header_bytes;
  u32_be vertex_data_bytes;
  u32_be shaders;            // From the file.
};
GUEST_OFFSET(MeshFile, skeleton, 36);
GUEST_OFFSET(MeshFile, header_bytes, 64);
GUEST_OFFSET(MeshFile, shaders, 72);

struct PartModel {
  Model model;
  uint8_t unknown_424[8];
  u32_be unknown_432;
  guest::i32_be unknown_436;
  u32_be unknown_440;
  u32_be vinyl_textures[2];
  u32_be unknown_452[3];
};
GUEST_OFFSET(PartModel, unknown_432, 432);
GUEST_OFFSET(PartModel, vinyl_textures, 444);

// A paint table row (PaintRecords, by model block; game/table_refs.h): the
// cockpit's speedometer and tachometer marks (Dial::TachometerAngles).
struct PaintRecord {
  struct Mark {
    guest::f32_be value;  // Revs.
    guest::f32_be angle;  // The needle's, in radians before the dial's scale.
  };
  // The speed at which the needle reaches `speed_angles[0]` and the speed at
  // `speed_angles[1]`; the interior record's first word picks the pair.
  guest::f32_be speed_ranges[2][2];
  guest::f32_be speed_angles[2];
  Mark revs_marks[3];  // The tachometer's needle between the marks.
};
GUEST_SIZE(PaintRecord, 48);
GUEST_OFFSET(PaintRecord, speed_angles, 16);
GUEST_OFFSET(PaintRecord, revs_marks, 24);

// PaintRecords::At (sub_820D3370), by block (material_passes.cpp).
uint32_t PaintRecordAt(uint32_t block);
// IsBlockSetA (sub_820D3248) and IsBlockSetB (sub_820D3280): the blocks with
// the first and second dial lights (material_passes.cpp; an addon block: its
// model files' block, its base's).
bool IsBlockSetA(int32_t block);
bool IsBlockSetB(int32_t block);

// --- models.cpp ---

Model* ModelConstruct(guest::Guest& g, Model* model);  // sub_8257A1C0
void ModelDestruct(guest::Guest& g, Model* model);     // sub_8257A858
void ModelLoad(guest::Guest& g, Model* model, uint32_t file, uint32_t xpr_file);  // sub_8257C238
void ModelRelease(guest::Guest& g, Model* model);                                 // sub_8257A270
uint32_t MaterialCount(Model* model, uint32_t shape, int32_t group);              // sub_8257A3D8
Material* ModelMaterial(Model* model, uint32_t shape, uint32_t index, int32_t group);  // sub_8257A420

// Model::RecordShape: returns the chunk's header slot, or 0.
uint32_t ModelRecordShape(guest::Guest& g, Model* model, uint32_t shape, int32_t group,
                          uint32_t set_shaders, uint32_t pixel_color,
                          uint32_t vertex_scale);  // sub_8257AE50
// Model::RecordMaterials (sub_820CEA60): one material group of a car part's
// shape. Returns the chunk's header slot, or 0.
uint32_t ModelRecordMaterials(guest::Guest& g, PartModel* part, uint32_t shape, int32_t group,
                              uint32_t set_shaders);

// The put-off frees counted down, those due freed (PendingFrees::FreeDue, sub_82573DD8).
void FreeDuePendingFrees(guest::Guest& g);
// The draw blocks put off to be freed (sub_8256F1D0, the render service's destructor's).
void FreeDrawBlocks(guest::Guest& g);
// The draw work memory's other half taken (WorkMem::Flip, sub_8256F5F8).
void FlipDrawWorkMemory();
struct PtrList;  // game/std_types.h
// Memory::FreeLater (sub_82574010): the block's free put off; PendingFrees::Clear
// (sub_82573D68): the list's nodes deleted (at exit).
void FreeLater(guest::Guest& g, uint32_t block);
void ClearPendingFrees(guest::Guest& g, PtrList* list);
// The draw globals, vertex declarations and draw work memory set up at boot
// (DrawGlobals::Init, sub_8256F9F8).
void DrawGlobalsInit(guest::Guest& g, uint32_t other_bytes, uint32_t vertices);

void XprConstruct(XPR* xpr);                                     // sub_8257C780
void XprFree(guest::Guest& g, XPR* xpr);                         // sub_8257C9C0, sub_8257CA60
uint32_t XprGetTexture(const XPR* xpr, uint32_t index);          // sub_8257CA30
// XPR::Create's core (the library's replacements around it are
// hooks/texture_library.cpp's CreateXpr): 0, or E_FAIL when the file isn't an
// XPR2.
uint32_t XprCreate(guest::Guest& g, XPR* xpr, uint32_t file);
// XPR::FindTexture (sub_8257C7A0): by name, case-insensitive; 0 for none.
uint32_t XprFindTexture(guest::Guest& g, XPR* xpr, uint32_t name);

// GPU resource header, as far as relocation reads it.
struct GpuResource {
  u32_be common;
  uint8_t unknown_4[20];
  u32_be address;  // Vertex and index buffers' data.
  uint8_t unknown_28[4];
  u32_be base_address;  // A texture's data (above its low 12 bits).
  uint8_t unknown_36[8];
  u32_be mip_info;     // Bits 6-9: the mip level count less 1.
  u32_be mip_address;  // A texture's mips (above its low 12 bits).
};
GUEST_OFFSET(GpuResource, address, 24);
GUEST_OFFSET(GpuResource, base_address, 32);
GUEST_OFFSET(GpuResource, mip_info, 44);
GUEST_OFFSET(GpuResource, mip_address, 48);
// Resource::Relocate (sub_82354B30): its data addresses moved by `base`.
void RelocateResource(guest::Guest& g, GpuResource* resource, uint32_t base);
void XprListConstruct(guest::Guest& g, XPRList* list, int32_t count);  // sub_8257A150

// 0 before they're set.
uint32_t SharedVertexShader(uint32_t pair);  // sub_8256F258
uint32_t SharedPixelShader(uint32_t pair);   // sub_8256F280
uint32_t VertexDeclaration(guest::Guest& g, int32_t first, int32_t second,
                           int32_t third);  // sub_8256F2A8

void SkeletonUpdateNodeMatrices(guest::Guest& g, SkeletonBase* skeleton);  // sub_82581AA8

// PointerVector::reserve (sub_82579E70).
void PointersReserve(guest::Guest& g, PointerVector* vector, uint32_t count);
// std::_Xlen (sub_82579A18, "vector<T> too long") and std::_Xran
// (sub_82579AD8, "invalid vector<T> subscript"): the length and range errors
// thrown.
void ThrowVectorLengthError(guest::Guest& g);
void ThrowVectorRangeError(guest::Guest& g);

// Skinning and morphs (skinning.cpp, models.cpp).
// The skin steps (Skinning::Run's): kind 5 with format 6, 7 or 8; kind 9; kind 10.
void SkinPositions(guest::Guest& g, const SkinningSetUp* set_up);             // sub_825707D8
void SkinTwoStreams(guest::Guest& g, const SkinningSetUp* set_up);            // sub_82570920
void SkinWideSecondStream(guest::Guest& g, const SkinningSetUp* set_up);      // sub_82570B00
void SkinPositionAndNormal(guest::Guest& g, const SkinningSetUp* set_up);     // sub_82570D40
void SkinPositionAndTwoVectors(guest::Guest& g, const SkinningSetUp* set_up); // sub_82570EE8
// The draw command that waits for a worker task, queued on its own (sub_8257A788).
void ModelQueueJobWait(guest::Guest& g, uint32_t job);
// A skinned shape's posed vertices for this frame, on the worker or here (sub_8257A8D0).
void ModelSkinShape(guest::Guest& g, Model* model, uint32_t matrices, uint32_t matrix_count, uint32_t shape);
struct Morph;
// The morphed shape's blended vertices, on the worker or here (sub_8257AA10).
void ModelMorphShape(guest::Guest& g, Model* model, Morph* morph, uint32_t shape);
void ModelSetVinylTextures(PartModel* part, uint32_t first, uint32_t second);  // sub_820CE7B8
void ShadersLoadAll(guest::Guest& g);  // sub_820A0A88
void ScenePoolsMakeA(guest::Guest& g);  // sub_820C3A50
uint32_t PartModelConstruct(guest::Guest& g, PartModel* part);  // sub_820CE6E8
void PartModelDestruct(guest::Guest& g, PartModel* part);  // sub_820CE750
void TextInit(guest::Guest& g);  // sub_8210AEF8
bool TextIsLoaded();  // sub_8220FA18
void TextLoad(guest::Guest& g);  // sub_8210AF20
void ClearPartModel(PartModel* part);
uint32_t RecordShapeDepth(guest::Guest& g, Model* model, uint32_t shape, uint32_t group, uint32_t mask, uint32_t with_alpha);
void SkeletonLocalMatrices(guest::Guest& g, Skeleton* skeleton);
void SkeletonResetPose(guest::Guest& g, Skeleton* skeleton);
void SkeletonSetUp(guest::Guest& g, SkeletonBase* skeleton, uint32_t file, uint32_t matrices, int32_t instances);
void XprListDestruct(guest::Guest& g, XPRList* list);
void SkeletonBind(guest::Guest& g, Skeleton* skeleton, uint32_t file, uint32_t matrices);

// Pointer vectors (PointerVector).
uint32_t PointersClear(PointerVector* vector);  // sub_825768C0: keeps the storage
uint32_t PointersInsert(guest::Guest& g, PointerVector* vector, uint32_t where,
                        uint32_t value);  // sub_82576A48
void PointersPushBack(guest::Guest& g, PointerVector* vector, uint32_t value);  // sub_82576DC0
uint32_t PointersCopyBackward(guest::Guest& g, uint32_t first, uint32_t last,
                              uint32_t to_end);  // sub_82576870

// Boxes and matrices.
void BoxExtend(Box* box, const Vector* point);  // sub_8257CA68
// The box around the array's points (an empty array: the inverted largest box) (sub_8257CB28).
Box* BoxFromPoints(Box* box, const VectorArray* points);
// A perspective projection: f1 the field of view, the aspect, the near and far planes (sub_8257CBC0).
void MatrixPerspective(guest::Guest& g, Matrix* m, double field_of_view, double aspect, double near_plane,
                       double far_plane);
// A view from `eye` towards `target` (sub_8257CC90); `eye` and `up` read 16-byte aligned.
void MatrixLookAt(guest::Guest& g, Matrix* m, const Vector* eye, const Vector* target, const Vector* up);
// Projector::Build (sub_8257CF28): the look-at view times the perspective, times the
// projectors' adjustment.
void ProjectorBuild(guest::Guest& g, Matrix* out, const Vector* eye, const Vector* target,
                    const Vector* up, double field_of_view, double aspect, double near_plane,
                    double far_plane);
// The same with an orthographic projection `width` by `height` (sub_8257CE30).
void OrthoProjectorBuild(guest::Guest& g, Matrix* out, const Vector* eye, const Vector* target,
                         const Vector* up, double width, double height, double near_plane,
                         double far_plane);

// A view's frustum (Frustum::FromMatrix).
struct Frustum {
  Vector planes[6];         // Normal and distance; the last column less and plus x, y and z.
  u32_be sign_masks[6];     // Each plane's normal signs: 1 x, 2 y, 4 z below 0.
  uint8_t unknown_120[8];
  Vector corners[8];        // Where three planes meet.
};
GUEST_SIZE(Frustum, 256);
GUEST_OFFSET(Frustum, sign_masks, 96);
GUEST_OFFSET(Frustum, corners, 128);

// Where three planes meet, w 1; false (out unchanged) when they don't (sub_8257CFE0).
bool PlanesMeet(guest::Guest& g, Vector* out, const Vector* a, const Vector* b, const Vector* c);
void FrustumFromMatrix(guest::Guest& g, Frustum* frustum, const Matrix* m);  // sub_8257D190
// Where the line from `from` to `to` meets the plane, w 1; false when parallel (sub_8257D770).
bool LineMeetsPlane(guest::Guest& g, Vector* out, const Vector* plane, const Vector* to, const Vector* from);
// The planar shadow matrix for a light and the plane through `point` (sub_8257D8F8).
void MatrixShadow(guest::Guest& g, Matrix* out, const Vector* light, const Vector* point, const Vector* normal);

struct CameraPass;  // race_camera.h
// The car scene's light-space perspective shadow projector (sub_8257DFB8):
// the camera's view between the planes y = `top` and y = `bottom`, seen
// from the light along `light_direction`; `view_distance` caps the far
// plane, the projector sits `distance_factor` times the far plane (at least
// `min_distance`) behind the view.
void FitShadowProjector(guest::Guest& g, Matrix* out, const CameraPass* camera,
                        const Vector* light_direction, double top, double bottom,
                        double view_distance, double min_distance, double distance_factor);

// Vector arrays (VectorArray). `value` is a 16-byte item.
uint32_t VectorArraySize(const VectorArray* array);  // sub_8257CB00
void VectorArrayInsertN(guest::Guest& g, VectorArray* array, uint32_t where, uint32_t count,
                        const Vector* value);  // sub_8257DAE0
// The new item's address (sub_8257DE98).
uint32_t VectorArrayInsert(guest::Guest& g, VectorArray* array, uint32_t where, const Vector* value);
void VectorArrayPushBack(guest::Guest& g, VectorArray* array, const Vector* value);  // sub_8257DF08

}  // namespace game
