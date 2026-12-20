// Native models: model loads, XPR lists and materials,
// GPU resource relocation, vertex declarations, shader loads, skeleton
// set-up, shape draw recording and the memory blocks' deferred frees.

#include "base/float_convert.h"
#include "base/settings.h"
#include "game/app.h"
#include "game/archive.h"
#include "game/c_runtime.h"
#include "game/model.h"

#include "game/command_list.h"
#include "game/critical_section.h"
#include "game/matrix_math.h"
#include "game/memory.h"
#include "game/model_animation.h"
#include "game/race_camera.h"
#include "game/render_services.h"
#include "game/scene_points.h"
#include "game/shader_objects.h"
#include "game/start_up.h"
#include "game/std_types.h"
#include "game/threads.h"
#include "guest/kernel/sync.h"
#include "game/vector_unit.h"
#include "hooks/texture_library.h"
#include "renderer/buffers.h"
#include "renderer/device_resources.h"

#include <bit>
#include <climits>
#include <cmath>


namespace {
using game::SkeletonBind;
using game::XprListDestruct;
using game::SkeletonSetUp;
using game::SkeletonResetPose;
using game::SkeletonLocalMatrices;
using game::ClearPartModel;
using game::CommandSlot;
using game::ShaderPairLoad;

using game::Material;
using game::MaterialList;
using game::Mesh;
using game::Matrix;
using game::Model;
using game::NodeFile;
using game::NodeFileView;
using game::NodeRecord;
using game::NodeState;
using game::PartModel;
using game::PointerVector;
using game::PointersClear;
using game::PointersPushBack;
using game::PointersCopyBackward;
using game::CriticalSectionEnter;
using game::PtrList;
using game::PtrListNode;
using game::ShaderPairEntry;
using game::Skeleton;
using game::SkeletonBase;
using game::TrackSet;
using game::VertexWeights;
using game::Vector;
using game::XPR;
using game::XPRList;
using game::XPRRecord;
using game::MaterialCount;
using game::ModelRelease;
using game::SkeletonApplyAnimation;
using game::SkeletonBaseFree;
using game::SkeletonCursorClear;
using game::SkeletonLoadNodeValues;
using game::SharedPixelShader;
using game::SharedVertexShader;
using game::SkeletonNodeCount;
using game::VertexDeclaration;
using game::XprListConstruct;
using game::XprFree;
using guest::AddressOf;
using guest::At;
using guest::Element;
using guest::Guest;
using guest::f32_be;
using guest::i32_be;
using guest::u32_be;

constexpr uint32_t kModelVtable = 0x82069AF8;
constexpr uint32_t kPartModelVtable = 0x8200336C;

constexpr uint32_t kShadersLoaded = 0x826B19B8;  // Cursor into kShaderBuffer.
constexpr uint32_t kShaderBuffer = 0x82694E14;
constexpr uint32_t kSharedShaders = 0x8296DC14;  // Two words.
constexpr uint32_t kSharedVertexShaders = 0x826AF998;
constexpr uint32_t kSharedPixelShaders = 0x826AD978;
constexpr uint32_t kOnPairLoaded = 0x820A08B8;  // Shaders::OnPairLoaded

// File ids within a run are two apart.
struct ShaderRun {
  uint32_t first_file;
  uint32_t first_slot;
  uint32_t count;
};
constexpr ShaderRun kShaderRuns[] = {
    {3, 0, 34},
    {22800, 1000, 6},
    {24256, 2000, 56},
};


// Stream kind tables by the first and third stream types.
constexpr uint32_t kFirstStreamKinds = 0x8264E960;
constexpr uint32_t kThirdStreamKinds = 0x8264E9A8;
constexpr uint32_t kDeclarations = 0x8296DC54;
constexpr uint32_t kDeclarationError = 0x82068D70;  // "...GetVertexDeclaration Error\n"

// Each memory block has a 4 KB header before it. A block whose header
// carries the magic is freed some frames later.
constexpr uint32_t kPendingFrees = 0x8296E1B4;  // A PtrList of headers.
using game::memory::MemoryBlockHeader;
using game::memory::MemoryBlocksLock;
constexpr uint32_t kBlockHeaderBytes = game::memory::kMemoryBlockHeaderBytes;
constexpr uint32_t kMaxListSize = 0x3FFFFFFF;

using game::GpuResource;

// GpuResource::Type (sub_822A3788) values.
constexpr int32_t kResourceVertexBuffer = 1;
constexpr int32_t kResourceIndexBuffer = 2;
constexpr int32_t kResourceTexture = 3;
constexpr int32_t kResourceType8 = 8;
constexpr int32_t kResourceFirstTexture2 = 17;  // 17 to 20: textures too.
constexpr int32_t kResourceLastTexture2 = 20;

constexpr uint32_t kMaxVectorSize = 0x3FFFFFFF;

using game::ScopedLock;

void OperatorDelete(Guest& g, uint32_t block) { game::memory::OperatorDelete(g, block); }
uint32_t NewArray(Guest& g, uint32_t bytes) {
  return game::memory::OperatorNewArray(g, bytes);
}  // operator new[]
void MemoryMove(Guest& g, uint32_t to, uint32_t from, uint32_t bytes) {
  game::crt::MoveMemoryChecked(g, to, bytes, from, bytes);  // memmove_s
}

// --- Memory blocks ---

// PendingFrees::IncSize (sub_82573EF8): a list that would pass the largest
// size raises std::list's length error first, then grows anyway.
void PendingFreesIncSize(Guest& g, PtrList* list, uint32_t count) {
  constexpr uint32_t kListTooLong = 0x82000D3C;  // "list<T> too long"
  guest::StackFrame frame(g.ctx, 176);
  if (kMaxListSize - list->size < count) {
    game::RaiseLogicError(g, frame, kListTooLong);
  }
  list->size += count;
}

void PendingFreesInsert(Guest& g, PtrList* list, PtrListNode* where, uint32_t value) {
  PtrListNode* before = where->previous;
  PtrListNode* node = At<PtrListNode>(game::memory::OperatorNew(g, 12u));  // operator new
  if (node == nullptr) {
    return;
  }
  node->next = where;
  node->previous = before;
  node->value = value;
  PendingFreesIncSize(g, list, 1);
  where->previous = node;
  node->previous->next = node;
}

MemoryBlockHeader* BlockHeader(uint32_t block) {
  if (block == 0) {
    return nullptr;
  }
  MemoryBlockHeader* header = At<MemoryBlockHeader>(block - kBlockHeaderBytes);
  return header->magic == MemoryBlockHeader::kMagic ? header : nullptr;
}

void QueueFree(Guest& g, MemoryBlockHeader* header) {
  PtrList* list = At<PtrList>(kPendingFrees);
  PendingFreesInsert(g, list, list->head, AddressOf(header));
}

}  // namespace

void game::FreeLater(Guest& g, uint32_t block) {
  MemoryBlocksLock lock(g);
  if (MemoryBlockHeader* header = BlockHeader(block)) {
    QueueFree(g, header);
  }
}

namespace {

void FreePhysicalLater(Guest& g, uint32_t block, uint32_t attributes) {
  MemoryBlocksLock lock(g);
  if (MemoryBlockHeader* header = BlockHeader(block)) {
    header->attributes = attributes;
    QueueFree(g, header);
  }
}

// The pending frees counted down once a frame: a header whose count has
// run out is freed by its kind and its node dropped.
void FreeDue(Guest& g) {
  MemoryBlocksLock lock(g);
  PtrList* list = At<PtrList>(kPendingFrees);
  PtrListNode* node = list->head->next;
  while (node != list->head) {
    MemoryBlockHeader* header = At<MemoryBlockHeader>(node->value);
    if (header->countdown != 0) {
      header->countdown -= 1;
      node = node->next;
      continue;
    }
    header->magic = 0;
    switch (uint32_t(header->kind)) {
      case MemoryBlockHeader::kVirtual:
        game::memory::FreeVirtual(g, AddressOf(header), 0, game::memory::kRelease);  // VirtualFree
        break;
      case MemoryBlockHeader::kPhysical:
        game::memory::FreePhysical(AddressOf(header));  // XPhysicalFree
        break;
      case MemoryBlockHeader::kAttributes:
        game::memory::FreeByAttributes(g, AddressOf(header),
                                       uint32_t(header->attributes));  // XMemFree
        break;
      default:
        break;
    }
    PtrListNode* next = node->next;
    if (node != list->head) {
      node->previous->next = next;
      node->next->previous = node->previous;
      OperatorDelete(g, AddressOf(node));
      list->size -= 1;
    }
    node = next;
  }
}

}  // namespace

// A list of the pending frees' kind emptied (the pending frees' at exit):
// every node deleted, the headers left.
void game::ClearPendingFrees(Guest& g, PtrList* list) {
  PtrListNode* node = list->head->next;
  list->head->next = list->head;
  list->head->previous = list->head;
  list->size = 0;
  while (node != list->head) {
    PtrListNode* next = node->next;
    OperatorDelete(g, AddressOf(node));
    node = next;
  }
}

namespace {

// The draw work memory (DrawGlobals::Init, sub_8256F9F8, sets it up): two
// halves, one filled while the other is drawn; each half's three counts are
// cleared when it's taken again. The blocks are put off to be freed with
// the render service.
struct DrawWorkMemory {
  u32_be half;
  u32_be first_count[2];
  u32_be blocks[2];  // 64 bytes a vertex.
  u32_be vertices;   // Each block's.
  u32_be second_count[2];
  u32_be third_count[2];
  u32_be other_blocks[2];
  u32_be other_bytes;  // Each other block's.
};
GUEST_SIZE(DrawWorkMemory, 52);
GUEST_OFFSET(DrawWorkMemory, blocks, 12);
GUEST_OFFSET(DrawWorkMemory, vertices, 20);
GUEST_OFFSET(DrawWorkMemory, second_count, 24);
GUEST_OFFSET(DrawWorkMemory, other_blocks, 40);
constexpr uint32_t kDrawWorkMemory = 0x8296DBE0;

void FreeDrawBlocksLater(Guest& g) {
  DrawWorkMemory* work = At<DrawWorkMemory>(kDrawWorkMemory);
  for (u32_be* block : {&work->other_blocks[0], &work->other_blocks[1], &work->blocks[0],
                        &work->blocks[1]}) {
    if (*block != 0) {
      game::FreeLater(g, *block);
    }
  }
}

// WorkMem::Flip: the other half taken, its counts cleared.
void FlipWorkMemory() {
  DrawWorkMemory* work = At<DrawWorkMemory>(kDrawWorkMemory);
  const uint32_t half = work->half ^ 1;
  work->half = half;
  work->third_count[half] = 0;
  work->second_count[half] = 0;
  work->first_count[half] = 0;
}

uint32_t AllocPhysical(Guest& g, uint32_t bytes, uint32_t attributes) {
  MemoryBlocksLock lock(g);
  const uint32_t pages = (bytes + kBlockHeaderBytes * 2 - 1) & ~(kBlockHeaderBytes - 1);
  MemoryBlockHeader* header =
      At<MemoryBlockHeader>(game::memory::AllocateByAttributes(g, pages, attributes));  // XMemAlloc
  if (header == nullptr) {
    return 0;
  }
  header->kind = MemoryBlockHeader::kAttributes;
  header->magic = MemoryBlockHeader::kMagic;
  header->countdown = 1;
  header->attributes = 0;
  return AddressOf(header) + kBlockHeaderBytes;
}

// --- XPRs ---

}  // namespace

uint32_t game::XprFindTexture(Guest& g, XPR* xpr, uint32_t name) {
  if (xpr->records == 0 || name == 0) {
    return 0;
  }
  for (uint32_t i = 0; i < xpr->record_count; i++) {
    if (game::crt::CompareNoCase(name, Element<XPRRecord>(xpr->records, i)->name) == 0) {  // _stricmp
      return xpr->header + Element<XPRRecord>(xpr->records, i)->offset;
    }
  }
  return 0;
}

namespace {

// --- GPU resource relocation ---

// Moves an address field by `base`, keeping its low bits.
uint32_t Moved(uint32_t field, uint32_t base, uint32_t low_mask) {
  return (((field & ~low_mask) + base) & ~low_mask) | (field & low_mask);
}

uint32_t MipLevelCount(const GpuResource* texture) { return ((texture->mip_info >> 6) & 0xF) + 1; }

void RelocateTexture(GpuResource* texture, uint32_t base, uint32_t mip_base) {
  texture->base_address = Moved(texture->base_address, base, 0xFFF);
  if (MipLevelCount(texture) > 1) {
    texture->mip_address = Moved(texture->mip_address, mip_base, 0xFFF);
  }
}

}  // namespace

void game::RelocateResource(Guest& g, GpuResource* resource, uint32_t base) {
  const int32_t type = int32_t(renderer::device::ResourceType(
      reinterpret_cast<const renderer::device::ResourceHeader*>(resource)));  // GpuResource::Type
  if (type == kResourceVertexBuffer) {
    resource->address = Moved(resource->address, base, 3);
  } else if (type == kResourceIndexBuffer || type == kResourceType8) {
    resource->address = resource->address + base;
  } else if (type == kResourceTexture ||
             (type >= kResourceFirstTexture2 && type <= kResourceLastTexture2)) {
    const uint32_t mip_base = (resource->mip_address & ~0xFFFu) != 0 ? base : 0;
    RelocateTexture(resource, base, mip_base);
  }
}

namespace {

// --- Vertex declarations and shared shaders ---

uint32_t SharedShader(uint32_t table_address, uint32_t pair) {
  const uint32_t table = *At<u32_be>(table_address);
  return table != 0 ? uint32_t(*Element<u32_be>(table, pair)) : 0;
}

// --- Shader loads ---

// The vertex and pixel files go back to back in the shader buffer; the
// pixel file's load callback (Shaders::OnPairLoaded) makes the pair.
void ShadersLoadPair(Guest& g, uint32_t vertex_file, uint32_t pair) {
  const uint32_t pixel_file = vertex_file + 1;
  const uint32_t vertex_size = game::ArchiveAssetSize(vertex_file);  // Archive::GetSize
  const uint32_t pixel_size = game::ArchiveAssetSize(pixel_file);
  u32_be& loaded = *At<u32_be>(kShadersLoaded);
  const uint32_t buffer = *At<u32_be>(kShaderBuffer);
  const uint32_t vertex_to = buffer + loaded;
  const uint32_t pixel_to = buffer + (loaded + vertex_size);
  loaded = loaded + vertex_size + pixel_size;
  ShaderPairLoad* load = At<ShaderPairLoad>(game::memory::OperatorNew(g, 12u));  // operator new
  if (load != nullptr) {
    load->vertex_file = vertex_to;
    load->pixel_file = pixel_to;
    load->pair = pair;
  }
  game::ArchiveLoad(g, vertex_file, vertex_to, 0u, 0u, 0u, 0u);  // Archive::Load
  game::ArchiveLoad(g, pixel_file, pixel_to, kOnPairLoaded, AddressOf(load), 0u, 0u);
}

// --- XPR lists (std::vector of XPR pointers) ---

// std::_Uninitialized_copy of words (sub_825798E8): to 0 copies nothing
// but still counts; returns the copy's end.
uint32_t CopyPointers(uint32_t first, uint32_t last, uint32_t to) {
  for (; first != last; first += 4, to += 4) {
    if (to != 0) {
      *At<u32_be>(to) = *At<u32_be>(first);
    }
  }
  return to;
}

// PointerVector::Allocate (sub_82576800): an overflowing count raises bad_alloc
// first.
uint32_t PointersAllocate(Guest& g, PointerVector*, uint32_t count) {
  return game::AllocateArray(g, count, 4);
}

}  // namespace

void game::PointersReserve(Guest& g, PointerVector* vector, uint32_t count) {
  if (count > kMaxVectorSize) {
    game::ThrowVectorLengthError(g);  // std::_Xlen (throws)
    return;
  }
  if (vector->Capacity() >= count) {
    return;
  }
  const uint32_t storage = PointersAllocate(g, vector, count);
  CopyPointers(vector->first, vector->last, storage);
  uint32_t size = 0;
  if (vector->first != 0) {
    size = vector->Size();
    OperatorDelete(g, vector->first);
  }
  vector->first = storage;
  vector->end = storage + count * 4;
  vector->last = storage + size * 4;
}

