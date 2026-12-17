// Small 3D math for skeletons and skinning: vectors, quaternions and
// rigid transforms (rotation then translation).
#pragma once

#include <cmath>

namespace ts {

struct Vec3 {
    float x = 0, y = 0, z = 0;
    Vec3 operator+(const Vec3 &o) const { return { x + o.x, y + o.y, z + o.z }; }
    Vec3 operator-(const Vec3 &o) const { return { x - o.x, y - o.y, z - o.z }; }
    Vec3 operator*(float s) const { return { x * s, y * s, z * s }; }
    float dot(const Vec3 &o) const { return x * o.x + y * o.y + z * o.z; }
    Vec3 cross(const Vec3 &o) const { return { y * o.z - z * o.y, z * o.x - x * o.z, x * o.y - y * o.x }; }
    float length() const { return std::sqrt(dot(*this)); }
    Vec3 normalized() const
    {
        const float l = length();
        return l > 1e-9f ? *this * (1 / l) : Vec3{};
    }
};

struct Quat {
    float x = 0, y = 0, z = 0, w = 1;
    Quat operator*(const Quat &q) const   // this, then q applied first (Hamilton product)
    {
        return { w * q.x + x * q.w + y * q.z - z * q.y, w * q.y - x * q.z + y * q.w + z * q.x,
                 w * q.z + x * q.y - y * q.x + z * q.w, w * q.w - x * q.x - y * q.y - z * q.z };
    }
    Vec3 rotate(const Vec3 &v) const
    {
        const Vec3 u{ x, y, z };
        const Vec3 t = u.cross(v) * 2;
        return v + t * w + u.cross(t);
    }
    Quat normalized() const
    {
        const float l = std::sqrt(x * x + y * y + z * z + w * w);
        return l > 1e-9f ? Quat{ x / l, y / l, z / l, w / l } : Quat{};
    }
    // Spherical interpolation, the short way round.
    static Quat slerp(Quat a, Quat b, float t)
    {
        float d = a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w;
        if (d < 0) {
            b = { -b.x, -b.y, -b.z, -b.w };
            d = -d;
        }
        if (d > 0.9995f)
            return Quat{ a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t, a.w + (b.w - a.w) * t }
                .normalized();
        const float th = std::acos(d), s = std::sin(th);
        const float wa = std::sin((1 - t) * th) / s, wb = std::sin(t * th) / s;
        return { a.x * wa + b.x * wb, a.y * wa + b.y * wb, a.z * wa + b.z * wb, a.w * wa + b.w * wb };
    }
};

// A rigid transform: p -> rotation(p) + translation.
struct Transform {
    Quat rotation;
    Vec3 translation;
    Vec3 apply(const Vec3 &p) const { return rotation.rotate(p) + translation; }
    Vec3 apply_dir(const Vec3 &d) const { return rotation.rotate(d); }
    // This transform applied after `inner` (inner first).
    Transform operator*(const Transform &inner) const
    {
        return { (rotation * inner.rotation).normalized(), apply(inner.translation) };
    }
};

} // namespace ts
