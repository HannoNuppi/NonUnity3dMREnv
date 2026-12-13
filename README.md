# NonUnity3dMREnv

A Unity-free native Mixed Reality starter for Meta Quest, built with Android NDK,
OpenXR and OpenGL ES.

## Current prototype

- Native Android NativeActivity application; no Unity or Unreal runtime.
- OpenXR stereo rendering and Meta Quest passthrough.
- 3D test cube when no user model is present; no blue floor reference grid.
- Optional left/right hand-joint tracking with configurable orange joint markers.
- In-world hand-tracked settings panel (left-hand Meta app-menu signal or visible right-hand `MENU` tab to open/close; right-hand point and pinch for in-app controls).
- Native glTF 2.0 / GLB importer for Blender exports.
- Skeletal vertex skinning (JOINTS_0 / WEIGHTS_0) and named animation clips.
- Automatic default Idle/Stand animation selection and looping.
- Automatic human-scale normalization to approximately 1.75 metres.
- arm64 APK build through GitHub Actions.

## Add a Fortnite character exported from Blender

Export only assets you are entitled to use. No Fortnite game files or proprietary
asset bundles are included in this repository.

1. Import the character into Blender and keep its armature, deform bones and
   animation actions.
2. Select the character mesh and its armature when exporting.
3. Choose **glTF 2.0**, format **GLB** (binary).
4. Enable **Skinning** and export the armature animations/actions. Keep actions
   as separate glTF animation clips instead of merging them into one clip.
5. Keep base-colour textures embedded in the GLB where possible. Do not enable
   Draco compression for this importer version.
6. On the Quest, launch the app and choose **Modellordner auf der Quest auswählen**.
   Select the folder containing one character export. The app copies supported
   glTF/GLB, BIN and image files to its app-specific storage while preserving
   subfolders and relative texture paths.
7. Restart the app when the import prompt appears. A file named `skin.glb` is
   preferred; otherwise the first supported GLB, then glTF, is selected.

You no longer need ADB or a manually created Android/data folder. The app's
private model directory is still:

```
/sdcard/Android/data/dev.nonunity.mrenv/files/models/
```

The importer scans subfolders as well, so external glTF buffers and textures
remain beside their original model-relative paths.

## In-app hand-tracked settings menu

The MR view provides a compact **MENU** tab in front of the user when the
settings panel is closed. Point the **right index fingertip** at this tab and
pinch to open the panel; the same tab becomes **CLOSE** while the panel is open.
Meta's left-hand app-menu palm-pinch signal
(`XR_HAND_TRACKING_AIM_MENU_PRESSED_BIT_FB`) remains an additional toggle.
The right-hand system-menu gesture is kept separate: app pointer and click
handling are suspended while Horizon OS reports that system gesture. With the
panel open, point the right index fingertip at a row and pinch to select it.
The menu provides Handpunkte, KI-Modell, Modellordner, Server-IP/Port, Browser,
Android-App launcher and **KI Setup** (the complete local AI and voice settings
dialog). The marker preference is stored in the app's private internal storage
and survives restarts.

## Android windows and AI actions

The settings menu and startup screen provide an Android-app launcher. It lists
apps that expose a normal Android launcher entry, and asks Horizon OS to open
the selected activity as an adjacent window. The Android manifest declares
only the launcher-intent query; it does not request broad visibility of every
installed package. Whether a separate window is shown and where it appears is
controlled by Horizon OS.

The integrated WebView browser can be controlled by the local AI in both the
manual text chat and the voice assistant. Supported actions include navigation,
back/forward, reload, scrolling, opening visible links, entering text in
ordinary non-password fields, and closing the browser panel. Forms are never
submitted automatically. Opening an external browser or another Android app
requires user confirmation.

The AI can launch an installed Android app, but launching it does not grant
access to that app's UI. The current native OpenXR renderer does not yet create
true scene-space Android panels: windows are not anchored to the 3D model's
hand, and the AI cannot reposition or resize OS-managed Android windows. Those
capabilities need a separate spatial-panel implementation and headset testing.


The blue floor reference grid is no longer rendered. This additive change does
not alter the existing boundary-visibility implementation: the current native
renderer contains a conditional `XR_META_boundary_visibility` request while
passthrough is active, and Horizon OS/runtime policy determines whether that
request is accepted. The optional `BOUNDARYLESS_APP` manifest feature remains
declared with `required="false"`. This behavior has not been verified on a
physical headset. Keep the play area clear and do not rely on passthrough alone
as a replacement for room-safety precautions.

