cmake_minimum_required(VERSION 3.25)

project(EyeTrackingTest LANGUAGES CXX)

include(FetchContent)

set(BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(BUILD_API_LAYERS OFF CACHE BOOL "" FORCE)
set(BUILD_CONFORMANCE_TESTS OFF CACHE BOOL "" FORCE)
set(DYNAMIC_LOADER OFF CACHE BOOL "" FORCE)

FetchContent_Declare(
  openxr_sdk
  GIT_REPOSITORY https://github.com/KhronosGroup/OpenXR-SDK.git
  GIT_TAG release-1.1.60
  GIT_SHALLOW TRUE
)
FetchContent_MakeAvailable(openxr_sdk)

add_executable(EyeTrackingTest
  src/main.cpp
)

target_compile_features(EyeTrackingTest PRIVATE cxx_std_17)
target_compile_definitions(EyeTrackingTest PRIVATE
  WIN32_LEAN_AND_MEAN
  NOMINMAX
  XR_USE_PLATFORM_WIN32
  XR_USE_GRAPHICS_API_D3D11
)

target_link_libraries(EyeTrackingTest PRIVATE
  openxr_loader
  d3d11
  dxgi
  d3dcompiler
)

if(MSVC)
  target_compile_options(EyeTrackingTest PRIVATE /W4 /permissive-)
endif()
