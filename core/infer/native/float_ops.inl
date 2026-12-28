// 浮点运算，按 8 路向量 V 写一遍，由各指令集的 .cpp 在定义好 V 之后包含进自己的命名空间。
// 各指令集的运算顺序相同，结果逐位一致。

// exp：Arm Optimized Routines 的多项式，误差约 2 ulp。输入截到 [-87, 88]，不处理溢出
inline V vexp(V x) {
    x = vmin(vmax(x, set1(-87.0f)), set1(88.0f));
    const V r = set1(0x1.8p23f);
    const V z = fmadd(x, set1(0x1.715476p+0f), r);
    const V n = sub(z, r);
    const V b = fnmadd(n, set1(0x1.7f7d1cp-20f), fnmadd(n, set1(0x1.62e4p-1f), x));
    const V k = pow2_bits(z);
    const V u = mul(b, b);
    const V p = fmadd(fmadd(set1(0x1.0e4020p-7f), b, set1(0x1.573e2ep-5f)), u,
                      fmadd(set1(0x1.555e66p-3f), b, set1(0x1.fffdb6p-2f)));
    const V j = fmadd(p, u, mul(set1(0x1.ffffecp-1f), b));
    return fmadd(j, k, k);
}

static void norm(const float * x, const float * w, const float * b, float eps, int n, float * out) {
    V s[4] = {set1(0), set1(0), set1(0), set1(0)};
    for (int i = 0; i < n; i += 32)
        for (int j = 0; j < 4; j++) s[j] = add(s[j], load(x + i + 8 * j));
    const V mean = set1(hsum(add(add(s[0], s[1]), add(s[2], s[3]))) / (float)n);
    for (auto & v : s) v = set1(0);
    for (int i = 0; i < n; i += 32)
        for (int j = 0; j < 4; j++) {
            const V y = sub(load(x + i + 8 * j), mean);
            s[j] = fmadd(y, y, s[j]);
        }
    const float var = hsum(add(add(s[0], s[1]), add(s[2], s[3]))) / (float)n;
    const V scale = set1(1.0f / std::sqrt(var + eps));
    for (int i = 0; i < n; i += 8)
        store(out + i, fmadd(mul(sub(load(x + i), mean), scale), load(w + i), load(b + i)));
}

static void add_to(float * y, const float * x, int n) {
    for (int i = 0; i < n; i += 8) store(y + i, add(load(y + i), load(x + i)));
}

static void embed(const Q8Block * row, const float * pos, int n, float * out) {
    for (int b = 0; b < n / kBlock; b++) {
        const V d = set1(half_to_float(row[b].d));
        for (int i = 0; i < kBlock; i += 8)
            store(out + b * kBlock + i, fmadd(load_i8(row[b].q + i), d, load(pos + b * kBlock + i)));
    }
}

// tanh 近似的 GELU：0.5x(1 + tanh(u)) = x / (1 + exp(-2u))，u = sqrt(2/pi) · x · (1 + 0.044715x²)
static void gelu(float * x, int n) {
    const V one = set1(1.0f), a = set1(0.044715f), c = set1(-2.0f * 0.79788456080286535587989211986876f);
    for (int i = 0; i < n; i += 8) {
        const V v = load(x + i);
        const V t = mul(mul(c, v), fmadd(mul(a, v), v, one));
        store(x + i, div(v, add(one, vexp(t))));
    }
}

static void to_half(const float * x, int n, half * out) {
    for (int i = 0; i < n; i += 8) store_half(out + i, load(x + i));
}

static void attend(const float * q, const half * k, const half * v, const int32_t * cells, int n, float * s, float * out) {
    V qv[kHeadDim / 8];
    for (int i = 0; i < kHeadDim / 8; i++) qv[i] = mul(load(q + 8 * i), set1(0.125f));   // 1 / sqrt(64)
    float peak = -INFINITY;
    for (int c = 0; c < n; c++) {
        const half * kc = k + (size_t)cells[c] * kHeadDim;
        V a = mul(qv[0], load_half(kc)), b = mul(qv[1], load_half(kc + 8));
        for (int i = 2; i < kHeadDim / 8; i += 2) {
            a = fmadd(qv[i], load_half(kc + 8 * i), a);
            b = fmadd(qv[i + 1], load_half(kc + 8 * i + 8), b);
        }
        s[c] = hsum(add(a, b));
        if (s[c] > peak) peak = s[c];
    }
    for (int c = n; c % 8; c++) s[c] = -INFINITY;   // 补齐到整向量；vexp 截断后约为 1e-38，不影响总和
    V total = set1(0);
    for (int c = 0; c < n; c += 8) {
        const V p = vexp(sub(load(s + c), set1(peak)));
        store(s + c, p);
        total = add(total, p);
    }
    const float inv = 1.0f / hsum(total);
    V o[kHeadDim / 8];
    for (auto & x : o) x = set1(0);
    for (int c = 0; c < n; c++) {
        const half * vc = v + (size_t)cells[c] * kHeadDim;
        const V p = set1(s[c]);
        for (int i = 0; i < kHeadDim / 8; i++) o[i] = fmadd(p, load_half(vc + 8 * i), o[i]);
    }
    for (int i = 0; i < kHeadDim / 8; i++) store(out + 8 * i, mul(o[i], set1(inv)));
}

static void diff(const float * a, const float * b, float lam, float * out) {
    float e[8];
    store(e, vexp(set1(-lam)));
    const V g = set1(1.0f / (1.0f + e[0]));
    for (int i = 0; i < kHeadDim; i += 8) store(out + i, fnmadd(g, load(b + i), load(a + i)));
}

static void normalizer(const float * x, int n, float * peak, double * lse) {
    float m = -1e30f;
    int i = 0;
    if (n >= 8) {
        V p = load(x);
        for (i = 8; i + 8 <= n; i += 8) p = vmax(p, load(x + i));
        float t[8];
        store(t, p);
        for (float v : t) if (v > m) m = v;
    }
    for (int j = i; j < n; j++) if (x[j] > m) m = x[j];
    // 分段用 float 累加、段间用 double，免得几千项累加丢精度
    double total = 0;
    for (i = 0; i < n;) {
        V s = set1(0);
        const int end = i + 256 < n ? i + 256 : n;
        for (; i < end; i += 8) {
            if (i + 8 <= n) { s = add(s, vexp(sub(load(x + i), set1(m)))); continue; }
            float t[8] = {}, e[8];
            for (int j = i; j < n; j++) t[j - i] = x[j] - m;
            store(e, vexp(load(t)));
            for (int j = i; j < n; j++) total += e[j - i];
        }
        total += hsum(s);
    }
    *peak = m;
    *lse = std::log(total);
}
