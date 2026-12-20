// The replayed render commands (the table at 0x8264EB40; render_commands.cpp),
// called from renderer/replay_hooks.cpp's wrappers, which
// pass each command to the renderer. Each takes the command's items, their
// count and its second argument, and returns the slots the items took.

#pragma once

#include "game/guest_types.h"

#include <cstdint>

namespace game {

uint32_t RenderCommandSetRenderStates(guest::Guest& g, uint32_t items, uint32_t count,
                                      uint32_t argument);
uint32_t RenderCommandSetSamplerStates(guest::Guest& g, uint32_t items, uint32_t count,
                                       uint32_t argument);
uint32_t RenderCommandSetBlendControls(guest::Guest& g, uint32_t items, uint32_t count,
                                       uint32_t argument);
uint32_t RenderCommandSetTextures(guest::Guest& g, uint32_t items, uint32_t count,
                                  uint32_t argument);
uint32_t RenderCommandSetDrawerVertices(guest::Guest& g, uint32_t items, uint32_t count,
                                        uint32_t argument);
uint32_t RenderCommandSetDrawerIndices(guest::Guest& g, uint32_t items, uint32_t count,
                                       uint32_t argument);
uint32_t RenderCommandSetShaderConstants(guest::Guest& g, uint32_t items, uint32_t count,
                                         uint32_t argument);
uint32_t RenderCommandSetVertexShaders(guest::Guest& g, uint32_t items, uint32_t count,
                                       uint32_t argument);
uint32_t RenderCommandSetPixelShaders(guest::Guest& g, uint32_t items, uint32_t count,
                                      uint32_t argument);
uint32_t RenderCommandSetVertexDeclarations(guest::Guest& g, uint32_t items, uint32_t count,
                                            uint32_t argument);
uint32_t RenderCommandSetStreamSources(guest::Guest& g, uint32_t items, uint32_t count,
                                       uint32_t argument);
uint32_t RenderCommandSetIndexBuffers(guest::Guest& g, uint32_t items, uint32_t count,
                                      uint32_t argument);
uint32_t RenderCommandSetUpDrawer(guest::Guest& g, uint32_t items, uint32_t count,
                                  uint32_t argument);
uint32_t RenderCommandDrawerDraw(guest::Guest& g, uint32_t items, uint32_t count,
                                 uint32_t argument);
uint32_t RenderCommandDrawerDrawIndexed(guest::Guest& g, uint32_t items, uint32_t count,
                                        uint32_t argument);
uint32_t RenderCommandDrawVertices(guest::Guest& g, uint32_t items, uint32_t count,
                                   uint32_t argument);
uint32_t RenderCommandDrawIndexedVertices(guest::Guest& g, uint32_t items, uint32_t count,
                                          uint32_t argument);
uint32_t RenderCommandDrawPrimitivesUp(guest::Guest& g, uint32_t items, uint32_t count,
                                       uint32_t argument);
uint32_t RenderCommandReleaseResources(guest::Guest& g, uint32_t items, uint32_t count,
                                       uint32_t argument);
uint32_t RenderCommandSkip(guest::Guest& g, uint32_t items, uint32_t count, uint32_t argument);
uint32_t RenderCommandReleaseObjects(guest::Guest& g, uint32_t items, uint32_t count,
                                     uint32_t argument);
uint32_t RenderCommandSetRenderTargets(guest::Guest& g, uint32_t items, uint32_t count,
                                       uint32_t argument);
uint32_t RenderCommandSetDepthStencils(guest::Guest& g, uint32_t items, uint32_t count,
                                       uint32_t argument);
uint32_t RenderCommandResolve(guest::Guest& g, uint32_t items, uint32_t count, uint32_t argument);
uint32_t RenderCommandClear(guest::Guest& g, uint32_t items, uint32_t count, uint32_t argument);
uint32_t RenderCommandDrawIndexedPrimitivesUp(guest::Guest& g, uint32_t items, uint32_t count,
                                              uint32_t argument);
uint32_t RenderCommandRunCallbacks(guest::Guest& g, uint32_t items, uint32_t count,
                                   uint32_t argument);
uint32_t RenderCommandRestoreTargets(guest::Guest& g, uint32_t items, uint32_t count,
                                     uint32_t argument);
uint32_t RenderCommandSetViewports(guest::Guest& g, uint32_t items, uint32_t count,
                                   uint32_t argument);
uint32_t RenderCommandSetScissorRects(guest::Guest& g, uint32_t items, uint32_t count,
                                      uint32_t argument);
uint32_t RenderCommandBeginTiling(guest::Guest& g, uint32_t items, uint32_t count,
                                  uint32_t argument);
uint32_t RenderCommandEndTiling(guest::Guest& g, uint32_t items, uint32_t count, uint32_t argument);
uint32_t RenderCommandSaveTargets(guest::Guest& g, uint32_t items, uint32_t count,
                                  uint32_t argument);
uint32_t RenderCommandRestoreSaved(guest::Guest& g, uint32_t items, uint32_t count,
                                   uint32_t argument);

}  // namespace game