namespace {

void FillPointers(uint32_t from, uint32_t to, uint32_t value) {
  for (uint32_t at = from; at != to; at += 4) {
    *At<u32_be>(at) = value;
  }
}

void PointersInsertN(Guest& g, PointerVector* vector, uint32_t where, uint32_t count,
                     uint32_t value) {
  if (count == 0) {
    return;
  }
  const uint32_t capacity = vector->Capacity();
  if (kMaxVectorSize - vector->Size() < count) {
    game::ThrowVectorLengthError(g);  // std::_Xlen (throws)
    return;
  }

  if (capacity < vector->Size() + count) {
    // Grows by half (none past the limit), at least to the new size.
    const uint32_t growth = capacity >> 1;
    uint32_t new_capacity = kMaxVectorSize - growth >= capacity ? growth + capacity : 0;
    if (new_capacity < vector->Size() + count) {
      new_capacity = vector->Size() + count;
    }
    const uint32_t storage = PointersAllocate(g, vector, new_capacity);
    const uint32_t front = uint32_t(int32_t(where - vector->first) >> 2);
    const uint32_t copies = storage + front * 4;
    if (front != 0) {
      MemoryMove(g, storage, vector->first, front * 4);
    }
    FillPointers(copies, copies + count * 4, value);
    const uint32_t back = uint32_t(int32_t(vector->last - where) >> 2);
    if (back != 0) {
      MemoryMove(g, copies + count * 4, where, back * 4);
    }
    const uint32_t new_size = vector->Size() + count;
    if (vector->first != 0) {
      OperatorDelete(g, vector->first);
    }
    vector->first = storage;
    vector->end = storage + new_capacity * 4;
    vector->last = storage + new_size * 4;
    return;
  }

  const uint32_t last = vector->last;
  const uint32_t tail = uint32_t(int32_t(last - where) >> 2);
  if (tail < count) {
    if (tail != 0) {
      MemoryMove(g, where + count * 4, where, tail * 4);
    }
    const uint32_t beyond = count - uint32_t(int32_t(vector->last - where) >> 2);
    FillPointers(vector->last, vector->last + beyond * 4, value);
    const uint32_t old_last = vector->last;
    vector->last = old_last + count * 4;
    FillPointers(where, old_last, value);
    return;
  }

  const uint32_t bytes = count * 4;
  MemoryMove(g, last, last - bytes, bytes);
  vector->last = last + bytes;
  PointersCopyBackward(g, where, last - bytes, last);
  FillPointers(where, where + bytes, value);
}


void PointersAssign(Guest& g, PointerVector* vector, uint32_t count, uint32_t value) {
  PointersClear(vector);
  PointersInsertN(g, vector, vector->first, count, value);
}

// --- Models ---

// Return addresses for Mesh::Parse's copies; the memcpy wrapper logs its callers.
constexpr uint32_t kParseHeaderCopyReturn = 0x8257BDB0;
constexpr uint32_t kParseVertexCopyReturn = 0x8257C080;
constexpr uint32_t kVersionError = 0x82069BC8;     // "Version Error %x\n"
constexpr uint32_t kPhysicalAllocError = 0x82069BA8;  // "XPhysicalAllocEx Error 0x%x\n"


void RelocateBuffer(Guest& g, game::GpuBuffer* buffer, uint32_t base) {
  RelocateResource(g, At<GpuResource>(AddressOf(buffer)), base);
}

// Mesh::Parse
void MeshParse(Guest& g, Model* model, uint32_t file_address) {
  game::MeshFile* file = At<game::MeshFile>(file_address);
  if (file->version != game::MeshFile::kVersion) {
    game::crt::Print(g, kVersionError, uint32_t(file->version));  // DebugPrint
  }
  MeshLoadShaders(g, model, At<game::ShaderSection>(file_address + file->shaders));

  model->header_copy =
      game::memory::AllocateBlock(g, uint32_t(file->header_bytes));  // Memory::AllocVirtual
  {
    guest::ReturnAddress from(g, kParseHeaderCopyReturn);
    renderer::Memcpy(g, model->header_copy, file_address, uint32_t(file->header_bytes));  // memcpy
  }
  const uint32_t header_address = model->header_copy;
  game::MeshFileHeader* header = At<game::MeshFileHeader>(header_address);
  model->header = header_address;
  model->header_sections[0] = header_address + header->section_offsets[0];
  model->header_sections[1] = header_address + header->section_offsets[1];
  model->meshes = header_address + header->section_offsets[2];
  model->header_section_44 = header_address + header->section_offsets[3];
  model->header_count_0 = header->counts[0];
  model->header_count_1 = header->counts[1];
  model->shape_count = header->counts[2];
  model->header_count_3 = header->counts[3];
  auto shape_count = [&] { return int32_t(uint32_t(model->shape_count)); };

  // Offsets into the header copy become addresses.
  for (int32_t i = 0; i < shape_count(); i++) {
    Mesh* mesh = model->MeshAt(i);
    mesh->materials.address = mesh->materials.address + model->header_copy;
    mesh->weights.address = mesh->weights.address + model->header_copy;
    mesh->unknown_400 = mesh->unknown_400 + model->header_copy;
    mesh->unknown_404 = mesh->unknown_404 + model->header_copy;
    VertexWeights* weights = model->MeshAt(i)->weights;
    const uint32_t counts = weights->counts;
    const uint32_t values = weights->weights;
    const uint32_t bones = weights->bones;
    weights->counts = counts + model->header_copy;
    weights->weights = values + model->header_copy;
    weights->bones = bones + model->header_copy;
  }
  // Materials' +384.
  for (int32_t i = 0; i < shape_count(); i++) {
    for (int32_t m = 0; m < int32_t(uint32_t(model->MeshAt(i)->materials->count)); m++) {
      u32_be& word = model->MeshAt(i)->materials->materials[m].unknown_384;
      word = model->header_copy + word;
    }
  }

  auto section = [&](uint32_t offset) { return model->header_copy + offset; };
  if (At<game::MeshFileHeader>(model->header)->has_skeleton != 0) {
    if (file->skeleton != 0) {
      SkeletonBind(g, model->SkeletonObject(), section(file->skeleton), 0);
    }
    if (file->node_values != 0) {
      SkeletonLoadNodeValues(model->SkeletonObject(), section(file->node_values));
    }
    if (file->float_tracks[0] != 0) {
      game::TrackSetSetupFloat(g, &model->tracks[1], section(file->float_tracks[0]));
    }
    if (file->float_tracks[1] != 0) {
      game::TrackSetSetupFloat(g, &model->tracks[2], section(file->float_tracks[1]));
    }
    if (file->tracks_32 != 0) {
      game::TrackSetSetup32(g, &model->tracks[3], section(file->tracks_32));
    }
    if (file->tracks_208 != 0) {
      game::TrackSetSetup208(g, &model->tracks[4], section(file->tracks_208));
    }
  }
  game::TrackSetSetupFloat4(g, &model->tracks[0], section(file->float4_tracks));

  if (model->shape_count == 0) {
    return;
  }
  const uint32_t data_in_file = file_address + file->header_bytes;
  model->vertex_data =
      game::memory::AllocatePhysicalBlock(g, uint32_t(file->vertex_data_bytes), 0u, -1, 4u,
                                          0x404u);  // Memory::AllocPhysicalEx
  if (model->vertex_data == 0) {
    game::DebugPrintf(g, kPhysicalAllocError, 0u);  // DebugPrint
  }
  {
    guest::ReturnAddress from(g, kParseVertexCopyReturn);
    renderer::Memcpy(g, model->vertex_data, data_in_file,
           uint32_t(file->vertex_data_bytes));  // memcpy
  }
  // A skinned mesh has only the first buffer.
  auto move_data = [&](u32_be& data) {
    data = data - file->header_bytes;
    data = model->vertex_data + data;
  };
  for (int32_t i = 0; i < shape_count(); i++) {
    move_data(model->MeshAt(i)->vertex_data);
    RelocateBuffer(g, &model->MeshAt(i)->streams[0], model->vertex_data);
    if (model->MeshAt(i)->skinned != 1) {
      move_data(model->MeshAt(i)->stream_data);
      RelocateBuffer(g, &model->MeshAt(i)->streams[1], model->vertex_data);
      move_data(model->MeshAt(i)->stream2_data);
      RelocateBuffer(g, &model->MeshAt(i)->streams[2], model->vertex_data);
    }
    for (int32_t m = 0; m < int32_t(uint32_t(model->MeshAt(i)->materials->count)); m++) {
      RelocateBuffer(g, &model->MeshAt(i)->materials->materials[m].index_buffer,
                     model->vertex_data);
    }
  }
}

// Rounds to thousandths as the game does: a fused x 1000 + 0.5, truncated
// to its unsigned low word, then x 0.001.
float QuantizeWeight(float weight) {
  const double scaled = double(float(std::fma(double(weight), 1000.0, 0.5)));
  const int64_t truncated = base::TruncateToInt64(scaled);
  const float whole = float(double(uint32_t(truncated)));
  return float(double(whole) * double(0.001f));
}

// A vertex's last weight is 1 less the sum of the others, per axis.
void NormalizeWeights(Model* model) {
  for (uint32_t shape = 0; shape < model->shape_count; shape++) {
    Mesh* mesh = model->MeshAt(shape);
    if (mesh->skinned != 1) {
      continue;
    }
    VertexWeights* block = mesh->weights;
    uint32_t weight = block->weights;
    for (uint32_t vertex = 0; vertex < block->vertex_count; vertex++) {
      const u32_be& count = *Element<u32_be>(block->counts, vertex);
      float sum_x = 0.0f;
      float sum_y = 0.0f;
      float sum_z = 0.0f;
      if (count != 1) {
        for (uint32_t i = 0; i < count - 1; i++, weight += sizeof(Vector)) {
          Vector* w = At<Vector>(weight);
          const float x = QuantizeWeight(w->x);
          const float y = QuantizeWeight(w->y);
          const float z = QuantizeWeight(w->z);
          w->x = x;
          sum_x = float(double(x) + double(sum_x));
          w->y = y;
          sum_y = float(double(y) + double(sum_y));
          w->z = z;
          sum_z = float(double(z) + double(sum_z));
        }
      }
      Vector* last = At<Vector>(weight);
      last->x = float(1.0 - double(sum_x));
      last->y = float(1.0 - double(sum_y));
      last->z = float(1.0 - double(sum_z));
      weight += sizeof(Vector);
    }
  }
}

// Mesh +396.
MaterialList* Materials(Model* model, uint32_t shape) { return model->MeshAt(shape)->materials; }

// --- Skeletons over a node file ---

void NodeFileViewOf(NodeFileView* view, uint32_t file_address) {
  NodeFile* file = At<NodeFile>(file_address);
  view->file = file;
  view->nodes = At<NodeRecord>(file_address + file->offsets[0]);
  view->translations = file_address + file->offsets[1];
  view->angles = file_address + file->offsets[2];
  view->scales = file_address + file->offsets[3];
  view->unknown_20 = file_address + file->offsets[4];
  view->matrices = file_address + file->offsets[5];
  view->unknown_28 = file_address + file->offsets[6];
  const uint32_t unknown_32 = file_address + file->offsets[7];
  view->unknown_32 = unknown_32;
  view->unknown_36 = unknown_32 + 16;
  view->faces = file_address + file->offsets[8];
  view->node_minus_bone_count = file->node_count - file->bone_count;
}

// Counted arrays have a 16-byte header; 0xFFFFFFFF on overflow, as the game asks.
uint32_t CountedArraySize(uint32_t count, uint32_t bytes, uint32_t max) {
  if (count > max) {
    return 0xFFFFFFFF;
  }
  const uint32_t values = count * bytes;
  return values <= 0xFFFFFFEFu ? values + 16 : 0xFFFFFFFF;
}

uint32_t NewCountedArray(Guest& g, uint32_t count, uint32_t bytes, uint32_t max) {
  const uint32_t block = NewArray(g, CountedArraySize(count, bytes, max));
  if (block == 0) {
    return 0;
  }
  *At<u32_be>(block) = count;
  return block + 16;
}

// The rest stays as operator new[] leaves it.
void SetRowEnds(Matrix* matrix) {
  matrix->right.w = 1.0f;
  matrix->up.w = 1.0f;
  matrix->forward.w = 1.0f;
  matrix->position.w = 1.0f;
}


void MultiplyInto(Guest& g, Matrix* matrix, Matrix* by) {
  game::MatrixMultiply(g, matrix, matrix, by);  // Matrix::Multiply
}

// --- Skeleton::LocalMatrices ---

// The rotation builders write their matrix at frame +208.
constexpr uint32_t kLocalMatricesFrame = 384;
constexpr uint32_t kRotationOffset = 208;

constexpr float kInverseTwoPi = std::bit_cast<float>(0x3E22F983u);  // 0x82001F7C
constexpr float kTwoPi = std::bit_cast<float>(0x40C90FDBu);         // 0x82001F80
constexpr uint32_t kPiBits = 0x40490FDB;

// Wraps into [-pi, pi] with the game's exact float steps.
float WrapAngle(float angle) {
  const float half_turn = std::bit_cast<float>((std::bit_cast<uint32_t>(angle) & 0x80000000u) | kPiBits);
  const float shifted = float(double(half_turn) + double(angle));
  const float turns = float(double(shifted) * double(kInverseTwoPi));
  const float whole = float(double(int64_t(base::TruncateToInt32(double(turns)))));
  return float(-std::fma(double(whole), double(kTwoPi), -double(angle)));
}

const Matrix kIdentity{{1.0f, 0.0f, 0.0f, 0.0f},
                       {0.0f, 1.0f, 0.0f, 0.0f},
                       {0.0f, 0.0f, 1.0f, 0.0f},
                       {0.0f, 0.0f, 0.0f, 1.0f}};

// X, Y, Z rotations, then the file's matrix. `angle(k)` is read when its
// turn comes.
template <typename Angle>
void TurnMatrix(Guest& g, Matrix* matrix, Matrix* rotation, Angle angle, Matrix* by) {
  game::MatrixRotationX(g, rotation, double(angle(0)));  // Matrix::RotateX
  MultiplyInto(g, matrix, rotation);
  game::MatrixRotationY(g, rotation, double(angle(1)));  // Matrix::RotateY
  MultiplyInto(g, matrix, rotation);
  game::MatrixRotationZ(g, rotation, double(angle(2)));  // Matrix::RotateZ
  MultiplyInto(g, matrix, rotation);
  MultiplyInto(g, matrix, by);
}

// --- Model::RecordShape ---

constexpr uint32_t kCommandList = 0x8296DD78;  // Holds the list's address.
// Render state 3 by material blend index; the defaults restore constants
// after a draw that set its own.
constexpr uint32_t kBlendTable = 0x8264EC14;
constexpr uint32_t kDefaultVertexScale = 0x8264EA80;
constexpr uint32_t kDefaultPixelColor = 0x8264EA90;

// Command ids and constant register descriptors.
constexpr uint32_t kRenderStates = 1;
constexpr uint32_t kSamplerStates = 2;
constexpr uint32_t kBlendState = 3;
constexpr uint32_t kTextures = 4;
constexpr uint32_t kShaderConstants = 7;
constexpr uint32_t kVertexShader = 8;
constexpr uint32_t kPixelShader = 9;
constexpr uint32_t kChunkHeader = 10;
constexpr uint32_t kVertexStreams = 11;
constexpr uint32_t kIndexBuffer = 12;
constexpr uint32_t kDraw = 18;
constexpr uint32_t kWaitForJob = 22;  // The draw waits for a worker task (the skin or morph).
constexpr uint32_t kChunkEnd = 36;
constexpr uint32_t kVertexConstantsC9 = 0x00010905;   // Five vertex constants from c9.
constexpr uint32_t kPixelConstantsC63 = 0x01013F05;   // Five pixel constants from c63.
constexpr uint32_t kVertexConstantC86 = 0x00015601;   // One vertex constant, c86.
constexpr uint32_t kPixelConstantC76 = 0x01014C01;    // One pixel constant, c76.


// The model's draw hook gets the blend index's address and may change it.
constexpr uint32_t kRecordShapeFrame = 304;
struct RecordShapeFrame {
  uint8_t linkage[80];
  i32_be blend;
  u32_be vertex_scale_default;  // kDefaultVertexScale's address.
  u32_be pixel_color_default;   // kDefaultPixelColor's address.
  u32_be header;                // Chunk header slot.
  f32_be texture_z[4];          // Pixel c67.
  Vector vertex_scale;          // Vertex c86, built here.
};
GUEST_OFFSET(RecordShapeFrame, blend, 80);
GUEST_OFFSET(RecordShapeFrame, texture_z, 96);
GUEST_OFFSET(RecordShapeFrame, vertex_scale, 112);

// Rereads the list's address each time.
CommandSlot* Slots(Guest& g, uint32_t count) {
  return At<CommandSlot>(game::CommandListTake(g, At<game::CommandList>(uint32_t(*At<u32_be>(kCommandList))), count));  // CommandList::AllocateSlots
}
CommandSlot* Put(Guest& g, uint32_t w0, uint32_t w1) {
  CommandSlot* slot = Slots(g, 1);
  slot->words[0] = w0;
  slot->words[1] = w1;
  return slot;
}
CommandSlot* Put(Guest& g, uint32_t w0, uint32_t w1, uint32_t w2) {
  CommandSlot* slot = Put(g, w0, w1);
  slot->words[2] = w2;
  return slot;
}
void CopySlot(CommandSlot* slot, uint32_t from) { *slot = *At<CommandSlot>(from); }

// Two streams for two-stream types, plus the wait for the skin task when skinned.
void RecordStreams(Guest& g, Mesh* mesh, uint32_t stream_1, uint32_t stream_2) {
  const bool two_streams = mesh->stream_type_1 == 9 || mesh->stream_type_1 == 10 ||
                           mesh->stream_type_2 == 6;
  Put(g, kVertexStreams, two_streams ? 2 : 3, 0);
  CommandSlot* slot = Put(g, 0, AddressOf(&mesh->streams[0]), 0);
  slot->words[3] = mesh->stream_stride_0;
  slot = Put(g, 1, stream_1, 0);
  slot->words[3] = mesh->stream_stride_1;
  if (!two_streams) {
    slot = Put(g, 2, stream_2, 0);
    slot->words[3] = mesh->stream_stride_2;
  }
  if (mesh->skinned == 1) {
    const VertexWeights* weights = mesh->weights;
    if (weights->skin_job != 0) {
      Put(g, kWaitForJob, 1, 0);
      CommandSlot* indices = Slots(g, 1);
      indices->words[1] = weights->skin_job;
      indices->words[2] = 1;
    }
  }
}

// --- Model::RecordMaterials (a car part's shape) ---

// kSharedEnvironmentTexture is 0 when the model's XPR list gives it.
constexpr uint32_t kPartBlendTable = 0x825F1854;
constexpr uint32_t kSharedEnvironmentTexture = 0x8296DD50;
constexpr uint32_t kNoRenderState48 = 0x826B4DE4;
constexpr uint32_t kSwapCullModes = 0x826B4DE0;

constexpr uint32_t kPairVinyl = 1000;
constexpr uint32_t kPairProviderTexture = 1001;
constexpr uint32_t kPairTextureAndVinyl = Material::kPairTextureAndVinyl;
constexpr uint32_t kPairReplaced = 1003;
constexpr uint32_t kPairVinylLike1000 = 1004;
constexpr uint32_t kPairForced = 1005;

// Material categories with a texture of their own source.
constexpr int32_t kCategoryPartTexture = 3;
constexpr int32_t kCategoryRenderTarget = 5;

uint32_t ListTexture(Guest& g, Model* model, uint32_t xpr, uint32_t id) {
  return g.CallVirtual(At<XPRList>(model->texture_provider.address), game::XPRList::kTextureSlot, xpr, id);  // XPRList::Texture
}

// Sampler states 0 and 4 per sampler.
void RecordSamplerStates(Guest& g, Material* material, int32_t count) {
  Put(g, kSamplerStates, uint32_t(count) * 2, 0);
  for (int32_t t = 0; t < count; t++) {
    Put(g, uint32_t(t), 0, *Element<u32_be>(AddressOf(material->sampler_state_0), t));
    Put(g, uint32_t(t), 4, *Element<u32_be>(AddressOf(material->sampler_state_4), t));
  }
}

// `texture(t)` is called in sampler order.
template <typename Texture>
void RecordTextures(Guest& g, Material* material, Texture texture) {
  Put(g, kTextures, uint32_t(int32_t(material->texture_count)), 0);
  for (int32_t t = 0; t < material->texture_count; t++) {
    const uint32_t value = texture(t);
    Put(g, uint32_t(t), value);
  }
  RecordSamplerStates(g, material, material->texture_count);
}

void RecordPartTextures(Guest& g, PartModel* part, Material* material) {
  Model* model = &part->model;
  const uint32_t shared = material->shared_pair;
  if ((model->texture_provider.address == 0 || material->texture_count == 0) && shared == 0) {
    Put(g, kTextures, 4, 0);
    for (uint32_t t = 0; t < 4; t++) {
      Put(g, t, 0);
    }
    return;
  }
  auto list_texture = [&](int32_t t) {
    return ListTexture(g, model, *Element<u32_be>(AddressOf(material->texture_xprs), t),
                       *Element<u32_be>(AddressOf(material->texture_ids), t));
  };
  auto single = [&](uint32_t texture) {
    Put(g, 0, texture);
    RecordSamplerStates(g, material, 1);
  };
  if (shared != 0) {
    switch (shared) {
      case kPairVinyl:
      case kPairVinylLike1000:
        Put(g, kTextures, 1, 0);
        single(part->vinyl_textures[0]);
        return;
      case kPairProviderTexture: {
        const uint32_t texture = list_texture(0);
        Put(g, kTextures, 1, 0);
        single(texture);
        return;
      }
      case kPairTextureAndVinyl: {
        const uint32_t texture = list_texture(0);
        Put(g, kTextures, 2, 0);
        Put(g, 0, texture);
        Put(g, 1, part->vinyl_textures[0]);
        RecordSamplerStates(g, material, 2);
        return;
      }
      case kPairReplaced:
        if (part->unknown_452[2] != 0 && int32_t(material->texture_ids[0]) == part->unknown_436) {
          RecordTextures(g, material, [&](int32_t t) {
            const uint32_t id = *Element<u32_be>(AddressOf(material->texture_ids), t);
            if (int32_t(id) == part->unknown_436) {
              return uint32_t(part->unknown_452[2]);
            }
            return ListTexture(g, model, *Element<u32_be>(AddressOf(material->texture_xprs), t), id);
          });
        } else {
          Put(g, kTextures, 1, 0);
          single(list_texture(0));
        }
        return;
      default:
        return;  // The other shared pairs have no textures.
    }
  }
  const int32_t category = material->category;
  if (category == kCategoryPartTexture) {
    if (part->unknown_452[0] != 0 && material->texture_count == 1) {
      Put(g, kTextures, 1, 0);
      single(part->unknown_452[0]);
      return;
    }
  } else if (category == kCategoryRenderTarget) {
    if (material->texture_count == 1) {
      Put(g, kTextures, 1, 0);
      CommandSlot* slot = Slots(g, 1);
      slot->words[0] = 0;
      slot->words[1] = (game::CameraPassesRenderTarget(0));  // CameraPasses::RenderTarget
      RecordSamplerStates(g, material, 1);
      return;
    }
  } else if (part->unknown_432 != 0 && part->unknown_452[1] != 0) {
    RecordTextures(g, material, [&](int32_t) { return uint32_t(part->unknown_452[1]); });
    return;
  } else if (part->unknown_452[2] != 0 && int32_t(material->texture_ids[0]) == part->unknown_436) {
    RecordTextures(g, material, [&](int32_t) { return uint32_t(part->unknown_452[2]); });
    return;
  }
  RecordTextures(g, material, list_texture);
}

}  // namespace

