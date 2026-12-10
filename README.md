# NonUnity3dMREnv

A Unity-free native Mixed Reality starter for Meta Quest, built with Android NDK,
OpenXR and OpenGL ES.

## Current prototype

- Native Android NativeActivity application; no Unity or Unreal runtime.
- OpenXR stereo rendering and Meta Quest passthrough.
- 3D test cube and floor reference grid when no user model is present.
- Optional left/right hand-joint tracking.
- Native glTF 2.0 / GLB importer for Blender exports.
- Skeletal vertex skinning (JOINTS_0 / WEIGHTS_0) and named animation clips.
- Automatic default Idle/Stand animation selection and looping.
- Automatic human-scale normalization to approximately 1.75 metres.
- arm64 APK build through GitHub Actions.

## Add a Fortnite character exported from Blender

Export only assets you are entitled to use. No Fortnite game files or proprietary
asset bundles are included in this repository.

1. Import your character into Blender and keep its armature, deform bones and
   animation actions.
2. Select the character mesh and its armature when exporting.
3. Choose **glTF 2.0**, format **GLB** (binary).
4. Enable **Skinning** and export the armature animations/actions. Keep actions
   as separate glTF animation clips instead of merging them into one clip.
5. Keep the base-colour textures embedded in the GLB. Do not enable Draco
   compression for this first importer version.
6. Name the preferred file `skin.glb` and copy it into the app's `models`
   folder on the headset.

The app reads the first supported `.glb` or `.gltf` file from:

```
/sdcard/Android/data/dev.nonunity.mrenv/files/models/
```

A file named `skin.glb` is preferred. For example, copy a file with ADB:

```bash
adb push skin.glb /sdcard/Android/data/dev.nonunity.mrenv/files/models/skin.glb
```

Restart the app after copying a model. The importer supports triangle meshes,
base-colour textures, material base-colour factors, skin joints/weights, inverse
bind matrices, and glTF translation/rotation/scale animation channels.

### Animation behaviour

Animation names exported from Blender are retained. The app searches for a clip
whose name contains `idle` or `stand` and plays it in a loop by default. If no
such clip exists, the first supported clip is used as a fallback. The model
controller also recognises walk/jog/move and run/sprint clip names when a
movement speed is supplied; this prototype currently starts stationary, so the
Idle/Stand state is used.

### Human-scale handling

The importer measures the bind-pose mesh bounds and scales the model so its
height is approximately **1.75 m**. This handles Blender exports whose character
units were accidentally changed, provided the model's mesh bounds represent the
full character. The model is placed on the virtual floor in front of the user.

## Importer limitations in this prototype

- Base-colour albedo textures are supported; normal, metallic/roughness,
  emissive and advanced Fortnite material graphs are not reproduced yet.
- Draco-compressed primitives are skipped. Export without Draco compression.
- Morph-target / shape-key animation, cloth simulation, physics, facial-control
  systems and proprietary Fortnite runtime features are not implemented.
- Walk/run clip selection is present in the model controller, but character
  locomotion and hand-driven character movement are not yet connected.
- A file-picker UI is not included; use the app-specific models folder.
- Room-mesh occlusion, spatial anchors and a full scene editor are still future
  work.

## Automatic APK builds

Every push to `main`, pull request targeting `main`, or manual workflow
dispatch starts the **Build Quest APK** workflow.

1. Open the repository's **Actions** tab.
2. Select the latest **Build Quest APK** run.
3. Download the `NonUnity3dMREnv-debug` artifact.
4. Extract the ZIP to get `app-debug.apk`.

The workflow installs the Android SDK, NDK, CMake and Gradle itself. No signing
secret is required for the debug APK.

## Local build

Open the repository root in Android Studio with Android SDK Platform 35,
NDK 27.2.12479018 and CMake 3.22.1 installed, or run:

    gradle :app:assembleDebug

The APK is written to `app/build/outputs/apk/debug/app-debug.apk`.

## Target and privacy

The initial target is Meta Quest 3 / Quest 3S (Android arm64). The app requests
the Quest passthrough feature. Hand tracking is optional and requires hand
tracking to be enabled in the headset settings.

The passthrough image is composed by the headset runtime. This app does not
read, record or export camera images from the physical environment.

## Technical stack

- Android NativeActivity + NDK native-app-glue
- Khronos OpenXR Android loader
- OpenGL ES 3
- XR_FB_passthrough and XR_EXT_hand_tracking
- cgltf (MIT) for glTF 2.0 parsing
- stb_image (public domain) for embedded/local image decoding
