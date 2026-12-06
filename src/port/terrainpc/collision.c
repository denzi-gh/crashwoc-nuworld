#include <math.h>

#include "port/terrainpc/nuterrpc.h"

/* The game can unmask FP exceptions on the calling thread. Keep arithmetic
   behind its zero-denominator checks even when the result would be discarded. */
#if defined(__clang__)
#pragma STDC FENV_ACCESS ON
#endif

typedef struct Vec {
    double v[3];
} Vec;

static Vec vector(const float v[3])
{
    return (Vec){ { v[0], v[1], v[2] } };
}

static Vec add(Vec a, Vec b, double scale)
{
    for (int i = 0; i < 3; i++) {
        a.v[i] += b.v[i] * scale;
    }
    return a;
}

static double dot(Vec a, Vec b)
{
    return a.v[0] * b.v[0] + a.v[1] * b.v[1] + a.v[2] * b.v[2];
}

static Vec cross(Vec a, Vec b)
{
    return (Vec){ { a.v[1] * b.v[2] - a.v[2] * b.v[1], a.v[2] * b.v[0] - a.v[0] * b.v[2],
                     a.v[0] * b.v[1] - a.v[1] * b.v[0] } };
}

static Vec scale(Vec v, double s)
{
    return (Vec){ { v.v[0] * s, v.v[1] * s, v.v[2] * s } };
}

static Vec unit(Vec v)
{
    double length = sqrt(dot(v, v));
    if (length == 0) {
        v = (Vec){ { 1, 0, 0 } };
        length = 1;
    }
    return scale(v, 1 / length);
}

static Vec support_local(const NUTERRPCSHAPE_s *shape, Vec dir)
{
    const float *size = shape->size;
    if (shape->kind == NUTERRPC_BOX) {
        return (Vec){ { copysign(size[0], dir.v[0]), copysign(size[1], dir.v[1]), copysign(size[2], dir.v[2]) } };
    }
    if (shape->kind == NUTERRPC_CYLINDER) {
        double radial = hypot(dir.v[0], dir.v[2]);
        double factor = size[0] / (radial > 0 ? radial : 1);
        return (Vec){ { factor * dir.v[0], copysign(size[1], dir.v[1]), factor * dir.v[2] } };
    }
    Vec point = scale(unit(dir), size[0]);
    if (shape->kind == NUTERRPC_CAPSULE) {
        point.v[1] += copysign(size[1], dir.v[1]);
    }
    return point;
}

void NuTerrPCShapeExtent(const NUTERRPCSHAPE_s *shape, const NUTERRPCPOSE_s *pose, float extent[3])
{
    for (int i = 0; i < 3; i++) {
        Vec dir = { { pose->axis[0][i], pose->axis[1][i], pose->axis[2][i] } };
        extent[i] = (float)dot(dir, support_local(shape, dir));
    }
}

static double distance_local(const NUTERRPCSHAPE_s *shape, Vec point, Vec *normal)
{
    const float *size = shape->size;
    if (shape->kind == NUTERRPC_SPHERE || shape->kind == NUTERRPC_CAPSULE) {
        point.v[1] -= fmin(size[1], fmax(-size[1], point.v[1]));
        *normal = unit(point);
        return sqrt(dot(point, point)) - size[0];
    }

    if (shape->kind == NUTERRPC_CYLINDER) {
        double radial = hypot(point.v[0], point.v[2]);
        double side = radial - size[0], cap = fabs(point.v[1]) - size[1];
        Vec outward = unit((Vec){ { point.v[0], 0, point.v[2] } });
        Vec vertical = { { 0, copysign(1, point.v[1]), 0 } };
        if (side > 0 && cap > 0) {
            double distance = hypot(side, cap);
            *normal = add(scale(outward, side / distance), vertical, cap / distance);
            return distance;
        }
        *normal = side >= cap ? outward : vertical;
        return fmax(side, cap);
    }

    Vec outside = { 0 };
    int nearest = 0;
    for (int i = 0; i < 3; i++) {
        if (fabs(point.v[i]) - size[i] > fabs(point.v[nearest]) - size[nearest]) {
            nearest = i;
        }
        outside.v[i] = point.v[i] - fmin(size[i], fmax(-size[i], point.v[i]));
    }
    double distance = sqrt(dot(outside, outside));
    if (distance > 0) {
        *normal = scale(outside, 1 / distance);
        return distance;
    }
    *normal = (Vec){ 0 };
    normal->v[nearest] = copysign(1, point.v[nearest]);
    return fabs(point.v[nearest]) - size[nearest];
}

