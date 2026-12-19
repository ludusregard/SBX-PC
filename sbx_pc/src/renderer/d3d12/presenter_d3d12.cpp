// The D3D12 back end's swapchain and frame loop (presenter.h).

#include "renderer/presenter.h"

#include "renderer/d3d12/gpu_d3d12.h"
#include "renderer/d3d12/overlay_d3d12.h"
#include "renderer/hdr_present.h"
#include "renderer/overlay.h"
#include "renderer/window.h"

#include "base/log.h"
#include "base/settings.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <chrono>
#include <memory>
#include <vector>

SBX_SETTING_DECLARE(bool, hdr);  // renderer/renderer.cpp

namespace renderer {
namespace {

using gpu::d3d12::ComPtr;

constexpr uint32_t kMaxFramesInFlight = 2;
constexpr uint32_t kMaxBuffers = 3;

class D3D12Presenter final : public Presenter {
 public:
  explicit D3D12Presenter(bool debug_layer) : debug_layer_(debug_layer) {}
  // A renderer switch (or the end): everything, the device's leftovers
  // (what the passes didn't release one by one) included.
  ~D3D12Presenter() override {
    if (device_) {
      device_->WaitIdle();
      overlay::d3d12::Shutdown();
      hdr_overlay_.Shutdown();
    }
    ReleaseBuffers();
    for (gpu::CommandList*& list : lists_) {
      if (list) {
        device_->Destroy(list);
      }
    }
    if (device_) {
      device_->DestroyLeftovers();
    }
  }

  bool Init(SDL_Window* window, uint32_t frames_in_flight) override;
  // With --hdr ImGui draws into HdrOverlay's 8-bit layer.
  void InitOverlay() override {
    overlay::d3d12::Init(window_, device_.get(),
                         hdr() ? DXGI_FORMAT_R8G8B8A8_UNORM : swapchain_format_,
                         kMaxFramesInFlight);
  }
  gpu::Device* device() override { return device_.get(); }
  gpu::Extent2D extent() const override { return extent_; }
  bool hdr() const override { return swapchain_format_ == DXGI_FORMAT_R16G16B16A16_FLOAT; }
  float display_peak_nits() const override { return display_peak_; }
  gpu::CommandList* BeginFrame(uint32_t frame, bool serialize) override;
  bool EndFrame(uint32_t frame, gpu::Texture* shown, gpu::Extent2D source,
                gpu::CommandList* uploads, const overlay::FrameInfo& overlay_frame) override;
  void WaitIdle() override { device_->WaitIdle(); }
  bool device_lost() const override { return device_lost_; }

 private:
  bool MakeBuffers();
  void ReleaseBuffers();
  // --hdr: the display's peak (IDXGIOutput6), and the HDR10 metadata when it
  // or the settings change.
  void ReadDisplayPeak();
  void UpdateHdrMetadata();
  gpu::Extent2D WindowPixels() const;

