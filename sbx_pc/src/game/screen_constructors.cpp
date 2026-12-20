// The constructors of the type 6 and 7 menus' screens and their parts.
// -1 means no node.

#include "game/screen_constructors.h"

#include "game/app.h"
#include "game/car_screens.h"
#include "game/memory.h"
#include "game/type67_screens.h"

#include "base/settings.h"


namespace {
using game::ConstructColorListScreen;
using game::ConstructListPartBase;
using game::ConstructListPartInnerBase;
using game::ConstructNodeListScreen;
using game::ConstructPairedNodeTable;
using game::ConstructPanelCBase;
using game::ConstructPanelDBase;
using game::ConstructPanelEBase;
using game::ConstructPanelFBase;
using game::ConstructPanelGroupBase;
using game::ConstructPanelSetBase;
using game::ConstructType6ListScreen;
using game::ConstructType7ListScreen;

using game::ColorNodeTable;
using game::GroupPair;
using game::ListPart;
using game::ListPartInner;
using game::ListScreen;
using game::MachineScreen;
using game::NodeBase;
using game::NodeListScreen;
using game::NodePair;
using game::NodeScreen;
using game::NodeTable;
using game::PairedNodeTable;
using game::PanelC;
using game::PanelD;
using game::PanelE;
using game::PanelF;
using game::PanelGroup;
using game::PanelSet;
using game::StateTable;
using game::Type6Screens;
using game::Type7Screens;
using game::VtableMachine;
using guest::At;
using guest::Guest;
using guest::i32_be;
using guest::u32_be;


constexpr uint32_t kNodeBaseVtable = 0x82000A40;
constexpr uint32_t kPanelGroupVtable = 0x82010630;
constexpr uint32_t kPanelVtable = 0x82010644;  // PanelGroupBase's, and panels D and F.
constexpr uint32_t kPanelCBaseVtable = 0x82010E70;
constexpr uint32_t kPanel6CVtable = 0x82010634;
constexpr uint32_t kPanel7CVtable = 0x82010B9C;
constexpr uint32_t kPanelSetBaseVtable = 0x82010D74;
constexpr uint32_t kGroupPairVtable = 0x82010D34;
constexpr uint32_t kMachineScreenVtable = 0x82010E18;
constexpr uint32_t kNodeTableVtable = 0x82010CA4;
constexpr uint32_t kPairedNodeTableVtable = 0x82010CAC;
constexpr uint32_t kColorNodeTableVtable = 0x82010CB4;
constexpr uint32_t kListScreenVtable = 0x82010EC8;
constexpr uint32_t kListPartBaseVtable = 0x82010F50;
constexpr uint32_t kListPartInnerBaseVtable = 0x82010F7C;
constexpr uint32_t kListPartInnerVtable = 0x82010FA8;
constexpr uint32_t kListPartVtable = 0x82010FC4;
constexpr uint32_t kNodeListScreenVtable = 0x82011208;
constexpr uint32_t kTitledListScreenVtable = 0x82011278;
constexpr uint32_t kNodeScreenVtable = 0x82011368;
constexpr uint32_t kType6NodeScreenVtable = 0x82010738;
constexpr uint32_t kType6ScreensVtable = 0x82010730;
constexpr uint32_t kType6Screen52692Vtable = 0x82010720;
constexpr uint32_t kType7ScreensVtable = 0x82010C94;
constexpr uint32_t kType7Screen42352Vtable = 0x82010C84;

// Cleared by the panel set's constructor.
constexpr uint32_t kPanelSetGlobal = 0x8280EEB4;

constexpr uint32_t kNodeListMovie = 25;

void ConstructMachine(Guest& g, StateTable& machine) {
  game::ConstructScreenMachine(g, reinterpret_cast<game::ScreenMachine*>(&machine));
}

template <size_t N>
void Fill(i32_be (&words)[N], int32_t value, size_t from = 0, size_t to = N) {
  for (size_t i = from; i < to; i++) {
    words[i] = value;
  }
}

template <size_t N>
void Fill(u32_be (&words)[N], uint32_t value) {
  for (u32_be& word : words) {
    word = value;
  }
}


// PanelGroup and the 6B and 7B groups.
void ConstructPanelGroup(Guest& g, PanelGroup* group, uint32_t unknown_4, int32_t word_1) {
  game::ConstructPanelGroupBase(group);
  group->unknown_4 = unknown_4;
  group->vtable = kPanelGroupVtable;
  group->words[1] = word_1;
  group->words[6] = 0;
}

}  // namespace

// PanelCBase: words 3, 34 and 60 to 62 are left as they were.
void game::ConstructPanelCBase(PanelC* panel) {
  panel->unknown_4 = 1;
  panel->vtable = kPanelCBaseVtable;
  panel->words[0] = -1;
  panel->words[1] = 0;
  panel->words[2] = -1;
  Fill(panel->words, -1, 4, 34);
  Fill(panel->words, -1, 35, 60);
  Fill(panel->words, -1, 63, 67);
  Fill(panel->unknown_276, 0);
}

namespace {

// Panel6C and Panel7C: the same nodes but for words 3, 4 and 6.
struct PanelCNodes {
  uint32_t vtable;
  int32_t word_3, word_4, word_6;
};
constexpr PanelCNodes kPanel6C = {kPanel6CVtable, 7, 0, 5};
constexpr PanelCNodes kPanel7C = {kPanel7CVtable, 6, 4, 3};

void ConstructPanelC(PanelC* panel, uint32_t r4, const PanelCNodes& nodes) {
  ConstructPanelCBase(panel);
  panel->vtable = nodes.vtable;
  panel->unknown_4 = 0;
  i32_be* w = panel->words;
  w[1] = int32_t(r4);
  w[3] = nodes.word_3;
  w[4] = nodes.word_4;
  w[6] = nodes.word_6;
  w[8] = 0x6D;
  w[13] = 0x70;
  w[15] = 5;
  w[16] = 6;
  w[25] = 0xF;
  w[26] = 0x10;
  w[29] = 0;
  w[30] = 0x2B;
  w[31] = 0xD;
  w[32] = 0xE;
  w[33] = 0xF;
  w[34] = 5;
  w[36] = 0;
  w[38] = 5;
  w[39] = 6;
  w[40] = 7;
  w[41] = 8;
  w[42] = 0xB;
  w[43] = 0xC;
  w[52] = 9;
  w[53] = 0xA;
  w[54] = 0xD;
  w[55] = 0xE;
  w[66] = 4;
  panel->unknown_276[0] = 0x7B;
  panel->unknown_276[1] = 0x70;
}

}  // namespace