// Model::RecordMaterials: one material group of a car part's shape. Part
// +440 forces shared pair 1005; 1004 draws with 1000's shaders. Returns
// the chunk's header slot, or 0.
uint32_t game::ModelRecordMaterials(Guest& g, PartModel* part, uint32_t shape, int32_t group,
                              uint32_t set_shaders) {
  Model* model = &part->model;
  if (MaterialCount(model, shape, group) == 0) {
    return 0;
  }

  Mesh* mesh = Element<Mesh>(model->meshes, shape);
  uint32_t stream_1 = AddressOf(&mesh->streams[1]);
  uint32_t stream_2 = AddressOf(&mesh->streams[2]);
  if (mesh->skinned == 1) {
    stream_1 = mesh->skin_stream_1;
    stream_2 = mesh->skin_stream_2;
  }
  game::CommandListOpenChunk(g, At<game::CommandList>(uint32_t(*At<u32_be>(kCommandList))));  // CommandList::BeginChunk
  CommandSlot* header = Slots(g, 1);
  header->words[0] = kChunkHeader;
  header->words[1] = 1;
  header->words[2] = 0;
  CommandSlot* declaration = Slots(g, 1);
  declaration->words[0] =
      VertexDeclaration(g, int32_t(uint32_t(mesh->stream_type_0)), int32_t(uint32_t(mesh->stream_type_1)),
                        int32_t(uint32_t(mesh->stream_type_2)));
  RecordStreams(g, mesh, stream_1, stream_2);

  const uint32_t first = AddressOf(Materials(model, shape)->InGroup(0, group == 0 ? 0 : 1));
  for (int32_t index = 0; index < int32_t(MaterialCount(model, shape, group)); index++) {
    Material* material = Element<Material>(first, index);
    // Pixel c67; textures past the fourth go unused.
    f32_be texture_z[4] = {1.0f, 1.0f, 1.0f, 1.0f};

    if (set_shaders != 0) {
      const uint32_t shared = material->shared_pair;
      if (shared == 0 && part->unknown_440 == 0) {
        ShaderPairEntry* pair = Element<ShaderPairEntry>(model->shader_pairs, material->shader_pair);
        Put(g, kVertexShader, 1, 0);
        Slots(g, 1)->words[0] = pair->vertex;
        Put(g, kPixelShader, 1, 0);
        Slots(g, 1)->words[0] =
            Element<ShaderPairEntry>(model->shader_pairs, material->shader_pair)->pixel;
      } else {
        const bool forced = part->unknown_440 != 0;
        const bool by_field = !forced && shared != kPairVinylLike1000;
        const uint32_t pair = forced ? kPairForced : shared == kPairVinylLike1000 ? kPairVinyl : 0;
        Put(g, kVertexShader, 1, 0);
        CommandSlot* slot = Slots(g, 1);
        slot->words[0] = SharedShader(kSharedShaders, by_field ? uint32_t(material->shared_pair) : pair);
        Put(g, kPixelShader, 1, 0);
        slot = Slots(g, 1);
        slot->words[0] = SharedShader(kSharedShaders + 4, by_field ? uint32_t(material->shared_pair) : pair);
      }
    }

    Put(g, kBlendState, 1, 0);
    CommandSlot* blend = Slots(g, 1);
    blend->words[0] = 0;
    blend->words[1] = *Element<u32_be>(kPartBlendTable, uint32_t(int32_t(material->blend)));

    // Vertex c9-c13.
    Put(g, kShaderConstants, 5, kVertexConstantsC9);
    CommandSlot* constants = Slots(g, 5);
    for (int32_t t = 0; t < 4; t++) {
      Vector* color = Element<Vector>(AddressOf(constants), t);
      color->x = 0.0f;
      color->y = 0.0f;
      color->z = 0.0f;
      color->w = 1.0f;
      texture_z[t] = material->texture_color_z[t];
    }
    for (int32_t t = 0; t < material->texture_count; t++) {
      Vector* color = Element<Vector>(AddressOf(constants), t);
      const int32_t id = *Element<i32_be>(AddressOf(material->texture_colors), t);
      float z;
      if (id != -1) {
        color->x = Element<Vector>(model->tracks[0].values, id)->x;
        color->y = Element<Vector>(model->tracks[0].values, id)->y;
        z = Element<Vector>(model->tracks[0].values, id)->z;
      } else {
        color->x = 0.0f;
        color->y = 0.0f;
        color->z = 0.0f;
        color->w = 1.0f;
        z = *Element<f32_be>(AddressOf(material->texture_color_z), t);
      }
      if (t < 4) {
        texture_z[t] = z;
      }
    }
    *Element<Vector>(AddressOf(constants), 4) = material->vertex_color;

    // Pixel c63-c67.
    Put(g, kShaderConstants, 5, kPixelConstantsC63);
    CommandSlot* pixel = Slots(g, 5);
    *Element<Vector>(AddressOf(pixel), 0) = material->color_64;
    *Element<Vector>(AddressOf(pixel), 1) = material->color_80;
    Vector* c65 = Element<Vector>(AddressOf(pixel), 2);
    *c65 = material->color_16;
    *Element<Vector>(AddressOf(pixel), 3) = material->color_32;
    c65->w = material->color_80.z;
    Vector* c67 = Element<Vector>(AddressOf(pixel), 4);
    c67->x = texture_z[0];
    c67->y = texture_z[1];
    c67->z = texture_z[2];
    c67->w = texture_z[3];

    // Cull modes 2 and 6 swap when kSwapCullModes is on.
    if (group == 0) {
      Put(g, kRenderStates, 1, 0);
      Put(g, 96, material->has_alpha != 0 ? 1 : 0);
    }
    Put(g, kRenderStates, 3, 0);
    Put(g, 48, *At<u32_be>(kNoRenderState48) != 0 ? 0 : 1);
    Put(g, 100, material->render_state_100);
    const uint32_t cull = material->cull_mode;
    if (*At<u32_be>(kSwapCullModes) != 0 && (cull == 2 || cull == 6)) {
      CommandSlot* slot = Slots(g, 1);
      slot->words[0] = 56;
      slot->words[1] = material->cull_mode == 2 ? 6 : 2;
    } else {
      Put(g, 56, material->cull_mode);
    }

    RecordPartTextures(g, part, material);

    // Environment texture on sampler 6.
    const int32_t category = material->category;
    if ((material->flags & 4) || material->shared_pair == 0 || category == 1 || category == 2 ||
        category == 7 || category == 9 || category == 10) {
      uint32_t texture = *At<u32_be>(kSharedEnvironmentTexture);
      if (texture == 0) {
        texture = g.CallVirtual(At<XPRList>(model->texture_provider.address), game::XPRList::kTexture2Slot, int32_t(material->environment_xpr),
                                int32_t(material->environment_texture));  // XPRList::EnvironmentTexture
      }
      Put(g, kTextures, 1, 0);
      Put(g, 6, texture);
      Put(g, kSamplerStates, 3, 0);
      Put(g, 6, 16, 4);
      Put(g, 6, 20, 4);
      Put(g, 6, 36, 3);
    }

    Put(g, kIndexBuffer, 1, 0);
    Slots(g, 1)->words[0] = AddressOf(&material->index_buffer);
    Put(g, kDraw, 1, 0);
    CommandSlot* draw = Slots(g, 1);
    draw->words[0] = material->draw_word_0;
    draw->words[1] = 0;  // Two halfwords, both 0.
    draw->words[2] = material->draw_word_8;
  }
  Put(g, kChunkEnd, 0, 0);
  game::CommandListCloseChunk(At<game::CommandList>(uint32_t(*At<u32_be>(kCommandList))));  // CommandList::EndChunk
  return AddressOf(header);
}

namespace {

// --- Per-frame vertex ring ---

// Posed vertices of skinned meshes, written by CPU skinning (sub_82571858)
// with plain stores. Two halves, one per frame; `half` flips elsewhere.
struct DynamicVertices {
  u32_be half;
  uint8_t unknown_4[20];
  u32_be headers_used[2];
  u32_be bytes_used[2];
  u32_be data[2];
  u32_be capacity;  // Bytes in each half.
};
GUEST_OFFSET(DynamicVertices, headers_used, 24);
GUEST_OFFSET(DynamicVertices, bytes_used, 32);
GUEST_OFFSET(DynamicVertices, data, 40);
GUEST_OFFSET(DynamicVertices, capacity, 48);
GUEST_SIZE(DynamicVertices, 52);

constexpr uint32_t kDynamicVertices = 0x8296DBE0;  // writable
constexpr uint32_t kDynamicHeaders = 0x82959BE0;   // writable
constexpr uint32_t kDynamicHeaderBytes = 32;
constexpr uint32_t kDynamicHeadersPerHalf = 1280;
constexpr uint32_t kDynamicAlignment = 128;
constexpr uint32_t kDynamicSpaceError = 0x82068DBC;    // Half is full.
constexpr uint32_t kDynamicHeadersError = 0x82068DB0;  // Headers used up.
constexpr uint32_t kDynamicVerticesAllocate = 0x82570568;
// Skinned and morphed shapes.
constexpr uint32_t kSkinTaskMaker = 0x8296DD70;   // The worker pool's skin task maker (0 for none).
constexpr uint32_t kMorphTaskMaker = 0x8296DD74;  // Its morph task maker.
constexpr uint32_t kMakeTaskSlot = 1;             // PoolMaker::Make
constexpr uint32_t kJobWaitKey = 0x8296DD64;      // The render queue key of the task waits.
constexpr uint32_t kRenderQueue = 0x8296DD7C;     // Holds the render queue.
// SkinShape's frame: the set-up's address goes to the maker or Skinning::Run.
constexpr uint32_t kSkinShapeFrame = 224;
constexpr uint32_t kSkinSetUpOffset = 80;
// The originals' frames, kept for their callees.
constexpr uint32_t kMorphShapeFrame = 128;
constexpr uint32_t kQueueJobWaitFrame = 144;

// DynamicVertices::Allocate (sub_82570568). When full, the game prints its
// error and returns the half's start without a header; kept as is.
// The space is marked written for the renderer, whose mirrors otherwise
// only see memcpy's writes (stale cockpit charms, the only skinned meshes).
// Skinning fills it before the frame's list is replayed.
uint32_t DynamicVerticesAllocate(Guest& g, u32_be* header_out, uint32_t bytes) {
  DynamicVertices* ring = At<DynamicVertices>(kDynamicVertices);
  const uint32_t half = ring->half;
  const uint32_t start = ring->bytes_used[half];
  const uint32_t headers = ring->headers_used[half];
  if (start + bytes >= ring->capacity) {
    game::DebugPrintf(g, kDynamicSpaceError);  // DebugPrint
    return ring->data[half];
  }
  if (headers >= kDynamicHeadersPerHalf) {
    game::DebugPrintf(g, kDynamicHeadersError);  // DebugPrint
    return ring->data[half];
  }
  const uint32_t header =
      kDynamicHeaders + (half * kDynamicHeadersPerHalf + headers) * kDynamicHeaderBytes;
  renderer::device::FillVertexBufferHeader(At<renderer::device::VertexBufferHeader>(header), bytes,
                                           0u, start);  // XGSetVertexBufferHeader
  RelocateResource(g, At<GpuResource>(header), ring->data[half]);
  ring->headers_used[half] = headers + 1;
  const uint32_t end = start + bytes;
  ring->bytes_used[half] = (end + kDynamicAlignment - 1) & ~(kDynamicAlignment - 1);
  *header_out = header;

  const uint32_t vertices = ring->data[half] + start;
  renderer::Buffers_RecordWrite(vertices, bytes, kDynamicVerticesAllocate);
  return vertices;
}

}  // namespace

// --- model.h ---

