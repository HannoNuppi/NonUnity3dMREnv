#include <jni.h>
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl3.h>
#include <android/log.h>
#include <android_native_app_glue.h>
#include "gltf_model.h"
#include <openxr/openxr.h>
#include <openxr/openxr_platform.h>

#ifndef EGL_OPENGL_ES3_BIT_KHR
#define EGL_OPENGL_ES3_BIT_KHR 0x0040
#endif
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>
#include <algorithm>
#include <iomanip>
#include <mutex>
#include <sstream>
#include <fstream>
#include <cctype>
#include <dirent.h>
#include <sys/stat.h>

namespace {
constexpr char kTag[] = "NonUnity3dMREnv";
#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, kTag, __VA_ARGS__)
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, kTag, __VA_ARGS__)
std::mutex gHandStateMutex;
std::string gHandStateJson = "{\"hands\":[]}";
constexpr uint32_t kEyes = 2;
constexpr float kNear = 0.05f;
constexpr float kFar = 50.0f;

struct Mat4 { std::array<float, 16> v{}; };

Mat4 Identity() {
    Mat4 m{};
    m.v[0] = m.v[5] = m.v[10] = m.v[15] = 1.0f;
    return m;
}
Mat4 Mul(const Mat4& a, const Mat4& b) {
    Mat4 o{};
    for (int c=0;c<4;++c) for (int r=0;r<4;++r)
        for (int k=0;k<4;++k) o.v[c*4+r] += a.v[k*4+r]*b.v[c*4+k];
    return o;
}
Mat4 Translate(float x,float y,float z) {
    Mat4 m=Identity(); m.v[12]=x; m.v[13]=y; m.v[14]=z; return m;
}
Mat4 Scaling(float x,float y,float z) {
    Mat4 m{};
    m.v[0]=x; m.v[5]=y; m.v[10]=z; m.v[15]=1.0f;
    return m;
}
Mat4 RotateY(float a) {
    Mat4 m=Identity(); const float c=std::cos(a), s=std::sin(a);
    m.v[0]=c; m.v[2]=-s; m.v[8]=s; m.v[10]=c; return m;
}
Mat4 QuatMatrix(const XrQuaternionf& q) {
    Mat4 m=Identity();
    const float xx=q.x*q.x, yy=q.y*q.y, zz=q.z*q.z;
    const float xy=q.x*q.y, xz=q.x*q.z, yz=q.y*q.z;
    const float wx=q.w*q.x, wy=q.w*q.y, wz=q.w*q.z;
    m.v[0]=1-2*(yy+zz); m.v[1]=2*(xy+wz); m.v[2]=2*(xz-wy);
    m.v[4]=2*(xy-wz); m.v[5]=1-2*(xx+zz); m.v[6]=2*(yz+wx);
    m.v[8]=2*(xz+wy); m.v[9]=2*(yz-wx); m.v[10]=1-2*(xx+yy);
    return m;
}
XrVector3f RotateVector(const XrQuaternionf& q,const XrVector3f& v) {
    const XrVector3f u{q.x,q.y,q.z};
    const float dotUV=u.x*v.x+u.y*v.y+u.z*v.z;
    const float dotUU=u.x*u.x+u.y*u.y+u.z*u.z;
    const XrVector3f cross{
        u.y*v.z-u.z*v.y,
        u.z*v.x-u.x*v.z,
        u.x*v.y-u.y*v.x
    };
    return {
        2.0f*dotUV*u.x+(q.w*q.w-dotUU)*v.x+2.0f*q.w*cross.x,
        2.0f*dotUV*u.y+(q.w*q.w-dotUU)*v.y+2.0f*q.w*cross.y,
        2.0f*dotUV*u.z+(q.w*q.w-dotUU)*v.z+2.0f*q.w*cross.z
    };
}
Mat4 View(const XrPosef& p) {
    XrQuaternionf q{-p.orientation.x,-p.orientation.y,-p.orientation.z,p.orientation.w};
    return Mul(QuatMatrix(q),Translate(-p.position.x,-p.position.y,-p.position.z));
}
Mat4 Projection(const XrFovf& f) {
    const float l=std::tan(f.angleLeft)*kNear, r=std::tan(f.angleRight)*kNear;
    const float d=std::tan(f.angleDown)*kNear, u=std::tan(f.angleUp)*kNear;
    Mat4 m{};
    m.v[0]=2*kNear/(r-l); m.v[5]=2*kNear/(u-d);
    m.v[8]=(r+l)/(r-l); m.v[9]=(u+d)/(u-d);
    m.v[10]=-(kFar+kNear)/(kFar-kNear); m.v[11]=-1;
    m.v[14]=-2*kFar*kNear/(kFar-kNear);
    return m;
}
bool HasExt(const std::vector<XrExtensionProperties>& list,const char* name) {
    for (const auto& e:list) if (std::strcmp(e.extensionName,name)==0) return true;
    return false;
}
GLuint Shader(GLenum type,const char* source) {
    GLuint s=glCreateShader(type); glShaderSource(s,1,&source,nullptr); glCompileShader(s);
    GLint ok=GL_FALSE; glGetShaderiv(s,GL_COMPILE_STATUS,&ok);
    if (ok!=GL_TRUE) {
        GLint n=0; glGetShaderiv(s,GL_INFO_LOG_LENGTH,&n);
        std::string log(static_cast<size_t>(n>1?n:1),'\0');
        glGetShaderInfoLog(s,n,nullptr,log.data()); LOGE("Shader: %s",log.c_str());
        glDeleteShader(s); return 0;
    }
    return s;
}

struct EyeSwapchain {
    XrSwapchain handle{XR_NULL_HANDLE};
    uint32_t width{0},height{0};
    std::vector<XrSwapchainImageOpenGLESKHR> images;
    std::vector<GLuint> fbos,depth;
};

class Runtime {
public:
    explicit Runtime(android_app* app):app_(app){}
    bool Init() {
        if (!InitEgl() || !InitInstance() || !InitSession() ||
            !InitSwapchains() || !InitRenderer()) return false;
        LoadSettings();
        LoadFirstModel();
        UpdateBoundaryContext();
        return true;
    }
    bool Running() const { return running_; }

    void Events() {
        if (instance_==XR_NULL_HANDLE) return;
        XrEventDataBuffer event{XR_TYPE_EVENT_DATA_BUFFER};
        while (xrPollEvent(instance_,&event)==XR_SUCCESS) {
            if (event.type==XR_TYPE_EVENT_DATA_SESSION_STATE_CHANGED) {
                auto* e=reinterpret_cast<XrEventDataSessionStateChanged*>(&event);
                sessionFocused_=(e->state==XR_SESSION_STATE_FOCUSED);
                if (e->state==XR_SESSION_STATE_READY) {
                    XrSessionBeginInfo b{XR_TYPE_SESSION_BEGIN_INFO};
                    b.primaryViewConfigurationType=XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
                    XrResult r=xrBeginSession(session_,&b);
                    if (XR_SUCCEEDED(r)) {
                        running_=true;
                        LOGI("Session running");
                        UpdateBoundaryContext();
                    } else {
                        Error("xrBeginSession",r);
                    }
                } else if (e->state==XR_SESSION_STATE_FOCUSED) {
                    UpdateBoundaryContext();
                } else if (e->state==XR_SESSION_STATE_STOPPING) {
                    sessionFocused_=false;
                    ResetBoundaryState();
                    if (running_) xrEndSession(session_);
                    running_=false;
                } else if (e->state==XR_SESSION_STATE_EXITING ||
                           e->state==XR_SESSION_STATE_LOSS_PENDING) {
                    sessionFocused_=false;
                    ResetBoundaryState();
                    app_->destroyRequested=1;
                }
            }
#if defined(XR_META_boundary_visibility) && defined(XR_TYPE_EVENT_DATA_BOUNDARY_VISIBILITY_CHANGED_META)
            else if (event.type==XR_TYPE_EVENT_DATA_BOUNDARY_VISIBILITY_CHANGED_META) {
                auto* be=reinterpret_cast<const XrEventDataBoundaryVisibilityChangedMETA*>(&event);
                currentBoundaryVisibility_=be->boundaryVisibility;
                desiredBoundaryVisibility_=be->boundaryVisibility;
                LOGI("Boundary visibility changed by runtime: %d", static_cast<int>(be->boundaryVisibility));
            }
#endif
            event={XR_TYPE_EVENT_DATA_BUFFER};
        }
    }