void game::ConstructPanelDBase(PanelD* panel) {
  panel->unknown_4 = 0;
  panel->vtable = kNodeBaseVtable;
  Fill(panel->words, -1);
  panel->unknown_88 = 0;
}

namespace {

struct PanelDNodes {
  int32_t word_1, word_4, word_5;
};
constexpr PanelDNodes kPanel6D = {0x16, 0x60, 0x69};
constexpr PanelDNodes kPanel7D = {0x14, 0x5E, 0x67};

void ConstructPanelD(PanelD* panel, uint32_t r4, const PanelDNodes& nodes) {
  ConstructPanelDBase(panel);
  panel->vtable = kPanelVtable;
  panel->unknown_4 = r4;
  i32_be* w = panel->words;
  w[1] = nodes.word_1;
  w[2] = 0x6E;
  w[3] = 0x6F;
  w[4] = nodes.word_4;
  for (int i = 0; i < 4; i++) {
    w[5 + i] = nodes.word_5 + i;
  }
  w[13] = nodes.word_1 - 1;
  w[14] = 0;
  w[15] = 1;
  w[18] = 2;
}

}  // namespace

void game::ConstructPanelEBase(PanelE* panel) {
  panel->unknown_0 = 0;
  panel->unknown_4 = 0;
  Fill(panel->words, -1);
  Fill(panel->unknown_152, 0);
}

void game::ConstructPanelFBase(PanelF* panel) {
  panel->unknown_4 = 0;
  panel->vtable = kNodeBaseVtable;
  Fill(panel->words, -1);
  panel->unknown_140 = 0;
}

namespace {

void ConstructNodeTable(NodeTable* table, uint32_t vtable) {
  table->vtable = vtable;
  Fill(table->words, -1);
  Fill(table->unknown_312, 0);
  Fill(table->unknown_420, -1);
}

}  // namespace

void game::ConstructListPartBase(ListPart* part) {
  part->vtable = kListPartBaseVtable;
  part->unknown_12 = 0;
  part->unknown_4[0] = 0;
  part->unknown_4[1] = 0;
  part->inner_address = 0;
}

void game::ConstructListPartInnerBase(ListPartInner* inner) {
  inner->unknown_32[0] = 0;
  inner->vtable = kListPartInnerBaseVtable;
  inner->unknown_32[1] = 0;
}

#define SBX_SCREEN_CONSTRUCTORS_FALLBACK(name) \
  GUEST_FUNC_PROLOGUE();                       \
  Guest g(ctx, base);                          \
  const uint32_t self = ctx.r3.u32;

// Each returns r3, the object.

namespace game {

void ConstructPairedNodeTable(PairedNodeTable* table, uint32_t vtable) {
  ConstructNodeTable(&table->table, vtable);
  for (NodePair& pair : table->pairs) {
    pair.unknown_0 = 0;
    pair.unknown_4 = -1;
  }
}

void ConstructPanelGroupBase(PanelGroup* group) {
  group->unknown_4 = 0;
  group->vtable = kPanelVtable;
  Fill(group->words, -1);
}

}  // namespace game

// NodeBase::NodeBase.
extern "C" GUEST_FUNC(sub_82256928) {
  SBX_SCREEN_CONSTRUCTORS_FALLBACK(sub_82256928)
  NodeBase* node = At<NodeBase>(self);
  node->unknown_4 = 0;
  node->vtable = kNodeBaseVtable;
}

// PanelGroupBase::PanelGroupBase.
extern "C" GUEST_FUNC(sub_8224C888) {
  SBX_SCREEN_CONSTRUCTORS_FALLBACK(sub_8224C888)
  ConstructPanelGroupBase(At<PanelGroup>(self));
}

// PanelCBase::PanelCBase.
extern "C" GUEST_FUNC(sub_8224B148) {
  SBX_SCREEN_CONSTRUCTORS_FALLBACK(sub_8224B148)
  ConstructPanelCBase(At<PanelC>(self));
}

// PanelDBase::PanelDBase.
extern "C" GUEST_FUNC(sub_8224A9F0) {
  SBX_SCREEN_CONSTRUCTORS_FALLBACK(sub_8224A9F0)
  ConstructPanelDBase(At<PanelD>(self));
}

// PanelEBase::PanelEBase.
extern "C" GUEST_FUNC(sub_8224C958) {
  SBX_SCREEN_CONSTRUCTORS_FALLBACK(sub_8224C958)
  ConstructPanelEBase(At<PanelE>(self));
}

namespace {

// PanelE::PanelE: `group` into +0.
void ConstructPanelE(PanelE* panel, uint32_t group) {
  ConstructPanelEBase(panel);
  panel->unknown_0 = group;
  panel->unknown_4 = 4;
  i32_be* w = panel->words;
  for (int i = 0; i < 5; i++) {
    w[2 + i] = 4 + i;
  }
  w[13] = 9;
  w[14] = 5;
  w[15] = 0xF;
  w[16] = 0x10;
  w[17] = 0x50;
  w[18] = 0x51;
  w[20] = 0x52;
  w[21] = 0x3E;
  w[22] = 0x43;
  w[23] = 0x44;
  w[24] = 0x48;
  w[26] = 2;
  w[27] = 0x53;
  w[28] = 3;
  for (int i = 0; i < 4; i++) {
    w[29 + i] = 5 + i;
  }
  w[34] = 1;
  w[35] = 3;
}

}  // namespace