namespace game {

// Model::QueueJobWait: a chunk of its own with the command that has the
// draws wait for the worker task, queued after the shapes' chunks.
void ModelQueueJobWait(Guest& g, uint32_t job) {
  guest::StackFrame frame(g.ctx, kQueueJobWaitFrame);
  auto list = [] { return At<game::CommandList>(*At<u32_be>(kCommandList)); };
  auto take = [&](uint32_t count) {
    return reinterpret_cast<CommandSlot*>(guest::Host(game::CommandListTake(g, list(), count)));
  };
  game::CommandListOpenChunk(g, list());
  game::CommandChunkHeader* header = reinterpret_cast<game::CommandChunkHeader*>(take(1));
  CommandSlot* wait = take(1);
  wait->words[0] = kWaitForJob;
  wait->words[1] = 1;
  wait->words[2] = 0;
  CommandSlot* task = take(1);  // Its first word is left as the slot held it.
  task->words[1] = job;
  task->words[2] = 1;
  CommandSlot* end = take(1);
  end->words[1] = 0;
  end->words[2] = 0;
  end->words[0] = kChunkEnd;
  game::CommandListCloseChunk(list());
  header->link = AddressOf(wait);
  header->kind = game::CommandChunkHeader::kDraw;
  g.ctx.f1.f64 = 0.0;  // 0x82000A24
  g.CallVirtual(At<u32_be>(*At<u32_be>(kRenderQueue)), game::RenderQueueSlots::kSubmit, header,
                uint32_t(*At<u32_be>(kJobWaitKey)));  // RenderQueue::Add
}

// Model::SkinShape: a skinned shape's posed vertices (one or two streams in
// the frame's vertex ring) from the bones' matrices, made by a skin task on
// the worker when there's a pool for them, else here.
void ModelSkinShape(Guest& g, Model* model, uint32_t matrices, uint32_t matrix_count, uint32_t shape) {
  guest::StackFrame frame(g.ctx, kSkinShapeFrame);
  Mesh* mesh = model->MeshAt(shape);
  if (mesh->skinned != 1) {
    return;
  }
  const game::MorphStream* first = At<game::MorphStream>(mesh->unknown_400);
  const game::MorphStream* second = At<game::MorphStream>(mesh->unknown_404);
  VertexWeights* weights = mesh->weights;
  const bool one_stream = first->format == 9 || first->format == 10;
  mesh->skin_vertices_1 = DynamicVerticesAllocate(g, &mesh->skin_stream_1, first->bytes);
  if (!one_stream && second->bytes != 0) {
    mesh->skin_vertices_2 = DynamicVerticesAllocate(g, &mesh->skin_stream_2, second->bytes);
  } else {
    mesh->skin_vertices_2 = 0;
  }
  game::SkinningSetUp* set_up = At<game::SkinningSetUp>(frame.Local(kSkinSetUpOffset));
  set_up->weight_counts = weights->counts;
  set_up->weights = weights->weights;
  set_up->bones = weights->bones;
  set_up->source = AddressOf(first + 1);
  set_up->destination = mesh->skin_vertices_1;
  set_up->source_2 = AddressOf(second + 1);
  set_up->destination_2 = mesh->skin_vertices_2;
  set_up->matrices = matrices;
  set_up->matrix_count = matrix_count;
  set_up->vertex_count = weights->vertex_count;
  set_up->kind = first->format;
  set_up->format = second->format;
  const uint32_t maker = *At<u32_be>(kSkinTaskMaker);
  if (maker != 0) {
    const uint32_t job = g.CallVirtual(At<void>(maker), kMakeTaskSlot, set_up);  // PoolMaker::Make
    weights->skin_job = job;
    ModelQueueJobWait(g, job);
    return;
  }
  game::app::SkinningRun(g, set_up);  // Skinning::Run
  weights->skin_job = 0;
}

// Model::MorphShape: a morphed shape's blended vertices (the morph's buffers,
// in the frame's vertex ring) by a morph task on the worker when there's a
// pool for them, else here. The shape then draws from them.
void ModelMorphShape(Guest& g, Model* model, game::Morph* morph, uint32_t shape) {
  guest::StackFrame frame(g.ctx, kMorphShapeFrame);
  Mesh* mesh = model->MeshAt(shape);
  const game::MorphStream* first = At<game::MorphStream>(mesh->unknown_400);
  const game::MorphStream* second = At<game::MorphStream>(mesh->unknown_404);
  VertexWeights* weights = mesh->weights;
  mesh->skin_vertices_1 = DynamicVerticesAllocate(g, &mesh->skin_stream_1, first->bytes);
  if (second->bytes == 0) {
    mesh->skin_vertices_2 = 0;
  } else {
    mesh->skin_vertices_2 = DynamicVerticesAllocate(g, &mesh->skin_stream_2, second->bytes);
  }
  morph->input_a = mesh->skin_vertices_1;
  morph->input_b = mesh->skin_vertices_2;
  const uint32_t maker = *At<u32_be>(kMorphTaskMaker);
  if (maker != 0) {
    const uint32_t job = g.CallVirtual(At<void>(maker), kMakeTaskSlot, morph);  // PoolMaker::Make
    weights->skin_job = job;
    ModelQueueJobWait(g, job);
    mesh->skinned = 1;
    return;
  }
  game::MorphBlend(g, morph);
  weights->skin_job = 0;
  mesh->skinned = 1;
}

void FreeDuePendingFrees(Guest& g) { FreeDue(g); }
void FreeDrawBlocks(Guest& g) { FreeDrawBlocksLater(g); }
void FlipDrawWorkMemory() { FlipWorkMemory(); }

// DrawGlobals::Init (sub_8256F9F8, Scene::Scene's, once at boot): the draw
// globals the scene's passes start from (the scene view, eye and lights,
// the default shader constants), the vertex declarations, and the draw work
// memory's blocks: two of `other_bytes` (physical, 4 KB aligned) and, with
// `vertices`, two of 64 bytes a vertex.
void DrawGlobalsInit(Guest& g, uint32_t other_bytes, uint32_t vertices) {
  constexpr uint32_t kSceneView = 0x8264EA00;          // Matrix
  constexpr uint32_t kSceneEye = 0x8264EA40;           // Vector
  constexpr uint32_t kSceneEyeScale = 0x8264EA50;      // Vector
  constexpr uint32_t kEyePosition = 0x8264EA60;        // Vector
  constexpr uint32_t kDefaultVertexRange = 0x8264EA80;  // Vector
  constexpr uint32_t kDefaultPixelConstant = 0x8264EA90;  // Vector
  constexpr uint32_t kSunDirections = 0x8296DDB0;      // 3 vectors
  constexpr uint32_t kLightRows = 0x8296DDE0;          // 6 vectors
  constexpr uint32_t kLightPositions = 0x8296DE40;     // 4 vectors
  constexpr uint32_t kLightCones2 = 0x8296DEC0;        // 8 vectors
  constexpr uint32_t kLightDiffuse = 0x8296DF40;       // 8 vectors
  constexpr uint32_t kLightAmbient = 0x8296DFC0;       // 8 vectors
  constexpr uint32_t kLightUps = 0x8296E040;           // 4 vectors
  constexpr uint32_t kLightCones = 0x8296E0C0;         // 8 vectors
  constexpr uint32_t kGroup0Key = 0x8296DD6C;  // The draw groups' render queue keys.
  constexpr uint32_t kGroup1Key = 0x8296DD60;
  // Each row of seven vertex element lists makes a row of declarations; the
  // declaration rows are filled from the last.
  constexpr uint32_t kElementLists = 0x8264E82C;
  constexpr uint32_t kDeclarationRows = kDeclarations - 2 * 28;
  constexpr uint32_t kRows = 11;
  constexpr uint32_t kColumns = 7;
  struct DeclarationRow {
    u32_be columns[7];
  };
  auto set = [](uint32_t address, float x, float y, float z, float w) {
    Vector* v = At<Vector>(address);
    v->x = x;
    v->y = y;
    v->z = z;
    v->w = w;
  };
  auto set_all = [&](uint32_t address, uint32_t count, float x, float y, float z, float w) {
    for (uint32_t i = 0; i < count; i++) {
      *Element<Vector>(address, i) = {x, y, z, w};
    }
  };

  set(kSceneView, 1.0f, 0.0f, 0.0f, 0.0f);
  set(kSceneView + 16, 0.0f, 1.0f, 0.0f, 0.0f);
  set(kSceneView + 32, 0.0f, 0.0f, 1.0f, 0.0f);
  set(kSceneView + 48, 0.0f, 0.0f, 0.0f, 1.0f);
  set(kSceneEye, 0.0f, 0.0f, 0.0f, 1.0f);
  set(kSceneEyeScale, 1.0f, 1.0f, 1.0f, 1.0f);
  set(kEyePosition, 0.0f, 0.0f, 0.0f, 0.0f);

  for (uint32_t column = 0; column < kColumns; column++) {
    for (uint32_t row = 0; row < kRows; row++) {
      const uint32_t elements = Element<DeclarationRow>(kElementLists, row)->columns[column];
      Element<DeclarationRow>(kDeclarationRows, kRows - 1 - row)->columns[column] =
          renderer::device::CreateVertexDeclaration(g,
                                                    elements);  // Device::CreateVertexDeclaration
    }
  }

  set(kSunDirections, 1.0f, 0.0f, 0.0f, 1.0f);
  set(kSunDirections + 16, 0.0f, 1.0f, 0.0f, 1.0f);
  set(kSunDirections + 32, 0.0f, 0.0f, 1.0f, 1.0f);
  set_all(kLightRows, 6, 0.5f, 0.5f, 0.5f, 1.0f);
  set(kLightPositions, 10.0f, 0.0f, 0.0f, 1.0f);
  set(kLightPositions + 16, 0.0f, 0.0f, 10.0f, 1.0f);
  set(kLightPositions + 32, -10.0f, 0.0f, 0.0f, 1.0f);
  set(kLightPositions + 48, 0.0f, 0.0f, -10.0f, 1.0f);
  set_all(kLightCones2, 8, 0.1f, 0.1f, 0.1f, 1.0f);
  set_all(kLightDiffuse, 8, 0.5f, 0.5f, 0.5f, 1.0f);
  set_all(kLightAmbient, 8, 0.5f, 0.5f, 0.5f, 1.0f);
  set(kLightUps, 1.0f, 0.0f, 0.0f, 1.0f);
  set(kLightUps + 16, 0.0f, 1.0f, 0.0f, 1.0f);
  set(kLightUps + 32, 0.0f, 0.0f, 1.0f, 1.0f);
  set(kLightUps + 48, 0.0f, 0.0f, -1.0f, 1.0f);
  set_all(kLightCones, 8, 1.0f, 1.0f, 1.0f, 1.0f);

  constexpr uint32_t kAnyAddress = 0xFFFFFFFFu;
  constexpr uint32_t kAlignment = 4;
  constexpr uint32_t kReadWrite = 4;  // PAGE_READWRITE
  DrawWorkMemory* work = At<DrawWorkMemory>(kDrawWorkMemory);
  work->other_bytes = other_bytes;
  work->other_blocks[0] = game::memory::AllocatePhysicalBlock(g, work->other_bytes, 0, kAnyAddress,
                                                              kAlignment, kReadWrite);
  work->other_blocks[1] = game::memory::AllocatePhysicalBlock(g, work->other_bytes, 0, kAnyAddress,
                                                              kAlignment, kReadWrite);
  work->vertices = vertices;
  work->third_count[0] = 0;
  work->second_count[0] = 0;
  work->third_count[1] = 0;
  work->second_count[1] = 0;
  if (vertices != 0) {
    constexpr uint32_t kVertexBytes = 64;
    work->blocks[0] = game::memory::AllocateBlock(g, vertices * kVertexBytes);
    work->blocks[1] = game::memory::AllocateBlock(g, work->vertices * kVertexBytes);
  }
  work->first_count[0] = 0;
  work->first_count[1] = 0;
  work->half = 0;

  set(kDefaultVertexRange, 5000.0f, 10000.0f, 0.0002f, 1.0f);
  set(kDefaultPixelConstant, 0.0f, 0.0f, 0.0f, 0.5f);
  *At<u32_be>(kGroup0Key) = 0;
  *At<u32_be>(kGroup1Key) = 1;
}

void XprFree(Guest& g, XPR* xpr) {
  if (xpr->header != 0) {
    FreeLater(g, xpr->header);
  }
  xpr->header = 0;
  xpr->header_size = 0;
  if (xpr->data != 0) {
    FreePhysicalLater(g, xpr->data, 0x807F0000);
  }
  xpr->data = 0;
  xpr->data_size = 0;
  xpr->records = 0;
  xpr->record_count = 0;
}

void XprConstruct(XPR* xpr) { *xpr = XPR{}; }

// XPR::Create (sub_8257C880): a loaded XPR2 file's header copied to normal
// memory and its data to physical memory, the records' names made
// addresses and each texture's header pointed at the data. 0, or E_FAIL
// (with a debug message) when the file isn't an XPR2.
uint32_t XprCreate(Guest& g, XPR* xpr, uint32_t file) {
  constexpr uint32_t kXpr2Magic = 0x58505232;          // "XPR2"
  constexpr uint32_t kNotXprMessage = 0x82069C00;      // "Invalid Xbox Packed Resource\n"
  constexpr uint32_t kNoMemoryMessage = 0x82069BDC;    // "Xpr::Create XPhysicalAlloc Error\n"
  constexpr uint32_t kFail = 0x80004005;
  constexpr uint32_t kDataAttributes = 0xBC7F0000;     // XMemAlloc's
  constexpr uint32_t kTextureType = 0x54580000;        // "TX" in the type's high half
  struct FileHeader {
    u32_be magic;
    u32_be header_size;
    u32_be data_size;
  };
  const FileHeader* header = At<FileHeader>(file);
  if (header->magic != kXpr2Magic) {
    DebugPrintf(g, kNotXprMessage);  // DebugPrintf
    return kFail;
  }
  const uint32_t header_bytes = file + uint32_t(sizeof(FileHeader));
  xpr->header_size = header->header_size;
  xpr->data_size = header->data_size;
  xpr->header = memory::AllocateBlock(g, xpr->header_size);  // Memory::Alloc
  xpr->data = AllocPhysical(g, xpr->data_size, kDataAttributes);  // Memory::AllocPhysical
  if (xpr->data == 0) {
    DebugPrintf(g, kNoMemoryMessage);  // DebugPrintf
  }
  renderer::Memcpy(g, uint32_t(xpr->header), header_bytes, uint32_t(xpr->header_size));  // memcpy
  renderer::Memcpy(g, uint32_t(xpr->data), header_bytes + xpr->header_size,
         uint32_t(xpr->data_size));
  const uint32_t resources = xpr->header;
  xpr->records = resources + 4;
  xpr->record_count = *At<u32_be>(resources);
  for (uint32_t i = 0; i < xpr->record_count; i++) {
    XPRRecord* record = Element<XPRRecord>(xpr->records, i);
    record->name = record->name + xpr->header;
    record = Element<XPRRecord>(xpr->records, i);
    if ((record->type & 0xFFFF0000) == kTextureType) {
      RelocateTexture(At<GpuResource>(record->offset + xpr->header), xpr->data, xpr->data);
    }
  }
  return 0;
}

// The first and third stream types name kinds; the second picks the table.
uint32_t VertexDeclaration(Guest& g, int32_t first, int32_t second, int32_t third) {
  const uint32_t kind = *Element<u32_be>(kFirstStreamKinds, first);
  const int32_t third_kind = int32_t(*Element<u32_be>(kThirdStreamKinds, third));
  // Rows of seven, starting two rows before kDeclarations.
  constexpr uint32_t kRowBytes = 7 * 4;
  constexpr uint32_t kFirstRow = kDeclarations - 2 * kRowBytes;
  int32_t row;
  if (second == 9) {
    row = 1;
  } else if (second == 10) {
    row = 0;
  } else if (second == 5 && first <= 4 && third_kind >= 0 && third_kind <= 2) {
    row = 10 - third_kind;
  } else if (second == 5 && first > 4 && third_kind >= 0 && third_kind <= 2) {
    row = 7 - third_kind;
  } else if (second == 11 && third_kind >= 0 && third_kind <= 2) {
    row = 4 - third_kind;
  } else {
    // No match: the first of row 9.
    DebugPrintf(g, kDeclarationError);  // DebugPrint
    return *Element<u32_be>(kFirstRow + 9 * kRowBytes, 0);
  }
  return *Element<u32_be>(kFirstRow + uint32_t(row) * kRowBytes, kind);
}

uint32_t SharedVertexShader(uint32_t pair) { return SharedShader(kSharedShaders, pair); }
uint32_t SharedPixelShader(uint32_t pair) { return SharedShader(kSharedShaders + 4, pair); }

// `count` -1 means 64.
void XprListConstruct(Guest& g, XPRList* list, int32_t count) {
  list->vtable = XPRList::kVtable;
  list->items.first = 0;
  list->items.last = 0;
  list->items.end = 0;
  const uint32_t slots = count == -1 ? 64 : uint32_t(count);
  PointersReserve(g, &list->items, slots);
  PointersAssign(g, &list->items, slots, 0);
}

// Model::Model
Model* ModelConstruct(Guest& g, Model* model) {
  model->vtable = kModelVtable;
  model->xpr = XPR{};
  XprListConstruct(g, &model->xpr_list, -1);
  SkeletonConstruct(g, model->SkeletonObject());
  for (TrackSet& tracks : model->tracks) {
    TrackSetConstruct(&tracks);
  }
  model->header_copy = 0;
  model->vertex_data = 0;
  model->shader_pairs = 0;
  model->header = 0;
  model->meshes = 0;
  model->texture_provider = nullptr;
  model->header_count_0 = 0;
  model->header_count_1 = 0;
  model->shape_count = 0;
  model->header_count_3 = 0;
  model->shader_pair_count = 0;
  return model;
}

// Model::~Model
void ModelDestruct(Guest& g, Model* model) {
  model->vtable = kModelVtable;
  ModelRelease(g, model);
  TrackSetReleaseArray(g, &model->tracks[4]);
  TrackSetReleaseArray(g, &model->tracks[3]);
  TrackSetRelease(g, &model->tracks[2]);
  TrackSetRelease(g, &model->tracks[1]);
  TrackSetReleaseArray(g, &model->tracks[0]);
  SkeletonDestruct(g, model->SkeletonObject());
  XprListDestruct(g, &model->xpr_list);
  XprFree(g, &model->xpr);  // XPR::~XPR
}

void ModelRelease(Guest& g, Model* model) {
  if (model->header_copy != 0) {
    FreeLater(g, model->header_copy);
  }
  if (model->vertex_data != 0) {
    FreeLater(g, model->vertex_data);
  }
  for (uint32_t i = 0; i < model->shader_pair_count; i++) {
    ShaderPairEntry* pair = Element<ShaderPairEntry>(model->shader_pairs, i);
    for (uint32_t block : {uint32_t(pair->vertex), uint32_t(pair->pixel), uint32_t(pair->vertex_code),
                           uint32_t(pair->pixel_code)}) {
      if (block != 0) {
        FreeLater(g, block);
      }
    }
  }
  if (model->shader_pairs != 0) {
    FreeLater(g, model->shader_pairs);
  }
  model->header_copy = 0;
  model->vertex_data = 0;
  model->shader_pairs = 0;
  model->shader_pair_count = 0;
  model->header = 0;
  model->meshes = 0;
  model->texture_provider = nullptr;
  model->header_count_0 = 0;
  model->shape_count = 0;
  model->header_count_1 = 0;
  model->header_count_3 = 0;
  XprFree(g, &model->xpr);
}

// Model::Load
void ModelLoad(Guest& g, Model* model, uint32_t file, uint32_t xpr_file) {
  ModelRelease(g, model);
  MeshParse(g, model, file);
  if (xpr_file != 0) {
    texture_library::CreateXpr(g, &model->xpr, xpr_file);           // XPR::Create
    g.CallVirtual(&model->xpr_list, game::XPRList::kSetSlot, 0, &model->xpr);  // XPRList::Set
    model->texture_provider = &model->xpr_list;
  }
  NormalizeWeights(model);
}

// Model::MaterialCount: any nonzero group means group 1.
uint32_t MaterialCount(Model* model, uint32_t shape, int32_t group) {
  return Materials(model, shape)->group_counts[group == 0 ? 0 : 1];
}

// Model::Material
Material* ModelMaterial(Model* model, uint32_t shape, uint32_t index, int32_t group) {
  return Materials(model, shape)->InGroup(index, group == 0 ? 0 : 1);
}

// Parents before children, in node order; bones last.
void SkeletonUpdateNodeMatrices(Guest& g, SkeletonBase* skeleton) {
  // The original's 144-byte frame: the aim and chain nodes' callees leave
  // words of it as the stack held them (TwistMatrix), so they sit where they did.
  guest::StackFrame frame(g.ctx, 144);
  MultiplyInto(g, skeleton->MatrixAt(skeleton->root_index), &skeleton->matrix);
  const uint32_t matrices = skeleton->matrices;
  const uint32_t nodes = skeleton->node_file.nodes.address;
  for (int32_t i = 0; i < skeleton->node_file.file->node_count; i++) {
    Matrix* matrix = Element<Matrix>(matrices, i);
    NodeRecord* node = Element<NodeRecord>(nodes, i);
    const int32_t kind = node->kind;
    if (kind <= NodeRecord::kLastPlainKind) {
      if (node->parent != -1) {
        MultiplyInto(g, matrix, skeleton->MatrixAt(node->parent));
      }
      const int32_t source = skeleton->Node(i)->translation_source;
      if (source != -1) {
        matrix->position = skeleton->MatrixAt(source)->position;
      }
    } else if (kind == NodeRecord::kKind8) {
      SkeletonAimNode(g, skeleton, uint32_t(i));
    } else if (kind == NodeRecord::kKind16) {
      SkeletonChainNode(g, skeleton, uint32_t(i));
    }
  }

  const uint32_t first_bone = skeleton->node_file.file->first_bone;
  const uint32_t bone_matrices = skeleton->matrices;
  const uint32_t bone_nodes = skeleton->node_file.nodes.address;
  for (int32_t i = 0; i < skeleton->node_file.file->bone_count; i++) {
    Matrix* bone = Element<Matrix>(bone_matrices, first_bone + i);
    NodeRecord* bone_node = Element<NodeRecord>(bone_nodes, first_bone + i);
    if ((bone_node->kind & NodeRecord::kBone) && bone_node->parent != -1) {
      MultiplyInto(g, bone, skeleton->MatrixAt(bone_node->parent));
    }
  }
}

// Model::RecordShape: one material group of a shape. Optional constants:
// `vertex_scale` (c86), `pixel_color` (c76). Returns the chunk's header
// slot, or 0. The frame stays in guest memory: the model's draw hook gets
// the blend's address.
uint32_t ModelRecordShape(Guest& g, Model* model, uint32_t shape, int32_t group,
                          uint32_t set_shaders, uint32_t pixel_color, uint32_t vertex_scale) {
  Mesh* mesh = Element<Mesh>(model->meshes, shape);
  if (MaterialCount(model, shape, group) == 0) {
    return 0;
  }
  guest::StackFrame stack(g.ctx, kRecordShapeFrame);
  RecordShapeFrame* frame = At<RecordShapeFrame>(stack.Local(0));

  uint32_t stream_1 = AddressOf(&mesh->streams[1]);
  uint32_t stream_2 = AddressOf(&mesh->streams[2]);
  if (mesh->skinned == 1) {
    stream_1 = mesh->skin_stream_1;
    stream_2 = mesh->skin_stream_2;
  }
  game::CommandListOpenChunk(g, At<game::CommandList>(uint32_t(*At<u32_be>(kCommandList))));  // CommandList::BeginChunk
  CommandSlot* header = Slots(g, 1);
  frame->header = AddressOf(header);
  header->words[0] = kChunkHeader;
  header->words[1] = 1;
  header->words[2] = 0;
  CommandSlot* declaration = Slots(g, 1);
  declaration->words[0] =
      VertexDeclaration(g, int32_t(uint32_t(mesh->stream_type_0)), int32_t(uint32_t(mesh->stream_type_1)),
                        int32_t(uint32_t(mesh->stream_type_2)));
  RecordStreams(g, mesh, stream_1, stream_2);
  Put(g, kSamplerStates, 4, 0);
  for (uint32_t sampler = 0; sampler < 4; sampler++) {
    Put(g, sampler, 28, mesh->sampler_28_value);
  }

  const uint32_t first = AddressOf(Materials(model, shape)->InGroup(0, group == 0 ? 0 : 1));
  if (int32_t(MaterialCount(model, shape, group)) <= 0) {
    Put(g, kChunkEnd, 0, 0);
    game::CommandListCloseChunk(At<game::CommandList>(uint32_t(*At<u32_be>(kCommandList))));  // CommandList::EndChunk
    return frame->header;
  }
  frame->pixel_color_default = kDefaultPixelColor;
  frame->vertex_scale_default = kDefaultVertexScale;
  for (int32_t index = 0; index < int32_t(MaterialCount(model, shape, group)); index++) {
    Material* material = Element<Material>(first, index);
    for (f32_be& z : frame->texture_z) {
      z = 1.0f;
    }
    frame->blend = material->blend;

    if (set_shaders != 0) {
      if (material->shared_pair == 0) {
        ShaderPairEntry* pair = Element<ShaderPairEntry>(model->shader_pairs, material->shader_pair);
        Put(g, kVertexShader, 1, 0);
        Slots(g, 1)->words[0] = pair->vertex;
        Put(g, kPixelShader, 1, 0);
        Slots(g, 1)->words[0] =
            Element<ShaderPairEntry>(model->shader_pairs, material->shader_pair)->pixel;
      } else {
        Put(g, kVertexShader, 1, 0);
        CommandSlot* slot = Slots(g, 1);
        slot->words[0] = SharedShader(kSharedShaders, material->shared_pair);
        Put(g, kPixelShader, 1, 0);
        slot = Slots(g, 1);
        slot->words[0] = SharedShader(kSharedShaders + 4, material->shared_pair);
      }
    }

    // Vertex c9-c13; each texture color's z goes to pixel c67.
    Put(g, kShaderConstants, 5, kVertexConstantsC9);
    CommandSlot* constants = Slots(g, 5);
    for (int32_t t = 0; t < material->texture_count; t++) {
      Vector* color = Element<Vector>(AddressOf(constants), t);
      f32_be* z = Element<f32_be>(AddressOf(frame->texture_z), t);
      const int32_t id = *Element<i32_be>(AddressOf(material->texture_colors), t);
      if (id != -1) {
        color->x = Element<Vector>(model->tracks[0].values, id)->x;
        color->y = Element<Vector>(model->tracks[0].values, id)->y;
        *z = Element<Vector>(model->tracks[0].values, id)->z;
      } else {
        color->x = 0.0f;
        color->y = 0.0f;
        color->z = 0.0f;
        color->w = 1.0f;
        *z = *Element<f32_be>(AddressOf(material->texture_color_z), t);
      }
    }
    Vector* vertex_color = Element<Vector>(AddressOf(constants), 4);
    *vertex_color = material->vertex_color;
    if (material->animation != -1) {
      game::TrackSetApplyMaterial(&model->tracks[3], &vertex_color->x, uint32_t(int32_t(material->animation)));
    }
    g.CallVirtual(model, 1, shape, index, vertex_color, &frame->blend);  // Model::OnRecordMaterial

    // Pixel c63-c67.
    Put(g, kShaderConstants, 5, kPixelConstantsC63);
    CommandSlot* pixel = Slots(g, 5);
    const Vector texture_z = *Element<Vector>(AddressOf(frame->texture_z), 0);
    *Element<Vector>(AddressOf(pixel), 0) = material->color_64;
    *Element<Vector>(AddressOf(pixel), 1) = material->color_80;
    Vector* c65 = Element<Vector>(AddressOf(pixel), 2);
    *c65 = material->color_16;
    c65->w = material->color_80.z;
    *Element<Vector>(AddressOf(pixel), 3) = material->color_32;
    *Element<Vector>(AddressOf(pixel), 4) = texture_z;

    Put(g, kBlendState, 1, 0);
    Put(g, 0, *Element<u32_be>(kBlendTable, uint32_t(int32_t(frame->blend))));
    if (group == 0) {
      Put(g, kRenderStates, 2, 0);
      if (material->has_alpha != 0) {
        Put(g, 96, 1);
        Put(g, 100, 64);
      } else {
        Put(g, 96, 0);
        Put(g, 100, material->render_state_100);
      }
    }
    Put(g, kRenderStates, 1, 0);
    Put(g, 56, material->cull_mode);

    const uint32_t textures = model->texture_provider.address;
    if (textures != 0 && material->texture_count != 0) {
      Put(g, kTextures, uint32_t(int32_t(material->texture_count)), 0);
      for (int32_t t = 0; t < material->texture_count; t++) {
        const uint32_t texture = g.CallVirtual(
            At<XPRList>(model->texture_provider.address), game::XPRList::kTextureSlot, uint32_t(*Element<u32_be>(AddressOf(material->texture_xprs), t)),
            uint32_t(*Element<u32_be>(AddressOf(material->texture_ids), t)));  // XPRList::Texture
        Put(g, uint32_t(t), texture);
      }
      Put(g, kSamplerStates, uint32_t(int32_t(material->texture_count)) * 2, 0);
      for (int32_t t = 0; t < material->texture_count; t++) {
        Put(g, uint32_t(t), 0, *Element<u32_be>(AddressOf(material->sampler_state_0), t));
        Put(g, uint32_t(t), 4, *Element<u32_be>(AddressOf(material->sampler_state_4), t));
      }
    } else {
      Put(g, kTextures, 4, 0);
      for (uint32_t t = 0; t < 4; t++) {
        Put(g, t, 0);
      }
    }
    // Two environment texture kinds, by flag.
    const uint32_t environment_slots[2] = {6, 5};
    const uint32_t environment_flags[2] = {2, 4};
    for (int e = 0; e < 2; e++) {
      if ((material->flags & environment_flags[e]) && material->environment_xpr != -1 &&
          material->environment_texture != -1) {
        const uint32_t texture = g.CallVirtual(At<XPRList>(model->texture_provider.address), environment_slots[e],
                                               int32_t(material->environment_xpr),
                                               int32_t(material->environment_texture));
        Put(g, kTextures, 1, 0);
        Put(g, 6, texture);
      }
    }

    if (vertex_scale != 0) {
      Put(g, kShaderConstants, 1, kVertexConstantC86);
      CommandSlot* slot = Slots(g, 1);
      const float low = At<f32_be>(vertex_scale)[0];
      const float high = At<f32_be>(vertex_scale)[1];
      const float span = float(double(high) - double(low));
      frame->vertex_scale.w = 0.0f;
      frame->vertex_scale.x = low;
      frame->vertex_scale.y = high;
      frame->vertex_scale.z = float(1.0 / double(span));
      CopySlot(slot, AddressOf(&frame->vertex_scale));
    }
    if (pixel_color != 0) {
      Put(g, kShaderConstants, 1, kPixelConstantC76);
      CopySlot(Slots(g, 1), pixel_color);
    }

    Put(g, kIndexBuffer, 1, 0);
    Slots(g, 1)->words[0] = AddressOf(&material->index_buffer);
    Put(g, kDraw, 1, 0);
    CommandSlot* draw = Slots(g, 1);
    draw->words[1] = 0;  // Two halfwords, both 0.
    draw->words[0] = material->draw_word_0;
    draw->words[2] = material->draw_word_8;

    // Restore the optional constants.
    if (vertex_scale != 0) {
      Put(g, kShaderConstants, 1, kVertexConstantC86);
      CopySlot(Slots(g, 1), frame->vertex_scale_default);
    }
    if (pixel_color != 0) {
      Put(g, kShaderConstants, 1, kPixelConstantC76);
      CopySlot(Slots(g, 1), frame->pixel_color_default);
    }
  }
  Put(g, kChunkEnd, 0, 0);
  game::CommandListCloseChunk(At<game::CommandList>(uint32_t(*At<u32_be>(kCommandList))));  // CommandList::EndChunk
  return frame->header;
}

// Model::SetVinylTextures
void ModelSetVinylTextures(PartModel* part, uint32_t first, uint32_t second) {
  part->vinyl_textures[0] = first;
  part->vinyl_textures[1] = second;
}

// Shaders::LoadAll
void ShadersLoadAll(Guest& g) {
  *At<u32_be>(kShadersLoaded) = 0;
  for (const ShaderRun& run : kShaderRuns) {
    for (uint32_t i = 0; i < run.count; i++) {
      ShadersLoadPair(g, run.first_file + 2 * i, run.first_slot + i);
    }
  }
  At<u32_be>(kSharedShaders)[0] = kSharedVertexShaders;
  At<u32_be>(kSharedShaders)[1] = kSharedPixelShaders;
}

// PartModel::PartModel
uint32_t PartModelConstruct(Guest& g, PartModel* part) {
  game::ModelConstruct(g, &part->model);
  part->model.vtable = kPartModelVtable;
  ClearPartModel(part);
  return AddressOf(part);
}

// PartModel::~PartModel
void PartModelDestruct(Guest& g, PartModel* part) {
  part->model.vtable = kPartModelVtable;
  ClearPartModel(part);
  game::ModelDestruct(g, &part->model);
}

void ClearPartModel(PartModel* part) {
  for (u32_be& word : part->vinyl_textures) {
    word = 0;
  }
  for (u32_be& word : part->unknown_452) {
    word = 0;
  }
  part->unknown_432 = 0;
  part->unknown_436 = -1;
  part->unknown_440 = 0;
}

// Skeleton::LocalMatrices: plain nodes wrap their angles and apply scale;
// bones do neither.
void SkeletonLocalMatrices(Guest& g, Skeleton* skeleton) {
  if (skeleton->node_values.address == 0) {
    return;
  }
  guest::StackFrame frame(g.ctx, kLocalMatricesFrame);
  Matrix* rotation = At<Matrix>(frame.Local(kRotationOffset));

  const uint32_t states = skeleton->node_states.address;
  const uint32_t matrices = skeleton->matrices;
  const uint32_t file_matrices = skeleton->node_file.matrices;
  for (int32_t i = 0; i < int32_t(SkeletonNodeCount(skeleton)); i++) {
    if (skeleton->Node(i)->kind > NodeRecord::kLastPlainKind) {
      continue;
    }
    NodeState* state = Element<NodeState>(states, i);
    Matrix* matrix = Element<Matrix>(matrices, i);
    const float x = WrapAngle(state->angles.x);
    state->angles.x = x;
    const float y = WrapAngle(state->angles.y);
    state->angles.y = y;
    const float z = WrapAngle(state->angles.z);
    state->angles.z = z;
    *matrix = kIdentity;
    matrix->right.x = state->scale.x;
    matrix->up.y = state->scale.y;
    matrix->forward.z = state->scale.z;
    const float wrapped[3] = {x, y, z};
    TurnMatrix(g, matrix, rotation, [&](int k) { return wrapped[k]; },
               Element<Matrix>(file_matrices, i));
    matrix->position.x = state->translation.x;
    matrix->position.y = state->translation.y;
    matrix->position.z = state->translation.z;
  }

  const uint32_t first_bone = skeleton->node_file.file->first_bone;
  const uint32_t bone_states = skeleton->bone_states.address;
  for (int32_t i = 0; i < skeleton->node_file.file->bone_count; i++) {
    if (!(skeleton->Node(skeleton->node_file.file->first_bone + i)->kind & NodeRecord::kBone)) {
      continue;
    }
    NodeState* state = Element<NodeState>(bone_states, i);
    Matrix* matrix = Element<Matrix>(matrices, first_bone + i);
    *matrix = kIdentity;
    const f32_be* angles = &state->angles.x;
    TurnMatrix(g, matrix, rotation, [&](int k) { return float(*Element<f32_be>(AddressOf(angles), k)); },
               Element<Matrix>(file_matrices, first_bone + i));
    matrix->position.x = state->translation.x;
    matrix->position.y = state->translation.y;
    matrix->position.z = state->translation.z;
  }
}

// Resets each node to the file's rest pose, then applies the node channels.
void SkeletonResetPose(Guest& g, Skeleton* skeleton) {
  if (skeleton->node_values.address == 0) {
    return;
  }
  const NodeFileView& view = skeleton->node_file;
  const uint32_t nodes = view.nodes.address;
  const uint32_t states = skeleton->node_states.address;
  const uint32_t translations = view.translations;
  const uint32_t angles = view.angles;
  const uint32_t scales = view.scales;
  for (int32_t i = 0; i < int32_t(SkeletonNodeCount(skeleton)); i++) {
    NodeState* state = Element<NodeState>(states, i);
    const NodeRecord* node = Element<NodeRecord>(nodes, i);
    state->translation = *Element<Vector>(translations, i);
    state->angles = *Element<Vector>(angles, i);
    state->scale = *Element<Vector>(scales, i);
    if (node->kind & NodeRecord::kRestExtra) {
      state->extra = node->extra;
    }
  }
  SkeletonApplyAnimation(g, skeleton);
}

// Allocates its own node matrices unless `matrices` is given.
void SkeletonSetUp(Guest& g, SkeletonBase* skeleton, uint32_t file, uint32_t matrices,
                   int32_t instances) {
  SkeletonBaseFree(g, skeleton);
  skeleton->instance_count = instances;
  if (instances <= 0) {
    skeleton->instance_count = 1;
  }
  const uint32_t cursor_count = uint32_t(int32_t(skeleton->instance_count));
  const uint32_t cursors =
      NewArray(g, cursor_count <= 0x0CCCCCCC ? cursor_count * 20 : 0xFFFFFFFF);
  if (cursors != 0) {
    for (int32_t i = 0; i < int32_t(cursor_count); i++) {
      SkeletonCursorClear(Element<game::SkeletonCursor>(cursors, i));
    }
  }
  skeleton->cursors = At<game::SkeletonCursor>(cursors);
  NodeFileViewOf(&skeleton->node_file, file);

  const uint32_t nodes = uint32_t(int32_t(skeleton->node_file.file->node_count));
  if (nodes != 0) {
    const uint32_t states = NewCountedArray(g, nodes, sizeof(NodeState), 0x01C71C71);
    if (states != 0) {
      for (int32_t i = 0; i < int32_t(nodes); i++) {
        NodeState* state = Element<NodeState>(states, i);
        state->translation.w = 1.0f;
        state->angles.w = 1.0f;
        state->scale.w = 1.0f;
        state->extra.w = 1.0f;
        state->unknown_132 = 0;
        for (guest::i32_be& cursor : state->channel_cursors) {
          cursor = 0;
        }
      }
    }
    skeleton->node_states = At<NodeState>(states);
    if (matrices == 0) {
      const uint32_t count = uint32_t(int32_t(skeleton->node_file.file->node_count));
      const uint32_t own = NewCountedArray(g, count, sizeof(Matrix), 0x03FFFFFF);
      if (own != 0) {
        for (int32_t i = 0; i < int32_t(count); i++) {
          SetRowEnds(Element<Matrix>(own, i));
        }
      }
      skeleton->own_matrices = own;
      skeleton->matrices = own;
    } else {
      skeleton->matrices = matrices;
    }
  }

  const uint32_t bones = uint32_t(int32_t(skeleton->node_file.file->bone_count));
  if (bones != 0) {
    const uint32_t blocks = NewCountedArray(g, bones, sizeof(game::BoneMatrix), 0x03FFFFFF);
    if (blocks != 0) {
      for (int32_t i = 0; i < int32_t(bones); i++) {
        game::BoneMatrix* block = Element<game::BoneMatrix>(blocks, i);
        block->position.w = 1.0f;
        block->normal.w = 1.0f;
        block->velocity.w = 1.0f;
      }
    }
    skeleton->bone_matrices = At<game::BoneMatrix>(blocks);
    for (int32_t i = 0; i < skeleton->node_file.file->bone_count && blocks != 0; i++) {
      Element<game::BoneMatrix>(skeleton->bone_matrices.address, i)->swinging = 1;
    }
  }
  skeleton->bone_states =
      At<NodeState>(skeleton->node_states.address +
                    uint32_t(sizeof(NodeState)) * skeleton->node_file.file->first_bone);
}

void XprListDestruct(Guest& g, XPRList* list) {
  list->vtable = XPRList::kVtable;
  PointersClear(&list->items);
  if (list->items.first != 0) {
    OperatorDelete(g, list->items.first);
  }
  list->items.first = 0;
  list->items.last = 0;
  list->items.end = 0;
}

// Skeleton::Bind
void SkeletonBind(Guest& g, Skeleton* skeleton, uint32_t file, uint32_t matrices) {
  SkeletonSetUp(g, skeleton, file, matrices, 1);
  if (skeleton->node_values.address != 0) {
    memory::OperatorDeleteArray(g, skeleton->node_values.address);  // operator delete[]
  }
  skeleton->node_values = nullptr;
  const uint32_t nodes = uint32_t(int32_t(skeleton->node_file.file->node_count));
  if (nodes != 0) {
    skeleton->node_values = At<Vector>(NewArray(g, nodes <= 0x0FFFFFFF ? nodes * 16 : 0xFFFFFFFF));
  }
  for (int32_t i = 0; i < int32_t(SkeletonNodeCount(skeleton)); i++) {
    Vector& value = *skeleton->Value(i);
    value.x = 0.0f;
    value.y = 0.0f;
    value.z = 0.0f;
  }
}

// XPR::GetTexture (sub_8257CA30): the texture by index in the XPR's header;
// an index past the count gives the first.
uint32_t XprGetTexture(const XPR* xpr, uint32_t index) {
  if (index >= xpr->record_count) {
    index = 0;
  }
  return xpr->header + Element<XPRRecord>(xpr->records, index)->offset;
}

// --- Pointer vectors and locks ---

// Keeps the storage.
uint32_t PointersClear(PointerVector* vector) {
  if (vector->first != vector->last) {
    vector->last = vector->first;
  }
  return vector->first;
}

// PointerVector::insert of one (sub_82576A48): the new item's address.
uint32_t PointersInsert(Guest& g, PointerVector* vector, uint32_t where, uint32_t value) {
  const uint32_t offset = vector->Size() == 0 ? 0 : uint32_t(int32_t(where - vector->first) >> 2);
  PointersInsertN(g, vector, where, 1, value);
  return vector->first + offset * 4;
}

// PointerVector::push_back (sub_82576DC0)
void PointersPushBack(Guest& g, PointerVector* vector, uint32_t value) {
  if (vector->first != 0 && vector->Size() < vector->Capacity()) {
    *At<u32_be>(vector->last) = value;
    vector->last = vector->last + 4;
    return;
  }
  PointersInsert(g, vector, vector->last, value);
}

// std::copy_backward of words (sub_82576870): returns where the copy starts.
uint32_t PointersCopyBackward(Guest& g, uint32_t first, uint32_t last, uint32_t to_end) {
  const int32_t count = int32_t(last - first) >> 2;
  const uint32_t to = to_end - uint32_t(count) * 4;
  if (count > 0) {
    MemoryMove(g, to, first, uint32_t(count) * 4);
  }
  return to;
}

// CriticalSection::CriticalSection (sub_82574148)
void CriticalSectionInit(Guest&, uint32_t section) {
  guest::kernel::InitializeCriticalSection(section);
}

// EnterCriticalSection (sub_82574178)
void CriticalSectionEnter(Guest& g, uint32_t section) {
  game::kernel::EnterCriticalSection(g, section);
}


// --- Boxes and matrices ---

namespace {

constexpr uint32_t kBoxEmptyMin = 0x82069C24;  // 1e33
constexpr uint32_t kBoxEmptyMax = 0x82069C20;  // -1e33
// The projectors' last matrix (writable data).
constexpr uint32_t kProjectorAdjust = 0x8264EC30;

using game::vu::Cross;

const Vector* Aligned(const Vector* v) { return At<Vector>(AddressOf(v) & ~0xFu); }

}  // namespace

void BoxExtend(Box* box, const Vector* point) {
  box->min.x = box->min.x < point->x ? float(box->min.x) : float(point->x);
  box->min.y = box->min.y < point->y ? float(box->min.y) : float(point->y);
  box->min.z = box->min.z < point->z ? float(box->min.z) : float(point->z);
  box->max.x = box->max.x > point->x ? float(box->max.x) : float(point->x);
  box->max.y = box->max.y > point->y ? float(box->max.y) : float(point->y);
  box->max.z = box->max.z > point->z ? float(box->max.z) : float(point->z);
}

Box* BoxFromPoints(Box* box, const VectorArray* points) {
  const float low = *At<f32_be>(kBoxEmptyMin);
  const float high = *At<f32_be>(kBoxEmptyMax);
  box->min = Vector{low, low, low, 1.0f};
  box->max = Vector{high, high, high, 1.0f};
  for (uint32_t i = 0; i < points->Size(); i++) {
    BoxExtend(box, At<Vector>(points->first + i * VectorArray::kItemBytes));
  }
  return box;
}

void MatrixPerspective(Guest& g, Matrix* m, double field_of_view, double aspect, double near_plane,
                       double far_plane) {
  g.ctx.f1.f64 = double(float(field_of_view * 0.5));
  g.ctx.f1.f64 = crt::Tan(g, g.ctx.f1.f64);  // tan
  g.ctx.fpscr.disableFlushMode();
  const float tangent = float(g.ctx.f1.f64);
  const float depth = float(far_plane - near_plane);
  const float z_scale = float(far_plane / double(depth));
  const float z_offset = float(float(near_plane * far_plane) / double(depth));
  const float y_scale = 1.0f / tangent;
  *m = Matrix{{float(double(y_scale) / aspect), 0.0f, 0.0f, 0.0f},
              {0.0f, y_scale, 0.0f, 0.0f},
              {0.0f, 0.0f, z_scale, 1.0f},
              {0.0f, 0.0f, -z_offset, 0.0f}};
}

// The matrix's columns are the side (up x forward), the up (forward x side)
// and the forward (towards the target), each normalized; the position row
// is the eye through them, negated.
void MatrixLookAt(Guest& g, Matrix* m, const Vector* eye, const Vector* target, const Vector* up) {
  g.ctx.fpscr.disableFlushMode();
  const Vector to_target = {float(target->x) - float(eye->x), float(target->y) - float(eye->y),
                            float(target->z) - float(eye->z), 1.0f};
  const vu::Vec up_lanes = vu::Load(*Aligned(up));
  vu::VectorFloats(g);
  const vu::Vec forward = vu::Normalize(vu::Load(to_target));
  const vu::Vec side = vu::Normalize(Cross(up_lanes, forward));
  const vu::Vec up_axis = Cross(forward, side);
  const vu::Vec eye_lanes = vu::Load(*Aligned(eye));
  Vector f, s, u;
  vu::Store(f, forward);
  vu::Store(s, side);
  vu::Store(u, up_axis);
  const float eye_side = vu::X(vu::Dot3(side, eye_lanes));
  const float eye_up = vu::X(vu::Dot3(up_axis, eye_lanes));
  const float eye_forward = vu::X(vu::Dot3(forward, eye_lanes));
  vu::ScalarFloats(g);
  *m = Matrix{{s.x, u.x, f.x, 0.0f},
              {s.y, u.y, f.y, 0.0f},
              {s.z, u.z, f.z, 0.0f},
              {-eye_side, -eye_up, -eye_forward, 1.0f}};
}

// Projector::Build (sub_8257CF28): the look-at view times the perspective
// projection, times the projectors' adjustment matrix (writable data).
void ProjectorBuild(Guest& g, Matrix* out, const Vector* eye, const Vector* target, const Vector* up,
                    double field_of_view, double aspect, double near_plane, double far_plane) {
  guest::StackFrame frame(g.ctx, 256);
  Matrix* view = At<Matrix>(frame.Local(144));
  Matrix* projection = At<Matrix>(frame.Local(80));
  MatrixLookAt(g, view, eye, target, up);
  MatrixPerspective(g, projection, field_of_view, aspect, near_plane, far_plane);
  game::MatrixMultiply(g, out, view, projection);
  game::MatrixMultiply(g, out, out, At<Matrix>(kProjectorAdjust));
}

// sub_8257CE30: ProjectorBuild with an orthographic projection `width` by
// `height`, depth from `near_plane` to `far_plane` (the car scene's shadow
// projector). The view's w column is set to 1 before the look-at.
void OrthoProjectorBuild(Guest& g, Matrix* out, const Vector* eye, const Vector* target,
                         const Vector* up, double width, double height, double near_plane,
                         double far_plane) {
  guest::StackFrame frame(g.ctx, 272);
  Matrix* view = At<Matrix>(frame.Local(144));
  Matrix* projection = At<Matrix>(frame.Local(80));
  view->right.w = 1.0f;
  view->up.w = 1.0f;
  view->forward.w = 1.0f;
  view->position.w = 1.0f;
  MatrixLookAt(g, view, eye, target, up);
  const float depth = float(far_plane - near_plane);
  const float negative_depth = float(near_plane - far_plane);
  projection->position.w = 1.0f;
  projection->right = {float(2.0 / width), 0.0f, 0.0f, 0.0f};
  projection->up = {0.0f, float(2.0 / height), 0.0f, 0.0f};
  projection->forward = {0.0f, 0.0f, float(1.0 / double(depth)), 0.0f};
  projection->position.x = 0.0f;
  projection->position.y = 0.0f;
  projection->position.z = float(near_plane / double(negative_depth));
  game::MatrixMultiply(g, out, view, projection);
  game::MatrixMultiply(g, out, out, At<Matrix>(kProjectorAdjust));
}

// --- Planes, frustums and the shadow matrix ---

namespace {

// The scalar unit's fused steps, from doubles as the generated code does them.
float MultiplyAdd(float a, float b, float c) { return float(std::fma(double(a), double(b), double(c))); }
// -(a b + c)
float NegativeMultiplyAdd(float a, float b, float c) { return float(-std::fma(double(a), double(b), double(c))); }
// c - a b
float NegativeMultiplySubtract(float a, float b, float c) {
  return float(-std::fma(double(a), double(b), -double(c)));
}

// A float's exponent all 0 (zero or denormal) or all 1 (infinity or NaN).
bool ZeroOrNotFinite(float value) {
  const uint32_t exponent = std::bit_cast<uint32_t>(value) & 0x7F800000u;
  return exponent == 0 || exponent == 0x7F800000u;
}

constexpr float kLineParallel = 1e-9f;  // 0x82069C28: |dot| below it counts as parallel.

}  // namespace

// The point where three planes (normal, w the distance) meet:
// -(a.w (b x c) + b.w (c x a) + c.w (a x b)) / (a . (b x c)), w 1. False,
// with `out` left alone, when the determinant is 0, denormal or not finite.
bool PlanesMeet(Guest& g, Vector* out, const Vector* a, const Vector* b, const Vector* c) {
  vu::ScalarFloats(g);
  const Vector a1 = {a->x, a->y, a->z, 1.0f};
  const Vector b1 = {b->x, b->y, b->z, 1.0f};
  const Vector c1 = {c->x, c->y, c->z, 1.0f};
  vu::VectorFloats(g);
  const vu::Vec a_lanes = vu::Load(a1);
  const vu::Vec b_lanes = vu::Load(b1);
  const vu::Vec c_lanes = vu::Load(c1);
  Vector bc, ca, ab;
  vu::Store(bc, Cross(b_lanes, c_lanes));
  vu::Store(ca, Cross(c_lanes, a_lanes));
  vu::Store(ab, Cross(a_lanes, b_lanes));
  const float determinant = vu::X(vu::Dot3(a_lanes, vu::Load(bc)));
  vu::ScalarFloats(g);
  if (ZeroOrNotFinite(determinant)) {
    return false;
  }
  const float inverse = 1.0f / determinant;
  const float aw = a->w, bw = b->w, cw = c->w;
  const float x = -((bw * ca.x + aw * bc.x) + cw * ab.x);
  const float y = -((bw * ca.y + aw * bc.y) + cw * ab.y);
  const float z = -((bw * ca.z + aw * bc.z) + cw * ab.z);
  *out = Vector{x * inverse, y * inverse, z * inverse, 1.0f};
  return true;
}

// The frustum of a view-projection matrix: its six planes (the last column
// less and plus each of the others, normalized by the normal's length), each
// plane's normal signs (1 x, 2 y, 4 z below 0), and the eight corners where
// three planes meet (a corner whose planes don't meet keeps its x, y and z).
void FrustumFromMatrix(Guest& g, Frustum* frustum, const Matrix* m) {
  vu::ScalarFloats(g);
  for (Vector& corner : frustum->corners) {
    corner.w = 1.0f;
  }
  const Vector& r0 = m->right;
  const Vector& r1 = m->up;
  const Vector& r2 = m->forward;
  const Vector& r3 = m->position;
  Vector planes[6] = {
      {r0.w - r0.x, r1.w - r1.x, r2.w - r2.x, r3.w - r3.x},
      {r0.x + r0.w, r1.x + r1.w, r2.x + r2.w, r3.x + r3.w},
      {r0.w - r0.y, r1.w - r1.y, r2.w - r2.y, r3.w - r3.y},
      {r0.y + r0.w, r1.y + r1.w, r2.y + r2.w, r3.y + r3.w},
      {r0.w - r0.z, r1.w - r1.z, r2.w - r2.z, r3.w - r3.z},
      {r0.z + r0.w, r1.z + r1.w, r2.z + r2.w, r3.z + r3.w},
  };
  for (Vector& plane : planes) {
    const float x = plane.x, y = plane.y, z = plane.z;
    const float squared = MultiplyAdd(y, y, MultiplyAdd(z, z, x * x));
    const float scale = 1.0f / float(std::sqrt(double(squared)));
    plane = Vector{x * scale, y * scale, z * scale, plane.w * scale};
  }
  for (uint32_t i = 0; i < 6; i++) {
    frustum->planes[i] = planes[i];
  }
  for (uint32_t i = 0; i < 6; i++) {
    const Vector& plane = planes[i];
    frustum->sign_masks[i] = (plane.x < 0.0f ? 1u : 0u) | (plane.y < 0.0f ? 2u : 0u) | (plane.z < 0.0f ? 4u : 0u);
  }
  for (uint32_t corner = 0; corner < 8; corner++) {
    const Vector* a = &frustum->planes[(corner & 1) != 0 ? 4 : 5];
    const Vector* b = &frustum->planes[(corner & 2) != 0 ? 3 : 2];
    const Vector* c = &frustum->planes[(corner & 4) != 0 ? 0 : 1];
    PlanesMeet(g, &frustum->corners[corner], a, b, c);
  }
}

// Where the line from `from` to `to` meets the plane (normal, w the
// distance), w 1. False, with `out` left alone, when the line is parallel to it.
bool LineMeetsPlane(Guest& g, Vector* out, const Vector* plane, const Vector* to, const Vector* from) {
  vu::ScalarFloats(g);
  const Vector direction = {to->x - from->x, to->y - from->y, to->z - from->z, 1.0f};
  const Vector normal = {plane->x, plane->y, plane->z, 0.0f};
  const float from_distance = -(MultiplyAdd(from->x, plane->x, MultiplyAdd(from->z, plane->z, from->y * plane->y)) + plane->w);
  vu::VectorFloats(g);
  const vu::Vec unit = vu::Normalize(vu::Load(direction));
  const float along = vu::X(vu::Dot3(vu::Load(normal), unit));
  vu::ScalarFloats(g);
  if (std::fabs(along) < kLineParallel) {
    return false;
  }
  Vector unit_direction;
  vu::Store(unit_direction, unit);
  const float t = from_distance / along;
  *out = Vector{unit_direction.x * t, unit_direction.y * t, unit_direction.z * t, 1.0f};
  // `from` is read again here, after `out` is written.
  *out = Vector{out->x + from->x, out->y + from->y, out->z + from->z, 1.0f};
  return true;
}

// The planar shadow matrix: points projected from the light (w 0 a
// direction) onto the plane through `point` with `normal` (normalized first):
// (n . L + d L.w) I less L times the plane, d = -(point . n).
void MatrixShadow(Guest& g, Matrix* out, const Vector* light, const Vector* point, const Vector* normal) {
  vu::VectorFloats(g);
  Vector n;
  vu::Store(n, vu::Normalize(vu::Load(*Aligned(normal))));
  vu::ScalarFloats(g);
  const float lx = light->x;
  const float d = NegativeMultiplyAdd(point->x, n.x, MultiplyAdd(point->z, n.z, point->y * n.y));
  const float x_term = lx * n.x;
  const float dot = MultiplyAdd(light->w, d, MultiplyAdd(light->y, n.y, light->z * n.z)) + x_term;
  // Each element reads the light again after the last is written, as the original.
  f32_be* o = &out->right.x;
  const f32_be* l = &light->x;
  const float plane[4] = {n.x, n.y, n.z, d};
  for (uint32_t row = 0; row < 4; row++) {
    for (uint32_t column = 0; column < 4; column++) {
      if (row == 0 && column == 0) {
        o[0] = dot - x_term;
      } else if (row == column) {
        o[row * 4 + column] = NegativeMultiplySubtract(l[column], plane[row], dot);
      } else {
        o[row * 4 + column] = -(l[column] * plane[row]);
      }
    }
  }
}

// --- The car scene's shadow projectors ---

namespace {

// The four lanes' products summed (the vector unit's 4-dot), in every lane.
vu::Vec Dot4(vu::Vec a, vu::Vec b) { return simde_mm_dp_ps(a, b, 0xFF); }

// The row vector through the matrix (v * m) on the vector unit: each
// column's 4-dot.
vu::Vec TransformRow(vu::Vec v, const Matrix& m) {
  const float x = vu::X(Dot4(v, vu::Make(m.right.x, m.up.x, m.forward.x, m.position.x)));
  const float y = vu::X(Dot4(v, vu::Make(m.right.y, m.up.y, m.forward.y, m.position.y)));
  const float z = vu::X(Dot4(v, vu::Make(m.right.z, m.up.z, m.forward.z, m.position.z)));
  const float w = vu::X(Dot4(v, vu::Make(m.right.w, m.up.w, m.forward.w, m.position.w)));
  return vu::Make(x, y, z, w);
}

// The length of x, y and z in every lane, the vector unit's way (the dot
// times its 1 / square root estimate with one Newton step; 0 stays 0).
vu::Vec Length(vu::Vec v) {
  const vu::Vec half = vu::Splat(0.5f);
  const vu::Vec dot = vu::Dot3(v, v);
  vu::Vec estimate = simde_mm_div_ps(vu::Splat(1.0f), simde_mm_sqrt_ps(dot));
  const vu::Vec half_dot = vu::Multiply(dot, half);
  const vu::Vec zero = simde_mm_cmpeq_ps(dot, simde_mm_setzero_ps());
  const vu::Vec step = vu::NegativeMultiplySubtract(half_dot, vu::Multiply(estimate, estimate), half);
  estimate = vu::MultiplyAdd(estimate, step, estimate);
  const vu::Vec length = vu::Multiply(dot, estimate);
  return simde_mm_or_ps(simde_mm_andnot_ps(zero, length), simde_mm_and_ps(zero, dot));
}

// A plane facing up through height `y`: the normal (0, 1, 0) normalized the
// vector unit's way, and its distance as the game works it out
// (-((n.z + n.x) * 0 + n.y * y)).
Vector HorizontalPlane(Guest& g, double y) {
  vu::VectorFloats(g);
  Vector n;
  vu::Store(n, vu::Normalize(vu::Make(0.0f, 1.0f, 0.0f, 0.0f)));
  vu::ScalarFloats(g);
  const float height_term = float(double(n.y) * y);
  return Vector{n.x, n.y, n.z, NegativeMultiplyAdd(n.z + n.x, 0.0f, height_term)};
}

// Which side of the plane the point is on: n . p + d.
float PlaneSide(const Vector& plane, const Vector& p) {
  return MultiplyAdd(p.y, plane.y, MultiplyAdd(p.x, plane.x, p.z * plane.z)) + plane.w;
}

// The original's frame (1,200 bytes): the records its callees are handed sit
// at the original's offsets.
struct ShadowFitFrame {
  uint8_t linkage[80];
  Vector to_point;     // 80: a line's far end; later the projector's eye in light space.
  Vector hit;          // 96: where a line meets a plane.
  Vector point;        // 112: a near corner in the world; the light in view space; the box's center.
  VectorArray points;  // 128: the corners in light space (later overwritten as a vector).
  Matrix work;         // 144: the camera's world matrix; the warp's projection; the remap.
  Vector line_from;    // 208
  Vector eye;          // 224: the camera's position in the world.
  Vector top_plane;    // 240
  Vector bottom_plane; // 256
  Vector light;        // 272: the light's direction, normalized; later a length.
  Matrix light_view;   // 288
  Vector line_to;      // 352: later a length.
  Matrix warp;         // 368
  Matrix view;         // 432: the camera's view.
  Box bounds;          // 496
  Matrix identity;     // 528
  Vector corners[8];   // 592: the frustum's four near corners, then the four far ones.
  Frustum frustum;     // 720
  uint8_t unknown_976[224];
};
GUEST_OFFSET(ShadowFitFrame, to_point, 80);
GUEST_OFFSET(ShadowFitFrame, points, 128);
GUEST_OFFSET(ShadowFitFrame, work, 144);
GUEST_OFFSET(ShadowFitFrame, eye, 224);
GUEST_OFFSET(ShadowFitFrame, light, 272);
GUEST_OFFSET(ShadowFitFrame, light_view, 288);
GUEST_OFFSET(ShadowFitFrame, line_to, 352);
GUEST_OFFSET(ShadowFitFrame, view, 432);
GUEST_OFFSET(ShadowFitFrame, bounds, 496);
GUEST_OFFSET(ShadowFitFrame, identity, 528);
GUEST_OFFSET(ShadowFitFrame, corners, 592);
GUEST_OFFSET(ShadowFitFrame, frustum, 720);
GUEST_SIZE(ShadowFitFrame, 1200);

// Where the line from the camera to `to` meets `plane`, in view space: the
// view depth, or false.
bool PlaneHitDepth(Guest& g, ShadowFitFrame* f, const Vector* plane, float* depth) {
  if (!LineMeetsPlane(g, &f->hit, plane, &f->to_point, &f->eye)) {
    return false;
  }
  vu::VectorFloats(g);
  vu::Store(f->hit, TransformRow(vu::Load(f->hit), f->view));
  vu::ScalarFloats(g);
  *depth = f->hit.z;
  return true;
}

// The length from line_from to where the line from line_from to line_to
// meets `plane`, over `distance`, into `largest` when larger. The length is
// stored in `length_out` (all four lanes), as the original does.
void WidenByPlaneHit(Guest& g, ShadowFitFrame* f, const Vector* plane, Vector* length_out,
                     double distance, float* largest) {
  if (!LineMeetsPlane(g, &f->hit, plane, &f->line_to, &f->line_from)) {
    return;
  }
  vu::ScalarFloats(g);
  Vector* offset = reinterpret_cast<Vector*>(&f->points);
  *offset = Vector{f->hit.x - f->line_from.x, f->hit.y - f->line_from.y, f->hit.z - f->line_from.z, 1.0f};
  vu::VectorFloats(g);
  vu::Store(*length_out, Length(vu::Load(*offset)));
  vu::ScalarFloats(g);
  const float ratio = float(double(float(length_out->x)) / distance);
  if (!(*largest > ratio)) {
    *largest = ratio;
  }
}

}  // namespace

// sub_8257DFB8: the car scene's light-space perspective shadow projector. The
// camera's view frustum (its far plane brought in to `view_distance`) is cut
// by two horizontal planes at `top` and `bottom` (the heights the shadows
// fall between); its corners go into the light's space (the light looking
// along `light_direction`), a perspective warp is fitted around them from a
// projector `distance_factor` times the far plane behind them (at least
// `min_distance`), and out = the camera's view * the light's view * the warp
// * the projectors' adjustment.
void FitShadowProjector(Guest& g, Matrix* out, const CameraPass* camera, const Vector* light_direction,
                        double top, double bottom, double view_distance, double min_distance,
                        double distance_factor) {
  guest::StackFrame frame(g.ctx, uint32_t(sizeof(ShadowFitFrame)));
  ShadowFitFrame* f = At<ShadowFitFrame>(frame.Local(0));

  // The light's direction and the camera's frustum, its far plane no
  // further than `view_distance`.
  vu::VectorFloats(g);
  const vu::Vec light = vu::Normalize(vu::Load(*Aligned(light_direction)));
  vu::Store(f->light, light);
  f->view = camera->view;
  Matrix* projection = reinterpret_cast<Matrix*>(&f->corners[0]);
  *projection = camera->projection;
  vu::ScalarFloats(g);
  double far_plane = float(camera->far_plane);
  double near_plane = float(camera->near_plane);
  if (far_plane < near_plane) {
    const double nearer = far_plane;
    far_plane = near_plane;
    near_plane = nearer;
  }
  if (!(far_plane < view_distance)) {
    far_plane = view_distance;
  }
  const float aspect = float(camera->width) / float(camera->height);
  MatrixPerspective(g, projection, float(camera->field_of_view), aspect, near_plane, far_plane);
  f->points.first = 0;
  f->points.last = 0;
  f->points.end = 0;
  FrustumFromMatrix(g, &f->frustum, projection);
  vu::ScalarFloats(g);
  for (Vector& corner : f->corners) {
    corner.w = 1.0f;
  }
  f->work.right.w = 1.0f;
  f->work.up.w = 1.0f;
  f->work.forward.w = 1.0f;
  f->work.position.w = 1.0f;
  MatrixInverse(g, &f->work, &f->view);  // The camera's world matrix.

  // The two planes the shadows fall between, and the camera's position.
  f->eye = Vector{0.0f, 0.0f, 0.0f, 1.0f};
  f->hit.w = 1.0f;
  f->bottom_plane = HorizontalPlane(g, bottom);
  f->top_plane = HorizontalPlane(g, top);
  vu::VectorFloats(g);
  vu::Store(f->eye, TransformRow(vu::Load(f->eye), f->work));

  // The frustum's corners, near (0, 2, 4, 6) then far (1, 3, 5, 7).
  for (int i = 0; i < 4; i++) {
    f->corners[i] = f->frustum.corners[2 * i];
    f->corners[4 + i] = f->frustum.corners[2 * i + 1];
  }

  // The lines from the camera through each far corner that cross the bottom
  // plane (when the near corner is above it) or the top plane (when it's
  // below) within the view's depth, counted.
  int bottom_hits = 0;
  int top_hits = 0;
  for (int i = 0; i < 4; i++) {
    vu::VectorFloats(g);
    vu::Store(f->point, TransformRow(vu::Load(f->corners[i]), f->work));
    vu::Store(f->to_point, TransformRow(vu::Load(f->corners[4 + i]), f->work));
    vu::ScalarFloats(g);
    const Vector near_corner = f->point;
    float depth = 0.0f;
    if (PlaneSide(f->bottom_plane, near_corner) > 0.0f &&
        PlaneHitDepth(g, f, &f->bottom_plane, &depth) && depth > near_plane && depth < far_plane) {
      bottom_hits++;
    }
    if (PlaneSide(f->top_plane, near_corner) < 0.0f &&
        PlaneHitDepth(g, f, &f->top_plane, &depth) && depth > near_plane && depth < far_plane) {
      top_hits++;
    }
  }
  // When all four edges cross one plane, the far corners move to it.
  const Vector* cut = bottom_hits == 4 ? &f->bottom_plane : top_hits == 4 ? &f->top_plane : nullptr;
  if (cut != nullptr) {
    for (int i = 0; i < 4; i++) {
      vu::VectorFloats(g);
      vu::Store(f->to_point, TransformRow(vu::Load(f->corners[4 + i]), f->work));
      float depth;
      if (PlaneHitDepth(g, f, cut, &depth)) {
        f->corners[4 + i] = f->hit;
      }
    }
  }
  for (const Vector& corner : f->corners) {
    VectorArrayPushBack(g, &f->points, &corner);
  }

  // The light's view: its direction in view space (the view's rotation
  // only) as y, x across it and the view's forward, z across both.
  vu::ScalarFloats(g);
  f->to_point = Vector{0.0f, 0.0f, -1.0f, 0.0f};
  f->work = f->view;
  f->work.position = Vector{0.0f, 0.0f, 0.0f, 1.0f};
  f->light_view.right.w = 0.0f;
  f->light_view.up.w = 0.0f;
  f->light_view.forward.w = 0.0f;
  f->light_view.position = Vector{0.0f, 0.0f, 0.0f, 0.0f};
  vu::VectorFloats(g);
  const vu::Vec light_in_view = TransformRow(light, f->work);
  vu::Store(f->point, light_in_view);
  const vu::Vec across_raw = Cross(light_in_view, vu::Load(f->to_point));
  vu::Store(f->to_point, across_raw);
  const vu::Vec across = vu::Normalize(across_raw);
  vu::Store(f->to_point, across);
  const vu::Vec depth_axis = vu::Normalize(Cross(light_in_view, across));
  vu::Store(f->point, depth_axis);
  vu::ScalarFloats(g);
  Vector y_axis, x_axis;
  vu::Store(y_axis, light_in_view);
  vu::Store(x_axis, across);
  const Vector z_axis = f->point;
  f->light_view.right.x = x_axis.x;
  f->light_view.up.x = x_axis.y;
  f->light_view.forward.x = x_axis.z;
  f->light_view.right.y = y_axis.x;
  f->light_view.up.y = y_axis.y;
  f->light_view.forward.y = y_axis.z;
  f->light_view.right.z = z_axis.x;
  f->light_view.up.z = z_axis.y;
  f->light_view.forward.z = z_axis.z;
  f->light_view.position.w = 1.0f;

  // The corners into the light's view.
  const uint32_t first = f->points.first;
  const uint32_t last = f->points.last;
  for (uint32_t i = 0; first != 0 && i < uint32_t(int32_t(last - first) >> 4); i++) {
    Vector* corner = At<Vector>(first + i * VectorArray::kItemBytes);
    vu::VectorFloats(g);
    vu::Store(*corner, TransformRow(vu::Load(*corner), f->light_view));
  }

  // The projector's eye: behind the box's center by `distance` (the far
  // plane times `distance_factor`, at least `min_distance`).
  BoxFromPoints(&f->bounds, &f->points);
  vu::ScalarFloats(g);
  const Box& box = f->bounds;
  const float center_x = (box.min.x + box.max.x) * 0.5f;
  const float center_y = (box.max.y + box.min.y) * 0.5f;
  const float center_z = (box.max.z + box.min.z) * 0.5f;
  f->point = Vector{center_x, center_y, center_z, 1.0f};
  double distance = float(far_plane * distance_factor);
  if (!(distance > min_distance)) {
    distance = min_distance;
  }
  const float eye_x = center_x;
  const float eye_y = center_y;
  const float eye_z = float(double(float(box.min.z)) - distance);
  f->to_point = Vector{eye_x, eye_y, eye_z, 1.0f};

  // The corners' spread across the eye's view (x / z and y / z) and the
  // deepest one.
  float spread_x = 0.0f;
  float spread_y = 0.0f;
  float deepest = 0.0f;
  for (uint32_t p = first; p != last; p += VectorArray::kItemBytes) {
    const Vector& corner = *At<Vector>(p);
    const float z = corner.z - eye_z;
    const float x = corner.x - eye_x;
    const float y = corner.y - eye_y;
    const float inverse = 1.0f / z;
    const float sx = x * inverse;
    if (!(spread_x > std::fabs(sx))) {
      spread_x = std::fabs(sx);
    }
    const float sy = y * inverse;
    if (!(spread_y > std::fabs(sy))) {
      spread_y = std::fabs(sy);
    }
    if (!(deepest > z)) {
      deepest = z;
    }
  }

  // The light's view moved to the eye.
  f->identity = Matrix{{1.0f, 0.0f, 0.0f, 0.0f},
                       {0.0f, 1.0f, 0.0f, 0.0f},
                       {0.0f, 0.0f, 1.0f, 0.0f},
                       {0.0f, 0.0f, 0.0f, 1.0f}};
  f->work.right.w = 1.0f;
  f->work.up.w = 1.0f;
  f->work.forward.w = 1.0f;
  f->work.position.w = 1.0f;
  Matrix* move = reinterpret_cast<Matrix*>(&f->corners[0]);
  *move = f->identity;
  move->position.x = -eye_x;
  move->position.y = -eye_y;
  move->position.z = -eye_z;
  MatrixMultiply(g, &f->light_view, &f->light_view, move);
  MatrixInverse(g, &f->work, &f->light_view);

  // Where the light's line through the eye's point `distance` along the
  // depth axis meets each plane widens the y spread.
  vu::ScalarFloats(g);
  const float step_x = float(distance * double(z_axis.x));
  const float step_y = float(distance * double(z_axis.y));
  const float step_z = float(distance * double(z_axis.z));
  f->line_from.w = 1.0f;
  f->point.w = 1.0f;
  Vector* offset = reinterpret_cast<Vector*>(&f->points);
  offset->w = 1.0f;
  f->line_to.w = 1.0f;
  vu::VectorFloats(g);
  vu::Store(f->line_from, TransformRow(vu::Load(f->to_point), f->work));
  vu::ScalarFloats(g);
  const Vector& light_vector = f->light;
  const float from_x = step_x + f->line_from.x;
  const float from_y = f->line_from.y + step_y;
  const float from_z = f->line_from.z + step_z;
  f->point = Vector{from_x, from_y, from_z, 1.0f};
  f->line_from = f->point;
  *offset = Vector{from_x + light_vector.x, light_vector.y + from_y, light_vector.z + from_z, 1.0f};
  f->line_to = *offset;
  WidenByPlaneHit(g, f, &f->top_plane, &f->light, distance, &spread_y);
  WidenByPlaneHit(g, f, &f->bottom_plane, &f->line_to, distance, &spread_y);

  // The warp: a perspective from the eye over the spread, depth from the
  // eye to the deepest corner.
  vu::ScalarFloats(g);
  const float height = float(double(spread_y) * distance);
  const float width = float(double(spread_x) * distance);
  const float depth_near = float(double(deepest) - distance);
  const float depth_product = float(double(deepest) * distance);
  const float depth_far = float(distance - double(deepest));
  const float double_height = height * 2.0f;
  const float double_width = width * 2.0f;
  const float z_scale = deepest / depth_near;
  const float z_offset = depth_product / depth_far;
  const float y_scale = float(distance / double(double_height)) * 2.0f;
  const float x_scale = float(distance / double(double_width)) * 2.0f;
  f->work = Matrix{{x_scale, 0.0f, 0.0f, 0.0f},
                   {0.0f, y_scale, 0.0f, 0.0f},
                   {0.0f, 0.0f, z_scale, 1.0f},
                   {0.0f, 0.0f, z_offset, 0.0f}};
  MatrixMultiply(g, &f->light_view, &f->light_view, &f->work);

  // Into the shadow texture's axes and depth range.
  f->warp = Matrix{{-1.0f, 0.0f, 0.0f, 0.0f},
                   {0.0f, 0.0f, -1.0f, 0.0f},
                   {0.0f, 1.0f, 0.0f, 0.0f},
                   {0.0f, -0.5f, 1.5f, 1.0f}};
  f->work = Matrix{{1.0f, 0.0f, 0.0f, 0.0f},
                   {0.0f, 2.0f, 0.0f, 0.0f},
                   {0.0f, 0.0f, 0.5f, 0.0f},
                   {0.0f, 0.0f, -0.25f, 1.0f}};
  MatrixMultiply(g, &f->warp, &f->warp, &f->work);
  MatrixMultiply(g, &f->light_view, &f->light_view, &f->warp);
  MatrixMultiply(g, out, &f->view, &f->light_view);
  MatrixMultiply(g, out, out, At<Matrix>(kProjectorAdjust));
  if (first != 0) {
    memory::OperatorDelete(g, first);
  }
}

// --- Vector arrays (std::vector of 16-byte items) ---

namespace {

constexpr uint32_t kMaxVectorArraySize = 0x0FFFFFFF;

// An item copied as it is (two doublewords); to 0 copies nothing.
void CopyItem(uint32_t to, uint32_t from) {
  if (to != 0) {
    std::memcpy(At<Vector>(to), At<Vector>(from), VectorArray::kItemBytes);
  }
}

void PutItem(uint32_t to, const Vector& value) {
  if (to != 0) {
    std::memcpy(At<Vector>(to), &value, VectorArray::kItemBytes);
  }
}

// std::allocator::allocate (sub_8257DA70): an overflowing count raises
// bad_alloc first.
uint32_t VectorArrayAllocate(Guest& g, VectorArray*, uint32_t count) {
  return game::AllocateArray(g, count, VectorArray::kItemBytes);
}

}  // namespace

uint32_t VectorArraySize(const VectorArray* array) { return array->Size(); }

// std::vector::_Insert_n: `count` copies of the value before `where`,
// growing by half when full (items moved one at a time).
void VectorArrayInsertN(Guest& g, VectorArray* array, uint32_t where, uint32_t count,
                        const Vector* value) {
  constexpr uint32_t kItem = VectorArray::kItemBytes;
  Vector item;
  std::memcpy(&item, value, kItem);
  const uint32_t capacity = array->Capacity();
  if (count == 0) {
    return;
  }
  if (kMaxVectorArraySize - array->Size() < count) {
    game::ThrowVectorLengthError(g);  // std::_Xlen (throws)
    return;
  }
  if (capacity < array->Size() + count) {
    const uint32_t growth = capacity >> 1;
    uint32_t new_capacity = kMaxVectorArraySize - growth >= capacity ? growth + capacity : 0;
    if (new_capacity < array->Size() + count) {
      new_capacity = array->Size() + count;
    }
    const uint32_t storage = VectorArrayAllocate(g, array, new_capacity);
    uint32_t to = storage;
    for (uint32_t from = array->first; from != where; from += kItem, to += kItem) {
      CopyItem(to, from);
    }
    for (uint32_t i = 0; i < count; i++) {
      PutItem(to + i * kItem, item);
    }
    const uint32_t last = array->last;
    for (uint32_t from = where, at = to + count * kItem; from != last; from += kItem, at += kItem) {
      CopyItem(at, from);
    }
    const uint32_t new_size = array->Size() + count;
    if (array->first != 0) {
      OperatorDelete(g, array->first);
    }
    array->first = storage;
    array->end = storage + new_capacity * kItem;
    array->last = storage + new_size * kItem;
    return;
  }

  const uint32_t bytes = count * kItem;
  const uint32_t last = array->last;
  if (uint32_t(int32_t(last - where) >> 4) < count) {
    // The items after `where` move past the new ones; the rest of the new
    // ones go past the old end, then over the moved items' places.
    for (uint32_t from = where, to = where + bytes; from != last; from += kItem, to += kItem) {
      CopyItem(to, from);
    }
    const uint32_t beyond = count - uint32_t(int32_t(array->last - where) >> 4);
    for (uint32_t i = 0, at = array->last; i < beyond; i++, at += kItem) {
      PutItem(at, item);
    }
    const uint32_t new_last = array->last + bytes;
    array->last = new_last;
    for (uint32_t at = where; at != new_last - bytes; at += kItem) {
      std::memcpy(At<Vector>(at), &item, kItem);
    }
    return;
  }

  // The last `count` items move past the end, the rest shift back, then the
  // new ones go in at `where`.
  uint32_t to = last;
  for (uint32_t from = last - bytes; from != last; from += kItem, to += kItem) {
    CopyItem(to, from);
  }
  array->last = to;
  for (uint32_t from = last - bytes, at = last; from != where;) {
    from -= kItem;
    at -= kItem;
    std::memcpy(At<Vector>(at), At<Vector>(from), kItem);
  }
  for (uint32_t at = where; at != where + bytes; at += kItem) {
    std::memcpy(At<Vector>(at), &item, kItem);
  }
}

uint32_t VectorArrayInsert(Guest& g, VectorArray* array, uint32_t where, const Vector* value) {
  const uint32_t offset = array->Size() == 0 ? 0 : uint32_t(int32_t(where - array->first) >> 4);
  VectorArrayInsertN(g, array, where, 1, value);
  return array->first + offset * VectorArray::kItemBytes;
}

void VectorArrayPushBack(Guest& g, VectorArray* array, const Vector* value) {
  if (array->first != 0 && array->Size() < array->Capacity()) {
    PutItem(array->last, *value);
    array->last = array->last + VectorArray::kItemBytes;
    return;
  }
  VectorArrayInsert(g, array, array->last, value);
}

}  // namespace game

