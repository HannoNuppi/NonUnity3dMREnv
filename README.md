# NonUnity3dMREnv

A Unity-free native Mixed Reality starter for Meta Quest, built with Android NDK,
OpenXR and OpenGL ES.

## Current prototype

- Native Android NativeActivity application; no Unity or Unreal runtime.
- OpenXR stereo rendering for the headset.
- Meta Quest passthrough through XR_FB_passthrough.
- A floating 3D test cube and a floor reference grid.
- Optional left/right hand-joint tracking through XR_EXT_hand_tracking.
- arm64-only APK build through GitHub Actions.

This is the foundation, not a finished scene editor. GLB/glTF model importing,
room-mesh occlusion, spatial anchors, object-placement controls and a visual
autocompiler UI are not implemented yet.

## Automatic APK builds

Every push to main, pull request targeting main, or manual workflow dispatch
starts the Build Quest APK workflow.

1. Open the repository Actions tab.
2. Select the latest Build Quest APK run.
3. Download the NonUnity3dMREnv-debug artifact.
4. Extract the ZIP to get app-debug.apk.

The workflow installs the Android SDK, NDK, CMake and Gradle itself. No signing
secret is required for the debug APK.

## Local build

Open the repository root in Android Studio with Android SDK Platform 35,
NDK 27.2.12479018 and CMake 3.22.1 installed, or run:

    gradle :app:assembleDebug

The APK is written to app/build/outputs/apk/debug/app-debug.apk.

## Target and privacy

The initial target is Meta Quest 3 / Quest 3S (Android arm64). The app requests
the Quest passthrough feature. Hand tracking is optional and also requires
hand tracking to be enabled in the headset settings.

The passthrough image is composed by the headset runtime. This app does not
read, record or export camera images from the physical environment.

## Technical stack

- Android NativeActivity + NDK native-app-glue
- Khronos OpenXR Android loader
- OpenGL ES 3
- XR_FB_passthrough
- XR_EXT_hand_tracking

## Current limitations

- Test geometry is compiled into the native renderer; external 3D assets are
  not loaded yet.
- Hand joints are drawn as markers rather than a skinned hand mesh.
- The floor grid is a visual reference, not a scanned or persistent room mesh.
- CI currently produces a debug-signed APK for testing, not a store-ready build.
