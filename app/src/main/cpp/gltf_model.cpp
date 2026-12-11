#include "gltf_model.h"

#include <jni.h>
#include <GLES3/gl3.h>
#include <android/log.h>

#define CGLTF_IMPLEMENTATION
#include "cgltf.h"
#define STB_IMAGE_IMPLEMENTATION
#define STBI_FAILURE_USERMSG
#include "stb_image.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <limits>
#include <string>
#include <unordered_map>
#include <vector>

namespace mrenv {
namespace {

constexpr char kTag[] = "NonUnityGltf";
#define MLOGI(...) __android_log_print(ANDROID_LOG_INFO, kTag, __VA_ARGS__)
#define MLOGW(...) __android_log_print(ANDROID_LOG_WARN, kTag, __VA_ARGS__)
#define MLOGE(...) __android_log_print(ANDROID_LOG_ERROR, kTag, __VA_ARGS__)

constexpr float kTargetHumanHeight = 1.75f;
constexpr size_t kMaxVerticesPerPrimitive = 2000000;
constexpr size_t kMaxAnimationJoints = 2048;
constexpr size_t kMaxMorphTargets = 256;

struct Mat4 { std::array<float, 16> v{}; };
struct Vec3 { float x{0}, y{0}, z{0}; };
struct Quat { float x{0}, y{0}, z{0}, w{1}; };
struct Pose { Vec3 translation{}; Quat rotation{}; Vec3 scale{1,1,1}; };

Mat4 Identity() {
    Mat4 m{};
    m.v[0] = m.v[5] = m.v[10] = m.v[15] = 1.0f;
    return m;
}

Mat4 Multiply(const Mat4& a, const Mat4& b) {
    Mat4 out{};
    for (int c=0;c<4;++c) for (int r=0;r<4;++r)
        for (int k=0;k<4;++k) out.v[c*4+r] += a.v[k*4+r]*b.v[c*4+k];
    return out;
}

Mat4 Translation(float x,float y,float z) {
    Mat4 m=Identity();
    m.v[12]=x; m.v[13]=y; m.v[14]=z;
    return m;
}

Mat4 Scaling(float x,float y,float z) {
    Mat4 m{};
    m.v[0]=x; m.v[5]=y; m.v[10]=z; m.v[15]=1.0f;
    return m;
}

Mat4 Rotation(const Quat& q) {
    Mat4 m=Identity();
    const float xx=q.x*q.x, yy=q.y*q.y, zz=q.z*q.z;
    const float xy=q.x*q.y, xz=q.x*q.z, yz=q.y*q.z;
    const float wx=q.w*q.x, wy=q.w*q.y, wz=q.w*q.z;
    m.v[0]=1.0f-2.0f*(yy+zz); m.v[1]=2.0f*(xy+wz); m.v[2]=2.0f*(xz-wy);
    m.v[4]=2.0f*(xy-wz); m.v[5]=1.0f-2.0f*(xx+zz); m.v[6]=2.0f*(yz+wx);
    m.v[8]=2.0f*(xz+wy); m.v[9]=2.0f*(yz-wx); m.v[10]=1.0f-2.0f*(xx+yy);
    return m;
}

Mat4 Compose(const Pose& p) {
    return Multiply(Multiply(Translation(p.translation.x,p.translation.y,p.translation.z),
                             Rotation(p.rotation)),
                    Scaling(p.scale.x,p.scale.y,p.scale.z));
}

bool Invert(const Mat4& input, Mat4* output) {
    float a[4][8]{};
    for (int r=0;r<4;++r) {
        for (int c=0;c<4;++c) a[r][c]=input.v[c*4+r];
        a[r][r+4]=1.0f;
    }
    for (int c=0;c<4;++c) {
        int pivot=c;
        for (int r=c+1;r<4;++r) if (std::fabs(a[r][c])>std::fabs(a[pivot][c])) pivot=r;
        if (std::fabs(a[pivot][c])<1.0e-9f) return false;
        if (pivot!=c) for (int k=0;k<8;++k) std::swap(a[pivot][k],a[c][k]);
        const float divisor=a[c][c];
        for (int k=0;k<8;++k) a[c][k]/=divisor;
        for (int r=0;r<4;++r) if (r!=c) {
            const float factor=a[r][c];
            for (int k=0;k<8;++k) a[r][k]-=factor*a[c][k];
        }
    }
    for (int r=0;r<4;++r) for (int c=0;c<4;++c) output->v[c*4+r]=a[r][c+4];
    return true;
}

Vec3 TransformPoint(const Mat4& m,const Vec3& p) {
    const float x=m.v[0]*p.x+m.v[4]*p.y+m.v[8]*p.z+m.v[12];
    const float y=m.v[1]*p.x+m.v[5]*p.y+m.v[9]*p.z+m.v[13];
    const float z=m.v[2]*p.x+m.v[6]*p.y+m.v[10]*p.z+m.v[14];
    const float w=m.v[3]*p.x+m.v[7]*p.y+m.v[11]*p.z+m.v[15];
    if (std::fabs(w)>1.0e-8f && std::fabs(w-1.0f)>1.0e-6f) return {x/w,y/w,z/w};
    return {x,y,z};
}

Quat Normalize(const Quat& q) {
    const float len=std::sqrt(q.x*q.x+q.y*q.y+q.z*q.z+q.w*q.w);
    if (len<1.0e-8f) return {};
    return {q.x/len,q.y/len,q.z/len,q.w/len};
}

Quat Slerp(const Quat& a0,const Quat& b0,float t) {
    Quat a=Normalize(a0), b=Normalize(b0);
    float dot=a.x*b.x+a.y*b.y+a.z*b.z+a.w*b.w;
    if (dot<0.0f) { dot=-dot; b={-b.x,-b.y,-b.z,-b.w}; }
    if (dot>0.9995f) return Normalize({
        a.x+(b.x-a.x)*t,a.y+(b.y-a.y)*t,
        a.z+(b.z-a.z)*t,a.w+(b.w-a.w)*t
    });
    const float theta=std::acos(std::max(-1.0f,std::min(1.0f,dot)));
    const float sinTheta=std::sin(theta);
    const float w0=std::sin((1.0f-t)*theta)/sinTheta;
    const float w1=std::sin(t*theta)/sinTheta;
    return Normalize({
        a.x*w0+b.x*w1,a.y*w0+b.y*w1,
        a.z*w0+b.z*w1,a.w*w0+b.w*w1
    });
}

std::string Lower(std::string value) {
    std::transform(value.begin(),value.end(),value.begin(),
        [](unsigned char c){ return static_cast<char>(std::tolower(c)); });
    return value;
}

size_t FindNodeIndex(const cgltf_data* data,const cgltf_node* node) {
    if (!data || !node) return static_cast<size_t>(-1);
    for (cgltf_size i=0;i<data->nodes_count;++i) if (&data->nodes[i]==node) return i;
    return static_cast<size_t>(-1);
}

size_t FindSkinIndex(const cgltf_data* data,const cgltf_skin* skin) {
    if (!data || !skin) return static_cast<size_t>(-1);
    for (cgltf_size i=0;i<data->skins_count;++i) if (&data->skins[i]==skin) return i;
    return static_cast<size_t>(-1);
}

bool ReadWholeFile(const std::string& path,std::vector<uint8_t>* bytes) {
    FILE* file=std::fopen(path.c_str(),"rb");
    if (!file) return false;
    if (std::fseek(file,0,SEEK_END)!=0) { std::fclose(file); return false; }
    const long length=std::ftell(file);
    if (length<=0 || length>256L*1024L*1024L) { std::fclose(file); return false; }
    std::rewind(file);
    bytes->resize(static_cast<size_t>(length));
    const size_t read=std::fread(bytes->data(),1,bytes->size(),file);
    std::fclose(file);
    return read==bytes->size();
}

bool DecodeBase64(const char* text,std::vector<uint8_t>* output) {
    static const std::string alphabet="ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    uint32_t accumulator=0;
    int bits=-8;
    for (const unsigned char c:std::string(text)) {
        if (c=='=') break;
        const size_t value=alphabet.find(static_cast<char>(c));
        if (value==std::string::npos) continue;
        accumulator=(accumulator<<6)|static_cast<uint32_t>(value);
        bits+=6;
        if (bits>=0) {
            output->push_back(static_cast<uint8_t>((accumulator>>bits)&0xff));
            bits-=8;
        }
    }
    return !output->empty();
}

const cgltf_accessor* FindAttribute(const cgltf_primitive* primitive,cgltf_attribute_type type) {
    return cgltf_find_accessor(primitive,type,0);
}

bool UnpackFloats(const cgltf_accessor* accessor,std::vector<float>* values) {
    if (!accessor) return false;
    const cgltf_size components=cgltf_num_components(accessor->type);
    if (components==0 || accessor->count>kMaxVerticesPerPrimitive*16) return false;
    values->resize(accessor->count*components);
    const cgltf_size written=cgltf_accessor_unpack_floats(
        accessor,values->data(),static_cast<cgltf_size>(values->size()));
    return written==values->size();
}

struct Vertex {
    float position[3];
    float normal[3];
    float uv[2];
    uint32_t joints[4];
    float weights[4];
};

struct MorphTargetData {
    std::vector<float> positions;
    std::vector<float> normals;
};

struct PrimitiveGpu {
    GLuint vao{0},vbo{0},ebo{0},baseColorTexture{0};
    GLsizei indexCount{0};
    GLenum drawMode{GL_TRIANGLES};
    GLenum alphaMode{GLenum(cgltf_alpha_mode_opaque)};
    bool doubleSided{false};
    bool hasIndices{false};
    float color[4]{1,1,1,1};
    std::vector<Vertex> baseVertices;
    std::vector<Vertex> morphedVertices;
    std::vector<MorphTargetData> morphTargets;
};

struct MeshInstance {
    size_t nodeIndex{0};
    size_t skinIndex{static_cast<size_t>(-1)};
    std::vector<PrimitiveGpu> primitives;
    std::vector<float> lastAppliedMorphWeights;
    GLuint jointTexture{0};
};

struct SkinData {
    std::vector<size_t> joints;
    std::vector<Mat4> inverseBind;
};

struct AnimationChannelData {
    size_t nodeIndex{static_cast<size_t>(-1)};
    cgltf_animation_path_type path{cgltf_animation_path_type_invalid};
    cgltf_interpolation_type interpolation{cgltf_interpolation_type_linear};
    cgltf_size components{0};
    std::vector<float> times;
    std::vector<float> values;
};

struct AnimationClip {
    std::string name;
    float start{0.0f};
    float end{0.0f};
    std::vector<AnimationChannelData> channels;
    std::vector<AnimationChannelData> morphChannels;
};

GLuint CompileShader(GLenum type,const char* source) {
    GLuint shader=glCreateShader(type);
    glShaderSource(shader,1,&source,nullptr);
    glCompileShader(shader);
    GLint ok=GL_FALSE;
    glGetShaderiv(shader,GL_COMPILE_STATUS,&ok);
    if (ok!=GL_TRUE) {
        GLint length=0;
        glGetShaderiv(shader,GL_INFO_LOG_LENGTH,&length);
        std::string log(static_cast<size_t>(std::max(1,length)),'\0');
        glGetShaderInfoLog(shader,length,nullptr,log.data());
        MLOGE("Model shader compile: %s",log.c_str());
        glDeleteShader(shader);
        return 0;
    }
    return shader;
}

} // namespace

struct GltfModel::Impl {
    cgltf_data* data{nullptr};
    std::string sourcePath;
    GLuint program{0};
    GLint mvpLoc{-1},modelLoc{-1},baseColorLoc{-1},hasTextureLoc{-1};
    GLint baseTextureLoc{-1},jointTextureLoc{-1},hasSkinLoc{-1},alphaCutoffLoc{-1};
    GLuint whiteTexture{0};
    std::vector<Pose> restPose;
    std::vector<std::vector<float>> restMorphWeights;
    std::vector<Mat4> restLocalMatrices;
    std::vector<Mat4> worldMatrices;
    std::vector<SkinData> skins;
    std::vector<MeshInstance> meshes;
    std::vector<AnimationClip> clips;
    std::unordered_map<const cgltf_texture*,GLuint> textureCache;
    std::vector<bool> nodeHasAnimation;
    size_t activeClip{static_cast<size_t>(-1)};
    size_t activeMorphClip{static_cast<size_t>(-1)};
    size_t gestureClip{static_cast<size_t>(-1)};
    std::string activeGesture{"neutral"};
    double gestureStartTime{std::numeric_limits<double>::quiet_NaN()};
    float movementSpeed{0.0f};
    float modelScale{1.0f};
    float centerX{0.0f},minY{0.0f},centerZ{0.0f};
    double lastPoseTime{std::numeric_limits<double>::quiet_NaN()};
    bool loaded{false};