extern "C" GUEST_FUNC(sub_8222E2A0) {
  SBX_SCREEN_CONSTRUCTORS_FALLBACK(sub_8222E2A0)
  ConstructPanelE(At<PanelE>(self), ctx.r4.u32);
}

// PanelFBase::PanelFBase.
extern "C" GUEST_FUNC(sub_8224D468) {
  SBX_SCREEN_CONSTRUCTORS_FALLBACK(sub_8224D468)
  ConstructPanelFBase(At<PanelF>(self));
}

// Panel6C::Panel6C and Panel7C::Panel7C: r4 into words[1].
extern "C" GUEST_FUNC(sub_8222F730) {
  SBX_SCREEN_CONSTRUCTORS_FALLBACK(sub_8222F730)
  ConstructPanelC(At<PanelC>(self), ctx.r4.u32, kPanel6C);
}

extern "C" GUEST_FUNC(sub_8223F270) {
  SBX_SCREEN_CONSTRUCTORS_FALLBACK(sub_8223F270)
  ConstructPanelC(At<PanelC>(self), ctx.r4.u32, kPanel7C);
}

// Panel6D::Panel6D and Panel7D::Panel7D: r4 into +4.
extern "C" GUEST_FUNC(sub_8222F8A0) {
  SBX_SCREEN_CONSTRUCTORS_FALLBACK(sub_8222F8A0)
  ConstructPanelD(At<PanelD>(self), ctx.r4.u32, kPanel6D);
}

extern "C" GUEST_FUNC(sub_8223F450) {
  SBX_SCREEN_CONSTRUCTORS_FALLBACK(sub_8223F450)
  ConstructPanelD(At<PanelD>(self), ctx.r4.u32, kPanel7D);
}

// Panel6F::Panel6F and Panel7F::Panel7F (the same): r4 into +4.
void ConstructPanelF(PanelF* panel, uint32_t r4) {
  ConstructPanelFBase(panel);
  panel->vtable = kPanelVtable;
  panel->unknown_4 = r4;
  i32_be* w = panel->words;
  w[1] = 3;
  w[2] = 6;
  w[3] = 0;
  w[4] = 0;
  w[5] = 5;
  w[6] = 6;
  w[7] = 7;
  w[15] = 4;
  w[16] = 1;
  w[17] = 0;
  w[18] = 5;
  w[19] = 0xF;
  w[20] = 0x10;
  w[21] = 0x1D;
  w[22] = 0x1E;
  w[23] = 0x4F;
  w[24] = 0x49;
  w[25] = 2;
  w[27] = 0x4B;
  w[28] = 0x53;
}

extern "C" GUEST_FUNC(sub_8222E388) {
  SBX_SCREEN_CONSTRUCTORS_FALLBACK(sub_8222E388)
  ConstructPanelF(At<PanelF>(self), ctx.r4.u32);
}

extern "C" GUEST_FUNC(sub_8223DE58) {
  SBX_SCREEN_CONSTRUCTORS_FALLBACK(sub_8223DE58)
  ConstructPanelF(At<PanelF>(self), ctx.r4.u32);
}

// PanelGroup::PanelGroup, PanelGroup6B::PanelGroup6B and
// PanelGroup7B::PanelGroup7B.
extern "C" GUEST_FUNC(sub_8222E128) {
  SBX_SCREEN_CONSTRUCTORS_FALLBACK(sub_8222E128)
  ConstructPanelGroup(g, At<PanelGroup>(self), 4, 1);
  ctx.r3.u64 = self;
}

extern "C" GUEST_FUNC(sub_8222F6C8) {
  SBX_SCREEN_CONSTRUCTORS_FALLBACK(sub_8222F6C8)
  ConstructPanelGroup(g, At<PanelGroup>(self), 28, 4);
  ctx.r3.u64 = self;
}

extern "C" GUEST_FUNC(sub_8223F218) {
  SBX_SCREEN_CONSTRUCTORS_FALLBACK(sub_8223F218)
  ConstructPanelGroup(g, At<PanelGroup>(self), 28, 2);
  ctx.r3.u64 = self;
}

// PanelSetBase::PanelSetBase.
void game::ConstructPanelSetBase(PanelSet* set) {
  set->vtable = kPanelSetBaseVtable;
  set->menu.enabled = 0;
  set->menu.unknown_60 = 0;
  set->rows_menu.enabled = 0;
  set->rows_menu.unknown_60 = 0;
  for (game::CarEntryList& list : set->lists) {
    list.count = 0;
  }
  set->colors.count = 0;
  Fill(set->unknown_204, 0);
  set->unknown_228 = 0;
  set->unknown_232 = 0;
  set->row = 0;
  set->first_row = 0;
  set->unknown_244 = 0;
  set->unknown_248 = 0;
  set->unknown_204[5] = 0xFFFFFFFFu;  // +224.
  set->rows_shown = 0;
  set->unknown_1920 = 1;
  set->unknown_4 = 0;
  set->answered = 0;
  set->power_graph = 0;
  set->unknown_20 = 0;
  set->unknown_24 = 0;
  set->unknown_28 = 0;
  *At<u32_be>(kPanelSetGlobal) = 0;
  set->open_kind = 1;
  set->unknown_1932 = -1;
  set->unknown_1936 = 1;
  set->unknown_1940 = 1;
  set->backed_out = 0;
  set->fades = 1;
  set->player = -1;
  set->unknown_1956[0] = 0;
  for (int i = 1; i < 4; i++) {
    set->unknown_1956[i] = -1;
  }
  set->unknown_1892 = 0;
  set->tabs = 0;
  set->rows = 0;
  set->colors_panel = 0;
  set->car_panel = 0;
  set->confirm = 0;
  set->rows_shown = 0;
}