#define SBX_MODELS_FALLBACK(name)   \
  GUEST_FUNC_PROLOGUE();            \
  Guest g(ctx, base);

// --- Shaders ---

// Shaders::LoadAll
extern "C" GUEST_FUNC(sub_820A0A88) {
  SBX_MODELS_FALLBACK(sub_820A0A88)
  game::ShadersLoadAll(g);
}

// Shaders::LoadPair: r3 vertex shader file id, r4 pair.
extern "C" GUEST_FUNC(sub_820A09D8) {
  SBX_MODELS_FALLBACK(sub_820A09D8)
  ShadersLoadPair(g, ctx.r3.u32, ctx.r4.u32);
}

// SetSharedShaders. Returns r3.
extern "C" GUEST_FUNC(sub_8256F240) {
  SBX_MODELS_FALLBACK(sub_8256F240)
  At<u32_be>(kSharedShaders)[0] = ctx.r3.u32;
  At<u32_be>(kSharedShaders)[1] = ctx.r4.u32;
}

// DrawGlobals::Init: r4 the other blocks' bytes, r5 the vertices.
extern "C" GUEST_FUNC(sub_8256F9F8) {
  SBX_MODELS_FALLBACK(sub_8256F9F8)
  game::DrawGlobalsInit(g, ctx.r4.u32, ctx.r5.u32);
}