    void Frame() {
        XrFrameWaitInfo wi{XR_TYPE_FRAME_WAIT_INFO};
        XrFrameState fs{XR_TYPE_FRAME_STATE};
        XrResult r=xrWaitFrame(session_,&wi,&fs);
        if (XR_FAILED(r)) { Error("xrWaitFrame",r); return; }
        XrFrameBeginInfo bi{XR_TYPE_FRAME_BEGIN_INFO};
        r=xrBeginFrame(session_,&bi);
        if (XR_FAILED(r)) { Error("xrBeginFrame",r); return; }

        std::array<XrView,kEyes> views{};
        std::array<XrCompositionLayerProjectionView,kEyes> pv{};
        bool rendered=false;
        if (fs.shouldRender==XR_TRUE) {
            for (auto& v:views) v={XR_TYPE_VIEW};
            XrViewLocateInfo li{XR_TYPE_VIEW_LOCATE_INFO};
            li.viewConfigurationType=XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
            li.displayTime=fs.predictedDisplayTime; li.space=space_;
            XrViewState vs{XR_TYPE_VIEW_STATE}; uint32_t count=0;
            r=xrLocateViews(session_,&li,&vs,kEyes,&count,views.data());
            if (XR_SUCCEEDED(r) && count==kEyes) {
                XrPosef headPose=views[0].pose;
                headPose.position.x=(views[0].pose.position.x+views[1].pose.position.x)*0.5f;
                headPose.position.y=(views[0].pose.position.y+views[1].pose.position.y)*0.5f;
                headPose.position.z=(views[0].pose.position.z+views[1].pose.position.z)*0.5f;
                UpdateHands(fs.predictedDisplayTime,headPose);
                rendered=RenderEyes(views,pv,fs.predictedDisplayTime);
            }
        }

        std::array<const XrCompositionLayerBaseHeader*,2> layers{};
        uint32_t layerCount=0;
        XrCompositionLayerPassthroughFB pass{XR_TYPE_COMPOSITION_LAYER_PASSTHROUGH_FB};
        if (rendered && passLayer_!=XR_NULL_HANDLE) {
            pass.flags=XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT;
            pass.space=XR_NULL_HANDLE; pass.layerHandle=passLayer_;
            layers[layerCount++]=reinterpret_cast<const XrCompositionLayerBaseHeader*>(&pass);
        }
        XrCompositionLayerProjection projection{XR_TYPE_COMPOSITION_LAYER_PROJECTION};
        if (rendered) {
            projection.layerFlags=XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT;
            projection.space=space_; projection.viewCount=kEyes; projection.views=pv.data();
            layers[layerCount++]=reinterpret_cast<const XrCompositionLayerBaseHeader*>(&projection);
        }
        XrFrameEndInfo ei{XR_TYPE_FRAME_END_INFO};
        ei.displayTime=fs.predictedDisplayTime;
        ei.environmentBlendMode=XR_ENVIRONMENT_BLEND_MODE_OPAQUE;
        ei.layerCount=layerCount; ei.layers=layerCount?layers.data():nullptr;
        r=xrEndFrame(session_,&ei);
        if (XR_FAILED(r)) Error("xrEndFrame",r);
    }

    void Shutdown() {
        sessionFocused_=false;
        passthroughActive_=false;
        ResetBoundaryState();
        if (display_!=EGL_NO_DISPLAY) eglMakeCurrent(display_,surface_,surface_,context_);
        model_.Destroy();
        for (auto& t:trackers_) if (t!=XR_NULL_HANDLE && destroyHand_) {
            destroyHand_(t); t=XR_NULL_HANDLE;
        }
        if (passLayer_!=XR_NULL_HANDLE && destroyPassLayer_) {
            if (pausePassLayer_) pausePassLayer_(passLayer_);
            destroyPassLayer_(passLayer_); passLayer_=XR_NULL_HANDLE;
        }
        if (passthrough_!=XR_NULL_HANDLE && destroyPass_) {
            destroyPass_(passthrough_); passthrough_=XR_NULL_HANDLE;
        }
        for (auto& s:swaps_) {
            if (!s.fbos.empty()) glDeleteFramebuffers((GLsizei)s.fbos.size(),s.fbos.data());
            if (!s.depth.empty()) glDeleteRenderbuffers((GLsizei)s.depth.size(),s.depth.data());
            if (s.handle!=XR_NULL_HANDLE) xrDestroySwapchain(s.handle);
        }
        if (cubeVbo_) glDeleteBuffers(1,&cubeVbo_);
        if (handVbo_) glDeleteBuffers(1,&handVbo_);
        if (uiQuadVbo_) glDeleteBuffers(1,&uiQuadVbo_);
        if (uiTextVbo_) glDeleteBuffers(1,&uiTextVbo_);
        if (program_) glDeleteProgram(program_);
        if (space_!=XR_NULL_HANDLE) xrDestroySpace(space_);
        if (session_!=XR_NULL_HANDLE) {
            if (running_) xrEndSession(session_);
            xrDestroySession(session_);
        }
        if (instance_!=XR_NULL_HANDLE) xrDestroyInstance(instance_);
        if (display_!=EGL_NO_DISPLAY) {
            eglMakeCurrent(display_,EGL_NO_SURFACE,EGL_NO_SURFACE,EGL_NO_CONTEXT);
            if (context_!=EGL_NO_CONTEXT) eglDestroyContext(display_,context_);
            if (surface_!=EGL_NO_SURFACE) eglDestroySurface(display_,surface_);
            eglTerminate(display_);
        }
        display_=EGL_NO_DISPLAY; context_=EGL_NO_CONTEXT; surface_=EGL_NO_SURFACE;
        instance_=XR_NULL_HANDLE; session_=XR_NULL_HANDLE; space_=XR_NULL_HANDLE;
    }

private:
    void ResetBoundaryState() {
#ifdef XR_META_boundary_visibility
        desiredBoundaryVisibility_=XR_BOUNDARY_VISIBILITY_NOT_SUPPRESSED_META;
        currentBoundaryVisibility_=XR_BOUNDARY_VISIBILITY_NOT_SUPPRESSED_META;
#endif
    }

    void UpdateBoundaryContext() {
#ifdef XR_META_boundary_visibility
        if (!hasBoundaryVisibility_ || requestBoundaryVisibility_==nullptr ||
            session_==XR_NULL_HANDLE || !running_ || !sessionFocused_) {
            return;
        }
        const XrBoundaryVisibilityMETA target=
            (passthroughActive_ && !settingsOpen_)
                ? XR_BOUNDARY_VISIBILITY_SUPPRESSED_META
                : XR_BOUNDARY_VISIBILITY_NOT_SUPPRESSED_META;

        if (target==desiredBoundaryVisibility_) return;

        const XrResult r=requestBoundaryVisibility_(session_,target);
#if defined(XR_BOUNDARY_VISIBILITY_SUPPRESSION_NOT_ALLOWED_META)
        if (r==XR_BOUNDARY_VISIBILITY_SUPPRESSION_NOT_ALLOWED_META) {
            desiredBoundaryVisibility_=XR_BOUNDARY_VISIBILITY_NOT_SUPPRESSED_META;
            LOGI("Boundary suppression not allowed in current runtime state");
            return;
        }
#endif
        if (XR_FAILED(r)) {
            Error("xrRequestBoundaryVisibilityMETA",r);
            return;
        }
        desiredBoundaryVisibility_=target;
        LOGI("Boundary visibility requested: %d",static_cast<int>(target));
#endif
    }

    bool InitEgl() {
        display_=eglGetDisplay(EGL_DEFAULT_DISPLAY);
        if (display_==EGL_NO_DISPLAY) { LOGE("eglGetDisplay: 0x%x",eglGetError()); return false; }
        EGLint major=0,minor=0;
        if (!eglInitialize(display_,&major,&minor) || !eglBindAPI(EGL_OPENGL_ES_API)) {
            LOGE("EGL initialization failed: 0x%x",eglGetError()); return false;
        }
        const EGLint attrs[]={EGL_SURFACE_TYPE,EGL_PBUFFER_BIT,
            EGL_RENDERABLE_TYPE,EGL_OPENGL_ES3_BIT_KHR,EGL_RED_SIZE,8,
            EGL_GREEN_SIZE,8,EGL_BLUE_SIZE,8,EGL_ALPHA_SIZE,8,EGL_DEPTH_SIZE,16,EGL_NONE};
        EGLint count=0;
        if (!eglChooseConfig(display_,attrs,&config_,1,&count) || count==0) {
            LOGE("No EGL ES3 config: 0x%x",eglGetError()); return false;
        }
        const EGLint pbuffer[]={EGL_WIDTH,16,EGL_HEIGHT,16,EGL_NONE};
        const EGLint ctx[]={EGL_CONTEXT_CLIENT_VERSION,3,EGL_NONE};
        surface_=eglCreatePbufferSurface(display_,config_,pbuffer);
        context_=eglCreateContext(display_,config_,EGL_NO_CONTEXT,ctx);
        if (surface_==EGL_NO_SURFACE || context_==EGL_NO_CONTEXT ||
            !eglMakeCurrent(display_,surface_,surface_,context_)) {
            LOGE("EGL context creation failed: 0x%x",eglGetError()); return false;
        }
        return true;
    }