namespace {

void ConstructGroupPair(GroupPair* pair, uint32_t first, uint32_t second) {
  pair->first = first;
  pair->second = second;
  pair->vtable = kGroupPairVtable;
}

}  // namespace

extern "C" GUEST_FUNC(sub_82248770) {
  SBX_SCREEN_CONSTRUCTORS_FALLBACK(sub_82248770)
  ConstructPanelSetBase(At<PanelSet>(self));
}

// GroupPair::GroupPair: r4 and r5 its two.
extern "C" GUEST_FUNC(sub_822477C0) {
  SBX_SCREEN_CONSTRUCTORS_FALLBACK(sub_822477C0)
  ConstructGroupPair(At<GroupPair>(self), ctx.r4.u32, ctx.r5.u32);
}

// MachineScreen::MachineScreen.
void game::ConstructMachineScreen(Guest& g, MachineScreen* screen) {
  ConstructMachine(g, screen->machine);
  screen->unknown_9652 = 0;
  screen->vtable = kMachineScreenVtable;
}

extern "C" GUEST_FUNC(sub_8224A9A8) {
  SBX_SCREEN_CONSTRUCTORS_FALLBACK(sub_8224A9A8)
  game::ConstructMachineScreen(g, At<MachineScreen>(self));
  ctx.r3.u64 = self;
}

// Type6Screen0::Type6Screen0
extern "C" GUEST_FUNC(sub_82233FE8) {
  SBX_SCREEN_CONSTRUCTORS_FALLBACK(sub_82233FE8)
  ConstructMachine(g, *At<StateTable>(self));
  ctx.r3.u64 = self;
}

namespace {

// Type7Screen0::Type7Screen0.
void ConstructType7Screen0(Guest& g, VtableMachine* screen) {
  ConstructMachine(g, screen->machine);
  screen->vtable = kNodeBaseVtable;
}

}  // namespace

// Type7Screen0::Type7Screen0.
extern "C" GUEST_FUNC(sub_82243B48) {
  SBX_SCREEN_CONSTRUCTORS_FALLBACK(sub_82243B48)
  ConstructType7Screen0(g, At<VtableMachine>(self));
  ctx.r3.u64 = self;
}

namespace {

void ConstructColorNodeTable(ColorNodeTable* table) {
  ConstructPairedNodeTable(&table->paired, kColorNodeTableVtable);
  Fill(table->unknown_476, -1);
  constexpr uint32_t kColors[] = {0xFF, 0xFF, 0xFF, 0xFF, 0xCD, 0xEB, 0x43, 0xFF};
  for (int i = 0; i < 8; i++) {
    table->colors[i] = kColors[i];
  }
}

}  // namespace

// NodeTable::NodeTable, PairedNodeTable::PairedNodeTable and
// ColorNodeTable::ColorNodeTable.
extern "C" GUEST_FUNC(sub_822457A0) {
  SBX_SCREEN_CONSTRUCTORS_FALLBACK(sub_822457A0)
  ConstructNodeTable(At<NodeTable>(self), kNodeTableVtable);
}

extern "C" GUEST_FUNC(sub_82245818) {
  SBX_SCREEN_CONSTRUCTORS_FALLBACK(sub_82245818)
  ConstructPairedNodeTable(At<PairedNodeTable>(self), kPairedNodeTableVtable);
}

extern "C" GUEST_FUNC(sub_822458D0) {
  SBX_SCREEN_CONSTRUCTORS_FALLBACK(sub_822458D0)
  ConstructColorNodeTable(At<ColorNodeTable>(self));
}

// ListScreen::ListScreen.
void ConstructListScreen(Guest& g, ListScreen* screen) {
  ConstructMachine(g, screen->machine);
  screen->vtable = kListScreenVtable;
  screen->unknown_9676 = 0;
  screen->unknown_9680[0] = 1;
  screen->unknown_9680[1] = 1;
  screen->unknown_9708 = 0;
  Fill(screen->unknown_9712, -1);
  screen->unknown_9772[0] = 0;
  screen->unknown_9772[1] = 0;
  screen->unknown_9784 = 0;
  screen->unknown_9788 = 1;
  Fill(screen->unknown_9792, -1);
  screen->unknown_10136 = 0;
  screen->unknown_10140 = -1;
}

extern "C" GUEST_FUNC(sub_8224FC08) {
  SBX_SCREEN_CONSTRUCTORS_FALLBACK(sub_8224FC08)
  ConstructListScreen(g, At<ListScreen>(self));
  ctx.r3.u64 = self;
}

// ListPartBase::ListPartBase, ListPartInnerBase::ListPartInnerBase and
// ListPartInner::ListPartInner.
extern "C" GUEST_FUNC(sub_8224FD70) {
  SBX_SCREEN_CONSTRUCTORS_FALLBACK(sub_8224FD70)
  ConstructListPartBase(At<ListPart>(self));
}

extern "C" GUEST_FUNC(sub_8224FF58) {
  SBX_SCREEN_CONSTRUCTORS_FALLBACK(sub_8224FF58)
  ConstructListPartInnerBase(At<ListPartInner>(self));
}

namespace {
void ConstructListPartInner(Guest& g, ListPartInner* inner) {
  ConstructListPartInnerBase(inner);
  inner->vtable = kListPartInnerVtable;
  inner->unknown_108 = 0;
  inner->unknown_100 = 0;
  inner->unknown_112 = 3;
  inner->unknown_116 = 0;
}

}  // namespace

extern "C" GUEST_FUNC(sub_82250018) {
  SBX_SCREEN_CONSTRUCTORS_FALLBACK(sub_82250018)
  ConstructListPartInner(g, At<ListPartInner>(self));
}

namespace {

// ListPart::ListPart
void ConstructListPart(Guest& g, ListPart* part) {
  ConstructListPartBase(part);
  part->vtable = kListPartVtable;
  ConstructListPartInner(g, &part->inner);
  part->inner_address = guest::AddressOf(&part->inner);
  part->unknown_12 = 16;
}

}  // namespace

