cmake_minimum_required(VERSION 3.22.1)
project(mrenv LANGUAGES C CXX)

find_package(OpenXR REQUIRED CONFIG)

set(NATIVE_APP_GLUE_DIR "${CMAKE_ANDROID_NDK}/sources/android/native_app_glue")
add_library(native_app_glue STATIC
    "${NATIVE_APP_GLUE_DIR}/android_native_app_glue.c"
)
target_include_directories(native_app_glue PUBLIC "${NATIVE_APP_GLUE_DIR}")

add_library(mrenv SHARED main.cpp gltf_model.cpp)
target_include_directories(mrenv PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../../../../third_party")
target_compile_features(mrenv PRIVATE cxx_std_17)
target_compile_definitions(mrenv PRIVATE XR_USE_PLATFORM_ANDROID XR_USE_GRAPHICS_API_OPENGL_ES)
target_link_libraries(mrenv PRIVATE
    OpenXR::openxr_loader
    native_app_glue
    EGL GLESv3 android log
)
target_link_options(mrenv PRIVATE "-Wl,-u,ANativeActivity_onCreate")
