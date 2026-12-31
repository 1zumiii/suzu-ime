// 精排各着色器共用。运算顺序与 model/refiner_ops.h 的通用写法相同。
#include "common.glsl"

const uint kHeads = 12, kProj = 3072, kFfn = 2048;
const uint kPersist = 67;                 // 每层先是记忆的格子，后面是这一批的行
const uint kSlots = kPersist + 96;
const float kEps = 1e-6;

// 输入缓冲的分区（按 uint 计），与 refiner_vulkan.cpp 的 In 对应
const uint kZero = 0, kFoldRows = 1;
const uint kIds = 16, kAnc = 112, kPathBegin = 496, kSteps = 592, kOrder = 688, kBranch = 784,
           kNeed = 896, kCommit = 1008, kFoldSlot = 1104, kFoldParent = 1168, kPath = 1232;
const uint kNone = 0xffffffffu;

// 十六路累加的合并次序
float total16(vec4 a, vec4 b, vec4 c, vec4 d) {
    precise vec4 v = (a + b) + (c + d);
    precise float t = (v.x + v.y) + (v.z + v.w);
    return t;
}

float silu(float x) { return div(x, 1.0 + vexp(-x)); }
float sigmoid(float x) { return div(1.0, 1.0 + vexp(-x)); }
float rms_scale(float sum, float n) { precise float m = div(sum, n) + kEps; return div(1.0, root(m)); }