extern "C" GUEST_FUNC(sub_82250280) {
  SBX_SCREEN_CONSTRUCTORS_FALLBACK(sub_82250280)
  ConstructListPart(g, At<ListPart>(self));
  ctx.r3.u64 = self;
}

// NodeListScreen::NodeListScreen
void game::ConstructNodeListScreen(Guest& g, NodeListScreen* screen) {
  ConstructListScreen(g, &screen->screen);
  screen->screen.vtable = kNodeListScreenVtable;
  screen->unknown_10212 = 0;
  screen->unknown_10204 = 0;
  screen->unknown_10284 = 0;
  screen->unknown_10276 = 0;
  screen->unknown_10356 = 0;
  screen->unknown_10348 = 0;
  game::ConstructPairedNodeTable(&screen->nodes, kPairedNodeTableVtable);
  screen->screen.table = guest::AddressOf(&screen->nodes);
  screen->screen.unknown_9680[0] = kNodeListMovie;
  screen->nodes.table.movie = kNodeListMovie;
}

// NodeListScreen::NodeListScreen
extern "C" GUEST_FUNC(sub_822549B0) {
  SBX_SCREEN_CONSTRUCTORS_FALLBACK(sub_822549B0)
  ConstructNodeListScreen(g, At<NodeListScreen>(self));
  ctx.r3.u64 = self;
}

namespace {

// TitledListScreen::TitledListScreen.
void ConstructTitledListScreen(Guest& g, NodeListScreen* screen) {
  ConstructNodeListScreen(g, screen);
  screen->unknown_10820 = 0x39C;
  screen->screen.vtable = kTitledListScreenVtable;
}

}  // namespace

extern "C" GUEST_FUNC(sub_82254B38) {
  SBX_SCREEN_CONSTRUCTORS_FALLBACK(sub_82254B38)
  ConstructTitledListScreen(g, At<NodeListScreen>(self));
  ctx.r3.u64 = self;
}

namespace {

// NodeScreen::NodeScreen.
void ConstructNodeScreen(Guest& g, NodeScreen* screen) {
  ConstructMachine(g, screen->machine);
  game::ConstructPairedNodeTable(&screen->nodes, kPairedNodeTableVtable);
  NodeTable& table = screen->nodes.table;
  table.vtable = kNodeScreenVtable;
  table.movie = 0xF;
  screen->unknown_10100 = 0xF;
  screen->unknown_10192 = 0;
  screen->unknown_10200 = 0;
  screen->unknown_10264 = 0;
  screen->unknown_10272 = 0;
  screen->words[0] = -1;
  Fill(screen->words, -1, 2, 17);
  Fill(screen->words, -1, 19, 67);
}

}  // namespace

// NodeScreen::NodeScreen.
extern "C" GUEST_FUNC(sub_82257D50) {
  SBX_SCREEN_CONSTRUCTORS_FALLBACK(sub_82257D50)
  ConstructNodeScreen(g, At<NodeScreen>(self));
  ctx.r3.u64 = self;
}

namespace {

// Type6NodeScreen::Type6NodeScreen
void ConstructType6NodeScreen(Guest& g, NodeScreen* screen) {
  ConstructNodeScreen(g, screen);
  NodeTable& table = screen->nodes.table;
  table.vtable = kType6NodeScreenVtable;
  i32_be* t = table.words;
  t[0] = 0xB;
  t[1] = 0xA;
  for (int i = 2; i <= 28; i++) {
    t[i] = 0x30 + (i - 2);
  }
  for (int i = 29; i <= 36; i++) {
    t[i] = 0x4F + (i - 29);
  }
  for (int i = 37; i <= 63; i++) {
    t[i] = 1 + (i - 37);
  }
  for (int i = 72; i <= 75; i++) {
    t[i] = 6 + (i - 72);
  }
  table.unknown_420[0] = 6;
  table.unknown_420[1] = 0x37;
  i32_be* w = screen->words;
  w[0] = 8;
  w[1] = 5;
  w[2] = 0x65;
  w[5] = 0;
  w[7] = 0x2F;
  w[8] = 0x66;
  w[9] = 0x2B;
  w[12] = 0x2C;
  w[13] = 0x2D;
  w[15] = 0x10;
  w[16] = 0x11;
  w[17] = 0x1D;
  w[18] = 0x1C;
  for (int i = 19; i <= 24; i++) {
    w[i] = 6 + (i - 19);
  }
  w[29] = 0x67;
  w[30] = 8;
  w[31] = 9;
  w[32] = 0;
  w[33] = 0xA;
  w[34] = 0xB;
  for (int row = 0; row < 3; row++) {
    for (int k = 0; k < 10; k++) {
      w[35 + 10 * row + k] = 0x1E + row + 5 * k;
    }
  }
  w[65] = 0;
  w[66] = 1;
  w[67] = 0xF;
  w[68] = 0;
}

}  // namespace

// Type6NodeScreen::Type6NodeScreen
extern "C" GUEST_FUNC(sub_82235090) {
  SBX_SCREEN_CONSTRUCTORS_FALLBACK(sub_82235090)
  ConstructType6NodeScreen(g, At<NodeScreen>(self));
  ctx.r3.u64 = self;
}

// Type6Screens::Type6Screens
void game::ConstructType6Screens(Guest& g, Type6Screens* screens) {
  screens->vtable = kType6ScreensVtable;
  ConstructMachine(g, screens->screen_0);
  ConstructMachine(g, screens->machine_9672);
  ConstructType6ListScreen(g, reinterpret_cast<Type6ListScreen*>(screens->list_screen));
  ConstructType6NodeScreen(g, &screens->node_screen);
  ConstructType6PanelScreen(g, reinterpret_cast<PanelScreen*>(screens->panel_screen));
  ConstructMachine(g, screens->screen_52692.slot.machine);
  screens->screen_52692.vtable = kType6Screen52692Vtable;
  for (auto& screen : screens->screens) {
    ConstructMachine(g, screen.machine);
  }
  screens->unknown_91260[0] = 0;
  screens->unknown_91256 = 0;
  screens->unknown_91260[1] = 0;
}

