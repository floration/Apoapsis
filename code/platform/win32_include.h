#pragma once
// The one place Windows and Vulkan headers are included. WIN32_LEAN_AND_MEAN, NOMINMAX and
// UNICODE are defined by build.bat for every translation unit.

#include <windows.h>
#include <timeapi.h>
#include <Xinput.h>

#define VK_USE_PLATFORM_WIN32_KHR
#include <vulkan/vulkan.h>