    bool InitInstance() {
        PFN_xrInitializeLoaderKHR initLoader=nullptr;
        XrResult r=xrGetInstanceProcAddr(XR_NULL_HANDLE,"xrInitializeLoaderKHR",
            reinterpret_cast<PFN_xrVoidFunction*>(&initLoader));
        if (XR_FAILED(r) || !initLoader) { LOGE("OpenXR Android loader init entry point missing"); return false; }
        XrLoaderInitInfoAndroidKHR loader{XR_TYPE_LOADER_INIT_INFO_ANDROID_KHR};
        loader.applicationVM=app_->activity->vm;
        loader.applicationContext=app_->activity->clazz;
        r=initLoader(reinterpret_cast<const XrLoaderInitInfoBaseHeaderKHR*>(&loader));
        if (XR_FAILED(r)) { Error("xrInitializeLoaderKHR",r); return false; }

        uint32_t n=0;
        r=xrEnumerateInstanceExtensionProperties(nullptr,0,&n,nullptr);
        if (XR_FAILED(r) || n==0) { Error("xrEnumerateInstanceExtensionProperties",r); return false; }
        std::vector<XrExtensionProperties> exts(n);
        for (auto& e:exts) e={XR_TYPE_EXTENSION_PROPERTIES};
        r=xrEnumerateInstanceExtensionProperties(nullptr,n,&n,exts.data());
        if (XR_FAILED(r)) { Error("xrEnumerateInstanceExtensionProperties",r); return false; }

        if (!HasExt(exts,XR_KHR_ANDROID_CREATE_INSTANCE_EXTENSION_NAME) ||
            !HasExt(exts,XR_KHR_OPENGL_ES_ENABLE_EXTENSION_NAME)) {
            LOGE("OpenXR runtime lacks Android create-instance or GLES extension"); return false;
        }
        std::vector<const char*> enabled{
            XR_KHR_ANDROID_CREATE_INSTANCE_EXTENSION_NAME,
            XR_KHR_OPENGL_ES_ENABLE_EXTENSION_NAME
        };
        hasPassthrough_=HasExt(exts,XR_FB_PASSTHROUGH_EXTENSION_NAME);
        hasHands_=HasExt(exts,XR_EXT_HAND_TRACKING_EXTENSION_NAME);
        hasHandAim_=hasHands_ && HasExt(exts,XR_FB_HAND_TRACKING_AIM_EXTENSION_NAME);
        if (hasPassthrough_) enabled.push_back(XR_FB_PASSTHROUGH_EXTENSION_NAME);
        if (hasHands_) enabled.push_back(XR_EXT_HAND_TRACKING_EXTENSION_NAME);
        if (hasHandAim_) enabled.push_back(XR_FB_HAND_TRACKING_AIM_EXTENSION_NAME);

#ifdef XR_META_boundary_visibility
#ifdef XR_META_BOUNDARY_VISIBILITY_EXTENSION_NAME
        constexpr const char* kBoundaryVisibilityExt = XR_META_BOUNDARY_VISIBILITY_EXTENSION_NAME;
#else
        constexpr const char* kBoundaryVisibilityExt = "XR_META_boundary_visibility";
#endif
        hasBoundaryVisibility_=HasExt(exts,kBoundaryVisibilityExt);
        if (hasBoundaryVisibility_) enabled.push_back(kBoundaryVisibilityExt);
#endif

        XrInstanceCreateInfoAndroidKHR androidInfo{XR_TYPE_INSTANCE_CREATE_INFO_ANDROID_KHR};
        androidInfo.applicationVM=app_->activity->vm;
        androidInfo.applicationActivity=app_->activity->clazz;
        XrInstanceCreateInfo ci{XR_TYPE_INSTANCE_CREATE_INFO};
        ci.next=&androidInfo;
        ci.enabledExtensionCount=(uint32_t)enabled.size();
        ci.enabledExtensionNames=enabled.data();
        std::strncpy(ci.applicationInfo.applicationName,"NonUnity3dMREnv",XR_MAX_APPLICATION_NAME_SIZE-1);
        ci.applicationInfo.applicationVersion=1;
        std::strncpy(ci.applicationInfo.engineName,"Native OpenXR",XR_MAX_ENGINE_NAME_SIZE-1);
        ci.applicationInfo.engineVersion=1;
        ci.applicationInfo.apiVersion=XR_CURRENT_API_VERSION;
        r=xrCreateInstance(&ci,&instance_);
        if (XR_FAILED(r)) { Error("xrCreateInstance",r); return false; }

#ifdef XR_META_boundary_visibility
        if (hasBoundaryVisibility_) {
            Load("xrRequestBoundaryVisibilityMETA",&requestBoundaryVisibility_);
            if (!requestBoundaryVisibility_) {
                LOGE("xrRequestBoundaryVisibilityMETA entry point missing");
                hasBoundaryVisibility_=false;
            }
        }
#endif

        XrSystemGetInfo si{XR_TYPE_SYSTEM_GET_INFO};
        si.formFactor=XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY;
        r=xrGetSystem(instance_,&si,&system_);
        if (XR_FAILED(r)) { Error("xrGetSystem",r); return false; }

        PFN_xrGetOpenGLESGraphicsRequirementsKHR getReq=nullptr;
        r=xrGetInstanceProcAddr(instance_,"xrGetOpenGLESGraphicsRequirementsKHR",
            reinterpret_cast<PFN_xrVoidFunction*>(&getReq));
        if (XR_FAILED(r) || !getReq) { Error("xrGetOpenGLESGraphicsRequirementsKHR",r); return false; }
        XrGraphicsRequirementsOpenGLESKHR req{XR_TYPE_GRAPHICS_REQUIREMENTS_OPENGL_ES_KHR};
        r=getReq(instance_,system_,&req);
        if (XR_FAILED(r)) { Error("xrGetOpenGLESGraphicsRequirementsKHR",r); return false; }
        return true;
    }

    bool InitSession() {
        XrGraphicsBindingOpenGLESAndroidKHR binding{XR_TYPE_GRAPHICS_BINDING_OPENGL_ES_ANDROID_KHR};
        binding.display=display_; binding.config=config_; binding.context=context_;
        XrSessionCreateInfo ci{XR_TYPE_SESSION_CREATE_INFO};
        ci.next=&binding; ci.systemId=system_;
        XrResult r=xrCreateSession(instance_,&ci,&session_);
        if (XR_FAILED(r)) { Error("xrCreateSession",r); return false; }

        XrReferenceSpaceCreateInfo spaceInfo{XR_TYPE_REFERENCE_SPACE_CREATE_INFO};
        spaceInfo.poseInReferenceSpace.orientation.w=1.0f;
        spaceInfo.referenceSpaceType=XR_REFERENCE_SPACE_TYPE_STAGE;
        r=xrCreateReferenceSpace(session_,&spaceInfo,&space_);
        if (XR_FAILED(r)) {
            spaceInfo.referenceSpaceType=XR_REFERENCE_SPACE_TYPE_LOCAL;
            r=xrCreateReferenceSpace(session_,&spaceInfo,&space_);
        }
        if (XR_FAILED(r)) { Error("xrCreateReferenceSpace",r); return false; }
        InitPassthrough();
        InitHands();
        return true;
    }

    bool InitSwapchains() {
        uint32_t count=0;
        XrResult r=xrEnumerateViewConfigurationViews(instance_,system_,
            XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO,0,&count,nullptr);
        if (XR_FAILED(r) || count!=kEyes) { Error("xrEnumerateViewConfigurationViews",r); return false; }
        std::array<XrViewConfigurationView,kEyes> configs{};
        for (auto& v:configs) v={XR_TYPE_VIEW_CONFIGURATION_VIEW};
        r=xrEnumerateViewConfigurationViews(instance_,system_,
            XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO,kEyes,&count,configs.data());
        if (XR_FAILED(r)) { Error("xrEnumerateViewConfigurationViews",r); return false; }

        uint32_t formatCount=0;
        r=xrEnumerateSwapchainFormats(session_,0,&formatCount,nullptr);
        if (XR_FAILED(r) || formatCount==0) { Error("xrEnumerateSwapchainFormats",r); return false; }
        std::vector<int64_t> formats(formatCount);
        r=xrEnumerateSwapchainFormats(session_,formatCount,&formatCount,formats.data());
        if (XR_FAILED(r)) { Error("xrEnumerateSwapchainFormats",r); return false; }
        int64_t format=0;
        for (int64_t f:formats) if (f==(int64_t)GL_RGBA8) { format=f; break; }
        if (!format) { LOGE("GL_RGBA8 swapchain format unavailable"); return false; }

        for (uint32_t eye=0;eye<kEyes;++eye) {
            auto& s=swaps_[eye];
            s.width=configs[eye].recommendedImageRectWidth;
            s.height=configs[eye].recommendedImageRectHeight;
            XrSwapchainCreateInfo ci{XR_TYPE_SWAPCHAIN_CREATE_INFO};
            ci.usageFlags=XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT;
            ci.format=format; ci.sampleCount=1; ci.width=s.width; ci.height=s.height;
            ci.faceCount=1; ci.arraySize=1; ci.mipCount=1;
            r=xrCreateSwapchain(session_,&ci,&s.handle);
            if (XR_FAILED(r)) { Error("xrCreateSwapchain",r); return false; }
            uint32_t imageCount=0;
            r=xrEnumerateSwapchainImages(s.handle,0,&imageCount,nullptr);
            if (XR_FAILED(r) || !imageCount) { Error("xrEnumerateSwapchainImages",r); return false; }
            s.images.resize(imageCount);
            for (auto& im:s.images) im={XR_TYPE_SWAPCHAIN_IMAGE_OPENGL_ES_KHR};
            r=xrEnumerateSwapchainImages(s.handle,imageCount,&imageCount,
                reinterpret_cast<XrSwapchainImageBaseHeader*>(s.images.data()));
            if (XR_FAILED(r)) { Error("xrEnumerateSwapchainImages",r); return false; }
            s.fbos.resize(imageCount); s.depth.resize(imageCount);
            glGenFramebuffers((GLsizei)imageCount,s.fbos.data());
            glGenRenderbuffers((GLsizei)imageCount,s.depth.data());
            for (uint32_t i=0;i<imageCount;++i) {
                glBindFramebuffer(GL_FRAMEBUFFER,s.fbos[i]);
                glFramebufferTexture2D(GL_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,
                    GL_TEXTURE_2D,s.images[i].image,0);
                glBindRenderbuffer(GL_RENDERBUFFER,s.depth[i]);
                glRenderbufferStorage(GL_RENDERBUFFER,GL_DEPTH_COMPONENT24,
                    (GLsizei)s.width,(GLsizei)s.height);
                glFramebufferRenderbuffer(GL_FRAMEBUFFER,GL_DEPTH_ATTACHMENT,
                    GL_RENDERBUFFER,s.depth[i]);
                if (glCheckFramebufferStatus(GL_FRAMEBUFFER)!=GL_FRAMEBUFFER_COMPLETE) {
                    LOGE("OpenXR eye framebuffer incomplete"); return false;
                }
            }
        }
        glBindFramebuffer(GL_FRAMEBUFFER,0);
        return true;
    }