extern "C" GUEST_FUNC(sub_82234B50) {
  SBX_SCREEN_CONSTRUCTORS_FALLBACK(sub_82234B50)
  game::ConstructType6Screens(g, At<Type6Screens>(self));
  ctx.r3.u64 = self;
}

// Type7Screens::Type7Screens
void game::ConstructType7Screens(Guest& g, Type7Screens* screens) {
  screens->vtable = kType7ScreensVtable;
  ConstructType7Screen0(g, &screens->screen_0);
  ConstructMachine(g, screens->machine_9664);
  ConstructType7ListScreen(g, reinterpret_cast<ColorListScreen*>(screens->list_screen));
  ConstructType7PanelScreen(g, reinterpret_cast<PanelScreen*>(screens->panel_screen));
  ConstructMachine(g, screens->screen_42352.slot.machine);
  screens->screen_42352.vtable = kType7Screen42352Vtable;
  for (auto& screen : screens->screens) {
    ConstructMachine(g, screen.machine);
  }
  screens->unknown_71280[0] = 0;
  screens->unknown_71276 = 0;
  screens->unknown_71280[1] = 0;
}

extern "C" GUEST_FUNC(sub_822446C8) {
  SBX_SCREEN_CONSTRUCTORS_FALLBACK(sub_822446C8)
  game::ConstructType7Screens(g, At<Type7Screens>(self));
  ctx.r3.u64 = self;
}

// --- The panel screens and the list screens ---

namespace {

using game::ColorListScreen;
using game::PanelScreen;
using game::SinglePanelSet;
using game::Type6ListScreen;

constexpr uint32_t kSinglePanelSetVtable = 0x82010D78;
constexpr uint32_t kType6PanelScreenVtable = 0x820105D8;
constexpr uint32_t kType7PanelScreenVtable = 0x82010B48;
constexpr uint32_t kType6ListScreenVtable = 0x82010660;
constexpr uint32_t kType7ListScreenVtable = 0x82010BD0;
constexpr uint32_t kColorListScreenVtable = 0x82011190;

// Writable: Type7ListScreen's 15 color rows (28 bytes each: +0 how many marks, +12 and
// +16 their bit numbers), and the table it points its list part at.
constexpr uint32_t kType7ColorRows = 0x82626FF8;
constexpr uint32_t kType7ListTable = 0x826270FC;

// PanelSet::PanelSet (the one-player car list): its panels and group B. Each panel's
// word gets [0x8280EEB4] (just cleared), read again each time.
uint32_t ConstructSinglePanelSet(SinglePanelSet* set, PanelF* tabs, PanelE* rows,
                                 PanelD* colors, PanelC* car, uint32_t group_b) {
  set->vtable = kSinglePanelSetVtable;
  PanelSet* base = &set->base;
  ConstructPanelSetBase(base);
  u32_be& global = *At<u32_be>(kPanelSetGlobal);
  global = 0;
  base->tabs = guest::AddressOf(tabs);
  tabs->unknown_140 = global;
  base->rows = guest::AddressOf(rows);
  rows->unknown_152[1] = global;
  base->colors_panel = guest::AddressOf(colors);
  colors->unknown_88 = global;
  base->car_panel = guest::AddressOf(car);
  car->unknown_276[10] = global;
  base->unknown_1956[0] = int32_t(group_b);
  return guest::AddressOf(set);
}

// What sets the type 6 and 7 panel screens apart.
struct PanelScreenKind {
  uint32_t vtable;
  int32_t group_b_word;  // PanelGroup6B's and 7B's word 1.
  const PanelCNodes& panel_c;
  const PanelDNodes& panel_d;
  bool type7;
};
const PanelScreenKind kType6PanelScreen = {kType6PanelScreenVtable, 4, kPanel6C, kPanel6D, false};
const PanelScreenKind kType7PanelScreen = {kType7PanelScreenVtable, 2, kPanel7C, kPanel7D, true};

// operator new; each panel is built when it got memory, else left 0.
template <typename Panel>
Panel* NewPanel(Guest& g, uint32_t size) {
  return At<Panel>(game::memory::OperatorNew(g, size));
}

// Type6PanelScreen::Type6PanelScreen and Type7PanelScreen::Type7PanelScreen: the car
// pick's groups, its four panels (C, D on group B; E, F on group A), its car list and
// its group pair.
uint32_t ConstructPanelScreen(Guest& g, PanelScreen* screen, const PanelScreenKind& kind) {
  MachineScreen* base = &screen->base;
  ConstructMachine(g, base->machine);
  base->unknown_9652 = 0;
  base->vtable = kMachineScreenVtable;
  base->vtable = kind.vtable;
  ConstructPanelGroup(g, &screen->group_a, 4, 1);
  ConstructPanelGroup(g, &screen->group_b, 28, kind.group_b_word);
  const uint32_t group_a = guest::AddressOf(&screen->group_a);
  const uint32_t group_b = guest::AddressOf(&screen->group_b);
  PanelC* car = NewPanel<PanelC>(g, 320);
  if (car != nullptr) {
    ConstructPanelC(car, group_b, kind.panel_c);
  }
  PanelD* colors = NewPanel<PanelD>(g, 92);
  if (colors != nullptr) {
    ConstructPanelD(colors, group_b, kind.panel_d);
  }
  PanelE* rows = NewPanel<PanelE>(g, 160);
  if (rows != nullptr) {
    ConstructPanelE(rows, group_a);
  }
  PanelF* tabs = NewPanel<PanelF>(g, 144);
  if (tabs != nullptr) {
    ConstructPanelF(tabs, group_a);
  }
  ConstructSinglePanelSet(&screen->cars, tabs, rows, colors, car, group_b);
  ConstructGroupPair(&screen->groups, group_a, group_b);
  base->car_list = guest::AddressOf(&screen->cars);
  base->groups = guest::AddressOf(&screen->groups);
  PanelSet& cars = screen->cars.base;
  cars.unknown_1892 = guest::AddressOf(&screen->groups);
  cars.rows_shown = 0;
  cars.unknown_1920 = 0;
  if (kind.type7) {
    cars.colors_shown = 0;
  }
  cars.unknown_1956[1] = 45;
  cars.unknown_1956[2] = 44;
  cars.unknown_1956[3] = 46;
  return guest::AddressOf(screen);
}

}  // namespace