// SharedVertexShader and SharedPixelShader: 0 before they're set.
extern "C" GUEST_FUNC(sub_8256F258) {
  SBX_MODELS_FALLBACK(sub_8256F258)
  ctx.r3.u64 = game::SharedVertexShader(ctx.r3.u32);
}

extern "C" GUEST_FUNC(sub_8256F280) {
  SBX_MODELS_FALLBACK(sub_8256F280)
  ctx.r3.u64 = game::SharedPixelShader(ctx.r3.u32);
}

// VertexDeclaration
extern "C" GUEST_FUNC(sub_8256F2A8) {
  SBX_MODELS_FALLBACK(sub_8256F2A8)
  ctx.r3.u64 = game::VertexDeclaration(g, ctx.r3.s32, ctx.r4.s32, ctx.r5.s32);
}

// --- Part models ---

// PartModel::PartModel
extern "C" GUEST_FUNC(sub_820CE6E8) {
  SBX_MODELS_FALLBACK(sub_820CE6E8)
  ctx.r3.u64 = game::PartModelConstruct(g, At<PartModel>(ctx.r3.u32));
}

// PartModel::~PartModel
extern "C" GUEST_FUNC(sub_820CE750) {
  SBX_MODELS_FALLBACK(sub_820CE750)
  game::PartModelDestruct(g, At<PartModel>(ctx.r3.u32));
}

