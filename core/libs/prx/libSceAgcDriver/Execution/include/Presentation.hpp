#ifndef CORE_LIBS_PRX_LIBSCEAGCDRIVER_EXECUTION_INCLUDE_PRESENTATION_HPP
#define CORE_LIBS_PRX_LIBSCEAGCDRIVER_EXECUTION_INCLUDE_PRESENTATION_HPP

#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>
#include <cstdint>
#include <exception>
#include <span>
#include <memory>
#include "prx/libSceAgcDriver/Execution/include/DisplayBuffer.hpp"

struct ImeKeyboardView;
struct ModalDialogView;

namespace AgcDriver {

class FrameTiming;

using PresentationIdle = void (*)(bool (*flipReady)(void*), void* context);

struct PresentationWindow {
    void* context;
    std::span<const char* const> extensions;
    VkSurfaceKHR (*createSurface)(void* context, VkInstance instance);
    void (*getDrawableSize)(void* context, std::uint32_t* width, std::uint32_t* height);
    std::uint32_t width;
    std::uint32_t height;
    std::shared_ptr<FrameTiming> timing;
    PresentationIdle* idle = nullptr;
    void (*pumpEvents)() = nullptr;
    bool (*recentFlip)() = nullptr;
    std::uint64_t frameNumber = 0;
};

}

extern "C" void AgcDriverAttachWindow_nid_postfix(const AgcDriver::PresentationWindow& window);
extern "C" void AgcDriverPresentClear_nid_postfix(const AgcDriver::PresentationWindow& window, bool opaque, const AgcDriver::DisplayBuffer* plane, void (*gpuReady)(void*), void* context);
extern "C" void AgcDriverPresentBuffer_nid_postfix(const AgcDriver::PresentationWindow& window, const AgcDriver::DisplayBuffer& buffer, const AgcDriver::DisplayBuffer* plane, void (*gpuReady)(void*), void* context);
extern "C" void AgcDriverReleaseWindow_nid_postfix(void* window);
extern "C" void AgcDriverTogglePerformanceOverlay_nid_postfix();
extern "C" void AgcDriverToggleGameMenu_nid_postfix();
extern "C" bool AgcDriverGameMenuCapturesInput_nid_postfix();
// The free camera flies: the controller moves it instead of playing. The sticks are left x, left y, right x, right y.
extern "C" bool AgcDriverFreeCameraCapturesInput_nid_postfix();
extern "C" void AgcDriverFreeCameraPublishPad_nid_postfix(std::uint32_t buttons, const std::uint8_t* sticks, std::uint8_t l2, std::uint8_t r2);
// The title is about to read its controller, having been blocked in timed waits for so long since the read before.
extern "C" void AgcDriverInputRead_nid_postfix(std::uint64_t waitedNanos);
// Whether a finished frame goes to the screen at once and does not wait for the console's 60 a second.
extern "C" bool AgcDriverFreeFlips_nid_postfix();
extern "C" void AgcDriverGameMenuPublishPad_nid_postfix(std::uint32_t buttons, std::uint8_t stickX, std::uint8_t stickY);
extern "C" void AgcDriverSetSystemOverlay_nid_postfix(const ImeKeyboardView* view);
extern "C" void AgcDriverSetSystemDialog_nid_postfix(const ModalDialogView* view);
extern "C" void AgcDriverReportFailure_nid_postfix(std::exception_ptr error);
extern "C" void AgcDriverPrestartGpu_nid_postfix();

#endif