// Type6ListScreen::Type6ListScreen: the titled list with its list part and node numbers.
uint32_t game::ConstructType6ListScreen(Guest& g, Type6ListScreen* screen) {
  ListScreen& s = screen->base.screen;
  ConstructTitledListScreen(g, &screen->base);
  s.vtable = kType6ListScreenVtable;
  ConstructListPart(g, &screen->part);
  NodeTable* table = At<NodeTable>(s.table);
  s.unknown_9676 = guest::AddressOf(&screen->part);
  const struct {
    int index;
    int32_t value;
  } k9712[] = {{0, 0}, {1, 10}, {2, 11}, {3, 15}, {4, 7}, {5, 2},
               {7, 1}, {8, 8}, {9, 0}, {10, 8}, {11, 9}, {12, 19}, {14, 3}};
  for (const auto& w : k9712) {
    s.unknown_9712[w.index] = w.value;
  }
  const struct {
    int index;
    int32_t value;
  } k9792[] = {{2, 0},   {3, 1},   {5, 4},   {6, 0},   {9, 0},   {10, 104}, {16, 105},
               {17, 0},  {19, 98}, {20, 107}, {21, 5}, {22, 106}, {25, 6},  {26, 7},
               {27, 103}, {28, 20}, {29, 21}, {34, 33}, {35, 32}};
  for (const auto& w : k9792) {
    s.unknown_9792[w.index] = w.value;
  }
  for (int i = 0; i < 8; i++) {
    s.unknown_9792[36 + i] = 10 + i;
  }
  s.unknown_9784 = 0;
  s.unknown_9788 = 0;
  table->words[0] = 10;
  table->words[1] = 9;
  for (int i = 0; i < 4; i++) {
    table->words[72 + i] = 6 + i;
  }
  for (int i = 0; i < 27; i++) {
    table->words[37 + i] = 1 + i;
    table->words[2 + i] = 46 + i;
  }
  for (int i = 0; i < 8; i++) {
    table->words[29 + i] = 77 + i;
  }
  table->unknown_420[0] = 6;
  table->unknown_420[1] = 55;
  return guest::AddressOf(screen);
}

// ColorListScreen::ColorListScreen: four menus over a color node table.
uint32_t game::ConstructColorListScreen(Guest& g, ColorListScreen* screen) {
  ListScreen& s = screen->base;
  ConstructListScreen(g, &s);
  s.vtable = kColorListScreenVtable;
  for (game::MenuList* menu : {&screen->items, &screen->list, &screen->toggle, &screen->colors}) {
    menu->enabled = 0;
    menu->unknown_60 = 0;
  }
  ConstructColorNodeTable(&screen->nodes);
  s.table = guest::AddressOf(&screen->nodes);
  screen->nodes.paired.table.movie = s.unknown_9680[0];
  for (int i = 0; i < 5; i++) {
    screen->texts[i] = 546 + i;
  }
  screen->texts[5] = -1;
  return guest::AddressOf(screen);
}

namespace {

// One of Type7ListScreen's color rows.
struct ColorRow {
  i32_be marks;  // How many of the two mark bits it has.
  uint8_t unknown_4[8];
  u32_be mark_bits[2];  // Bit numbers.
  uint8_t unknown_20[8];
};
GUEST_SIZE(ColorRow, 28);

// A color row's marks as bits: none, the first, or both (a shift of 32 or more gives 0).
uint32_t ColorRowBits(const ColorRow* row) {
  const auto bit = [](uint32_t n) { return (n & 63) >= 32 ? 0u : 1u << (n & 63); };
  const int32_t marks = row->marks;
  if (marks >= 2) {
    return bit(row->mark_bits[1]) | bit(row->mark_bits[0]);
  }
  return marks != 0 ? bit(row->mark_bits[0]) : 0u;
}

}  // namespace