## Connect a skin to a local AI

The Quest app can send text chat requests to an AI server running on another
device on the same network. The client uses the OpenAI-compatible
`/v1/chat/completions` API, which is supported by local inference servers such
as LM Studio.

1. Start the local model server on the PC or server and enable LAN access.
2. In the Quest app startup menu, choose **Lokale KI konfigurieren / Skin-Chat**.
3. Enter the server's LAN address (for example
   `http://192.168.2.50:1234` for an LM Studio server), the model ID, and an
   optional bearer token.
4. Set a character name and personality prompt. These profile values are stored
   for the currently selected model folder, so different skin folders can have
   different personalities.
5. Save and send a message in the headset chat dialog.

The AI runs on the external device; the Quest only sends chat text and receives
the reply. Camera passthrough and hand-tracking positions are not sent to the
AI. Use a trusted private LAN for HTTP connections; public hosts require HTTPS.
The optional bearer token is stored in the app's private preferences and is not
encrypted. Do not use a high-value password or expose an unauthenticated local
model endpoint directly to the internet.

This first AI connection is text-chat based. It does not yet drive the skin's
animations, voice, gestures or movement from the AI, and the chat panel is
currently available from the app startup menu.

## Animation behaviour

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
- glTF morph targets for POSITION/NORMAL deltas, node/mesh default weights, and
  LINEAR, STEP or CUBICSPLINE weight animation are supported (up to 256 targets
  per primitive). The first morph-animation clip is layered with the selected
  skeletal clip; independent morph-clip selection is not exposed yet.
- Cloth simulation, physics and proprietary Fortnite runtime features are not implemented.
- Walk/run clip selection is present in the model controller, but character
  locomotion and hand-driven character movement are not yet connected.
- The Quest folder picker imports GLB/glTF files and their supported external buffers/textures into app-specific storage; restart after importing.
- The local AI link currently provides a text chat panel; in-world speech, AI-driven animation and gestures are future work.
- Room-mesh occlusion, spatial anchors and a full scene editor are still future
  work.

## Automatic APK builds and GitHub pre-releases

Every push to `main`, pull request targeting `main`, or manual workflow
dispatch starts the **Build Quest APK** workflow.

After a successful build from `main` (push or manual dispatch), the workflow
automatically creates a GitHub **pre-release** and attaches
`app-debug.apk`. Each release uses a unique tag containing the workflow run
number, run attempt and short commit SHA. Pull-request builds only create a
temporary Actions artifact; they never publish a release.

To download the latest test APK:

1. Open the repository's **Releases** section.
2. Open the newest release marked **Pre-release**.
3. Download `app-debug.apk` from its assets.

The workflow also keeps a downloadable Actions artifact for 14 days. The APK is
an unsigned debug build intended for testing, not a Play Store release.

The workflow installs the Android SDK, NDK, CMake and Gradle itself. No signing
secret is required.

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


## Lokale Sprach-KI mit Quest-Kamera und Handtracking

Beim Start von "MR starten (Sprach-KI aktivieren)" erkennt die Quest Sprache
lokal per einfacher Lautstärke-/Stille-Erkennung. Ein Sprachabschnitt endet
nach etwa 850 ms Stille oder spätestens nach 15 Sekunden. Die Quest sendet
diesen WAV-Abschnitt an den PC, wo faster-whisper Deutsch transkribiert und
Ollama die Antwort erzeugt.

Während des Sprechabschnitts nimmt die Quest eine Momentaufnahme der
Passthrough-RGB-Kamera auf und eine weitere kurz danach. Die Kamera wird nur
für die jeweilige Einzelaufnahme geöffnet. Das Programm erkennt die
Passthrough-Kamera anhand des Meta-camera_source-Tags und wandelt YUV420 in
JPEG um. Die Kamera ist optional; Sprache und Handdaten funktionieren auch
ohne Kamerabild.

Der AI-Kontext enthält links/rechts die OpenXR-Gelenkpositionen im lokalen
Raum in Metern und die erkannten Gesten. Die Klassifikation umfasst Pinch,
Daumen hoch, Zeigen, offene Hand, Faust und Winken (offene Hand mit
seitlicher Richtungsumkehr). Die Erkennung ist heuristisch und kann je nach
Handhaltung und Trackingqualität variieren.