// PartModel::Clear. Returns r3.
extern "C" GUEST_FUNC(sub_820CE788) {
  SBX_MODELS_FALLBACK(sub_820CE788)
  ClearPartModel(At<PartModel>(ctx.r3.u32));
}

// Model::SetVinylTextures
extern "C" GUEST_FUNC(sub_820CE7B8) {
  SBX_MODELS_FALLBACK(sub_820CE7B8)
  game::ModelSetVinylTextures(At<PartModel>(ctx.r3.u32), ctx.r4.u32, ctx.r5.u32);
}

// --- Memory blocks ---

// ScopedLock::ScopedLock
ScopedLock* game::ScopedLockConstruct(Guest& g, ScopedLock* holder, uint32_t section) {
  holder->lock = section;
  CriticalSectionEnter(g, holder->lock);
  return holder;
}
extern "C" GUEST_FUNC(sub_82574180) {
  SBX_MODELS_FALLBACK(sub_82574180)
  ctx.r3.u64 = AddressOf(game::ScopedLockConstruct(g, At<ScopedLock>(ctx.r3.u32), ctx.r4.u32));
}

// ScopedLock::~ScopedLock
void game::ScopedLockDestruct(Guest& g, ScopedLock* holder) {
  game::kernel::LeaveCriticalSection(g, holder->lock);  // Unlock
}
extern "C" GUEST_FUNC(sub_825741B8) {
  SBX_MODELS_FALLBACK(sub_825741B8)
  game::ScopedLockDestruct(g, At<ScopedLock>(ctx.r3.u32));
}

// Memory::AllocPhysical: r4 is XMemAlloc's attributes.
extern "C" GUEST_FUNC(sub_82573CC8) {
  SBX_MODELS_FALLBACK(sub_82573CC8)
  const uint32_t bytes = ctx.r3.u32;
  const uint32_t attributes = ctx.r4.u32;
  ctx.r3.u64 = AllocPhysical(g, bytes, attributes);
}

// PendingFrees::FreeDue (the frame start's)
extern "C" GUEST_FUNC(sub_82573DD8) {
  SBX_MODELS_FALLBACK(sub_82573DD8)
  game::FreeDuePendingFrees(g);
}

// PendingFrees::Clear: r3 the list (the pending frees, from an exit handler).
extern "C" GUEST_FUNC(sub_82573D68) {
  SBX_MODELS_FALLBACK(sub_82573D68)
  game::ClearPendingFrees(g, At<PtrList>(ctx.r3.u32));
}

// WorkMem::Flip
extern "C" GUEST_FUNC(sub_8256F5F8) {
  SBX_MODELS_FALLBACK(sub_8256F5F8)
  FlipWorkMemory();
}

// Draw::FreeBlocks (the render service's destructor's)
extern "C" GUEST_FUNC(sub_8256F1D0) {
  SBX_MODELS_FALLBACK(sub_8256F1D0)
  game::FreeDrawBlocks(g);
}

// Memory::FreeLater
extern "C" GUEST_FUNC(sub_82574010) {
  SBX_MODELS_FALLBACK(sub_82574010)
  game::FreeLater(g, ctx.r3.u32);
}

// Memory::FreePhysicalLater
extern "C" GUEST_FUNC(sub_82574098) {
  SBX_MODELS_FALLBACK(sub_82574098)
  const uint32_t block = ctx.r3.u32;
  const uint32_t attributes = ctx.r4.u32;
  FreePhysicalLater(g, block, attributes);
}

// PendingFrees::Insert: r4 is the node to insert before.
extern "C" GUEST_FUNC(sub_82573F98) {
  SBX_MODELS_FALLBACK(sub_82573F98)
  PtrList* list = At<PtrList>(ctx.r3.u32);
  PtrListNode* where = At<PtrListNode>(ctx.r4.u32);
  const uint32_t value = *At<u32_be>(ctx.r5.u32);
  PendingFreesInsert(g, list, where, value);
}

// PendingFrees::IncSize
extern "C" GUEST_FUNC(sub_82573EF8) {
  SBX_MODELS_FALLBACK(sub_82573EF8)
  PtrList* list = At<PtrList>(ctx.r3.u32);
  const uint32_t count = ctx.r4.u32;
  PendingFreesIncSize(g, list, count);
}

// --- XPRs ---

// XPR::XPR
extern "C" GUEST_FUNC(sub_8257C780) {
  SBX_MODELS_FALLBACK(sub_8257C780)
  game::XprConstruct(At<XPR>(ctx.r3.u32));
}

