#pragma once

#include <memory>
#include <string>

namespace mrenv {

class GltfModel {
public:
    GltfModel();
    ~GltfModel();

    GltfModel(const GltfModel&) = delete;
    GltfModel& operator=(const GltfModel&) = delete;

    bool Load(const std::string& path);
    bool IsLoaded() const;
    void SetMovementSpeed(float metersPerSecond);
    void SetGesture(const std::string& gesture);
    void Draw(const float* viewProjection, double timeSeconds);
    void Destroy();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace mrenv