    ~Impl() { Destroy(); }

    bool InitShader() {
        static constexpr char vertexSource[]=R"(
            #version 300 es
            precision highp float;
            precision highp int;
            layout(location=0) in vec3 aPosition;
            layout(location=1) in vec3 aNormal;
            layout(location=2) in vec2 aUV;
            layout(location=3) in uvec4 aJoints;
            layout(location=4) in vec4 aWeights;
            uniform mat4 uMvp;
            uniform mat4 uModel;
            uniform sampler2D uJointTexture;
            uniform int uHasSkin;
            out vec2 vUV;
            out vec3 vNormal;

            mat4 readJoint(uint jointIndex) {
                int row = int(jointIndex);
                return mat4(
                    texelFetch(uJointTexture, ivec2(0,row), 0),
                    texelFetch(uJointTexture, ivec2(1,row), 0),
                    texelFetch(uJointTexture, ivec2(2,row), 0),
                    texelFetch(uJointTexture, ivec2(3,row), 0)
                );
            }

            void main() {
                vec4 localPosition = vec4(aPosition, 1.0);
                vec3 localNormal = aNormal;
                if (uHasSkin != 0) {
                    mat4 skinMatrix =
                        readJoint(aJoints.x) * aWeights.x +
                        readJoint(aJoints.y) * aWeights.y +
                        readJoint(aJoints.z) * aWeights.z +
                        readJoint(aJoints.w) * aWeights.w;
                    localPosition = skinMatrix * localPosition;
                    localNormal = mat3(skinMatrix) * localNormal;
                }
                gl_Position = uMvp * localPosition;
                vUV = aUV;
                vNormal = normalize(mat3(uModel) * localNormal);
            }
        )";
        static constexpr char fragmentSource[]=R"(
            #version 300 es
            precision highp float;
            uniform sampler2D uBaseColorTexture;
            uniform int uHasTexture;
            uniform vec4 uBaseColor;
            uniform float uAlphaCutoff;
            in vec2 vUV;
            in vec3 vNormal;
            out vec4 outColor;
            void main() {
                vec4 color = uBaseColor;
                if (uHasTexture != 0) color *= texture(uBaseColorTexture, vUV);
                if (uAlphaCutoff >= 0.0 && color.a < uAlphaCutoff) discard;
                vec3 lightDirection = normalize(vec3(-0.25, 0.85, 0.45));
                float diffuse = max(dot(normalize(vNormal), lightDirection), 0.0);
                float lighting = 0.62 + 0.38 * diffuse;
                outColor = vec4(color.rgb * lighting, color.a);
            }
        )";