// XPR::~XPR and XPR::Release
extern "C" GUEST_FUNC(sub_8257CA60) {
  SBX_MODELS_FALLBACK(sub_8257CA60)
  game::XprFree(g, At<XPR>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_8257C9C0) {
  SBX_MODELS_FALLBACK(sub_8257C9C0)
  game::XprFree(g, At<XPR>(ctx.r3.u32));
}

// XPR::FindTexture: case-insensitive.
extern "C" GUEST_FUNC(sub_8257C7A0) {
  SBX_MODELS_FALLBACK(sub_8257C7A0)
  ctx.r3.u64 = game::XprFindTexture(g, At<XPR>(ctx.r3.u32), ctx.r4.u32);
}

// Resource::Relocate
extern "C" GUEST_FUNC(sub_82354B30) {
  SBX_MODELS_FALLBACK(sub_82354B30)
  game::RelocateResource(g, At<GpuResource>(ctx.r3.u32), ctx.r4.u32);
}

// DynamicVertices::Allocate; the space is marked written for the renderer.
extern "C" GUEST_FUNC(sub_82570568) {
  GUEST_FUNC_PROLOGUE();
  const uint32_t bytes = ctx.r4.u32;
  Guest g(ctx, base);
  ctx.r3.u64 = DynamicVerticesAllocate(g, At<u32_be>(ctx.r3.u32), bytes);
}

// TextureHeader::Relocate
extern "C" GUEST_FUNC(sub_82354AC8) {
  SBX_MODELS_FALLBACK(sub_82354AC8)
  RelocateTexture(At<GpuResource>(ctx.r3.u32), ctx.r4.u32, ctx.r5.u32);
}

// TextureHeader::MipLevelCount
extern "C" GUEST_FUNC(sub_822A3150) {
  SBX_MODELS_FALLBACK(sub_822A3150)
  ctx.r3.u64 = MipLevelCount(At<GpuResource>(ctx.r3.u32));
}

// --- XPR lists ---

// XPRList::XPRList: slot count -1 means 64.
extern "C" GUEST_FUNC(sub_8257A150) {
  SBX_MODELS_FALLBACK(sub_8257A150)
  XPRList* list = At<XPRList>(ctx.r3.u32);
  game::XprListConstruct(g, list, ctx.r4.s32);
  ctx.r3.u64 = AddressOf(list);
}

// XPRList::~XPRList
extern "C" GUEST_FUNC(sub_82579948) {
  SBX_MODELS_FALLBACK(sub_82579948)
  XprListDestruct(g, At<XPRList>(ctx.r3.u32));
}

// XPRList::Get (vtable slot 3)
extern "C" GUEST_FUNC(sub_82579FB8) {
  SBX_MODELS_FALLBACK(sub_82579FB8)
  const PointerVector& items = At<XPRList>(ctx.r3.u32)->items;
  const uint32_t slot = ctx.r4.u32;
  ctx.r3.u64 = items.first != 0 && slot < items.Size() ? uint32_t(*Element<u32_be>(items.first, slot)) : 0;
}

// PointerVector::at
extern "C" GUEST_FUNC(sub_82579F48) {
  SBX_MODELS_FALLBACK(sub_82579F48)
  PointerVector* vector = At<PointerVector>(ctx.r3.u32);
  const uint32_t index = ctx.r4.u32;
  if (vector->first == 0 || vector->Size() <= index) {
    game::ThrowVectorRangeError(g);  // std::_Xran
  }
  ctx.r3.u64 = vector->first + index * 4;
}

// PointerVector::reserve
extern "C" GUEST_FUNC(sub_82579E70) {
  SBX_MODELS_FALLBACK(sub_82579E70)
  game::PointersReserve(g, At<PointerVector>(ctx.r3.u32), ctx.r4.u32);
}

// PointerVector::allocate
extern "C" GUEST_FUNC(sub_82576800) {
  SBX_MODELS_FALLBACK(sub_82576800)
  ctx.r3.u64 = PointersAllocate(g, At<PointerVector>(ctx.r3.u32), ctx.r4.u32);
}

// PointerVector::assign
extern "C" GUEST_FUNC(sub_8257A0D0) {
  SBX_MODELS_FALLBACK(sub_8257A0D0)
  PointerVector* vector = At<PointerVector>(ctx.r3.u32);
  const uint32_t count = ctx.r4.u32;
  const uint32_t value = *At<u32_be>(ctx.r5.u32);
  PointersAssign(g, vector, count, value);
}

// PointerVector::insert (n copies)
extern "C" GUEST_FUNC(sub_82579B98) {
  SBX_MODELS_FALLBACK(sub_82579B98)
  PointerVector* vector = At<PointerVector>(ctx.r3.u32);
  const uint32_t where = ctx.r4.u32;
  const uint32_t count = ctx.r5.u32;
  const uint32_t value = *At<u32_be>(ctx.r6.u32);
  PointersInsertN(g, vector, where, count, value);
}

// PointerVector::clear
extern "C" GUEST_FUNC(sub_825768C0) {
  SBX_MODELS_FALLBACK(sub_825768C0)
  ctx.r3.u64 = PointersClear(At<PointerVector>(ctx.r3.u32));
}

// --- Models ---

// Model::Model
extern "C" GUEST_FUNC(sub_8257A1C0) {
  SBX_MODELS_FALLBACK(sub_8257A1C0)
  ctx.r3.u64 = AddressOf(game::ModelConstruct(g, At<Model>(ctx.r3.u32)));
}

// Model::~Model
extern "C" GUEST_FUNC(sub_8257A858) {
  SBX_MODELS_FALLBACK(sub_8257A858)
  game::ModelDestruct(g, At<Model>(ctx.r3.u32));
}

// Model's deleting destructor (vtable slot 0): r4 the flags (1 frees it).
extern "C" GUEST_FUNC(sub_8257C1E8) {
  SBX_MODELS_FALLBACK(sub_8257C1E8)
  Model* model = At<Model>(ctx.r3.u32);
  const uint32_t flags = ctx.r4.u32;
  game::ModelDestruct(g, model);
  if ((flags & 1) != 0) {
    OperatorDelete(g, AddressOf(model));
  }
  ctx.r3.u64 = AddressOf(model);
}

// Model::Load: r5 is an XPR file or 0.
extern "C" GUEST_FUNC(sub_8257C238) {
  SBX_MODELS_FALLBACK(sub_8257C238)
  Model* model = At<Model>(ctx.r3.u32);
  const uint32_t file = ctx.r4.u32;
  const uint32_t xpr_file = ctx.r5.u32;
  game::ModelLoad(g, model, file, xpr_file);
}

// Mesh::Parse
extern "C" GUEST_FUNC(sub_8257BD58) {
  SBX_MODELS_FALLBACK(sub_8257BD58)
  Model* model = At<Model>(ctx.r3.u32);
  const uint32_t file = ctx.r4.u32;
  MeshParse(g, model, file);
}

// Model::Release
extern "C" GUEST_FUNC(sub_8257A270) {
  SBX_MODELS_FALLBACK(sub_8257A270)
  game::ModelRelease(g, At<Model>(ctx.r3.u32));
}

// Model::MaterialCount
extern "C" GUEST_FUNC(sub_8257A3D8) {
  SBX_MODELS_FALLBACK(sub_8257A3D8)
  ctx.r3.u64 = game::MaterialCount(At<Model>(ctx.r3.u32), ctx.r4.u32, ctx.r5.s32);
}

// Model::Material
extern "C" GUEST_FUNC(sub_8257A420) {
  SBX_MODELS_FALLBACK(sub_8257A420)
  ctx.r3.u64 = AddressOf(game::ModelMaterial(At<Model>(ctx.r3.u32), ctx.r4.u32, ctx.r5.u32, ctx.r6.s32));
}

// --- Skeletons over a node file ---

// NodeFile::View
extern "C" GUEST_FUNC(sub_82587928) {
  SBX_MODELS_FALLBACK(sub_82587928)
  NodeFileViewOf(At<NodeFileView>(ctx.r3.u32), ctx.r4.u32);
}

// SkeletonBase::SetUp
extern "C" GUEST_FUNC(sub_82580098) {
  SBX_MODELS_FALLBACK(sub_82580098)
  SkeletonBase* skeleton = At<SkeletonBase>(ctx.r3.u32);
  const uint32_t file = ctx.r4.u32;
  const uint32_t matrices = ctx.r5.u32;
  const int32_t instances = ctx.r6.s32;
  SkeletonSetUp(g, skeleton, file, matrices, instances);
}

// Skeleton::Bind
extern "C" GUEST_FUNC(sub_8257F1D8) {
  SBX_MODELS_FALLBACK(sub_8257F1D8)
  Skeleton* skeleton = At<Skeleton>(ctx.r3.u32);
  const uint32_t file = ctx.r4.u32;
  const uint32_t matrices = ctx.r5.u32;
  SkeletonBind(g, skeleton, file, matrices);
}

// Skeleton::ResetPose
extern "C" GUEST_FUNC(sub_8257F2A8) {
  SBX_MODELS_FALLBACK(sub_8257F2A8)
  SkeletonResetPose(g, At<Skeleton>(ctx.r3.u32));
}

// Model::RecordMaterials
extern "C" GUEST_FUNC(sub_820CEA60) {
  SBX_MODELS_FALLBACK(sub_820CEA60)
  PartModel* part = At<PartModel>(ctx.r3.u32);
  const uint32_t shape = ctx.r4.u32;
  const int32_t group = ctx.r5.s32;
  const uint32_t set_shaders = ctx.r6.u32;
  ctx.r3.u64 = game::ModelRecordMaterials(g, part, shape, group, set_shaders);
}

// Model::RecordShape
extern "C" GUEST_FUNC(sub_8257AE50) {
  SBX_MODELS_FALLBACK(sub_8257AE50)
  Model* model = At<Model>(ctx.r3.u32);
  const uint32_t shape = ctx.r4.u32;
  const int32_t group = ctx.r5.s32;
  const uint32_t set_shaders = ctx.r6.u32;
  const uint32_t pixel_color = ctx.r7.u32;
  const uint32_t vertex_scale = ctx.r8.u32;
  ctx.r3.u64 = game::ModelRecordShape(g, model, shape, group, set_shaders, pixel_color, vertex_scale);
}

// Skeleton::LocalMatrices
extern "C" GUEST_FUNC(sub_8257F410) {
  SBX_MODELS_FALLBACK(sub_8257F410)
  SkeletonLocalMatrices(g, At<Skeleton>(ctx.r3.u32));
}

// Skeleton::UpdateNodeMatrices
extern "C" GUEST_FUNC(sub_82581AA8) {
  SBX_MODELS_FALLBACK(sub_82581AA8)
  game::SkeletonUpdateNodeMatrices(g, At<Skeleton>(ctx.r3.u32));
}

// PartModel's deleting destructor.
extern "C" GUEST_FUNC(sub_820CE9E0) {
  SBX_MODELS_FALLBACK(sub_820CE9E0)
  const uint32_t part = ctx.r3.u32;
  const uint32_t flags = ctx.r4.u32;
  game::PartModelDestruct(g, At<PartModel>(part));
  if ((flags & 1) != 0) {
    game::memory::OperatorDelete(g, part);  // operator delete
  }
  ctx.r3.u64 = part;
}

// --- Pointer vectors and locks ---

// PointerVector::insert of one: r3 where the result goes, r4 the vector, r5
// where, r6 the value's address. Returns r3.
extern "C" GUEST_FUNC(sub_82576A48) {
  SBX_MODELS_FALLBACK(sub_82576A48)
  const uint32_t out = ctx.r3.u32;
  const uint32_t value = *At<u32_be>(ctx.r6.u32);
  *At<u32_be>(out) = game::PointersInsert(g, At<PointerVector>(ctx.r4.u32), ctx.r5.u32, value);
  ctx.r3.u64 = out;
}

// PointerVector::push_back: r4 the value's address.
extern "C" GUEST_FUNC(sub_82576DC0) {
  SBX_MODELS_FALLBACK(sub_82576DC0)
  PointersPushBack(g, At<PointerVector>(ctx.r3.u32), *At<u32_be>(ctx.r4.u32));
}

// std::copy_backward of words: r3 first, r4 last, r5 the destination's end.
extern "C" GUEST_FUNC(sub_82576870) {
  SBX_MODELS_FALLBACK(sub_82576870)
  ctx.r3.u64 = PointersCopyBackward(g, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32);
}

// CriticalSection::CriticalSection: returns the section.
extern "C" GUEST_FUNC(sub_82574148) {
  SBX_MODELS_FALLBACK(sub_82574148)
  const uint32_t section = ctx.r3.u32;
  game::CriticalSectionInit(g, section);
  ctx.r3.u64 = section;
}

// EnterCriticalSection
extern "C" GUEST_FUNC(sub_82574178) {
  SBX_MODELS_FALLBACK(sub_82574178)
  CriticalSectionEnter(g, ctx.r3.u32);
}

// --- XPR lists' virtuals (vtable 0x82069A94) ---

// Slot 0: the items' storage reserved (r4 the count).
extern "C" GUEST_FUNC(sub_82579FB0) {
  SBX_MODELS_FALLBACK(sub_82579FB0)
  PointersReserve(g, &At<XPRList>(ctx.r3.u32)->items, ctx.r4.u32);
}

// Slot 1: the slot count (the items' capacity).
extern "C" GUEST_FUNC(sub_82579868) {
  SBX_MODELS_FALLBACK(sub_82579868)
  ctx.r3.u64 = At<XPRList>(ctx.r3.u32)->items.Capacity();
}

// Slot 2 (Reset): every slot emptied.
extern "C" GUEST_FUNC(sub_82579890) {
  SBX_MODELS_FALLBACK(sub_82579890)
  PointerVector& items = At<XPRList>(ctx.r3.u32)->items;
  for (uint32_t at = items.first; at != items.last; at += 4) {
    *At<u32_be>(at) = 0;
  }
}

// Slots 5 to 7: r4 the slot, r5 the texture's index in that XPR; 0 for an empty slot.
extern "C" GUEST_FUNC(sub_825797A8) {
  SBX_MODELS_FALLBACK(sub_825797A8)
  const uint32_t index = ctx.r5.u32;
  const uint32_t xpr = g.CallVirtual(At<XPRList>(ctx.r3.u32), XPRList::kGetSlot, ctx.r4.u32);
  ctx.r3.u64 = xpr != 0 ? game::XprGetTexture(At<XPR>(xpr), index) : 0;
}

// Slots 8 to 10: r4 the slot, r5 the texture's name; 0 for an empty slot.
extern "C" GUEST_FUNC(sub_82579808) {
  SBX_MODELS_FALLBACK(sub_82579808)
  const uint32_t name = ctx.r5.u32;
  const uint32_t xpr = g.CallVirtual(At<XPRList>(ctx.r3.u32), XPRList::kGetSlot, ctx.r4.u32);
  ctx.r3.u64 = xpr != 0 ? XprFindTexture(g, At<XPR>(xpr), name) : 0;
}

// Slot 11, the deleting destructor: r4 the flags.
extern "C" GUEST_FUNC(sub_825799A8) {
  SBX_MODELS_FALLBACK(sub_825799A8)
  XPRList* list = At<XPRList>(ctx.r3.u32);
  const uint32_t flags = ctx.r4.u32;
  XprListDestruct(g, list);
  if ((flags & 1) != 0) {
    OperatorDelete(g, AddressOf(list));
  }
  ctx.r3.u64 = AddressOf(list);
}

// XPR::GetTexture: r4 the index.
extern "C" GUEST_FUNC(sub_8257CA30) {
  SBX_MODELS_FALLBACK(sub_8257CA30)
  ctx.r3.u64 = game::XprGetTexture(At<XPR>(ctx.r3.u32), ctx.r4.u32);
}

// std::_Uninitialized_copy of words: r3 first, r4 last, r5 the destination.
extern "C" GUEST_FUNC(sub_825798E8) {
  SBX_MODELS_FALLBACK(sub_825798E8)
  ctx.r3.u64 = CopyPointers(ctx.r3.u32, ctx.r4.u32, ctx.r5.u32);
}

// --- The vector errors ---

namespace {

// std::_Xlen and std::_Xran: the message into a std::string on the
// original's frame, a length_error or out_of_range made from it there, the
// raise handler ([0x82973468]) if set, the error's virtual 2, then the
// runtime's raise (sub_8258C158); the error and the string destroyed after.
void ThrowVectorError(Guest& g, uint32_t message, uint32_t length) {
  constexpr uint32_t kRaiseHandler = 0x82973468;
  constexpr uint32_t kExceptionVtable = 0x82000CF4;
  constexpr uint32_t kRaiseSlot = 2;
  guest::StackFrame frame(g.ctx, 176);
  const uint32_t text = frame.Local(80);       // std::string
  const uint32_t error = frame.Local(112);
  *At<u32_be>(text + 24) = 15;  // Capacity: the short buffer.
  *At<u32_be>(text + 20) = 0;   // Size.
  *At<uint8_t>(text + 4) = 0;
  game::StringAssign(g, At<game::String>(text), At<char>(message), length);  // std::string::assign
  const uint32_t made = AddressOf(game::ConstructRangeError(g, At<game::LogicError>(error),
                                                            At<game::String>(text)));  // The error's constructor
  if (const uint32_t handler = *At<u32_be>(kRaiseHandler)) {
    g.CallAddress(handler, made);
  }
  g.CallVirtual(At<void>(made), kRaiseSlot);
  game::crt::Throw(g, made);  // The runtime's raise
  *At<u32_be>(error) = kExceptionVtable;
  game::DestroyLogicError(g, At<game::LogicError>(error));  // The error's destructor
  if (*At<u32_be>(text + 24) >= 16) {
    OperatorDelete(g, *At<u32_be>(text + 4));
  }
}

}  // namespace

// std::_Xlen: "vector<T> too long".
void game::ThrowVectorLengthError(Guest& g) { ThrowVectorError(g, 0x82000D58, 18); }
extern "C" GUEST_FUNC(sub_82579A18) {
  SBX_MODELS_FALLBACK(sub_82579A18)
  game::ThrowVectorLengthError(g);
}

// std::_Xran: "invalid vector<T> subscript".
void game::ThrowVectorRangeError(Guest& g) { ThrowVectorError(g, 0x820021CC, 27); }
extern "C" GUEST_FUNC(sub_82579AD8) {
  SBX_MODELS_FALLBACK(sub_82579AD8)
  game::ThrowVectorRangeError(g);
}

// --- Vector arrays: r3 the array (Insert: r3 the iterator out, r4 the array) ---

extern "C" GUEST_FUNC(sub_8257CB00) {  // VectorArray::size
  SBX_MODELS_FALLBACK(sub_8257CB00)
  (void)g;
  ctx.r3.u64 = game::VectorArraySize(At<game::VectorArray>(ctx.r3.u32));
}

// r4 the count; the storage.
extern "C" GUEST_FUNC(sub_8257DA70) {  // VectorArray's allocate
  SBX_MODELS_FALLBACK(sub_8257DA70)
  ctx.r3.u64 = game::VectorArrayAllocate(g, At<game::VectorArray>(ctx.r3.u32), ctx.r4.u32);
}

// r4 where, r5 the count, r6 the value's address.
extern "C" GUEST_FUNC(sub_8257DAE0) {  // VectorArray::_Insert_n
  SBX_MODELS_FALLBACK(sub_8257DAE0)
  game::VectorArrayInsertN(g, At<game::VectorArray>(ctx.r3.u32), ctx.r4.u32, ctx.r5.u32,
                           At<game::Vector>(ctx.r6.u32));
}

// r5 where, r6 the value's address; r3 the iterator.
extern "C" GUEST_FUNC(sub_8257DE98) {  // VectorArray::insert
  SBX_MODELS_FALLBACK(sub_8257DE98)
  u32_be* out = At<u32_be>(ctx.r3.u32);
  *out = game::VectorArrayInsert(g, At<game::VectorArray>(ctx.r4.u32), ctx.r5.u32,
                                 At<game::Vector>(ctx.r6.u32));
  ctx.r3.u64 = AddressOf(out);
}

// r4 the value's address.
extern "C" GUEST_FUNC(sub_8257DF08) {  // VectorArray::push_back
  SBX_MODELS_FALLBACK(sub_8257DF08)
  game::VectorArrayPushBack(g, At<game::VectorArray>(ctx.r3.u32), At<game::Vector>(ctx.r4.u32));
}

// --- Boxes and matrices ---

// r3 the box, r4 the point.
extern "C" GUEST_FUNC(sub_8257CA68) {  // Box::Extend
  SBX_MODELS_FALLBACK(sub_8257CA68)
  (void)g;
  game::BoxExtend(At<game::Box>(ctx.r3.u32), At<game::Vector>(ctx.r4.u32));
}

// r4 the points (a VectorArray); r3 the box.
extern "C" GUEST_FUNC(sub_8257CB28) {  // Box::FromPoints
  SBX_MODELS_FALLBACK(sub_8257CB28)
  (void)g;
  ctx.r3.u64 = AddressOf(game::BoxFromPoints(At<game::Box>(ctx.r3.u32), At<game::VectorArray>(ctx.r4.u32)));
}

// f1 the field of view, f2 the aspect, f3 near, f4 far.
extern "C" GUEST_FUNC(sub_8257CBC0) {  // Matrix::Perspective
  SBX_MODELS_FALLBACK(sub_8257CBC0)
  game::MatrixPerspective(g, At<Matrix>(ctx.r3.u32), ctx.f1.f64, ctx.f2.f64, ctx.f3.f64, ctx.f4.f64);
}

// r4 the eye, r5 the target, r6 the up direction.
extern "C" GUEST_FUNC(sub_8257CC90) {  // Matrix::LookAt
  SBX_MODELS_FALLBACK(sub_8257CC90)
  game::MatrixLookAt(g, At<Matrix>(ctx.r3.u32), At<game::Vector>(ctx.r4.u32),
                     At<game::Vector>(ctx.r5.u32), At<game::Vector>(ctx.r6.u32));
}

// The orthographic projector: r3 the matrix, r4-r6 LookAt's, f1 the
// width, f2 the height, f3 and f4 the near and far planes.
extern "C" GUEST_FUNC(sub_8257CE30) {
  SBX_MODELS_FALLBACK(sub_8257CE30)
  const uint32_t out = ctx.r3.u32;
  game::OrthoProjectorBuild(g, At<Matrix>(out), At<game::Vector>(ctx.r4.u32),
                            At<game::Vector>(ctx.r5.u32), At<game::Vector>(ctx.r6.u32),
                            ctx.f1.f64, ctx.f2.f64, ctx.f3.f64, ctx.f4.f64);
  ctx.r3.u64 = out;  // As the last multiply leaves it.
}

// Projector::Build: r3 the matrix, r4-r6 LookAt's, f1-f4 Perspective's.
extern "C" GUEST_FUNC(sub_8257CF28) {
  SBX_MODELS_FALLBACK(sub_8257CF28)
  const uint32_t out = ctx.r3.u32;
  game::ProjectorBuild(g, At<Matrix>(out), At<game::Vector>(ctx.r4.u32),
                       At<game::Vector>(ctx.r5.u32), At<game::Vector>(ctx.r6.u32), ctx.f1.f64,
                       ctx.f2.f64, ctx.f3.f64, ctx.f4.f64);
  ctx.r3.u64 = out;  // As the last multiply leaves it.
}

// Model::QueueJobWait: r4 the worker task (r3, the model, unused).
extern "C" GUEST_FUNC(sub_8257A788) {
  SBX_MODELS_FALLBACK(sub_8257A788)
  game::ModelQueueJobWait(g, ctx.r4.u32);
}

// Model::SkinShape: r3 the model, r4 the bones' matrices, r5 their count, r6 the shape.
extern "C" GUEST_FUNC(sub_8257A8D0) {
  SBX_MODELS_FALLBACK(sub_8257A8D0)
  game::ModelSkinShape(g, At<Model>(ctx.r3.u32), ctx.r4.u32, ctx.r5.u32, ctx.r6.u32);
}

// Model::MorphShape: r3 the model, r4 the morph, r5 the shape.
extern "C" GUEST_FUNC(sub_8257AA10) {
  SBX_MODELS_FALLBACK(sub_8257AA10)
  game::ModelMorphShape(g, At<Model>(ctx.r3.u32), At<game::Morph>(ctx.r4.u32), ctx.r5.u32);
}

// Planes, frustums and the shadow matrix: r3 the result, then the inputs; r3 1 or 0 where there's one.
extern "C" GUEST_FUNC(sub_8257CFE0) {
  SBX_MODELS_FALLBACK(sub_8257CFE0)
  ctx.r3.u64 = game::PlanesMeet(g, At<Vector>(ctx.r3.u32), At<Vector>(ctx.r4.u32), At<Vector>(ctx.r5.u32),
                                At<Vector>(ctx.r6.u32)) ? 1 : 0;
}

extern "C" GUEST_FUNC(sub_8257D190) {
  SBX_MODELS_FALLBACK(sub_8257D190)
  game::FrustumFromMatrix(g, At<game::Frustum>(ctx.r3.u32), At<Matrix>(ctx.r4.u32));
  // r3 stays the frustum, which the original returns.
}

extern "C" GUEST_FUNC(sub_8257D770) {
  SBX_MODELS_FALLBACK(sub_8257D770)
  ctx.r3.u64 = game::LineMeetsPlane(g, At<Vector>(ctx.r3.u32), At<Vector>(ctx.r4.u32), At<Vector>(ctx.r5.u32),
                                    At<Vector>(ctx.r6.u32)) ? 1 : 0;
}

extern "C" GUEST_FUNC(sub_8257D8F8) {
  SBX_MODELS_FALLBACK(sub_8257D8F8)
  game::MatrixShadow(g, At<Matrix>(ctx.r3.u32), At<Vector>(ctx.r4.u32), At<Vector>(ctx.r5.u32), At<Vector>(ctx.r6.u32));
}

// The car scene's shadow projector fit: r3 the matrix, r4 the camera pass,
// r5 the light's direction, f1 the top plane's height, f2 the bottom's, f3
// the view distance, f4 the least projector distance, f5 its factor of the
// far plane.
extern "C" GUEST_FUNC(sub_8257DFB8) {
  SBX_MODELS_FALLBACK(sub_8257DFB8)
  game::FitShadowProjector(g, At<Matrix>(ctx.r3.u32), At<game::CameraPass>(ctx.r4.u32),
                           At<Vector>(ctx.r5.u32), ctx.f1.f64, ctx.f2.f64, ctx.f3.f64, ctx.f4.f64,
                           ctx.f5.f64);
}