/* Try the orthogonal projection onto a simplex face, then keep it only if its
   barycentric weights put the projection on that face. */
static bool project(const Vec vertex[4], const int index[4], int n, Vec *point)
{
    Vec a = vertex[index[0]];
    Vec edge[3];
    double w[3];
    for (int i = 0; i < n - 1; i++) {
        edge[i] = add(vertex[index[i + 1]], a, -1);
    }
    if (n == 2) {
        double denom = dot(edge[0], edge[0]);
        if (denom == 0) {
            return false;
        }
        w[0] = -dot(a, edge[0]) / denom;
    } else if (n == 3) {
        Vec axis = cross(edge[0], edge[1]);
        double denom = dot(axis, axis);
        if (denom == 0) {
            return false;
        }
        w[0] = dot(cross(edge[1], a), axis) / denom;
        w[1] = dot(cross(a, edge[0]), axis) / denom;
    } else if (n == 4) {
        Vec axis = cross(edge[1], edge[2]);
        double denom = dot(edge[0], axis);
        if (denom == 0) {
            return false;
        }
        w[0] = -dot(a, axis) / denom;
        w[1] = -dot(a, cross(edge[2], edge[0])) / denom;
        w[2] = -dot(a, cross(edge[0], edge[1])) / denom;
    }
    double first = 1;
    for (int i = 0; i < n - 1; i++) {
        if (w[i] < 0) {
            return false;
        }
        first -= w[i];
        a = add(a, edge[i], w[i]);
    }
    *point = n == 4 ? (Vec){ 0 } : a;
    return first >= 0;
}

static Vec closest_simplex(Vec vertex[4], int *count)
{
    Vec closest = vertex[0];
    double best = dot(closest, closest);
    unsigned keep = 1;
    for (unsigned face = 2; face < (1u << *count); face++) {
        int index[4], n = 0;
        for (int i = 0; i < *count; i++) {
            if (face & (1u << i)) {
                index[n++] = i;
            }
        }
        Vec point;
        if (project(vertex, index, n, &point)) {
            double distance = dot(point, point);
            if (distance < best) {
                closest = point;
                best = distance;
                keep = face;
            }
        }
    }
    int n = 0;
    for (int i = 0; i < *count; i++) {
        if (keep & (1u << i)) {
            vertex[n++] = vertex[i];
        }
    }
    *count = n;
    return closest;
}

/* GJK point distance for the affine case (an actor with a scaled Y axis or
   a special with scale). Use the support plane for conservative advancement. */
static double affine_gap(const NUTERRPCSHAPE_s *shape, const Vec axis[3], Vec point, Vec *normal)
{
    Vec vertex[4];
    Vec dir = unit(point);
    Vec closest = point;
    int count = 0;
    double lower = 0;
    for (int k = 0; k < 48; k++) {
        Vec local = support_local(shape, (Vec){ { dot(axis[0], dir), dot(axis[1], dir), dot(axis[2], dir) } });
        Vec support = scale(point, -1);
        for (int i = 0; i < 3; i++) {
            support = add(support, axis[i], local.v[i]);
        }
        lower = -dot(support, dir);
        double upper = sqrt(dot(closest, closest));
        if (count && upper - lower <= 1e-8 * fmax(1, upper)) {
            break;
        }
        vertex[count++] = support;
        closest = closest_simplex(vertex, &count);
        if (dot(closest, closest) <= 1e-18 || count == 4) {
            return 0;
        }
        if (k < 47) {
            dir = scale(unit(closest), -1);
        }
    }
    *normal = dir;
    return fmax(0, lower);
}