        const GLuint vs=CompileShader(GL_VERTEX_SHADER,vertexSource);
        const GLuint fs=CompileShader(GL_FRAGMENT_SHADER,fragmentSource);
        if (!vs || !fs) return false;
        program=glCreateProgram();
        glAttachShader(program,vs); glAttachShader(program,fs);
        glLinkProgram(program);
        glDeleteShader(vs); glDeleteShader(fs);
        GLint ok=GL_FALSE;
        glGetProgramiv(program,GL_LINK_STATUS,&ok);
        if (ok!=GL_TRUE) {
            GLint length=0; glGetProgramiv(program,GL_INFO_LOG_LENGTH,&length);
            std::string log(static_cast<size_t>(std::max(1,length)),'\0');
            glGetProgramInfoLog(program,length,nullptr,log.data());
            MLOGE("Model shader link: %s",log.c_str());
            return false;
        }
        mvpLoc=glGetUniformLocation(program,"uMvp");
        modelLoc=glGetUniformLocation(program,"uModel");
        baseColorLoc=glGetUniformLocation(program,"uBaseColor");
        hasTextureLoc=glGetUniformLocation(program,"uHasTexture");
        baseTextureLoc=glGetUniformLocation(program,"uBaseColorTexture");
        jointTextureLoc=glGetUniformLocation(program,"uJointTexture");
        hasSkinLoc=glGetUniformLocation(program,"uHasSkin");
        alphaCutoffLoc=glGetUniformLocation(program,"uAlphaCutoff");
        if (mvpLoc<0 || modelLoc<0 || baseColorLoc<0 || hasTextureLoc<0 ||
            baseTextureLoc<0 || jointTextureLoc<0 || hasSkinLoc<0 || alphaCutoffLoc<0) {
            MLOGE("Model shader uniform lookup failed");
            return false;
        }