  bool debug_layer_ = false;
  bool device_lost_ = false;
  SDL_Window* window_ = nullptr;
  ComPtr<IDXGIFactory4> factory_;
  std::unique_ptr<gpu::d3d12::D3D12Device> device_;
  ComPtr<IDXGISwapChain3> swapchain_;
  bool tearing_ = false;
  // --hdr: FP16 in scRGB.
  DXGI_FORMAT swapchain_format_ = DXGI_FORMAT_B8G8R8A8_UNORM;
  gpu::Extent2D extent_{};
  uint32_t buffer_count_ = kMaxBuffers;  // VSyncBuffers of --vsync's mode
  std::array<gpu::Texture*, kMaxBuffers> buffers_{};
  std::array<D3D12_CPU_DESCRIPTOR_HANDLE, kMaxBuffers> targets_{};
  // Adaptive: the refresh interval, and when the last frame was presented.
  double refresh_ms_ = 1000.0 / 60.0;
  std::chrono::steady_clock::time_point last_present_{};
  std::array<gpu::CommandList*, kMaxFramesInFlight> lists_{};
  float display_peak_ = 0.0f;
  HdrMetadata metadata_{};
  bool metadata_set_ = false;
  HdrOverlay hdr_overlay_;
  std::array<uint64_t, kMaxFramesInFlight> done_{};
};

gpu::Extent2D D3D12Presenter::WindowPixels() const {
  int width = 0, height = 0;
  SDL_GetWindowSizeInPixels(window_, &width, &height);
  return {uint32_t(std::max(width, 0)), uint32_t(std::max(height, 0))};
}

bool D3D12Presenter::Init(SDL_Window* window, uint32_t frames_in_flight) {
  window_ = window;
  if (frames_in_flight > kMaxFramesInFlight) {
    return false;
  }
  if (FAILED(CreateDXGIFactory2(debug_layer_ ? DXGI_CREATE_FACTORY_DEBUG : 0,
                                IID_PPV_ARGS(&factory_))) &&
      FAILED(CreateDXGIFactory2(0, IID_PPV_ARGS(&factory_)))) {
    SBX_LOG_ERROR("renderer: D3D12: no DXGI");
    return false;
  }
  device_ = std::make_unique<gpu::d3d12::D3D12Device>();
  if (!device_->Init(factory_.Get(), debug_layer_)) {
    return false;
  }
  for (uint32_t i = 0; i < frames_in_flight; i++) {
    lists_[i] = device_->CreateCommandList();
    if (!lists_[i]) {
      return false;
    }
  }
  ComPtr<IDXGIFactory5> factory5;
  BOOL tearing = FALSE;
  if (SUCCEEDED(factory_.As(&factory5)) &&
      SUCCEEDED(factory5->CheckFeatureSupport(DXGI_FEATURE_PRESENT_ALLOW_TEARING, &tearing,
                                              sizeof(tearing)))) {
    tearing_ = tearing;
  }
  auto hwnd = static_cast<HWND>(SDL_GetPointerProperty(
      SDL_GetWindowProperties(window), SDL_PROP_WINDOW_WIN32_HWND_POINTER, nullptr));
  if (!hwnd) {
    SBX_LOG_ERROR("renderer: D3D12: the window has no HWND");
    return false;
  }
  extent_ = WindowPixels();
  DXGI_SWAP_CHAIN_DESC1 desc{};
  desc.Width = std::max(extent_.width, 1u);
  desc.Height = std::max(extent_.height, 1u);
  swapchain_format_ = SBX_GET(hdr) ? DXGI_FORMAT_R16G16B16A16_FLOAT : DXGI_FORMAT_B8G8R8A8_UNORM;
  desc.Format = swapchain_format_;
  desc.SampleDesc.Count = 1;
  desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
  buffer_count_ = VSyncBuffers(VSyncMode());
  refresh_ms_ = 1000.0 / RefreshRate(window_);
  desc.BufferCount = buffer_count_;
  desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
  desc.AlphaMode = DXGI_ALPHA_MODE_IGNORE;
  desc.Flags = tearing_ ? DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING : 0;
  ComPtr<IDXGISwapChain1> swapchain;
  if (FAILED(factory_->CreateSwapChainForHwnd(device_->queue(), hwnd, &desc, nullptr, nullptr,
                                              &swapchain)) ||
      FAILED(swapchain.As(&swapchain_))) {
    SBX_LOG_ERROR("renderer: D3D12: can't make the swapchain");
    return false;
  }
  if (hdr()) {
    // FP16 is scRGB by default; said outright where the display takes it.
    UINT support = 0;
    if (SUCCEEDED(swapchain_->CheckColorSpaceSupport(DXGI_COLOR_SPACE_RGB_FULL_G10_NONE_P709,
                                                     &support)) &&
        (support & DXGI_SWAP_CHAIN_COLOR_SPACE_SUPPORT_FLAG_PRESENT)) {
      swapchain_->SetColorSpace1(DXGI_COLOR_SPACE_RGB_FULL_G10_NONE_P709);
    }
    ReadDisplayPeak();
    SBX_LOG_INFO("renderer: D3D12: HDR: an FP16 scRGB swapchain; the display's peak {} nits",
                 display_peak_);
    UpdateHdrMetadata();
  }
  // Fullscreen is SDL's (borderless); Alt+Enter isn't DXGI's.
  factory_->MakeWindowAssociation(hwnd, DXGI_MWA_NO_ALT_ENTER);
  extent_ = {desc.Width, desc.Height};
  if (!MakeBuffers()) {
    return false;
  }
  SBX_LOG_INFO("renderer: D3D12: swapchain {}x{}, {} buffers{}", extent_.width,
               extent_.height, buffer_count_, tearing_ ? ", tearing allowed" : "");
  return true;
}

void D3D12Presenter::ReadDisplayPeak() {
  ComPtr<IDXGIOutput> output;
  ComPtr<IDXGIOutput6> output6;
  DXGI_OUTPUT_DESC1 desc{};
  if (SUCCEEDED(swapchain_->GetContainingOutput(&output)) && SUCCEEDED(output.As(&output6)) &&
      SUCCEEDED(output6->GetDesc1(&desc))) {
    display_peak_ = desc.MaxLuminance;
  }
}

void D3D12Presenter::UpdateHdrMetadata() {
  const HdrMetadata metadata = CurrentHdrMetadata(display_peak_);
  if (metadata_set_ && metadata == metadata_) {
    return;
  }
  metadata_ = metadata;
  metadata_set_ = true;
  ComPtr<IDXGISwapChain4> swapchain4;
  if (FAILED(swapchain_.As(&swapchain4))) {
    return;
  }
  // HDR10's units: chromaticities in 0.00002, the mastering minimum in
  // 0.0001 nits, the rest in nits. Windows takes it for scRGB too.
  auto chromaticity = [](float value) { return UINT16(std::lround(value * 50000.0f)); };
  DXGI_HDR_METADATA_HDR10 hdr10{};
  hdr10.RedPrimary[0] = chromaticity(metadata.red[0]);
  hdr10.RedPrimary[1] = chromaticity(metadata.red[1]);
  hdr10.GreenPrimary[0] = chromaticity(metadata.green[0]);
  hdr10.GreenPrimary[1] = chromaticity(metadata.green[1]);
  hdr10.BluePrimary[0] = chromaticity(metadata.blue[0]);
  hdr10.BluePrimary[1] = chromaticity(metadata.blue[1]);
  hdr10.WhitePoint[0] = chromaticity(metadata.white[0]);
  hdr10.WhitePoint[1] = chromaticity(metadata.white[1]);
  hdr10.MaxMasteringLuminance = UINT(std::lround(metadata.max_nits));
  hdr10.MinMasteringLuminance = UINT(std::lround(metadata.min_nits * 10000.0f));
  hdr10.MaxContentLightLevel = UINT16(std::lround(metadata.max_content));
  hdr10.MaxFrameAverageLightLevel = UINT16(std::lround(metadata.max_frame_average));
  if (FAILED(swapchain4->SetHDRMetaData(DXGI_HDR_METADATA_TYPE_HDR10, sizeof(hdr10), &hdr10))) {
    SBX_LOG_WARN("renderer: D3D12: the display didn't take the HDR metadata");
  }
}

bool D3D12Presenter::MakeBuffers() {
  for (uint32_t i = 0; i < buffer_count_; i++) {
    ComPtr<ID3D12Resource> buffer;
    if (FAILED(swapchain_->GetBuffer(i, IID_PPV_ARGS(&buffer)))) {
      return false;
    }
    gpu::TextureDesc desc;
    desc.format = hdr() ? gpu::Format::kR16G16B16A16Float : gpu::Format::kB8G8R8A8Unorm;
    desc.extent = {extent_.width, extent_.height, 1};
    desc.usage = gpu::kTextureColorTarget | gpu::kTextureCopyDest;
    buffers_[i] = gpu::d3d12::WrapResource(buffer.Get(), desc, D3D12_RESOURCE_STATE_PRESENT);
    targets_[i] = device_->rtvs().Allocate();
    D3D12_RENDER_TARGET_VIEW_DESC rtv{};
    rtv.Format = swapchain_format_;
    rtv.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2D;
    device_->device()->CreateRenderTargetView(buffer.Get(), &rtv, targets_[i]);
  }
  return true;
}

void D3D12Presenter::ReleaseBuffers() {
  for (uint32_t i = 0; i < kMaxBuffers; i++) {
    delete buffers_[i];  // a wrapper: releases its reference only
    buffers_[i] = nullptr;
    if (targets_[i].ptr) {
      device_->rtvs().Free(targets_[i]);
      targets_[i] = {};
    }
  }
}

gpu::CommandList* D3D12Presenter::BeginFrame(uint32_t frame, bool serialize) {
  if (serialize) {
    device_->WaitIdle();
  } else {
    device_->WaitFor(done_[frame]);
  }
  auto* list = static_cast<gpu::d3d12::D3D12CommandList*>(lists_[frame]);
  list->Recycle();
  list->Begin();
  return list;
}

bool D3D12Presenter::EndFrame(uint32_t frame, gpu::Texture* shown, gpu::Extent2D source,
                              gpu::CommandList* uploads, const overlay::FrameInfo& overlay_frame) {
  auto* list = static_cast<gpu::d3d12::D3D12CommandList*>(lists_[frame]);
  // New size or --vsync buffer count: remake the buffers between frames,
  // when the GPU is done with them.
  const bool resized = TakeWindowResized();
  const uint32_t wanted_buffers = VSyncBuffers(VSyncMode());
  if (resized || wanted_buffers != buffer_count_) {
    const gpu::Extent2D pixels = WindowPixels();
    if (pixels.width && pixels.height &&
        (!(pixels == extent_) || wanted_buffers != buffer_count_)) {
      FrameEnding(list);
      list->End();
      gpu::CommandList* lists[] = {uploads, list};
      done_[frame] =
          device_->Submit(uploads ? std::span(lists) : std::span(lists).subspan(1));
      device_->WaitIdle();
      ReleaseBuffers();
      buffer_count_ = wanted_buffers;
      refresh_ms_ = 1000.0 / RefreshRate(window_);  // maybe another display
      if (FAILED(swapchain_->ResizeBuffers(buffer_count_, pixels.width, pixels.height,
                                           swapchain_format_,
                                           tearing_ ? DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING : 0))) {
        SBX_LOG_ERROR("renderer: D3D12: can't resize the swapchain");
      }
      extent_ = pixels;
      MakeBuffers();
      SBX_LOG_INFO("renderer: D3D12: swapchain {}x{}, {} buffers", extent_.width,
                   extent_.height, buffer_count_);
      return false;  // this frame isn't shown
    }
  }
  const uint32_t index = swapchain_->GetCurrentBackBufferIndex();
  gpu::Texture* target = buffers_[index];
  const bool shown_now = target && extent_.width && extent_.height;
  if (shown_now && hdr()) {
    UpdateHdrMetadata();  // the settings may have changed
  }
  // --hdr: the overlay at the paper white, blended over the frame first.
  bool overlay_drawn = false;
  if (shown_now && hdr() && overlay::Visible() &&
      hdr_overlay_.Begin(device_.get(), list, shown, source, extent_)) {
    auto* view = static_cast<gpu::d3d12::D3D12TextureView*>(hdr_overlay_.layer_view());
    list->BeginNative();
    overlay::d3d12::Draw(list->list(), view->rtv, extent_, overlay_frame);
    list->EndNative();
    shown = hdr_overlay_.End(list, HdrPaperWhite());
    source = extent_;
    overlay_drawn = true;
  }
  if (shown_now) {
    // The frame keeps its shape: black bars where the window's differs (and
    // behind spanned displays' bezels); with the HDR overlay it's the
    // window's already.
    bool bars = false;
    std::vector<gpu::TextureBlit> blits;
    if (overlay_drawn) {
      gpu::TextureBlit& whole = blits.emplace_back();
      whole.src_offsets[1] = whole.dst_offsets[1] = {int32_t(extent_.width),
                                                     int32_t(extent_.height), 1};
    } else {
      blits = PresentBlits(source, extent_, bars);
    }
    if (bars) {
      const float black[4] = {0, 0, 0, 1};
      list->ClearColorTexture(target, gpu::Layout::kColorTarget, black, {});
    }
    // Drawn, not copied: the swapchain's format isn't the frame's.
    list->BlitTexture(shown, gpu::Layout::kCopySource, target, gpu::Layout::kColorTarget,
                      blits, gpu::Filter::kLinear);
    if (overlay::Visible() && !overlay_drawn && !hdr()) {
      overlay::d3d12::Draw(list->list(), targets_[index], extent_, overlay_frame);
    }
    gpu::TextureBarrier barrier;
    barrier.texture = target;
    barrier.old_layout = gpu::Layout::kColorTarget;
    barrier.new_layout = gpu::Layout::kPresent;
    list->Barrier(gpu::kSyncColorOutput, gpu::kSyncBottom, {&barrier, 1}, 0, 0);
  }
  FrameEnding(list);
  list->End();
  gpu::CommandList* lists[] = {uploads, list};
  done_[frame] = device_->Submit(uploads ? std::span(lists) : std::span(lists).subspan(1));
  if (!shown_now) {
    return false;
  }
  // --vsync: double and triple wait for a refresh; fast and off don't, and
  // off may tear. Adaptive waits while the last frame kept up with the
  // refresh rate, and presents at once (tearing) when it was late, as
  // FIFO relaxed does.
  const VSync vsync = VSyncMode();
  const auto now = std::chrono::steady_clock::now();
  const double since_last = std::chrono::duration<double, std::milli>(now - last_present_).count();
  last_present_ = now;
  bool wait = vsync == VSync::kDouble || vsync == VSync::kTriple;
  bool tear = vsync == VSync::kOff;
  if (vsync == VSync::kAdaptive) {
    wait = since_last <= refresh_ms_ * 1.05;
    tear = !wait;
  }
  const HRESULT result = swapchain_->Present(
      wait ? 1 : 0, tear && tearing_ ? DXGI_PRESENT_ALLOW_TEARING : 0);
  if (FAILED(result)) {
    if (!device_lost_) {
      SBX_LOG_ERROR("renderer: D3D12: Present: {:08X}", uint32_t(result));
    }
    if (!device_lost_ &&
        (result == DXGI_ERROR_DEVICE_REMOVED || result == DXGI_ERROR_DEVICE_RESET)) {
      SBX_LOG_ERROR("renderer: D3D12: device removed: {:08X}",
                    uint32_t(device_->device()->GetDeviceRemovedReason()));
      device_lost_ = true;
    }
    return false;
  }
  return true;
}

}  // namespace

std::unique_ptr<Presenter> MakeD3D12Presenter(bool debug_layer) {
  return std::make_unique<D3D12Presenter>(debug_layer);
}

}  // namespace renderer