bool NuTerrPCShapeSweep(const NUTERRPCSHAPE_s *shape, const NUTERRPCPOSE_s *pose, const float start[3],
                        const float move[3], float radius, float before, NUTERRPCCONTACT_s *contact)
{
    Vec axis[3] = { vector(pose->axis[0]), vector(pose->axis[1]), vector(pose->axis[2]) };
    Vec inverse[3] = { cross(axis[1], axis[2]), cross(axis[2], axis[0]), cross(axis[0], axis[1]) };
    double determinant = dot(axis[0], inverse[0]);
    if (!isfinite(determinant) || determinant == 0 || before <= 0) {
        return false;
    }
    bool rigid = true;
    for (int i = 0; i < 3; i++) {
        inverse[i] = scale(inverse[i], 1 / determinant);
        for (int j = i; j < 3; j++) {
            rigid &= fabs(dot(axis[i], axis[j]) - (i == j)) < 1e-6;
        }
    }
    Vec origin = add(vector(start), vector(pose->origin), -1);
    Vec velocity = vector(move);
    double t = 0;
    for (int step = 0; step < 48; step++) {
        Vec point = add(origin, velocity, t), local_normal;
        Vec local = { { dot(inverse[0], point), dot(inverse[1], point), dot(inverse[2], point) } };
        double distance = distance_local(shape, local, &local_normal);
        Vec normal = { 0 };
        for (int i = 0; i < 3; i++) {
            normal = add(normal, inverse[i], local_normal.v[i]);
        }
        if (radius > 0 && !rigid && distance > 0) {
            distance = affine_gap(shape, axis, point, &normal);
        } else {
            distance /= sqrt(dot(normal, normal));
            normal = unit(normal);
        }
        const double gap = distance - radius;
        const double closing = -dot(velocity, normal);
        if (gap <= 1e-6) {
            if (!t && gap >= -1e-6 && closing <= 0) {
                return false;
            }
            *contact = (NUTERRPCCONTACT_s){
                .time = (float)t,
                .normal = { (float)normal.v[0], (float)normal.v[1], (float)normal.v[2] },
                .overlap = !t && gap < -1e-6,
            };
            return true;
        }
        if (closing <= 0) {
            return false;
        }
        t += gap / closing;
        if (t > 1 || t >= before) {
            return false;
        }
    }
    return false;
}

bool NuTerrPCWallSweep(const float a[3], const float b[3], const float start[3], const float move[3],
                      float radius, float before, NUTERRPCCONTACT_s *contact)
{
    const double dx = (double)b[0] - a[0], dz = (double)b[2] - a[2];
    const double length = hypot(dx, dz);
    if (length == 0 || before <= 0) {
        return false;
    }
    const double ux = dx / length, uz = dz / length;
    const double nx = uz, nz = -ux;
    if (nx * ((double)start[0] - a[0]) + nz * ((double)start[2] - a[2]) < 0) {
        return false;
    }

    double t = 0;
    for (int step = 0; step < 32; step++) {
        double x = start[0] + t * move[0] - a[0];
        double y = start[1] + t * move[1];
        double z = start[2] + t * move[2] - a[2];
        const double along = fmin(length, fmax(0, x * ux + z * uz));
        x -= along * ux;
        z -= along * uz;
        if (!isnan(a[1]) && y < a[1]) {
            y -= a[1];
        } else if (!isnan(b[1]) && y > b[1]) {
            y -= b[1];
        } else {
            y = 0;
        }
        const double distance = sqrt(x * x + y * y + z * z);
        if (distance == 0) {
            x = nx;
            z = nz;
        }
        const double inv_distance = 1 / (distance > 0 ? distance : 1);
        const double closing = -(x * move[0] + y * move[1] + z * move[2]) * inv_distance;
        const double gap = distance - radius;
        if (gap <= 1e-6) {
            if (nx * x + nz * z < -1e-6 || (t == 0 && gap >= -1e-6 && closing <= 0)) {
                return false;
            }
            *contact = (NUTERRPCCONTACT_s){
                .time = (float)t,
                .normal = { (float)(x * inv_distance), (float)(y * inv_distance), (float)(z * inv_distance) },
                .overlap = t == 0 && gap < -1e-6,
            };
            return true;
        }
        if (closing <= 0) {
            return false;
        }
        t += gap / closing;
        if (t > 1 || t >= before) {
            return false;
        }
    }
    return false;
}