        const uint8_t white[4]={255,255,255,255};
        glGenTextures(1,&whiteTexture);
        glBindTexture(GL_TEXTURE_2D,whiteTexture);
        glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA8,1,1,0,GL_RGBA,GL_UNSIGNED_BYTE,white);
        glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_LINEAR);
        glBindTexture(GL_TEXTURE_2D,0);
        return true;
    }

    std::string DirectoryOf(const std::string& path) {
        const size_t slash=path.find_last_of('/');
        return slash==std::string::npos ? std::string(".") : path.substr(0,slash);
    }

    GLuint LoadImageTexture(const cgltf_image* image) {
        if (!image) return 0;
        std::vector<uint8_t> encoded;
        const uint8_t* bytes=nullptr;
        size_t byteCount=0;
        if (image->buffer_view) {
            bytes=cgltf_buffer_view_data(image->buffer_view);
            byteCount=image->buffer_view->size;
        } else if (image->uri) {
            const std::string uri=image->uri;
            const size_t comma=uri.find(',');
            if (uri.rfind("data:",0)==0 && comma!=std::string::npos) {
                if (uri.find(";base64",0)==std::string::npos) {
                    MLOGW("Skipping non-base64 data URI image");
                    return 0;
                }
                if (!DecodeBase64(uri.c_str()+comma+1,&encoded)) return 0;
            } else {
                if (uri.find("://")!=std::string::npos) {
                    MLOGW("Remote glTF image URIs are not loaded: %s",uri.c_str());
                    return 0;
                }
                const std::string imagePath=DirectoryOf(sourcePath)+"/"+uri;
                if (!ReadWholeFile(imagePath,&encoded)) {
                    MLOGW("Could not read texture: %s",imagePath.c_str());
                    return 0;
                }
            }
            bytes=encoded.data();
            byteCount=encoded.size();
        }
        if (!bytes || byteCount==0 || byteCount>static_cast<size_t>(std::numeric_limits<int>::max())) {
            MLOGW("Image has no supported embedded or local data");
            return 0;
        }

        int width=0,height=0,channels=0;
        stbi_set_flip_vertically_on_load(1);
        stbi_uc* pixels=stbi_load_from_memory(bytes,static_cast<int>(byteCount),
                                               &width,&height,&channels,STBI_rgb_alpha);
        if (!pixels || width<=0 || height<=0) {
            MLOGW("Texture decode failed: %s",stbi_failure_reason()?stbi_failure_reason():"unknown");
            if (pixels) stbi_image_free(pixels);
            return 0;
        }
        GLuint texture=0;
        glGenTextures(1,&texture);
        glBindTexture(GL_TEXTURE_2D,texture);
        glPixelStorei(GL_UNPACK_ALIGNMENT,1);
        glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA8,width,height,0,GL_RGBA,GL_UNSIGNED_BYTE,pixels);
        glGenerateMipmap(GL_TEXTURE_2D);
        glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_LINEAR_MIPMAP_LINEAR);
        glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_S,GL_REPEAT);
        glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_T,GL_REPEAT);
        stbi_image_free(pixels);
        glBindTexture(GL_TEXTURE_2D,0);
        return texture;
    }

    GLuint TextureFor(const cgltf_texture* texture) {
        if (!texture || !texture->image) return 0;
        auto found=textureCache.find(texture);
        if (found!=textureCache.end()) return found->second;
        const GLuint id=LoadImageTexture(texture->image);
        textureCache.emplace(texture,id);
        return id;
    }

    bool BuildSkins() {
        skins.resize(data->skins_count);
        for (cgltf_size s=0;s<data->skins_count;++s) {
            const cgltf_skin& source=data->skins[s];
            SkinData& skin=skins[s];
            if (source.joints_count>kMaxAnimationJoints) {
                MLOGW("Skin '%s' has %zu joints; limit is %zu",
                    source.name?source.name:"unnamed",source.joints_count,kMaxAnimationJoints);
                continue;
            }
            skin.joints.reserve(source.joints_count);
            skin.inverseBind.assign(source.joints_count,Identity());
            for (cgltf_size j=0;j<source.joints_count;++j) {
                skin.joints.push_back(FindNodeIndex(data,source.joints[j]));
            }
            if (source.inverse_bind_matrices) {
                std::vector<float> matrices;
                if (UnpackFloats(source.inverse_bind_matrices,&matrices) &&
                    matrices.size()>=source.joints_count*16) {
                    for (cgltf_size j=0;j<source.joints_count;++j)
                        std::copy_n(matrices.data()+j*16,16,skin.inverseBind[j].v.data());
                } else {
                    MLOGW("Could not read inverse-bind matrices for skin %s",
                        source.name?source.name:"unnamed");
                }
            }
        }
        return true;
    }

    bool BuildPrimitive(const cgltf_primitive& source,PrimitiveGpu* output) {
        if (source.has_draco_mesh_compression) {
            MLOGW("Skipping Draco-compressed primitive; export Blender GLB without Draco compression");
            return false;
        }
        if (source.type!=cgltf_primitive_type_triangles &&
            source.type!=cgltf_primitive_type_triangle_strip &&
            source.type!=cgltf_primitive_type_triangle_fan) {
            MLOGW("Skipping non-triangle primitive");
            return false;
        }

        const cgltf_accessor* position=FindAttribute(&source,cgltf_attribute_type_position);
        if (!position || position->count==0 || position->count>kMaxVerticesPerPrimitive) return false;
        std::vector<float> positions,normals,uvs,joints,weights;
        if (!UnpackFloats(position,&positions)) return false;
        const cgltf_accessor* normal=FindAttribute(&source,cgltf_attribute_type_normal);
        const cgltf_accessor* texcoord=FindAttribute(&source,cgltf_attribute_type_texcoord);
        const cgltf_accessor* jointAccessor=FindAttribute(&source,cgltf_attribute_type_joints);
        const cgltf_accessor* weightAccessor=FindAttribute(&source,cgltf_attribute_type_weights);
        const bool hasNormals=normal && UnpackFloats(normal,&normals) && normals.size()>=position->count*3;
        const bool hasUvs=texcoord && UnpackFloats(texcoord,&uvs) && uvs.size()>=position->count*2;
        const bool hasJoints=jointAccessor && UnpackFloats(jointAccessor,&joints) && joints.size()>=position->count*4;
        const bool hasWeights=weightAccessor && UnpackFloats(weightAccessor,&weights) && weights.size()>=position->count*4;

        std::vector<Vertex> vertices(position->count);
        for (cgltf_size i=0;i<position->count;++i) {
            Vertex& v=vertices[i];
            v=Vertex{};
            v.position[0]=positions[i*3+0];
            v.position[1]=positions[i*3+1];
            v.position[2]=positions[i*3+2];
            if (hasNormals) {
                v.normal[0]=normals[i*3+0]; v.normal[1]=normals[i*3+1]; v.normal[2]=normals[i*3+2];
            } else {
                v.normal[0]=0; v.normal[1]=1; v.normal[2]=0;
            }
            if (hasUvs) { v.uv[0]=uvs[i*2]; v.uv[1]=uvs[i*2+1]; }
            v.joints[0]=0; v.joints[1]=v.joints[2]=v.joints[3]=0;
            v.weights[0]=1; v.weights[1]=v.weights[2]=v.weights[3]=0;
            if (hasJoints && hasWeights) {
                float sum=0;
                for (int c=0;c<4;++c) {
                    const float jointValue=joints[i*4+c];
                    v.joints[c]=static_cast<uint32_t>(std::max(0.0f,jointValue));
                    v.weights[c]=std::max(0.0f,weights[i*4+c]);
                    sum+=v.weights[c];
                }
                if (sum>1.0e-8f) for (float& w:v.weights) w/=sum;
                else { v.joints[0]=0; v.weights[0]=1; v.weights[1]=v.weights[2]=v.weights[3]=0; }
            }
        }

        std::vector<uint32_t> sourceIndices;
        if (source.indices) {
            if (source.indices->count>kMaxVerticesPerPrimitive*6) return false;
            sourceIndices.resize(source.indices->count);
            if (cgltf_accessor_unpack_indices(source.indices,sourceIndices.data(),
                    sizeof(uint32_t),source.indices->count)!=source.indices->count) return false;
        } else {
            sourceIndices.resize(position->count);
            for (size_t i=0;i<sourceIndices.size();++i) sourceIndices[i]=static_cast<uint32_t>(i);
        }

        std::vector<uint32_t> triangleIndices;
        if (source.type==cgltf_primitive_type_triangles) {
            triangleIndices=std::move(sourceIndices);
            triangleIndices.resize((triangleIndices.size()/3)*3);
        } else if (source.type==cgltf_primitive_type_triangle_strip) {
            for (size_t i=2;i<sourceIndices.size();++i) {
                const uint32_t a=sourceIndices[i-2],b=sourceIndices[i-1],c=sourceIndices[i];
                if (a==b || b==c || a==c) continue;
                if ((i&1)==0) triangleIndices.insert(triangleIndices.end(),{a,b,c});
                else triangleIndices.insert(triangleIndices.end(),{b,a,c});
            }
        } else {
            for (size_t i=2;i<sourceIndices.size();++i) {
                const uint32_t a=sourceIndices[0],b=sourceIndices[i-1],c=sourceIndices[i];
                if (a!=b && b!=c && a!=c) triangleIndices.insert(triangleIndices.end(),{a,b,c});
            }
        }
        if (triangleIndices.empty()) return false;
        for (const uint32_t index:triangleIndices) if (index>=vertices.size()) return false;

        const cgltf_size morphCount=std::min<cgltf_size>(
            source.targets_count,static_cast<cgltf_size>(kMaxMorphTargets));
        if (source.targets_count>kMaxMorphTargets) {
            MLOGW("Primitive has %zu morph targets; limiting to %zu",
                source.targets_count,kMaxMorphTargets);
        }
        output->morphTargets.reserve(morphCount);
        for (cgltf_size targetIndex=0;targetIndex<morphCount;++targetIndex) {
            MorphTargetData target;
            const cgltf_morph_target& sourceTarget=source.targets[targetIndex];
            const cgltf_accessor* positionDelta=nullptr;
            const cgltf_accessor* normalDelta=nullptr;
            for (cgltf_size attributeIndex=0;
                 attributeIndex<sourceTarget.attributes_count;++attributeIndex) {
                const cgltf_attribute& attribute=sourceTarget.attributes[attributeIndex];
                if (attribute.type==cgltf_attribute_type_position) positionDelta=attribute.data;
                else if (attribute.type==cgltf_attribute_type_normal) normalDelta=attribute.data;
            }
            if (positionDelta && positionDelta->count==position->count &&
                UnpackFloats(positionDelta,&target.positions) &&
                target.positions.size()>=position->count*3) {
                // Keep POSITION deltas in their glTF accessor order.
            } else {
                target.positions.clear();
            }
            if (normalDelta && normalDelta->count==position->count &&
                UnpackFloats(normalDelta,&target.normals) &&
                target.normals.size()>=position->count*3) {
                // NORMAL deltas are optional in glTF.
            } else {
                target.normals.clear();
            }
            output->morphTargets.push_back(std::move(target));
        }
        if (!output->morphTargets.empty()) {
            output->baseVertices=vertices;
            output->morphedVertices=vertices;
        }

        glGenVertexArrays(1,&output->vao);
        glBindVertexArray(output->vao);
        glGenBuffers(1,&output->vbo);
        glBindBuffer(GL_ARRAY_BUFFER,output->vbo);
        glBufferData(GL_ARRAY_BUFFER,
            static_cast<GLsizeiptr>(vertices.size()*sizeof(Vertex)),vertices.data(),
            output->morphTargets.empty()?GL_STATIC_DRAW:GL_DYNAMIC_DRAW);
        glEnableVertexAttribArray(0);
        glVertexAttribPointer(0,3,GL_FLOAT,GL_FALSE,sizeof(Vertex),
            reinterpret_cast<void*>(offsetof(Vertex,position)));
        glEnableVertexAttribArray(1);
        glVertexAttribPointer(1,3,GL_FLOAT,GL_FALSE,sizeof(Vertex),
            reinterpret_cast<void*>(offsetof(Vertex,normal)));
        glEnableVertexAttribArray(2);
        glVertexAttribPointer(2,2,GL_FLOAT,GL_FALSE,sizeof(Vertex),
            reinterpret_cast<void*>(offsetof(Vertex,uv)));
        glEnableVertexAttribArray(3);
        glVertexAttribIPointer(3,4,GL_UNSIGNED_INT,sizeof(Vertex),
            reinterpret_cast<void*>(offsetof(Vertex,joints)));
        glEnableVertexAttribArray(4);
        glVertexAttribPointer(4,4,GL_FLOAT,GL_FALSE,sizeof(Vertex),
            reinterpret_cast<void*>(offsetof(Vertex,weights)));

        glGenBuffers(1,&output->ebo);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER,output->ebo);
        glBufferData(GL_ELEMENT_ARRAY_BUFFER,
            static_cast<GLsizeiptr>(triangleIndices.size()*sizeof(uint32_t)),
            triangleIndices.data(),GL_STATIC_DRAW);
        glBindVertexArray(0);
        output->indexCount=static_cast<GLsizei>(triangleIndices.size());
        output->hasIndices=true;

        if (source.material) {
            const cgltf_material& material=*source.material;
            if (material.has_pbr_metallic_roughness) {
                std::copy_n(material.pbr_metallic_roughness.base_color_factor,4,output->color);
                output->baseColorTexture=TextureFor(material.pbr_metallic_roughness.base_color_texture.texture);
            }
            output->doubleSided=material.double_sided!=0;
            output->alphaMode=static_cast<GLenum>(material.alpha_mode);
        }
        return true;
    }

    bool BuildMeshes() {
        for (cgltf_size n=0;n<data->nodes_count;++n) {
            const cgltf_node& node=data->nodes[n];
            if (!node.mesh) continue;
            MeshInstance instance;
            instance.nodeIndex=n;
            instance.skinIndex=FindSkinIndex(data,node.skin);
            if (restMorphWeights.size()<data->nodes_count)
                restMorphWeights.resize(data->nodes_count);
            cgltf_size morphWeightCount=node.mesh->weights_count;
            if (morphWeightCount==0 && node.mesh->primitives_count>0)
                morphWeightCount=node.mesh->primitives[0].targets_count;
            morphWeightCount=std::min<cgltf_size>(
                morphWeightCount,static_cast<cgltf_size>(kMaxMorphTargets));
            restMorphWeights[n].assign(morphWeightCount,0.0f);
            const cgltf_float* defaultWeights=nullptr;
            cgltf_size defaultWeightCount=0;
            if (node.weights && node.weights_count>0) {
                defaultWeights=node.weights;
                defaultWeightCount=node.weights_count;
            } else if (node.mesh->weights && node.mesh->weights_count>0) {
                defaultWeights=node.mesh->weights;
                defaultWeightCount=node.mesh->weights_count;
            }
            for (cgltf_size weightIndex=0;
                 defaultWeights && weightIndex<std::min(morphWeightCount,defaultWeightCount);
                 ++weightIndex) {
                const float weight=defaultWeights[weightIndex];
                restMorphWeights[n][weightIndex]=std::isfinite(weight)?weight:0.0f;
            }
            if (node.skin && instance.skinIndex!=static_cast<size_t>(-1) &&
                !skins[instance.skinIndex].joints.empty()) {
                glGenTextures(1,&instance.jointTexture);
                glBindTexture(GL_TEXTURE_2D,instance.jointTexture);
                glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_NEAREST);
                glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_NEAREST);
                glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_S,GL_CLAMP_TO_EDGE);
                glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_T,GL_CLAMP_TO_EDGE);
            }
            for (cgltf_size p=0;p<node.mesh->primitives_count;++p) {
                PrimitiveGpu primitive;
                if (BuildPrimitive(node.mesh->primitives[p],&primitive))
                    instance.primitives.push_back(primitive);
            }
            if (!instance.primitives.empty()) meshes.push_back(std::move(instance));
            else if (instance.jointTexture) glDeleteTextures(1,&instance.jointTexture);
        }
        glBindVertexArray(0);
        glBindTexture(GL_TEXTURE_2D,0);
        return !meshes.empty();
    }

    void CalculateHumanScale() {
        float minX=std::numeric_limits<float>::max();
        float minY=std::numeric_limits<float>::max();
        float minZ=std::numeric_limits<float>::max();
        float maxX=-std::numeric_limits<float>::max();
        float maxY=-std::numeric_limits<float>::max();
        float maxZ=-std::numeric_limits<float>::max();

        for (cgltf_size n=0;n<data->nodes_count;++n) {
            const cgltf_node& node=data->nodes[n];
            if (!node.mesh) continue;
            float worldValues[16]{};
            cgltf_node_transform_world(&node,worldValues);
            Mat4 world{};
            std::copy_n(worldValues,16,world.v.data());
            for (cgltf_size p=0;p<node.mesh->primitives_count;++p) {
                const cgltf_primitive& primitive=node.mesh->primitives[p];
                const cgltf_accessor* position=FindAttribute(&primitive,cgltf_attribute_type_position);
                std::vector<float> positions;
                if (!position || !UnpackFloats(position,&positions)) continue;
                for (cgltf_size i=0;i<position->count;++i) {
                    const Vec3 v=TransformPoint(world,{
                        positions[i*3],positions[i*3+1],positions[i*3+2]
                    });
                    minX=std::min(minX,v.x); maxX=std::max(maxX,v.x);
                    minY=std::min(minY,v.y); maxY=std::max(maxY,v.y);
                    minZ=std::min(minZ,v.z); maxZ=std::max(maxZ,v.z);
                }
            }
        }

        const float height=maxY-minY;
        if (!std::isfinite(height) || height<0.05f || height>10000.0f) {
            MLOGW("Could not determine a reliable model height; using scale 1");
            modelScale=1.0f; centerX=0; minY=0; centerZ=0;
            return;
        }
        modelScale=kTargetHumanHeight/height;
        centerX=(minX+maxX)*0.5f;
        centerZ=(minZ+maxZ)*0.5f;
        MLOGI("Model dimensions: %.2fm high; scale %.5f to target %.2fm",
            height,modelScale,kTargetHumanHeight);
    }

    bool BuildAnimations() {
        clips.clear();
        nodeHasAnimation.assign(data->nodes_count,false);
        for (cgltf_size a=0;a<data->animations_count;++a) {
            const cgltf_animation& animation=data->animations[a];
            AnimationClip clip;
            clip.name=animation.name?animation.name:("Animation_"+std::to_string(a));
            clip.start=std::numeric_limits<float>::max();
            clip.end=-std::numeric_limits<float>::max();
            for (cgltf_size c=0;c<animation.channels_count;++c) {
                const cgltf_animation_channel& source=animation.channels[c];
                if (!source.sampler || !source.target_node) continue;
                const bool isMorph=source.target_path==cgltf_animation_path_type_weights;
                if (!isMorph &&
                    source.target_path!=cgltf_animation_path_type_translation &&
                    source.target_path!=cgltf_animation_path_type_rotation &&
                    source.target_path!=cgltf_animation_path_type_scale) continue;
                const size_t nodeIndex=FindNodeIndex(data,source.target_node);
                if (nodeIndex==static_cast<size_t>(-1)) continue;

                AnimationChannelData channel;
                channel.nodeIndex=nodeIndex;
                channel.path=source.target_path;
                channel.interpolation=source.sampler->interpolation;
                if (isMorph) {
                    const cgltf_mesh* mesh=source.target_node->mesh;
                    if (!mesh) continue;
                    cgltf_size targetCount=mesh->weights_count;
                    if (targetCount==0 && mesh->primitives_count>0)
                        targetCount=mesh->primitives[0].targets_count;
                    if (targetCount==0 || targetCount>kMaxMorphTargets) {
                        MLOGW("Skipping morph animation '%s': unsupported target count %zu",
                            clip.name.c_str(),targetCount);
                        continue;
                    }
                    channel.components=targetCount;
                } else {
                    channel.components=source.sampler->output?
                        cgltf_num_components(source.sampler->output->type):0;
                    if (channel.components!=3 && channel.components!=4) continue;
                }
                if (!UnpackFloats(source.sampler->input,&channel.times) ||
                    !UnpackFloats(source.sampler->output,&channel.values) ||
                    channel.times.empty()) continue;
                const size_t interpolationFactor=
                    channel.interpolation==cgltf_interpolation_type_cubic_spline?3u:1u;
                const size_t expectedValues=channel.times.size()*
                    static_cast<size_t>(channel.components)*interpolationFactor;
                if (channel.values.size()!=expectedValues) {
                    MLOGW("Skipping animation channel '%s': expected %zu values, got %zu",
                        clip.name.c_str(),expectedValues,channel.values.size());
                    continue;
                }
                clip.start=std::min(clip.start,channel.times.front());
                clip.end=std::max(clip.end,channel.times.back());
                if (isMorph) {
                    clip.morphChannels.push_back(std::move(channel));
                } else {
                    nodeHasAnimation[nodeIndex]=true;
                    clip.channels.push_back(std::move(channel));
                }
            }
            if ((!clip.channels.empty() || !clip.morphChannels.empty()) && clip.end>=clip.start) {
                MLOGI("Animation clip: %s (%.3fs, %zu skeletal channels, %zu morph channels)",
                    clip.name.c_str(),clip.end-clip.start,
                    clip.channels.size(),clip.morphChannels.size());
                clips.push_back(std::move(clip));
            }
        }

        activeClip=FindClip({"idle","stand"});
        if (activeClip==static_cast<size_t>(-1)) {
            for (size_t i=0;i<clips.size();++i) {
                if (!clips[i].channels.empty()) { activeClip=i; break; }
            }
            if (activeClip<clips.size()) {
                MLOGW("No clip named Idle/Stand was found; using '%s' as default",
                    clips[activeClip].name.c_str());
            }
        } else {
            MLOGI("Default idle animation: %s",clips[activeClip].name.c_str());
        }

        activeMorphClip=FindClip({"face","morph","shape","expression"},true);
        if (activeMorphClip==static_cast<size_t>(-1)) {
            for (size_t i=0;i<clips.size();++i) {
                if (!clips[i].morphChannels.empty()) { activeMorphClip=i; break; }
            }
        }
        if (activeMorphClip<clips.size()) {
            MLOGI("Default morph animation: %s",clips[activeMorphClip].name.c_str());
        }
        return true;
    }

    size_t FindClip(const std::vector<std::string>& needles,bool morph=false) const {
        for (size_t i=0;i<clips.size();++i) {
            if (morph?clips[i].morphChannels.empty():clips[i].channels.empty()) continue;
            const std::string name=Lower(clips[i].name);
            for (const auto& needle:needles)
                if (name.find(needle)!=std::string::npos) return i;
        }
        return static_cast<size_t>(-1);
    }

    void SelectAnimationForSpeed() {
        size_t wanted=static_cast<size_t>(-1);
        if (movementSpeed<0.12f) wanted=FindClip({"idle","stand"});
        else if (movementSpeed<2.0f) wanted=FindClip({"walk","jog","move"});
        else wanted=FindClip({"run","sprint"});
        if (wanted==static_cast<size_t>(-1)) {
            if (movementSpeed<0.12f && activeClip==static_cast<size_t>(-1) && !clips.empty())
                wanted=0;
            else return;
        }
        activeClip=wanted;
    }

    void SetGesture(const std::string& value) {
        const std::string normalized=Lower(value);
        if (normalized==activeGesture) return;
        activeGesture=normalized;
        gestureClip=static_cast<size_t>(-1);
        gestureStartTime=std::numeric_limits<double>::quiet_NaN();
        if (normalized=="wave") gestureClip=FindClip({"wave","greet","hello"});
        else if (normalized=="point") gestureClip=FindClip({"pointing","point"});
        else if (normalized=="thumbs_up") gestureClip=FindClip({"thumbsup","thumbs_up","thumbs-up","approve","like"});
        else if (normalized=="open_palm") gestureClip=FindClip({"open_hand","openhand","open_palm"});
        else if (normalized=="fist") gestureClip=FindClip({"fist","clench"});
        else if (normalized=="pinch") gestureClip=FindClip({"pinch","grab","hold"});
        if (gestureClip<clips.size())
            MLOGI("Gesture '%s' selects animation '%s'",normalized.c_str(),clips[gestureClip].name.c_str());
    }

    float Hermite(float p0,float m0,float p1,float m1,float t,float dt) const {
        const float t2=t*t,t3=t2*t;
        const float h00=2*t3-3*t2+1;
        const float h10=t3-2*t2+t;
        const float h01=-2*t3+3*t2;
        const float h11=t3-t2;
        return h00*p0+h10*(m0*dt)+h01*p1+h11*(m1*dt);
    }

    void SampleChannel(const AnimationChannelData& channel,float time,Pose* pose,
                       std::vector<std::vector<float>>* morphWeights) const {
        if (channel.times.empty() || channel.nodeIndex>=restPose.size()) return;
        const size_t keyCount=channel.times.size();
        const size_t components=channel.components;
        size_t left=0,right=0;
        float t=0.0f,dt=0.0f;
        if (time<=channel.times.front()) {
            left=right=0;
        } else if (time>=channel.times.back()) {
            left=right=keyCount-1;
        } else {
            auto upper=std::upper_bound(channel.times.begin(),channel.times.end(),time);
            right=static_cast<size_t>(upper-channel.times.begin());
            left=right-1;
            dt=channel.times[right]-channel.times[left];
            t=dt>1.0e-8f?(time-channel.times[left])/dt:0.0f;
        }

        auto readValue=[&](size_t key,size_t cubicSlot,size_t component)->float {
            const size_t offset=(channel.interpolation==cgltf_interpolation_type_cubic_spline?
                key*3+cubicSlot:key)*components+component;
            return offset<channel.values.size()?channel.values[offset]:0.0f;
        };
        auto sampleComponent=[&](size_t component)->float {
            if (left==right || channel.interpolation==cgltf_interpolation_type_step) {
                const size_t slot=channel.interpolation==cgltf_interpolation_type_cubic_spline?1:0;
                return readValue(left,slot,component);
            }
            if (channel.interpolation==cgltf_interpolation_type_cubic_spline) {
                return Hermite(
                    readValue(left,1,component),readValue(left,2,component),
                    readValue(right,1,component),readValue(right,0,component),t,dt);
            }
            const float a=readValue(left,0,component);
            const float b=readValue(right,0,component);
            return a+(b-a)*t;
        };

        if (channel.path==cgltf_animation_path_type_weights) {
            if (!morphWeights || channel.nodeIndex>=morphWeights->size()) return;
            std::vector<float>& target=(*morphWeights)[channel.nodeIndex];
            if (target.size()<components) target.resize(components,0.0f);
            for (size_t c=0;c<components;++c) {
                const float sampled=sampleComponent(c);
                target[c]=std::isfinite(sampled)?sampled:0.0f;
            }
            return;
        }
        if (components>4) return;
        std::array<float,4> value{};
        for (size_t c=0;c<components;++c) value[c]=sampleComponent(c);
        if (channel.path==cgltf_animation_path_type_rotation && components==4 &&
            left!=right && channel.interpolation==cgltf_interpolation_type_linear) {
            const Quat q=Slerp(
                {readValue(left,0,0),readValue(left,0,1),readValue(left,0,2),readValue(left,0,3)},
                {readValue(right,0,0),readValue(right,0,1),readValue(right,0,2),readValue(right,0,3)},t);
            value={q.x,q.y,q.z,q.w};
        }

        Pose& target=pose[channel.nodeIndex];
        if (channel.path==cgltf_animation_path_type_translation && components==3)
            target.translation={value[0],value[1],value[2]};
        else if (channel.path==cgltf_animation_path_type_scale && components==3)
            target.scale={value[0],value[1],value[2]};
        else if (channel.path==cgltf_animation_path_type_rotation && components==4)
            target.rotation=Normalize({value[0],value[1],value[2],value[3]});
    }

    void UpdatePose(double timeSeconds) {
        if (std::isfinite(lastPoseTime) && std::fabs(timeSeconds-lastPoseTime)<1.0e-8) return;
        lastPoseTime=timeSeconds;
        SelectAnimationForSpeed();

        std::vector<Pose> pose=restPose;
        std::vector<std::vector<float>> morphWeights=restMorphWeights;
        const bool gestureOverride=gestureClip<clips.size();
        double animationTime=timeSeconds;
        if (gestureOverride) {
            if (!std::isfinite(gestureStartTime)) gestureStartTime=timeSeconds;
            animationTime=std::max(0.0,timeSeconds-gestureStartTime);
        } else {
            gestureStartTime=std::numeric_limits<double>::quiet_NaN();
        }
        const size_t clipToPlay=gestureOverride?gestureClip:activeClip;
        if (clipToPlay<clips.size()) {
            const AnimationClip& clip=clips[clipToPlay];
            const float duration=clip.end-clip.start;
            float localTime=clip.start;
            if (duration>1.0e-5f && std::isfinite(animationTime)) {
                double wrapped=std::fmod(std::max(0.0,animationTime),static_cast<double>(duration));
                if (wrapped<0) wrapped+=duration;
                localTime=clip.start+static_cast<float>(wrapped);
            }
            for (const auto& channel:clip.channels)
                SampleChannel(channel,localTime,pose.data(),&morphWeights);
            for (const auto& channel:clip.morphChannels)
                SampleChannel(channel,localTime,pose.data(),&morphWeights);
        }
        if (activeMorphClip<clips.size() && activeMorphClip!=clipToPlay) {
            const AnimationClip& morphClip=clips[activeMorphClip];
            const float duration=morphClip.end-morphClip.start;
            float morphTime=morphClip.start;
            if (duration>1.0e-5f && std::isfinite(timeSeconds)) {
                double wrapped=std::fmod(std::max(0.0,timeSeconds),static_cast<double>(duration));
                if (wrapped<0) wrapped+=duration;
                morphTime=morphClip.start+static_cast<float>(wrapped);
            }
            for (const auto& channel:morphClip.morphChannels)
                SampleChannel(channel,morphTime,pose.data(),&morphWeights);
        }

        std::vector<Mat4> local(data->nodes_count);
        for (cgltf_size i=0;i<data->nodes_count;++i) {
            if (data->nodes[i].has_matrix && !nodeHasAnimation[i]) local[i]=restLocalMatrices[i];
            else local[i]=Compose(pose[i]);
        }

        std::vector<uint8_t> state(data->nodes_count,0);
        std::function<void(size_t)> makeWorld=[&](size_t index) {
            if (state[index]==2) return;
            if (state[index]==1) { worldMatrices[index]=local[index]; state[index]=2; return; }
            state[index]=1;
            const size_t parent=FindNodeIndex(data,data->nodes[index].parent);
            if (parent!=static_cast<size_t>(-1)) {
                makeWorld(parent);
                worldMatrices[index]=Multiply(worldMatrices[parent],local[index]);
            } else {
                worldMatrices[index]=local[index];
            }
            state[index]=2;
        };
        for (size_t i=0;i<data->nodes_count;++i) makeWorld(i);

        for (auto& instance:meshes) {
            if (instance.nodeIndex<morphWeights.size())
                ApplyMorphWeights(instance,morphWeights[instance.nodeIndex]);
            UpdateJointTexture(instance);
        }
    }

    void ApplyMorphWeights(MeshInstance& instance,const std::vector<float>& weights) {
        bool changed=instance.lastAppliedMorphWeights.size()!=weights.size();
        if (!changed) {
            for (size_t i=0;i<weights.size();++i) {
                if (std::fabs(instance.lastAppliedMorphWeights[i]-weights[i])>1.0e-6f) {
                    changed=true;
                    break;
                }
            }
        }
        if (!changed) return;
        instance.lastAppliedMorphWeights=weights;

        for (auto& primitive:instance.primitives) {
            if (primitive.morphTargets.empty() || primitive.baseVertices.empty()) continue;
            primitive.morphedVertices=primitive.baseVertices;
            std::vector<Vertex>& morphed=primitive.morphedVertices;
            const size_t targetCount=std::min(weights.size(),primitive.morphTargets.size());
            for (size_t targetIndex=0;targetIndex<targetCount;++targetIndex) {
                const float weight=weights[targetIndex];
                if (!std::isfinite(weight) || std::fabs(weight)<1.0e-7f) continue;
                const MorphTargetData& target=primitive.morphTargets[targetIndex];
                for (size_t vertexIndex=0;vertexIndex<morphed.size();++vertexIndex) {
                    Vertex& vertex=morphed[vertexIndex];
                    const size_t offset=vertexIndex*3;
                    if (target.positions.size()>=offset+3) {
                        vertex.position[0]+=target.positions[offset]*weight;
                        vertex.position[1]+=target.positions[offset+1]*weight;
                        vertex.position[2]+=target.positions[offset+2]*weight;
                    }
                    if (target.normals.size()>=offset+3) {
                        vertex.normal[0]+=target.normals[offset]*weight;
                        vertex.normal[1]+=target.normals[offset+1]*weight;
                        vertex.normal[2]+=target.normals[offset+2]*weight;
                    }
                }
            }
            // Upload base vertices as well when all weights return to zero.
            glBindBuffer(GL_ARRAY_BUFFER,primitive.vbo);
            glBufferSubData(GL_ARRAY_BUFFER,0,
                static_cast<GLsizeiptr>(morphed.size()*sizeof(Vertex)),morphed.data());
        }
        glBindBuffer(GL_ARRAY_BUFFER,0);
    }

    void UpdateJointTexture(MeshInstance& instance) {
        if (instance.jointTexture==0 || instance.skinIndex>=skins.size()) return;
        const SkinData& skin=skins[instance.skinIndex];
        if (skin.joints.empty() || skin.joints.size()>kMaxAnimationJoints) return;
        Mat4 inverseMesh=Identity();
        if (!Invert(worldMatrices[instance.nodeIndex],&inverseMesh)) return;
        std::vector<float> matrices(skin.joints.size()*16,0.0f);
        for (size_t j=0;j<skin.joints.size();++j) {
            const size_t jointNode=skin.joints[j];
            if (jointNode>=worldMatrices.size()) continue;
            const Mat4 joint=Multiply(
                Multiply(inverseMesh,worldMatrices[jointNode]),skin.inverseBind[j]);
            std::copy_n(joint.v.data(),16,matrices.data()+j*16);
        }
        glBindTexture(GL_TEXTURE_2D,instance.jointTexture);
        glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA32F,4,
            static_cast<GLsizei>(skin.joints.size()),0,GL_RGBA,GL_FLOAT,matrices.data());
    }

    bool Load(const std::string& path) {
        Destroy();
        sourcePath=path;
        cgltf_options options{};
        cgltf_result result=cgltf_parse_file(&options,path.c_str(),&data);
        if (result!=cgltf_result_success || !data) {
            MLOGE("Could not parse glTF model '%s' (error %d)",path.c_str(),static_cast<int>(result));
            Destroy();
            return false;
        }
        result=cgltf_load_buffers(&options,data,path.c_str());
        if (result!=cgltf_result_success) {
            MLOGE("Could not load glTF buffers for '%s' (error %d)",path.c_str(),static_cast<int>(result));
            Destroy();
            return false;
        }
        result=cgltf_validate(data);
        if (result!=cgltf_result_success) {
            MLOGE("glTF validation warning/error %d for '%s'",static_cast<int>(result),path.c_str());
        }

        restPose.resize(data->nodes_count);
        restLocalMatrices.resize(data->nodes_count);
        worldMatrices.resize(data->nodes_count);
        nodeHasAnimation.assign(data->nodes_count,false);
        for (cgltf_size i=0;i<data->nodes_count;++i) {
            const cgltf_node& node=data->nodes[i];
            Pose& pose=restPose[i];
            if (node.has_translation) pose.translation={node.translation[0],node.translation[1],node.translation[2]};
            if (node.has_rotation) pose.rotation=Normalize({node.rotation[0],node.rotation[1],node.rotation[2],node.rotation[3]});
            if (node.has_scale) pose.scale={node.scale[0],node.scale[1],node.scale[2]};
            float localValues[16]{};
            cgltf_node_transform_local(&node,localValues);
            std::copy_n(localValues,16,restLocalMatrices[i].v.data());
            cgltf_node_transform_world(&node,localValues);
            std::copy_n(localValues,16,worldMatrices[i].v.data());
        }

        if (!InitShader() || !BuildSkins() || !BuildMeshes()) {
            MLOGE("No supported triangle meshes found in '%s'",path.c_str());
            Destroy();
            return false;
        }
        BuildAnimations();
        CalculateHumanScale();
        loaded=true;
        MLOGI("Loaded model '%s': %zu mesh nodes, %zu animation clips",
            path.c_str(),meshes.size(),clips.size());
        return true;
    }

    void Draw(const float* viewProjection,double timeSeconds) {
        if (!loaded || !viewProjection) return;
        UpdatePose(timeSeconds);

        const Mat4 rootModel=Multiply(
            Translation(-centerX*modelScale,-minY*modelScale,-centerZ*modelScale-2.0f),
            Scaling(modelScale,modelScale,modelScale));

        glUseProgram(program);
        glActiveTexture(GL_TEXTURE1);
        glUniform1i(jointTextureLoc,1);
        glActiveTexture(GL_TEXTURE0);
        glUniform1i(baseTextureLoc,0);
        glEnable(GL_DEPTH_TEST);
        glEnable(GL_BLEND);
        glBlendFunc(GL_SRC_ALPHA,GL_ONE_MINUS_SRC_ALPHA);

        for (const auto& instance:meshes) {
            if (instance.nodeIndex>=worldMatrices.size()) continue;
            const Mat4 nodeModel=Multiply(rootModel,worldMatrices[instance.nodeIndex]);
            Mat4 viewProjectionMatrix{};
            std::copy_n(viewProjection,16,viewProjectionMatrix.v.data());
            const Mat4 mvp=Multiply(viewProjectionMatrix,nodeModel);
            glUniformMatrix4fv(mvpLoc,1,GL_FALSE,mvp.v.data());
            glUniformMatrix4fv(modelLoc,1,GL_FALSE,nodeModel.v.data());

            const bool skinned=instance.jointTexture!=0 && instance.skinIndex<skins.size() &&
                !skins[instance.skinIndex].joints.empty();
            glUniform1i(hasSkinLoc,skinned?1:0);
            glActiveTexture(GL_TEXTURE1);
            glBindTexture(GL_TEXTURE_2D,skinned?instance.jointTexture:0);
            for (const auto& primitive:instance.primitives) {
                glUniform4fv(baseColorLoc,1,primitive.color);
                const bool textured=primitive.baseColorTexture!=0;
                glUniform1i(hasTextureLoc,textured?1:0);
                glActiveTexture(GL_TEXTURE0);
                glBindTexture(GL_TEXTURE_2D,textured?primitive.baseColorTexture:whiteTexture);
                const float alphaCutoff=primitive.alphaMode==static_cast<GLenum>(cgltf_alpha_mode_mask)?
                    0.5f:-1.0f;
                glUniform1f(alphaCutoffLoc,alphaCutoff);

                if (primitive.doubleSided) glDisable(GL_CULL_FACE);
                else { glEnable(GL_CULL_FACE); glCullFace(GL_BACK); }
                if (primitive.alphaMode==static_cast<GLenum>(cgltf_alpha_mode_blend))
                    glDepthMask(GL_FALSE);
                else glDepthMask(GL_TRUE);

                glBindVertexArray(primitive.vao);
                glDrawElements(GL_TRIANGLES,primitive.indexCount,GL_UNSIGNED_INT,nullptr);
            }
        }

        glDepthMask(GL_TRUE);
        glDisable(GL_CULL_FACE);
        glDisable(GL_BLEND);
        glBindVertexArray(0);
        glBindTexture(GL_TEXTURE_2D,0);
        glUseProgram(0);
    }

    void Destroy() {
        for (auto& instance:meshes) {
            for (auto& primitive:instance.primitives) {
                if (primitive.vao) glDeleteVertexArrays(1,&primitive.vao);
                if (primitive.vbo) glDeleteBuffers(1,&primitive.vbo);
                if (primitive.ebo) glDeleteBuffers(1,&primitive.ebo);
            }
            if (instance.jointTexture) glDeleteTextures(1,&instance.jointTexture);
        }
        for (auto& entry:textureCache) if (entry.second) glDeleteTextures(1,&entry.second);
        textureCache.clear();
        if (whiteTexture) glDeleteTextures(1,&whiteTexture);
        if (program) glDeleteProgram(program);
        if (data) cgltf_free(data);
        data=nullptr;
        program=whiteTexture=0;
        meshes.clear(); skins.clear(); clips.clear();
        restPose.clear(); restMorphWeights.clear();
        restLocalMatrices.clear(); worldMatrices.clear(); nodeHasAnimation.clear();
        activeClip=static_cast<size_t>(-1);
        activeMorphClip=static_cast<size_t>(-1);
        gestureClip=static_cast<size_t>(-1);
        activeGesture="neutral";
        gestureStartTime=std::numeric_limits<double>::quiet_NaN();
        loaded=false;
        lastPoseTime=std::numeric_limits<double>::quiet_NaN();
    }
};

GltfModel::GltfModel():impl_(std::make_unique<Impl>()) {}
GltfModel::~GltfModel()=default;
bool GltfModel::Load(const std::string& path) { return impl_->Load(path); }
bool GltfModel::IsLoaded() const { return impl_ && impl_->loaded; }
void GltfModel::SetMovementSpeed(float speed) {
    impl_->movementSpeed=std::max(0.0f,std::isfinite(speed)?speed:0.0f);
    impl_->SelectAnimationForSpeed();
}
void GltfModel::SetGesture(const std::string& gesture) {
    if (impl_) impl_->SetGesture(gesture);
}
void GltfModel::Draw(const float* viewProjection,double timeSeconds) {
    if (impl_) impl_->Draw(viewProjection,timeSeconds);
}
void GltfModel::Destroy() { if (impl_) impl_->Destroy(); }

} // namespace mrenv