// Type7ListScreen::Type7ListScreen: the color list with its list part, node numbers and
// the color rows' marks.
uint32_t game::ConstructType7ListScreen(Guest& g, ColorListScreen* screen) {
  ListScreen& s = screen->base;
  ConstructColorListScreen(g, screen);
  s.vtable = kType7ListScreenVtable;
  ConstructListPart(g, &screen->part);
  s.unknown_9676 = guest::AddressOf(&screen->part);
  NodeTable& nodes = screen->nodes.paired.table;
  const struct {
    int index;
    int32_t value;
  } k9712[] = {{0, 0}, {1, 10}, {2, 11}, {3, 16}, {4, 6}, {5, 2},  {6, 9},
               {7, 1}, {8, 21}, {9, 0}, {10, 8}, {11, 9}, {14, 3}};
  for (const auto& w : k9712) {
    s.unknown_9712[w.index] = w.value;
  }
  const struct {
    int index;
    int32_t value;
  } k9792[] = {{2, 0},    {3, 1},    {4, 0},    {5, 4},    {6, 0},    {9, 0},    {10, 165},
               {12, 166}, {13, 168}, {14, 167}, {15, 169}, {16, 170}, {17, 0},   {19, 47},
               {20, 171}, {21, 5},   {23, 82},  {25, 6},   {26, 7},   {27, 87},  {28, 139},
               {29, 140}, {30, 100}, {31, 101}, {32, 20},  {33, 21},  {34, 152}, {35, 151},
               {66, 141}, {67, 142}, {68, 143}, {76, 155}, {77, 156}, {78, 157}};
  for (const auto& w : k9792) {
    s.unknown_9792[w.index] = w.value;
  }
  for (int i = 0; i < 3; i++) {
    s.unknown_9792[36 + i] = 129 + i;
    s.unknown_9792[46 + i] = 90 + i;
    s.unknown_9792[56 + i] = 10 + i;
  }
  s.unknown_9772[1] = kType7ListTable;
  s.unknown_9680[1] = 0;
  s.unknown_9784 = 2;
  s.unknown_9788 = 1;
  nodes.words[0] = 12;
  nodes.words[1] = 11;
  NodeTable* table = At<NodeTable>(s.table);
  for (int i = 0; i < 4; i++) {
    table->words[72 + i] = 6 + i;
  }
  for (int i = 0; i < 15; i++) {
    nodes.words[2 + i] = 48 + i;
    nodes.words[37 + i] = 1 + i;
    nodes.unknown_312[i] = ColorRowBits(guest::Element<ColorRow>(kType7ColorRows, uint32_t(i)));
  }
  nodes.unknown_420[0] = 5;
  nodes.unknown_420[1] = 20;
  const struct {
    int index;
    int32_t value;
  } k476[] = {{2, 79},  {3, 76},  {4, 77},  {6, 78},  {7, 80},  {8, 81},
              {11, 67}, {12, 64}, {13, 65}, {15, 66}, {16, 68}, {17, 69}};
  for (const auto& w : k476) {
    screen->nodes.unknown_476[w.index] = w.value;
  }
  return guest::AddressOf(screen);
}

extern "C" GUEST_FUNC(sub_822490A8) {  // PanelSet::PanelSet: r4 to r7 panels F, E, D, C; r8 group B
  SBX_SCREEN_CONSTRUCTORS_FALLBACK(sub_822490A8)
  ctx.r3.u64 = ConstructSinglePanelSet(At<SinglePanelSet>(self), At<PanelF>(ctx.r4.u32),
                                       At<PanelE>(ctx.r5.u32), At<PanelD>(ctx.r6.u32),
                                       At<PanelC>(ctx.r7.u32), ctx.r8.u32);
}

// Type6PanelScreen::Type6PanelScreen and Type7PanelScreen::Type7PanelScreen
uint32_t game::ConstructType6PanelScreen(Guest& g, PanelScreen* screen) {
  return ConstructPanelScreen(g, screen, kType6PanelScreen);
}
uint32_t game::ConstructType7PanelScreen(Guest& g, PanelScreen* screen) {
  return ConstructPanelScreen(g, screen, kType7PanelScreen);
}

extern "C" GUEST_FUNC(sub_8222E480) {
  SBX_SCREEN_CONSTRUCTORS_FALLBACK(sub_8222E480)
  ctx.r3.u64 = game::ConstructType6PanelScreen(g, At<PanelScreen>(self));
}

extern "C" GUEST_FUNC(sub_8223DF38) {
  SBX_SCREEN_CONSTRUCTORS_FALLBACK(sub_8223DF38)
  ctx.r3.u64 = game::ConstructType7PanelScreen(g, At<PanelScreen>(self));
}

extern "C" GUEST_FUNC(sub_82230D80) {  // Type6ListScreen::Type6ListScreen
  SBX_SCREEN_CONSTRUCTORS_FALLBACK(sub_82230D80)
  ctx.r3.u64 = ConstructType6ListScreen(g, At<Type6ListScreen>(self));
}

extern "C" GUEST_FUNC(sub_82252A70) {  // ColorListScreen::ColorListScreen
  SBX_SCREEN_CONSTRUCTORS_FALLBACK(sub_82252A70)
  ctx.r3.u64 = ConstructColorListScreen(g, At<ColorListScreen>(self));
}

extern "C" GUEST_FUNC(sub_82240758) {  // Type7ListScreen::Type7ListScreen
  SBX_SCREEN_CONSTRUCTORS_FALLBACK(sub_82240758)
  ctx.r3.u64 = ConstructType7ListScreen(g, At<ColorListScreen>(self));
}

// PanelGroup's deleting destructors (vtables 0x82010630 and 0x82010634):
// their destructors (car_list.cpp's C++) through Guest::Call.
extern "C" GUEST_FUNC(sub_8222F950) {
  SBX_SCREEN_CONSTRUCTORS_FALLBACK(sub_8222F950)
  const uint32_t flags = ctx.r4.u32;
  *At<u32_be>(self) = kPanelGroupVtable;
  DestructPanelGroupBase(g, At<NodeBase>(self));
  if ((flags & 1) != 0) {
    game::memory::OperatorDelete(g, self);  // operator delete
  }
  ctx.r3.u64 = self;
}

extern "C" GUEST_FUNC(sub_8222F9A8) {
  SBX_SCREEN_CONSTRUCTORS_FALLBACK(sub_8222F9A8)
  constexpr uint32_t kVtable = 0x82010634;
  const uint32_t flags = ctx.r4.u32;
  *At<u32_be>(self) = kVtable;
  DestructCarPanelBase(At<PanelC>(self));
  if ((flags & 1) != 0) {
    game::memory::OperatorDelete(g, self);  // operator delete
  }
  ctx.r3.u64 = self;
}

// MemberDelegate::Invoke (slot 1 of MemberDelegate's vtable 0x82000BAC, slot 0 of
// the state machines' adjusted handler vtable 0x820092D4): the member function
// called on the object plus its adjustment, every other argument passed on as
// it came (a tail call).
extern "C" GUEST_FUNC(sub_8222E468) {
  SBX_SCREEN_CONSTRUCTORS_FALLBACK(sub_8222E468)
  const game::app::MemberDelegate* delegate = At<game::app::MemberDelegate>(self);
  ctx.r3.u64 = g.CallAddress(delegate->function, delegate->object + delegate->adjustment);
}
