// Copyright 2023-2026 Citra Emulator Project / Azahar Emulator Project
// Licensed under GPLv2 or any later version
// Refer to the misc/licenses/gplv2.txt file included.

#include <atomic>
#include <condition_variable>
#include <mutex>
#include <optional>
#include <queue>
#include "common/polyfill_thread.h"
#include "video_core/renderer_vulkan/vk_swapchain.h"

VK_DEFINE_HANDLE(VmaAllocation)

namespace Frontend {
class EmuWindow;
}

namespace Vulkan {

class Instance;
class Swapchain;
class Scheduler;
class RenderManager;

struct Frame {
    u32 width;
    u32 height;
    VmaAllocation allocation;
    vk::Framebuffer framebuffer;
    vk::Image image;
    vk::ImageView image_view;
    vk::Semaphore render_ready;
    vk::Fence present_done;
    vk::CommandBuffer cmdbuf;
    /// The swapchain image this frame is rendered to. The frame's own image is used if not set.
    std::optional<AcquiredImage> swapchain_image;
    vk::Framebuffer swapchain_framebuffer;
    /// The submission that rendered to the swapchain image, or zero
    u64 swapchain_tick;
};

class PresentWindow final {
public:
    explicit PresentWindow(Frontend::EmuWindow& emu_window, const Instance& instance,
                           Scheduler& scheduler, bool low_refresh_rate);
    ~PresentWindow();

    /// Waits for all queued frames to finish presenting.
    void WaitPresent();

    /// Returns the last used render frame.
    Frame* GetRenderFrame();

    /// Recreates the render frame to match provided parameters.
    void RecreateFrame(Frame* frame, u32 width, u32 height);

    /// Lets the frame render to a swapchain image, if one of this size happens to be available.
    /// Never waits for one, as presentation can block for as long as the display wants.
    [[nodiscard]] bool TryUseSwapchainImage(Frame* frame, u32 width, u32 height);

    /// Returns true once after a frame could not be shown, so that it can be rendered again.
    [[nodiscard]] bool ConsumeLostFrame() {
        return lost_frame.exchange(false);
    }

    /// Returns true if every frame is still waiting to be shown, so GetRenderFrame would block.
    [[nodiscard]] bool IsBacklogged();

    /// Queues the provided frame for presentation.
    void Present(Frame* frame);

    /// This is called to notify the rendering backend of a surface change
    void NotifySurfaceChanged();

    [[nodiscard]] vk::RenderPass Renderpass() const noexcept {
        return present_renderpass;
    }

    /// Compatible with Renderpass(), but renders to a swapchain image
    [[nodiscard]] vk::RenderPass SwapchainRenderpass() const noexcept {
        return swapchain_renderpass;
    }

    u32 ImageCount() const noexcept {
        return swapchain.GetImageCount();
    }

    vk::Format GetSurfaceFormat() const noexcept {
        return swapchain.GetSurfaceFormat().format;
    }

private:
    void PresentThread(std::stop_token token);

    /// Shows the frame, copying it to a swapchain image first unless it was rendered to one
    void PresentFrame(Frame* frame);

    void CopyToSwapchain(Frame* frame);

    /// Acquires an image for a later frame to render to
    void AcquireEarlyImage();

    void RecreateSwapchain(u32 width, u32 height);

    void CreateSwapchainFramebuffers();

    void DestroySwapchainFramebuffers();

    vk::RenderPass CreateRenderpass(vk::ImageLayout initial_layout, vk::ImageLayout layout,
                                    vk::ImageLayout final_layout);

private:
    Frontend::EmuWindow& emu_window;
    const Instance& instance;
    Scheduler& scheduler;
    bool low_refresh_rate;
    vk::SurfaceKHR surface;
    vk::SurfaceKHR next_surface{};
    Swapchain swapchain;
    vk::CommandPool command_pool;
    vk::Queue graphics_queue;
    vk::Queue present_queue_handle;
    vk::RenderPass present_renderpass;
    vk::RenderPass swapchain_renderpass;
    std::vector<vk::ImageView> swapchain_views;
    std::vector<vk::Framebuffer> swapchain_framebuffers;
    std::vector<Frame> swap_chain;
    std::queue<Frame*> free_queue;
    std::queue<Frame*> present_queue;
    std::condition_variable free_cv;
    std::condition_variable recreate_surface_cv;
    std::condition_variable_any frame_cv;
    std::mutex swapchain_mutex;
    std::mutex recreate_surface_mutex;
    std::mutex queue_mutex;
    std::mutex free_mutex;
    std::jthread present_thread;
    bool vsync_enabled{};
    bool blit_supported;
    bool use_present_thread{true};
    void* last_render_surface{};

    std::optional<AcquiredImage> early_image; ///< Not used by a frame yet, guarded by queue_mutex
    bool rendering_to_swapchain{};            ///< Until the frame is queued, guarded by queue_mutex
    bool has_early_image{};                   ///< Until it is presented, only used when presenting
    std::atomic_bool has_new_surface{};
    std::atomic_bool lost_frame{};
};

} // namespace Vulkan
