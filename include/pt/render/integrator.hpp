#pragma once
#include "pt/math/color.hpp"
#include "pt/math/ray.hpp"

namespace pt {

class Sampler;

class Integrator {
public:
    // By reference: passed by value, the ray would be copied whole for the call, with loads wider than the stores that
    // have just written it. An integrator that walks a path keeps a ray of its own.
    [[nodiscard]] virtual Color radiance(const Ray& camera_ray, Sampler& sampler) const = 0;

protected:
    ~Integrator() = default;
};

} // namespace pt