    bool InitRenderer() {
        static constexpr char vsSource[]=R"(
            #version 300 es
            layout(location=0) in vec3 aPosition;
            uniform mat4 uMvp;
            void main(){ gl_Position=uMvp*vec4(aPosition,1.0); gl_PointSize=9.0; }
        )";
        static constexpr char fsSource[]=R"(
            #version 300 es
            precision mediump float;
            uniform vec4 uColor;
            out vec4 outColor;
            void main(){ outColor=uColor; }
        )";
        GLuint vs=Shader(GL_VERTEX_SHADER,vsSource), fs=Shader(GL_FRAGMENT_SHADER,fsSource);
        if (!vs || !fs) return false;
        program_=glCreateProgram(); glAttachShader(program_,vs); glAttachShader(program_,fs);
        glLinkProgram(program_); glDeleteShader(vs); glDeleteShader(fs);
        GLint ok=GL_FALSE; glGetProgramiv(program_,GL_LINK_STATUS,&ok);
        if (ok!=GL_TRUE) { LOGE("OpenGL shader link failed"); return false; }
        mvpLoc_=glGetUniformLocation(program_,"uMvp");
        colorLoc_=glGetUniformLocation(program_,"uColor");
        if (mvpLoc_<0 || colorLoc_<0) return false;

        const float cube[]={
            -.18f,-.18f,.18f, .18f,-.18f,.18f, .18f,.18f,.18f, -.18f,-.18f,.18f, .18f,.18f,.18f, -.18f,.18f,.18f,
            .18f,-.18f,-.18f, -.18f,-.18f,-.18f, -.18f,.18f,-.18f, .18f,-.18f,-.18f, -.18f,.18f,-.18f, .18f,.18f,-.18f,
            -.18f,-.18f,-.18f, -.18f,-.18f,.18f, -.18f,.18f,.18f, -.18f,-.18f,-.18f, -.18f,.18f,.18f, -.18f,.18f,-.18f,
            .18f,-.18f,.18f, .18f,-.18f,-.18f, .18f,.18f,-.18f, .18f,-.18f,.18f, .18f,.18f,-.18f, .18f,.18f,.18f,
            -.18f,.18f,.18f, .18f,.18f,.18f, .18f,.18f,-.18f, -.18f,.18f,.18f, .18f,.18f,-.18f, -.18f,.18f,-.18f,
            -.18f,-.18f,-.18f, .18f,-.18f,-.18f, .18f,-.18f,.18f, -.18f,-.18f,-.18f, .18f,-.18f,.18f, -.18f,-.18f,.18f
        };
        const float uiQuad[]={
            -0.5f,-0.5f,0.0f, 0.5f,-0.5f,0.0f, 0.5f,0.5f,0.0f,
            -0.5f,-0.5f,0.0f, 0.5f,0.5f,0.0f, -0.5f,0.5f,0.0f
        };
        glGenBuffers(1,&cubeVbo_); glBindBuffer(GL_ARRAY_BUFFER,cubeVbo_);
        glBufferData(GL_ARRAY_BUFFER,sizeof(cube),cube,GL_STATIC_DRAW);
        glGenBuffers(1,&handVbo_);
        glGenBuffers(1,&uiQuadVbo_); glBindBuffer(GL_ARRAY_BUFFER,uiQuadVbo_);
        glBufferData(GL_ARRAY_BUFFER,sizeof(uiQuad),uiQuad,GL_STATIC_DRAW);
        glGenBuffers(1,&uiTextVbo_); glBindBuffer(GL_ARRAY_BUFFER,0);
        return true;
    }

    void CollectModelFiles(const std::string& directoryPath, int depth,
                           std::vector<std::string>* candidates) {
        if (depth > 10 || !candidates) return;
        DIR* directory = opendir(directoryPath.c_str());
        if (!directory) return;
        while (dirent* entry = readdir(directory)) {
            const std::string name = entry->d_name;
            if (name == "." || name == "..") continue;
            const std::string path = directoryPath + "/" + name;
            struct stat info{};
            if (stat(path.c_str(), &info) != 0) continue;
            if (S_ISDIR(info.st_mode)) {
                CollectModelFiles(path, depth + 1, candidates);
                continue;
            }
            if (!S_ISREG(info.st_mode)) continue;
            std::string lower = name;
            std::transform(lower.begin(), lower.end(), lower.begin(),
                [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            const bool glb = lower.size() > 4 && lower.substr(lower.size() - 4) == ".glb";
            const bool gltf = lower.size() > 5 && lower.substr(lower.size() - 5) == ".gltf";
            if (glb || gltf) candidates->push_back(path);
        }
        closedir(directory);
    }

    void LoadFirstModel() {
        const char* externalPath = app_ && app_->activity ? app_->activity->externalDataPath : nullptr;
        if (!externalPath || !externalPath[0]) {
            LOGI("No app external-data path; starting with the built-in test cube");
            return;
        }
        const std::string modelDirectory = std::string(externalPath) + "/models";
        mkdir(modelDirectory.c_str(), 0775);

        std::vector<std::string> candidates;
        CollectModelFiles(modelDirectory, 0, &candidates);
        const auto lower = [](std::string value) {
            std::transform(value.begin(), value.end(), value.begin(),
                [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            return value;
        };
        const auto priority = [&](const std::string& path) {
            const size_t slash = path.find_last_of('/');
            const std::string filename = lower(slash == std::string::npos ? path : path.substr(slash + 1));
            if (filename == "skin.glb") return 0;
            return filename.size() >= 4 && filename.substr(filename.size() - 4) == ".glb" ? 1 : 2;
        };
        std::sort(candidates.begin(), candidates.end(), [&](const std::string& a, const std::string& b) {
            const int pa = priority(a), pb = priority(b);
            if (pa != pb) return pa < pb;
            return lower(a) < lower(b);
        });

        if (candidates.empty()) {
            LOGI("No .glb/.gltf model found. Choose a model folder from the Quest startup menu (%s)",
                modelDirectory.c_str());
            return;
        }
        for (const auto& path : candidates) {
            if (model_.Load(path)) {
                model_.SetMovementSpeed(0.0f);
                LOGI("Loaded Blender-exported model: %s", path.c_str());
                return;
            }
            LOGE("Could not load model candidate: %s", path.c_str());
        }
    }

    template<class T> void Load(const char* name,T* fn) {
        *fn=nullptr;
        xrGetInstanceProcAddr(instance_,name,reinterpret_cast<PFN_xrVoidFunction*>(fn));
    }
    void InitPassthrough() {
        passthroughActive_=false;
        if (!hasPassthrough_) { LOGE("Runtime has no XR_FB_passthrough extension"); return; }
        Load("xrCreatePassthroughFB",&createPass_);
        Load("xrDestroyPassthroughFB",&destroyPass_);
        Load("xrCreatePassthroughLayerFB",&createPassLayer_);
        Load("xrDestroyPassthroughLayerFB",&destroyPassLayer_);
        Load("xrPassthroughLayerResumeFB",&resumePassLayer_);
        Load("xrPassthroughLayerPauseFB",&pausePassLayer_);
        if (!createPass_ || !destroyPass_ || !createPassLayer_ || !destroyPassLayer_) return;
        XrPassthroughCreateInfoFB pi{XR_TYPE_PASSTHROUGH_CREATE_INFO_FB};
        pi.flags=XR_PASSTHROUGH_IS_RUNNING_AT_CREATION_BIT_FB;
        XrResult r=createPass_(session_,&pi,&passthrough_);
        if (XR_FAILED(r)) { Error("xrCreatePassthroughFB",r); return; }
        XrPassthroughLayerCreateInfoFB li{XR_TYPE_PASSTHROUGH_LAYER_CREATE_INFO_FB};
        li.flags=XR_PASSTHROUGH_IS_RUNNING_AT_CREATION_BIT_FB;
        li.passthrough=passthrough_;
        li.purpose=XR_PASSTHROUGH_LAYER_PURPOSE_RECONSTRUCTION_FB;
        r=createPassLayer_(session_,&li,&passLayer_);
        if (XR_FAILED(r)) { Error("xrCreatePassthroughLayerFB",r); passLayer_=XR_NULL_HANDLE; return; }
        if (resumePassLayer_) {
            r=resumePassLayer_(passLayer_);
            if (XR_FAILED(r)) Error("xrPassthroughLayerResumeFB",r);
        }
        passthroughActive_=(passLayer_!=XR_NULL_HANDLE);
        LOGI("Quest passthrough initialized");
    }
    void InitHands() {
        if (!hasHands_) return;
        Load("xrCreateHandTrackerEXT",&createHand_);
        Load("xrDestroyHandTrackerEXT",&destroyHand_);
        Load("xrLocateHandJointsEXT",&locateHand_);
        if (!createHand_ || !destroyHand_ || !locateHand_) return;
        const std::array<XrHandEXT,2> sides{XR_HAND_LEFT_EXT,XR_HAND_RIGHT_EXT};
        for (size_t i=0;i<2;++i) {
            XrHandTrackerCreateInfoEXT ci{XR_TYPE_HAND_TRACKER_CREATE_INFO_EXT};
            ci.hand=sides[i]; ci.handJointSet=XR_HAND_JOINT_SET_DEFAULT_EXT;
            XrResult r=createHand_(session_,&ci,&trackers_[i]);
            if (XR_FAILED(r)) { trackers_[i]=XR_NULL_HANDLE; Error("xrCreateHandTrackerEXT",r); }
        }
    }
    struct WaveTrackerState {
        float lastX{0.0f};
        int lastDirection{0};
        int reversals{0};
        XrTime lastMotionTime{0};
        XrTime waveUntil{0};
        bool initialized{false};
    };

    static bool JointPositionValid(const XrHandJointLocationEXT& joint) {
        return (joint.locationFlags&XR_SPACE_LOCATION_POSITION_VALID_BIT)!=0;
    }

    static float JointDistance(const XrVector3f& a,const XrVector3f& b) {
        const float x=a.x-b.x,y=a.y-b.y,z=a.z-b.z;
        return std::sqrt(x*x+y*y+z*z);
    }

    static bool FingerExtended(
        const std::array<XrHandJointLocationEXT,XR_HAND_JOINT_COUNT_EXT>& joints,
        XrHandJointEXT proximal,XrHandJointEXT tip) {
        const auto& wrist=joints[XR_HAND_JOINT_WRIST_EXT];
        const auto& base=joints[proximal];
        const auto& end=joints[tip];
        if (!JointPositionValid(wrist)||!JointPositionValid(base)||!JointPositionValid(end)) return false;
        const float baseDistance=JointDistance(wrist.pose.position,base.pose.position);
        const float tipDistance=JointDistance(wrist.pose.position,end.pose.position);
        return tipDistance>baseDistance*1.22f && tipDistance-baseDistance>0.02f;
    }

    std::string ClassifyGesture(
        const std::array<XrHandJointLocationEXT,XR_HAND_JOINT_COUNT_EXT>& joints,
        size_t side,XrTime time,bool pinch) {
        if (pinch) return "pinch";
        WaveTrackerState& wave=waveStates_[side];
        if (time<wave.waveUntil) return "wave";
        const bool index=FingerExtended(joints,XR_HAND_JOINT_INDEX_PROXIMAL_EXT,XR_HAND_JOINT_INDEX_TIP_EXT);
        const bool middle=FingerExtended(joints,XR_HAND_JOINT_MIDDLE_PROXIMAL_EXT,XR_HAND_JOINT_MIDDLE_TIP_EXT);
        const bool ring=FingerExtended(joints,XR_HAND_JOINT_RING_PROXIMAL_EXT,XR_HAND_JOINT_RING_TIP_EXT);
        const bool little=FingerExtended(joints,XR_HAND_JOINT_LITTLE_PROXIMAL_EXT,XR_HAND_JOINT_LITTLE_TIP_EXT);
        const bool thumb=FingerExtended(joints,XR_HAND_JOINT_THUMB_PROXIMAL_EXT,XR_HAND_JOINT_THUMB_TIP_EXT);

        if (thumb&&!index&&!middle&&!ring&&!little) return "thumbs_up";
        if (index&&!middle&&!ring&&!little) return "point";
        const bool openPalm=index&&middle&&ring&&little;
        if (openPalm && JointPositionValid(joints[XR_HAND_JOINT_PALM_EXT])) {
            const float x=joints[XR_HAND_JOINT_PALM_EXT].pose.position.x;
            if (!wave.initialized) {
                wave.lastX=x;
                wave.initialized=true;
            } else {
                const float dx=x-wave.lastX;
                if (std::fabs(dx)>0.0025f) {
                    const int direction=dx>0.0f?1:-1;
                    if (wave.lastDirection!=0 && direction!=wave.lastDirection) {
                        if (wave.lastMotionTime!=0 && time-wave.lastMotionTime<=850000000LL)
                            ++wave.reversals;
                        else
                            wave.reversals=1;
                    }
                    wave.lastDirection=direction;
                    wave.lastMotionTime=time;
                }
                wave.lastX=x;
            }
            if (wave.lastMotionTime==0 || time-wave.lastMotionTime>850000000LL) {
                wave.reversals=0;
                wave.lastDirection=0;
            }
            if (wave.reversals>=2) {
                wave.reversals=0;
                wave.lastDirection=0;
                wave.lastMotionTime=time;
                wave.waveUntil=time+750000000LL;
                return "wave";
            }
            return "open_palm";
        }

        if (time-wave.lastMotionTime>850000000LL) {
            wave.reversals=0;
            wave.lastDirection=0;
        }
        if (!index&&!middle&&!ring&&!little&&!thumb) return "fist";
        return "neutral";
    }

    void UpdateHands(XrTime time,const XrPosef& headPose) {
        points_.clear();
        const XrVector3f panelOffset=RotateVector(headPose.orientation,{0.0f,-0.055f,-0.72f});
        panelPosition_={
            headPose.position.x+panelOffset.x,
            headPose.position.y+panelOffset.y,
            headPose.position.z+panelOffset.z
        };
        panelOrientation_=headPose.orientation;
        panelTransform_=Mul(
            Translate(panelPosition_.x,panelPosition_.y,panelPosition_.z),
            QuatMatrix(panelOrientation_));
        std::ostringstream state;
        state << std::fixed << std::setprecision(3) << "{\"hands\":[";
        bool firstHand=true;
        std::string leftGesture="neutral",rightGesture="neutral";
        bool leftMenuPressed=false,rightMenuPressed=false;
        bool leftPalmPinchFallback=false;
        bool rightPinch=false,rightPointerValid=false;
        XrVector3f rightIndexTip{};
        if (locateHand_) {
            const std::array<const char*,2> names{"left","right"};
            for (size_t side=0;side<trackers_.size();++side) {
                XrHandTrackerEXT tracker=trackers_[side];
                if (tracker==XR_NULL_HANDLE) continue;
                std::array<XrHandJointLocationEXT,XR_HAND_JOINT_COUNT_EXT> joints{};
                XrHandJointsLocateInfoEXT li{XR_TYPE_HAND_JOINTS_LOCATE_INFO_EXT};
                li.baseSpace=space_; li.time=time;
                XrHandTrackingAimStateFB aimState{XR_TYPE_HAND_TRACKING_AIM_STATE_FB};
                XrHandJointLocationsEXT locations{XR_TYPE_HAND_JOINT_LOCATIONS_EXT};
                locations.next=hasHandAim_?&aimState:nullptr;
                locations.jointCount=XR_HAND_JOINT_COUNT_EXT;
                locations.jointLocations=joints.data();
                XrResult r=locateHand_(tracker,&li,&locations);
                if (XR_FAILED(r) || locations.isActive!=XR_TRUE) continue;
                if (hasHandAim_) {
                    const bool menuPressed =
                        (aimState.status&XR_HAND_TRACKING_AIM_MENU_PRESSED_BIT_FB)!=0;
                    if (side==0) leftMenuPressed=menuPressed;
                    else rightMenuPressed=menuPressed;
                }
                for (const auto& joint:joints) {
                    if (joint.locationFlags&XR_SPACE_LOCATION_POSITION_VALID_BIT)
                        points_.insert(points_.end(),{joint.pose.position.x,joint.pose.position.y,joint.pose.position.z});
                }
                const auto& thumb=joints[XR_HAND_JOINT_THUMB_TIP_EXT];
                const auto& index=joints[XR_HAND_JOINT_INDEX_TIP_EXT];
                const bool valid=(thumb.locationFlags&XR_SPACE_LOCATION_POSITION_VALID_BIT) &&
                    (index.locationFlags&XR_SPACE_LOCATION_POSITION_VALID_BIT);
                const float dx=thumb.pose.position.x-index.pose.position.x;
                const float dy=thumb.pose.position.y-index.pose.position.y;
                const float dz=thumb.pose.position.z-index.pose.position.z;
                const bool pinch=valid && (dx*dx+dy*dy+dz*dz)<0.0016f;
                if (side==0) {
                    // Fallback for runtimes that track hand joints but do not
                    // expose XR_HAND_TRACKING_AIM_MENU_PRESSED_BIT_FB reliably.
                    // Requiring the other fingers to stay extended keeps this
                    // specific to the left-hand palm-pinch menu gesture.
                    const bool middle=FingerExtended(joints,XR_HAND_JOINT_MIDDLE_PROXIMAL_EXT,XR_HAND_JOINT_MIDDLE_TIP_EXT);
                    const bool ring=FingerExtended(joints,XR_HAND_JOINT_RING_PROXIMAL_EXT,XR_HAND_JOINT_RING_TIP_EXT);
                    const bool little=FingerExtended(joints,XR_HAND_JOINT_LITTLE_PROXIMAL_EXT,XR_HAND_JOINT_LITTLE_TIP_EXT);
                    leftPalmPinchFallback=pinch && middle && ring && little;
                }
                if (side==1) {
                    rightPinch=pinch;
                    rightPointerValid=(index.locationFlags&XR_SPACE_LOCATION_POSITION_VALID_BIT)!=0;
                    if (rightPointerValid) rightIndexTip=index.pose.position;
                }
                const std::string gesture=ClassifyGesture(joints,side,time,pinch);
                if (side==0) leftGesture=gesture; else rightGesture=gesture;
                if(!firstHand)state<<",";
                firstHand=false;
                state<<"{\"side\":\"" << names[side] << "\",\"pinch\":"
                     << (pinch?"true":"false") << ",\"gesture\":\"" << gesture << "\",\"joints\":[";
                for(size_t j=0;j<joints.size();++j){
                    if(j)state<<",";
                    if(joints[j].locationFlags&XR_SPACE_LOCATION_POSITION_VALID_BIT){
                        const auto& p=joints[j].pose.position;
                        state<<"["<<p.x<<","<<p.y<<","<<p.z<<"]";
                    } else state<<"null";
                }
                state<<"]}";
            }
        }
        UpdateMenuInteraction(leftMenuPressed || leftPalmPinchFallback,
                              rightMenuPressed,rightPinch,
                              rightPointerValid,rightIndexTip,time);
        const std::string activeGesture=rightGesture!="neutral"?rightGesture:leftGesture;
        model_.SetGesture(activeGesture);
        state<<"],\"active_gesture\":\"" << activeGesture << "\"}";
        {
            std::lock_guard<std::mutex> lock(gHandStateMutex);
            gHandStateJson=state.str();
        }
    }
    void LoadSettings() {
        if (!app_ || !app_->activity || !app_->activity->internalDataPath) return;
        const std::string path=std::string(app_->activity->internalDataPath)+"/mrenv_settings.ini";
        std::ifstream input(path);
        std::string key;
        int value=1;
        while (input>>key>>value) {
            if (key=="show_hand_points") showHandPoints_=value!=0;
        }
    }

    void SaveSettings() const {
        if (!app_ || !app_->activity || !app_->activity->internalDataPath) return;
        const std::string path=std::string(app_->activity->internalDataPath)+"/mrenv_settings.ini";
        std::ofstream output(path,std::ios::trunc);
        if (!output) {
            LOGE("Could not save settings to %s",path.c_str());
            return;
        }
        output<<"show_hand_points "<<(showHandPoints_?1:0)<<"\n";
    }

    void DispatchMenuAction(int action) {
        if (!app_ || !app_->activity || !app_->activity->vm || !app_->activity->clazz) return;
        JavaVM* vm=app_->activity->vm;
        JNIEnv* env=nullptr;
        bool attached=false;
        const jint status=vm->GetEnv(reinterpret_cast<void**>(&env),JNI_VERSION_1_6);
        if (status==JNI_EDETACHED) {
            if (vm->AttachCurrentThread(&env,nullptr)!=JNI_OK) {
                LOGE("Could not attach OpenXR thread to Java VM");
                return;
            }
            attached=true;
        } else if (status!=JNI_OK) {
            LOGE("Could not get JNI environment");
            return;
        }

        jobject activity=app_->activity->clazz;
        jclass activityClass=env->GetObjectClass(activity);
        jmethodID callback=activityClass
            ? env->GetMethodID(activityClass,"onNativeMenuAction","(I)V")
            : nullptr;
        if (callback) env->CallVoidMethod(activity,callback,static_cast<jint>(action));
        if (env->ExceptionCheck()) {
            LOGE("Exception while dispatching native settings action");
            env->ExceptionDescribe();
            env->ExceptionClear();
        }
        if (activityClass) env->DeleteLocalRef(activityClass);
        if (attached) vm->DetachCurrentThread();
    }

    void UpdateMenuInteraction(bool leftMenuPressed,bool rightMenuPressed,
                               bool rightPinch,bool rightPointerValid,
                               const XrVector3f& rightIndexTip,XrTime time) {
        const bool previousSettingsOpen=settingsOpen_;

        // Hand-tracking aim flags can flicker for a few frames. Require a stable
        // press and a stable release before the gesture can toggle the menu again.
        constexpr XrTime kMenuPressDebounce=120000000LL;
        constexpr XrTime kMenuReleaseDebounce=220000000LL;
        constexpr XrTime kMenuToggleCooldown=550000000LL;
        if (leftMenuPressed) {
            leftMenuReleaseSince_=0;
            if (!leftMenuCandidateActive_) {
                leftMenuCandidateActive_=true;
                leftMenuCandidateSince_=time;
            }
            const bool stablePress=time>=leftMenuCandidateSince_ &&
                time-leftMenuCandidateSince_>=kMenuPressDebounce;
            const bool cooldownElapsed=lastMenuToggleTime_==0 ||
                (time>=lastMenuToggleTime_ &&
                 time-lastMenuToggleTime_>=kMenuToggleCooldown);
            if (leftMenuArmed_ && stablePress && cooldownElapsed) {
                settingsOpen_=!settingsOpen_;
                leftMenuArmed_=false;
                lastMenuToggleTime_=time;
                pointerVisible_=false;
                LOGI("Settings menu toggled: %s",settingsOpen_?"open":"closed");
            }
        } else {
            leftMenuCandidateActive_=false;
            leftMenuCandidateSince_=0;
            if (leftMenuReleaseSince_==0) leftMenuReleaseSince_=time;
            if (time>=leftMenuReleaseSince_ &&
                time-leftMenuReleaseSince_>=kMenuReleaseDebounce) {
                leftMenuArmed_=true;
            }
        }

        pointerVisible_=false;
        // The right-hand palm-pinch belongs to Horizon OS system navigation.
        // Never allow it to trigger an in-app pointer action at the same time.
        if (settingsOpen_ && !rightMenuPressed && rightPointerValid) {
            const XrVector3f delta{
                rightIndexTip.x-panelPosition_.x,
                rightIndexTip.y-panelPosition_.y,
                rightIndexTip.z-panelPosition_.z
            };
            const XrQuaternionf inverse{
                -panelOrientation_.x,-panelOrientation_.y,
                -panelOrientation_.z,panelOrientation_.w
            };
            pointerLocal_=RotateVector(inverse,delta);
            pointerVisible_=pointerLocal_.z>0.015f && pointerLocal_.z<0.40f &&
                std::fabs(pointerLocal_.x)<0.36f &&
                pointerLocal_.y>-0.43f && pointerLocal_.y<0.39f;
        }
        int selectedAction=-1;
        if (pointerVisible_ && pointerLocal_.x>=-0.33f && pointerLocal_.x<=0.33f) {
            if (pointerLocal_.y>=0.145f && pointerLocal_.y<=0.235f) selectedAction=0;
            else if (pointerLocal_.y>=0.035f && pointerLocal_.y<=0.125f) selectedAction=1;
            else if (pointerLocal_.y>=-0.075f && pointerLocal_.y<=0.015f) selectedAction=2;
            else if (pointerLocal_.y>=-0.185f && pointerLocal_.y<=-0.095f) selectedAction=3;
            else if (pointerLocal_.y>=-0.295f && pointerLocal_.y<=-0.205f) selectedAction=4;
            else if (pointerLocal_.y>=-0.405f && pointerLocal_.y<=-0.315f) selectedAction=5;
        }
        if (settingsOpen_ && !rightMenuPressed && rightPinch &&
            !previousRightPinch_ && selectedAction>=0 &&
            (lastMenuActionTime_==0 ||
             (time>=lastMenuActionTime_ && time-lastMenuActionTime_>=350000000LL))) {
            lastMenuActionTime_=time;
            LOGI("Settings menu action selected: %d",selectedAction);
            if (selectedAction==0) {
                showHandPoints_=!showHandPoints_;
                SaveSettings();
            } else {
                settingsOpen_=false;
                DispatchMenuAction(selectedAction);
            }
        }
        // Keep the pinch edge detector synchronized while the OS menu gesture
        // is active, preventing a synthetic click when that gesture is released.
        previousRightPinch_=rightPinch;
        if (settingsOpen_!=previousSettingsOpen) {
            UpdateBoundaryContext();
        }
    }

    static std::array<uint8_t,7> GlyphRows(char character) {
        switch (character) {
            case 'A': return {14,17,17,31,17,17,17};
            case 'B': return {30,17,17,30,17,17,30};
            case 'C': return {14,17,16,16,16,17,14};
            case 'D': return {30,17,17,17,17,17,30};
            case 'E': return {31,16,16,30,16,16,31};
            case 'F': return {31,16,16,30,16,16,16};
            case 'G': return {14,17,16,23,17,17,15};
            case 'H': return {17,17,17,31,17,17,17};
            case 'I': return {14,4,4,4,4,4,14};
            case 'K': return {17,18,20,24,20,18,17};
            case 'L': return {16,16,16,16,16,16,31};
            case 'M': return {17,27,21,21,17,17,17};
            case 'N': return {17,25,21,19,17,17,17};
            case 'O': return {14,17,17,17,17,17,14};
            case 'P': return {30,17,17,30,16,16,16};
            case 'S': return {15,16,16,14,1,1,30};
            case 'T': return {31,4,4,4,4,4,4};
            case 'U': return {17,17,17,17,17,17,14};
            case 'R': return {30,17,17,30,20,18,17};
            case '=': return {0,0,31,0,31,0,0};
            default: return {0,0,0,0,0,0,0};
        }
    }

    void DrawPanelRect(const Mat4& vp,float x,float y,float width,float height,
                       float z,const std::array<float,4>& color) {
        const Mat4 model=Mul(panelTransform_,Mul(Translate(x,y,z),Scaling(width,height,1.0f)));
        const Mat4 mvp=Mul(vp,model);
        glBindBuffer(GL_ARRAY_BUFFER,uiQuadVbo_);
        glEnableVertexAttribArray(0);
        glVertexAttribPointer(0,3,GL_FLOAT,GL_FALSE,0,nullptr);
        glUniformMatrix4fv(mvpLoc_,1,GL_FALSE,mvp.v.data());
        glUniform4f(colorLoc_,color[0],color[1],color[2],color[3]);
        glDrawArrays(GL_TRIANGLES,0,6);
    }

    void DrawPanelText(const Mat4& vp,const std::string& value,float x,float y,
                       float cellSize,const std::array<float,4>& color) {
        std::vector<float> vertices;
        float cursor=x;
        for (const char raw:value) {
            const char character=static_cast<char>(std::toupper(static_cast<unsigned char>(raw)));
            const auto glyph=GlyphRows(character);
            for (size_t row=0;row<7;++row) for (size_t column=0;column<5;++column) {
                if ((glyph[row]&(1u<<(4u-column)))==0) continue;
                vertices.insert(vertices.end(),{
                    cursor+static_cast<float>(column)*cellSize,
                    y+static_cast<float>(6u-row)*cellSize,0.014f
                });
            }
            cursor+=6.0f*cellSize;
        }
        if (vertices.empty()) return;
        const Mat4 mvp=Mul(vp,panelTransform_);
        glBindBuffer(GL_ARRAY_BUFFER,uiTextVbo_);
        glBufferData(GL_ARRAY_BUFFER,static_cast<GLsizeiptr>(vertices.size()*sizeof(float)),
                     vertices.data(),GL_DYNAMIC_DRAW);
        glEnableVertexAttribArray(0);
        glVertexAttribPointer(0,3,GL_FLOAT,GL_FALSE,0,nullptr);
        glUniformMatrix4fv(mvpLoc_,1,GL_FALSE,mvp.v.data());
        glUniform4f(colorLoc_,color[0],color[1],color[2],color[3]);
        glDrawArrays(GL_POINTS,0,static_cast<GLsizei>(vertices.size()/3));
    }

    void DrawSettingsMenu(const Mat4& vp) {
        if (!settingsOpen_) return;
        const std::array<float,4> background{0.018f,0.030f,0.050f,0.94f};
        const std::array<float,4> header{0.035f,0.20f,0.29f,0.98f};
        const std::array<float,4> row{0.075f,0.095f,0.12f,0.98f};
        const std::array<float,4> hover{0.12f,0.18f,0.22f,0.98f};
        const std::array<float,4> enabled{0.08f,0.48f,0.25f,1.0f};
        const std::array<float,4> disabled{0.32f,0.34f,0.37f,1.0f};
        const std::array<float,4> text{0.92f,0.96f,1.0f,1.0f};
        const bool overHand=pointerVisible_ && pointerLocal_.x>=-0.33f &&
            pointerLocal_.x<=0.33f && pointerLocal_.y>=0.145f && pointerLocal_.y<=0.235f;
        const bool overModel=pointerVisible_ && pointerLocal_.x>=-0.33f &&
            pointerLocal_.x<=0.33f && pointerLocal_.y>=0.035f && pointerLocal_.y<=0.125f;
        const bool overFolder=pointerVisible_ && pointerLocal_.x>=-0.33f &&
            pointerLocal_.x<=0.33f && pointerLocal_.y>=-0.075f && pointerLocal_.y<=0.015f;
        const bool overServer=pointerVisible_ && pointerLocal_.x>=-0.33f &&
            pointerLocal_.x<=0.33f && pointerLocal_.y>=-0.185f && pointerLocal_.y<=-0.095f;
        const bool overBrowser=pointerVisible_ && pointerLocal_.x>=-0.33f &&
            pointerLocal_.x<=0.33f && pointerLocal_.y>=-0.295f && pointerLocal_.y<=-0.205f;
        const bool overAndroidApps=pointerVisible_ && pointerLocal_.x>=-0.33f &&
            pointerLocal_.x<=0.33f && pointerLocal_.y>=-0.405f && pointerLocal_.y<=-0.315f;
        DrawPanelRect(vp,0.0f,-0.045f,0.72f,1.02f,0.0f,background);
        DrawPanelRect(vp,0.0f,0.335f,0.69f,0.075f,0.004f,header);
        DrawPanelText(vp,"EINSTELLUNGEN",-0.29f,0.315f,0.0046f,text);

        DrawPanelRect(vp,0.0f,0.19f,0.66f,0.09f,0.004f,overHand?hover:row);
        DrawPanelRect(vp,0.245f,0.19f,0.105f,0.060f,0.010f,showHandPoints_?enabled:disabled);
        DrawPanelText(vp,"HANDPUNKTE",-0.29f,0.175f,0.0048f,text);
        DrawPanelText(vp,showHandPoints_?"AN":"AUS",0.216f,0.175f,0.0040f,text);

        DrawPanelRect(vp,0.0f,0.08f,0.66f,0.09f,0.004f,overModel?hover:row);
        DrawPanelText(vp,"KI MODELL",-0.29f,0.065f,0.0048f,text);

        DrawPanelRect(vp,0.0f,-0.03f,0.66f,0.09f,0.004f,overFolder?hover:row);
        DrawPanelText(vp,"ORDNER",-0.29f,-0.045f,0.0048f,text);

        DrawPanelRect(vp,0.0f,-0.14f,0.66f,0.09f,0.004f,overServer?hover:row);
        DrawPanelText(vp,"IP PORT",-0.29f,-0.155f,0.0048f,text);

        DrawPanelRect(vp,0.0f,-0.25f,0.66f,0.09f,0.004f,overBrowser?hover:row);
        DrawPanelText(vp,"BROWSER",-0.29f,-0.265f,0.0048f,text);

        DrawPanelRect(vp,0.0f,-0.36f,0.66f,0.09f,0.004f,overAndroidApps?hover:row);
        DrawPanelText(vp,"ANDROID APPS",-0.29f,-0.375f,0.0045f,text);

        DrawPanelText(vp,"LINKS PALM PINCH = MENUE",-0.245f,-0.49f,0.0032f,
                      {0.62f,0.73f,0.82f,1.0f});
        if (pointerVisible_)
            DrawPanelRect(vp,pointerLocal_.x,pointerLocal_.y,0.014f,0.014f,0.021f,
                          {1.0f,0.94f,0.45f,1.0f});
    }

    void Draw(const Mat4& vp,XrTime time) {
        glUseProgram(program_); glEnable(GL_DEPTH_TEST); glEnable(GL_BLEND);
        glBlendFunc(GL_SRC_ALPHA,GL_ONE_MINUS_SRC_ALPHA);

        if (model_.IsLoaded()) {
            model_.Draw(vp.v.data(),static_cast<double>(time)*1.0e-9);
        } else {
            const float seconds=(float)time*1.0e-9f;
            Mat4 model=Mul(Translate(0.f,1.15f,-1.35f),RotateY(seconds*.45f));
            Mat4 mvp=Mul(vp,model);
            glBindBuffer(GL_ARRAY_BUFFER,cubeVbo_);
            glEnableVertexAttribArray(0);
            glVertexAttribPointer(0,3,GL_FLOAT,GL_FALSE,0,nullptr);
            glUniformMatrix4fv(mvpLoc_,1,GL_FALSE,mvp.v.data());
            glUniform4f(colorLoc_,.08f,.72f,1.f,1.f);
            glDrawArrays(GL_TRIANGLES,0,36);
        }

        glUseProgram(program_);
        glEnable(GL_DEPTH_TEST);
        glEnable(GL_BLEND);
        glBlendFunc(GL_SRC_ALPHA,GL_ONE_MINUS_SRC_ALPHA);
        if (showHandPoints_ && !points_.empty()) {
            glBindBuffer(GL_ARRAY_BUFFER,handVbo_);
            glBufferData(GL_ARRAY_BUFFER,(GLsizeiptr)(points_.size()*sizeof(float)),points_.data(),GL_DYNAMIC_DRAW);
            glEnableVertexAttribArray(0);
            glVertexAttribPointer(0,3,GL_FLOAT,GL_FALSE,0,nullptr);
            glUniformMatrix4fv(mvpLoc_,1,GL_FALSE,vp.v.data());
            glUniform4f(colorLoc_,1.f,.82f,.20f,.95f);
            glDrawArrays(GL_POINTS,0,(GLsizei)(points_.size()/3));
        }
        DrawSettingsMenu(vp);
        glDisableVertexAttribArray(0); glDisable(GL_BLEND); glBindBuffer(GL_ARRAY_BUFFER,0); glUseProgram(0);
    }
    bool RenderEyes(const std::array<XrView,kEyes>& views,
                    std::array<XrCompositionLayerProjectionView,kEyes>& out,
                    XrTime time) {
        std::array<uint32_t,kEyes> indices{};
        std::array<bool,kEyes> acquired{false,false};
        for (uint32_t i=0;i<kEyes;++i) {
            XrSwapchainImageAcquireInfo ai{XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO};
            XrResult r=xrAcquireSwapchainImage(swaps_[i].handle,&ai,&indices[i]);
            if (XR_FAILED(r)) { Error("xrAcquireSwapchainImage",r); break; }
            acquired[i]=true;
            XrSwapchainImageWaitInfo wi{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO};
            wi.timeout=XR_INFINITE_DURATION; r=xrWaitSwapchainImage(swaps_[i].handle,&wi);
            if (XR_FAILED(r)) { Error("xrWaitSwapchainImage",r); break; }
        }
        if (!acquired[0] || !acquired[1]) {
            for (uint32_t i=0;i<kEyes;++i) if (acquired[i]) {
                XrSwapchainImageReleaseInfo ri{XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
                xrReleaseSwapchainImage(swaps_[i].handle,&ri);
            }
            return false;
        }
        for (uint32_t i=0;i<kEyes;++i) {
            auto& s=swaps_[i];
            glBindFramebuffer(GL_FRAMEBUFFER,s.fbos[indices[i]]);
            glViewport(0,0,(GLsizei)s.width,(GLsizei)s.height);
            glClearColor(0,0,0,0); glClear(GL_COLOR_BUFFER_BIT|GL_DEPTH_BUFFER_BIT);
            Mat4 vp=Mul(Projection(views[i].fov),View(views[i].pose));
            Draw(vp,time);
            out[i]={XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW};
            out[i].pose=views[i].pose; out[i].fov=views[i].fov;
            out[i].subImage.swapchain=s.handle;
            out[i].subImage.imageRect.offset={0,0};
            out[i].subImage.imageRect.extent={(int32_t)s.width,(int32_t)s.height};
            XrSwapchainImageReleaseInfo ri{XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
            XrResult r=xrReleaseSwapchainImage(s.handle,&ri);
            if (XR_FAILED(r)) { Error("xrReleaseSwapchainImage",r); glBindFramebuffer(GL_FRAMEBUFFER,0); return false; }
        }
        glBindFramebuffer(GL_FRAMEBUFFER,0); return true;
    }
    void Error(const char* what,XrResult r) const {
        char text[XR_MAX_RESULT_STRING_SIZE]{};
        if (instance_!=XR_NULL_HANDLE) xrResultToString(instance_,r,text);
        LOGE("%s: %s (%d)",what,text,(int)r);
    }

    android_app* app_{};
    mrenv::GltfModel model_;
    EGLDisplay display_{EGL_NO_DISPLAY}; EGLConfig config_{nullptr};
    EGLSurface surface_{EGL_NO_SURFACE}; EGLContext context_{EGL_NO_CONTEXT};
    XrInstance instance_{XR_NULL_HANDLE}; XrSystemId system_{XR_NULL_SYSTEM_ID};
    XrSession session_{XR_NULL_HANDLE}; XrSpace space_{XR_NULL_HANDLE};
    bool running_{false},sessionFocused_{false},passthroughActive_{false},hasPassthrough_{false},hasHands_{false},hasHandAim_{false};
#ifdef XR_META_boundary_visibility
    bool hasBoundaryVisibility_{false};
    PFN_xrRequestBoundaryVisibilityMETA requestBoundaryVisibility_{nullptr};
    XrBoundaryVisibilityMETA desiredBoundaryVisibility_{XR_BOUNDARY_VISIBILITY_NOT_SUPPRESSED_META};
    XrBoundaryVisibilityMETA currentBoundaryVisibility_{XR_BOUNDARY_VISIBILITY_NOT_SUPPRESSED_META};
#endif
    std::array<EyeSwapchain,kEyes> swaps_{};
    GLuint program_{0},cubeVbo_{0},handVbo_{0},uiQuadVbo_{0},uiTextVbo_{0};
    GLint mvpLoc_{-1},colorLoc_{-1};
    std::vector<float> points_;
    bool showHandPoints_{true};
    bool settingsOpen_{false};
    bool leftMenuCandidateActive_{false},leftMenuArmed_{true};
    bool previousRightPinch_{false};
    XrTime leftMenuCandidateSince_{0},leftMenuReleaseSince_{0};
    XrTime lastMenuToggleTime_{0},lastMenuActionTime_{0};
    bool pointerVisible_{false};
    XrVector3f panelPosition_{};
    XrQuaternionf panelOrientation_{0,0,0,1};
    XrVector3f pointerLocal_{};
    Mat4 panelTransform_{Identity()};
    XrPassthroughFB passthrough_{XR_NULL_HANDLE};
    XrPassthroughLayerFB passLayer_{XR_NULL_HANDLE};
    PFN_xrCreatePassthroughFB createPass_{nullptr};
    PFN_xrDestroyPassthroughFB destroyPass_{nullptr};
    PFN_xrCreatePassthroughLayerFB createPassLayer_{nullptr};
    PFN_xrDestroyPassthroughLayerFB destroyPassLayer_{nullptr};
    PFN_xrPassthroughLayerResumeFB resumePassLayer_{nullptr};
    PFN_xrPassthroughLayerPauseFB pausePassLayer_{nullptr};
    std::array<XrHandTrackerEXT,2> trackers_{XR_NULL_HANDLE,XR_NULL_HANDLE};
    std::array<WaveTrackerState,2> waveStates_{};
    PFN_xrCreateHandTrackerEXT createHand_{nullptr};
    PFN_xrDestroyHandTrackerEXT destroyHand_{nullptr};
    PFN_xrLocateHandJointsEXT locateHand_{nullptr};
};
} // namespace

extern "C" JNIEXPORT jstring JNICALL
Java_dev_nonunity_mrenv_MainActivity_nativeGetHandSummary(JNIEnv* env, jobject) {
    std::string snapshot;
    {
        std::lock_guard<std::mutex> lock(gHandStateMutex);
        snapshot=gHandStateJson;
    }
    return env->NewStringUTF(snapshot.c_str());
}

void android_main(android_app* app) {
    LOGI("Starting native OpenXR MR environment");
    Runtime runtime(app);
    if (!runtime.Init()) {
        LOGE("Initialization failed. Check headset OS and OpenXR runtime.");
        ANativeActivity_finish(app->activity);
        runtime.Shutdown();
        return;
    }
    while (app->destroyRequested==0) {
        android_poll_source* source=nullptr;
        const int timeout=runtime.Running()?0:100;
        while (ALooper_pollOnce(timeout,nullptr,nullptr,reinterpret_cast<void**>(&source))>=0) {
            if (source) source->process(app,source);
            if (app->destroyRequested!=0 || timeout==0) break;
        }
        runtime.Events();
        if (runtime.Running()) runtime.Frame();
    }
    runtime.Shutdown();
    LOGI("MR runtime stopped");
}