Erkannte Gesten werden zusätzlich direkt an den Animationscontroller des
importierten GLB weitergegeben. Der Controller sucht passende Clipnamen:
wave/greet/hello, point/pointing, thumbsup/thumbs_up, open_hand/open_palm,
fist/clench und pinch/grab/hold. Fehlt ein passender Clip, bleibt die normale
Idle-/Bewegungsanimation aktiv. Die Animationen müssen als separate
glTF-Animationsclips exportiert sein.

### PC einrichten

1. Ollama für Windows installieren und einmal starten.
2. Für die natürlichere VoxCPM2-Stimme einmalig tools/install_voxcpm2.bat
   ausführen. Das Skript erstellt bewusst eine eigene .venv-voxcpm2, damit
   PyTorch/VoxCPM2 die bestehende Whisper-Umgebung nicht verändert. Es
   installiert PyTorch mit CUDA 12.8 und lädt die VoxCPM2-Modellgewichte
   (mehrere GB) von Hugging Face herunter. Dafür wird beim Setup eine
   Internetverbindung benötigt.
3. tools/start_voice_ai.bat öffnen. Die normale Python-Umgebung richtet
   die Voice-Brücke ein und lädt bei Bedarf qwen3.5:9b. Ist VoxCPM2
   installiert, startet zusätzlich automatisch der lokale Worker auf
   127.0.0.1:8766; ohne ihn bleibt Windows-SAPI als Fallback aktiv.
4. Python in der privaten Windows-Firewall freigeben. Die Quest-Brücke nutzt
   TCP 8765; der VoxCPM2-Worker ist ausschließlich an 127.0.0.1 gebunden
   und wird nicht im LAN veröffentlicht. Ollama bleibt ebenfalls auf localhost.
5. Die LAN-IPv4-Adresse des PCs ermitteln, z. B. 192.168.2.50.
6. In den Quest-KI-Einstellungen die Voice-/Whisper-Brücke auf
   http://192.168.2.50:8765 setzen und als Modell-ID qwen3.5:9b verwenden.
   Für Voice-only kann das Feld "Lokale Server-Adresse" leer bleiben. Dadurch
   muss Ollamas Port 11434 nicht für die Quest geöffnet werden.
7. Den normalen Textchat-Endpunkt nur ausfüllen, wenn du zusätzlich den
   separaten manuellen Textchat nutzen möchtest und Ollama bewusst für
   Verbindungen aus deinem privaten LAN konfiguriert hast.

Whisper läuft standardmäßig mit CPU-int8, damit der Grafikspeicher für Qwen frei bleibt. Für die Sprachausgabe wird zunächst
VoxCPM2 mit einer festen deutschen Voice-Design-Beschreibung verwendet; der
Voice-Worker lädt es erst beim Sprechen in den GPU-Speicher. Da die RTX 5060 Ti
16 GB VRAM hat und parallel auch qwen3.5:9b verwendet wird, entlädt die Brücke
VoxCPM2 vor der Ollama-Anfrage und wartet nach der Antwort darauf, dass Ollama
seinen Chat-Model-Speicher freigibt. Erst dann wird VoxCPM2 für die WAV-Ausgabe
geladen. So sollen die beiden großen Modelle nicht gleichzeitig im VRAM liegen.
Dieser sichere Speicheraustausch kann die Antwortzeit pro Runde erhöhen.

Wenn VoxCPM2 nicht installiert, nicht erreichbar oder nicht ladbar ist, versucht
die Brücke automatisch die bisherige deutsche Windows-SAPI-Stimme. Die
Textantwort bleibt unabhängig davon verfügbar. Die Sprachausgabe wird als WAV
an die Quest übertragen; das Modell läuft vollständig lokal auf dem PC.

### Bekannte Grenzen

- Zielgerät ist Quest 3/3S mit Horizon OS v74+ und aktiviertem Passthrough.
- Die Sprachaktivitätserkennung ist ein RMS-Schwellwert, kein neuronaler VAD;
  laute Hintergrundgeräusche können Fehlstarts auslösen.
- Die Gestenerkennung ist regelbasiert und nicht trainiert; stark verdeckte
  oder teilweise verlorene Handgelenke können zu falschen Klassifikationen führen.
- Animationen werden nur dann passend umgeschaltet, wenn das GLB einen Clip
  mit einem der oben genannten Namen enthält. Aktuell gibt es kein Blending
  zwischen diesen Clips.
- Die lokale Sprachausgabe benötigt eine installierte Windows-SAPI-Stimme.
  Die Quest zeigt die Textantwort weiterhin an, wenn keine Stimme verfügbar ist.
