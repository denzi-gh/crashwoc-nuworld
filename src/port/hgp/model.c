/* What a model does with its file (docs/formats/hgp.md, 4.7 to 4.10): a vertex's influences as numbers, a pose's
   matrices, the numbered slots. */
#include "port/hgp/nuhgobjpc.h"

static uint32_t four(const NUHGOBJPCFORMAT_s *f, const uint8_t *vertex, uint8_t use_joints, uint8_t use_weights,
                     uint32_t *joints, float *weights)
{
    const NUGSCNPCELEMENT_s *ej = NuHGobjPCElement(f, use_joints), *ew = NuHGobjPCElement(f, use_weights);
    if (!ej || !ew) {
        return 0;
    }
    const uint8_t *j = vertex + ej->offset, *w = vertex + ew->offset;
    for (int i = 0; i < 4; i++) {
        joints[i] = ej->type == NUHGOBJPC_U16X4 ? NuCorePCRead16(j + 2 * i) : j[i];
        weights[i] = ew->type == NUGSCNPC_F32X4      ? NuCorePCReadF32(w + 4 * i)
                     : ew->type == NUGSCNPC_UNORM8X4 ? (float)w[i] / 255.0f
                                                     : (float)NuCorePCRead16(w + 2 * i) / 65535.0f;
    }
    return 4;
}

uint32_t NuHGobjPCInfluences(const NUHGOBJPC_s *model, const NUHGOBJPCPART_s *part, uint32_t vertex,
                             uint32_t joints[8], float weights[8])
{
    const NUHGOBJPCFORMAT_s *f = &model->formats[part->format];
    if (!part->stream[2]) {
        return 0;
    }
    const uint8_t *v = part->stream[2] + (size_t)vertex * f->stride[2];
    uint32_t n = four(f, v, NUHGOBJPC_USE_JOINTS, NUHGOBJPC_USE_WEIGHTS, joints, weights);
    return n + four(f, v, NUHGOBJPC_USE_JOINTS2, NUHGOBJPC_USE_WEIGHTS2, joints + n, weights + n);
}

uint32_t NuHGobjPCNormalJoint(const NUHGOBJPC_s *model, const NUHGOBJPCPART_s *part, uint32_t vertex)
{
    const NUHGOBJPCFORMAT_s *f = &model->formats[part->format];
    const NUGSCNPCELEMENT_s *e = part->stream[2] ? NuHGobjPCElement(f, NUHGOBJPC_USE_NORMAL_JOINT) : NULL;
    if (!e) {
        return NUHGOBJPC_NONE;
    }
    const uint8_t *q = part->stream[2] + (size_t)vertex * f->stride[2] + e->offset;
    return e->type == NUHGOBJPC_U16X4 ? NuCorePCRead16(q) : q[0];
}

void NuHGobjPCMul(const float a[12], const float b[12], float out[12])
{
    for (int r = 0; r < 4; r++) {
        for (int c = 0; c < 3; c++) {
            float v = a[r * 3] * b[c] + a[r * 3 + 1] * b[3 + c] + a[r * 3 + 2] * b[6 + c];
            out[r * 3 + c] = r == 3 ? v + b[9 + c] : v;
        }
    }
}

void NuHGobjPCPose(const NUHGOBJPC_s *model, const float *local, float *world, float *skin)
{
    for (uint32_t j = 0; j < model->joint_count; j++) {
        const NUHGOBJPCJOINT_s *joint = &model->joints[j];
        const float *l = local ? local + 12 * (size_t)j : joint->bind;
        float w[12];
        if (joint->parent == NUHGOBJPC_NONE) {
            memcpy(w, l, sizeof(w));
        } else {
            NuHGobjPCMul(l, world + 12 * (size_t)joint->parent, w);
        }
        memcpy(world + 12 * (size_t)j, w, sizeof(w));
        if (skin) {
            NuHGobjPCMul(joint->inverse_bind, w, skin + 12 * (size_t)j);
        }
    }
}

uint32_t NuHGobjPCRole(const NUHGOBJPC_s *model, uint8_t kind, uint32_t slot)
{
    for (uint32_t k = 0; k < model->role_count; k++) {
        if (model->roles[k].kind == kind && model->roles[k].slot == slot) {
            return model->roles[k].target;
        }
    }
    return NUHGOBJPC_NONE;
}

uint32_t NuHGobjPCJoint(const NUHGOBJPC_s *model, const char *name)
{
    for (uint32_t k = 0; k < model->joint_count; k++) {
        if (strcmp(model->joints[k].name, name) == 0) {
            return k;
        }
    }
    return NUHGOBJPC_NONE;
}
