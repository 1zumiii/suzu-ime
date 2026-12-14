// Modified from llama.cpp b11632 src/models/gpt2.cpp (MIT License, Copyright (c) 2023-2026 The ggml authors; see LICENSE).
// Adds the Suzu differential attention path; standard GPT-2 models run unchanged.

#include "models.h"

#include <cmath>
#include <cstdlib>

namespace {

// Suzu differential attention: dst[d, h, t] = kqv[d, 2h, t] - sigmoid(lam[h, t]) * kqv[d, 2h+1, t]
static void diff_attn_v2_combine_cb(struct ggml_tensor * dst, int ith, int nth, void * /*userdata*/) {
    const struct ggml_tensor * kqv = dst->src[0]; // [head_dim * 2 * n_head_kv, n_tokens] (F32, contiguous)
    const struct ggml_tensor * lam = dst->src[1]; // [n_head_kv, n_tokens] (F32, contiguous or row-strided)

    const int64_t n_head_kv = lam->ne[0];
    const int64_t n_tokens  = dst->ne[1];
    const int64_t head_dim  = dst->ne[0] / n_head_kv;
    const int64_t total     = n_tokens * n_head_kv;

    const int64_t i0 = (total * ith) / nth;
    const int64_t i1 = (total * (ith + 1)) / nth;

    const size_t kqv_nb1 = kqv->nb[1];
    const size_t lam_nb1 = lam->nb[1];
    const size_t dst_nb1 = dst->nb[1];

    for (int64_t idx = i0; idx < i1; ++idx) {
        const int64_t t = idx / n_head_kv;
        const int64_t h = idx % n_head_kv;

        const float * lam_row = (const float *)((const char *)lam->data + t * lam_nb1);
        const float g = 1.0f / (1.0f + expf(-lam_row[h]));

        const float * kqv_row = (const float *)((const char *)kqv->data + t * kqv_nb1);
        const float * a1 = kqv_row + (2 * h) * head_dim;
        const float * a2 = a1 + head_dim;

        float * out = (float *)((char *)dst->data + t * dst_nb1) + h * head_dim;
        for (int64_t d = 0; d < head_dim; ++d) {
            out[d] = a1[d] - g * a2[d];
        }
    }
}

// The fused combine is a CPU callback (GGML_OP_CUSTOM). GPU backends cannot run it, so a layer placed on a GPU
// uses standard ops instead; otherwise every layer would bounce back to the CPU. SUZU_DIFF_V2_FUSED_COMBINE=0
// forces standard ops everywhere (for comparisons).
static bool use_fused_diff_combine(const llama_model & model, int il) {
    const char * env = std::getenv("SUZU_DIFF_V2_FUSED_COMBINE");
    if (env && env[0] == '0' && env[1] == '\0') return false;
    ggml_backend_dev_t dev = model.dev_layer(il);
    return dev == nullptr || ggml_backend_dev_type(dev) == GGML_BACKEND_DEVICE_TYPE_CPU;
}

}  // namespace

void llama_model_gpt2::load_arch_hparams(llama_model_loader & ml) {
    ml.get_key(LLM_KV_ATTENTION_LAYERNORM_EPS, hparams.f_norm_eps);

    switch (hparams.n_layer()) {
        case 12: type = LLM_TYPE_SMALL; break;
        case 24: type = LLM_TYPE_MEDIUM; break;
        case 36: type = LLM_TYPE_LARGE; break;
        case 48: type = LLM_TYPE_XL; break;
        default: type = LLM_TYPE_UNKNOWN;
    }
}

void llama_model_gpt2::load_arch_tensors(llama_model_loader & ml) {
    LLAMA_LOAD_LOCALS;

    tok_embd = create_tensor(tn(LLM_TENSOR_TOKEN_EMBD, "weight"), {n_embd, n_vocab}, 0);
    pos_embd = create_tensor(tn(LLM_TENSOR_POS_EMBD,   "weight"), {n_embd, n_ctx_train}, 0);

    // output
    output_norm   = create_tensor(tn(LLM_TENSOR_OUTPUT_NORM, "weight"), {n_embd}, 0);
    output_norm_b = create_tensor(tn(LLM_TENSOR_OUTPUT_NORM, "bias"),   {n_embd}, 0);
    output        = create_tensor(tn(LLM_TENSOR_OUTPUT,      "weight"), {n_embd, n_vocab}, TENSOR_NOT_REQUIRED);

    // if output is NULL, init from the input tok embed
    if (output == NULL) {
        output = create_tensor(tn(LLM_TENSOR_TOKEN_EMBD, "weight"), {n_embd, n_vocab}, TENSOR_DUPLICATED);
    }

    for (int i = 0; i < n_layer; ++i) {
        auto & layer = layers[i];

        layer.attn_norm   = create_tensor(tn(LLM_TENSOR_ATTN_NORM,   "weight", i), {n_embd}, 0);
        layer.attn_norm_b = create_tensor(tn(LLM_TENSOR_ATTN_NORM,   "bias", i),   {n_embd}, 0);

        const int64_t n_embd_q = hparams.n_embd_head_k() * hparams.n_head(i);
        const int64_t n_qkv_base = n_embd_q + 2*n_embd_gqa;
        const int64_t n_lam_pad  = GGML_PAD(hparams.n_head_kv(i), 32);

        // Suzu differential attention: QKV weight may carry the lambda rows (padded to 32), or a separate attn_gate
        const auto qkv_tn = tn(LLM_TENSOR_ATTN_QKV, "weight", i);
        const struct ggml_tensor * qkv_meta = ml.get_tensor_meta(qkv_tn.str().c_str());
        if (qkv_meta && qkv_meta->ne[1] == n_qkv_base + n_lam_pad) {
            layer.wqkv   = create_tensor(qkv_tn, {n_embd, n_qkv_base + n_lam_pad}, 0);
            layer.wqkv_b = create_tensor(tn(LLM_TENSOR_ATTN_QKV, "bias", i), {n_qkv_base + n_lam_pad}, 0);
        } else {
            layer.wqkv   = create_tensor(qkv_tn, {n_embd, n_qkv_base}, 0);
            layer.wqkv_b = create_tensor(tn(LLM_TENSOR_ATTN_QKV, "bias", i), {n_qkv_base}, 0);
            // optional lambda gate; absent in standard GPT-2 models
            layer.attn_v_gate   = create_tensor(tn(LLM_TENSOR_ATTN_GATE, "weight", i), {n_embd, hparams.n_head_kv(i)}, TENSOR_NOT_REQUIRED);
            layer.attn_v_gate_b = create_tensor(tn(LLM_TENSOR_ATTN_GATE, "bias", i),   {hparams.n_head_kv(i)}, TENSOR_NOT_REQUIRED);
        }

        layer.wo   = create_tensor(tn(LLM_TENSOR_ATTN_OUT, "weight", i), {n_embd, n_embd}, 0);
        layer.wo_b = create_tensor(tn(LLM_TENSOR_ATTN_OUT, "bias", i),   {n_embd}, 0);

        layer.ffn_norm   = create_tensor(tn(LLM_TENSOR_FFN_NORM, "weight", i), {n_embd}, 0);
        layer.ffn_norm_b = create_tensor(tn(LLM_TENSOR_FFN_NORM, "bias", i),   {n_embd}, 0);

        layer.ffn_down   = create_tensor(tn(LLM_TENSOR_FFN_DOWN, "weight", i), {n_ff, n_embd}, 0);
        layer.ffn_down_b = create_tensor(tn(LLM_TENSOR_FFN_DOWN, "bias", i),   {n_embd}, 0);

        layer.ffn_up     = create_tensor(tn(LLM_TENSOR_FFN_UP,   "weight", i), {n_embd, n_ff}, 0);
        layer.ffn_up_b   = create_tensor(tn(LLM_TENSOR_FFN_UP,   "bias", i),   {n_ff}, 0);
    }
}

std::unique_ptr<llm_graph_context> llama_model_gpt2::build_arch_graph(const llm_graph_params & params) const {
    return std::make_unique<graph>(*this, params);
}

llama_model_gpt2::graph::graph(const llama_model & model, const llm_graph_params & params) : llm_graph_context(params) {
    const int64_t n_embd_head = hparams.n_embd_head_v();

    GGML_ASSERT(n_embd_head == hparams.n_embd_head_k());

    ggml_tensor * cur;
    ggml_tensor * pos;
    ggml_tensor * inpL;

    inpL = build_inp_embd(model.tok_embd);

    // inp_pos - contains the positions
    ggml_tensor * inp_pos = build_inp_pos();

    auto * inp_attn = build_attn_inp_kv();

    pos = ggml_get_rows(ctx0, model.pos_embd, inp_pos);
    cb(pos, "pos_embd", -1);

    inpL = ggml_add(ctx0, inpL, pos);
    cb(inpL, "inpL", -1);

    ggml_tensor * inp_out_ids = build_inp_out_ids();

    for (int il = 0; il < n_layer; ++il) {
        cur = build_norm(inpL,
                model.layers[il].attn_norm,
                model.layers[il].attn_norm_b,
                LLM_NORM, il);
        cb(cur, "attn_norm", il);

        // self-attention
        {
            const int64_t n_embd_q = n_embd_head * n_head;
            const int64_t n_qkv_base = n_embd_q + 2 * n_embd_head * n_head_kv;
            const bool has_fused_lam = model.layers[il].wqkv && model.layers[il].wqkv->ne[1] > n_qkv_base;
            const bool is_diff_v2 = has_fused_lam || (model.layers[il].attn_v_gate != nullptr);

            ggml_tensor * Qcur = nullptr;
            ggml_tensor * Kcur = nullptr;
            ggml_tensor * Vcur = nullptr;
            ggml_tensor * lam_raw = nullptr;

            if (has_fused_lam) {
                ggml_tensor * qkv_lam = build_lora_mm(model.layers[il].wqkv, cur, model.layers[il].wqkv_s);
                if (model.layers[il].wqkv_b) {
                    qkv_lam = ggml_add(ctx0, qkv_lam, model.layers[il].wqkv_b);
                }
                const int64_t n_embd_k = n_embd_head * n_head_kv;
                Qcur = ggml_view_3d(ctx0, qkv_lam, n_embd_head, n_head, n_tokens,
                        ggml_row_size(qkv_lam->type, n_embd_head), qkv_lam->nb[1], 0);
                Kcur = ggml_view_3d(ctx0, qkv_lam, n_embd_head, n_head_kv, n_tokens,
                        ggml_row_size(qkv_lam->type, n_embd_head), qkv_lam->nb[1], ggml_row_size(qkv_lam->type, n_embd_q));
                Vcur = ggml_view_3d(ctx0, qkv_lam, n_embd_head, n_head_kv, n_tokens,
                        ggml_row_size(qkv_lam->type, n_embd_head), qkv_lam->nb[1], ggml_row_size(qkv_lam->type, n_embd_q + n_embd_k));
                lam_raw = ggml_view_2d(ctx0, qkv_lam, n_head_kv, n_tokens,
                        qkv_lam->nb[1], ggml_row_size(qkv_lam->type, n_qkv_base));
            } else {
                auto qkv_res = build_qkv(model.layers[il], cur, n_embd_head, n_head, n_head_kv, il);
                Qcur = qkv_res.q;
                Kcur = qkv_res.k;
                Vcur = qkv_res.v;
            }

            if (is_diff_v2) {
                // Suzu differential attention: 2h query heads over h KV heads
                GGML_ASSERT(n_head == 2 * n_head_kv);
                ggml_tensor * kqv = build_attn(inp_attn,
                        nullptr, nullptr, nullptr,
                        Qcur, Kcur, Vcur, nullptr, nullptr, nullptr, 1.0f/sqrtf(float(n_embd_head)), il);
                if (!lam_raw) {
                    lam_raw = ggml_mul_mat(ctx0, model.layers[il].attn_v_gate, cur);
                    if (model.layers[il].attn_v_gate_b) {
                        lam_raw = ggml_add(ctx0, lam_raw, model.layers[il].attn_v_gate_b);
                    }
                }
                ggml_tensor * diff = nullptr;
                if (use_fused_diff_combine(model, il)) {
                    ggml_tensor * args[2] = { kqv, lam_raw };
                    diff = ggml_custom_4d(ctx0, GGML_TYPE_F32, n_embd_head * n_head_kv, n_tokens, 1, 1,
                            args, 2, diff_attn_v2_combine_cb, GGML_N_TASKS_MAX, nullptr);
                } else {
                    ggml_tensor * kqv_4d = ggml_reshape_4d(ctx0, kqv, n_embd_head, 2, n_head_kv, n_tokens);
                    ggml_tensor * attn1 = ggml_cont(ctx0, ggml_view_4d(ctx0, kqv_4d, n_embd_head, 1, n_head_kv, n_tokens,
                            kqv_4d->nb[1], kqv_4d->nb[2], kqv_4d->nb[3], 0));
                    ggml_tensor * attn2 = ggml_cont(ctx0, ggml_view_4d(ctx0, kqv_4d, n_embd_head, 1, n_head_kv, n_tokens,
                            kqv_4d->nb[1], kqv_4d->nb[2], kqv_4d->nb[3], kqv_4d->nb[1]));
                    ggml_tensor * lam = ggml_reshape_4d(ctx0, ggml_sigmoid(ctx0, ggml_cont(ctx0, lam_raw)), 1, 1, n_head_kv, n_tokens);
                    diff = ggml_sub(ctx0, attn1, ggml_mul(ctx0, attn2, lam));
                    diff = ggml_reshape_2d(ctx0, diff, n_embd_head * n_head_kv, n_tokens);
                }
                cur = build_lora_mm(model.layers[il].wo, diff, model.layers[il].wo_s);
                if (model.layers[il].wo_b) {
                    cur = ggml_add(ctx0, cur, model.layers[il].wo_b);
                }
            } else {
                cur = build_attn(inp_attn,
                        model.layers[il].wo, model.layers[il].wo_b, model.layers[il].wo_s,
                        Qcur, Kcur, Vcur, nullptr, nullptr, nullptr, 1.0f/sqrtf(float(n_embd_head)), il);
            }
        }

        if (il == n_layer - 1 && inp_out_ids) {
            cur  = ggml_get_rows(ctx0,  cur, inp_out_ids);
            inpL = ggml_get_rows(ctx0, inpL, inp_out_ids);
        }

        // add the input
        ggml_tensor * ffn_inp = ggml_add(ctx0, cur, inpL);
        cb(ffn_inp, "ffn_inp", il);

        // FF
        {
            cur = build_norm(ffn_inp,
                    model.layers[il].ffn_norm,
                    model.layers[il].ffn_norm_b,
                    LLM_NORM, il);
            cb(cur, "ffn_norm", il);

            cur = build_ffn(cur,
                    model.layers[il].ffn_up,   model.layers[il].ffn_up_b,   NULL,
                    NULL,                      NULL,                        NULL,
                    model.layers[il].ffn_down, model.layers[il].ffn_down_b, NULL,
                    NULL,
                    LLM_FFN_GELU, LLM_FFN_SEQ, il);
            cb(cur, "ffn_out", il);
        }

        cur = ggml_add(ctx0, cur, ffn_inp);

        cur = build_cvec(cur, il);
        cb(cur, "l_out", il);

        // input for next layer
        inpL = cur;
    }

    cur = build_norm(inpL,
            model.output_norm,
            model.output_norm_b,
            LLM_NORM, -1);

    cb(cur, "result_norm", -1);
    res->t_embd = cur;

    cur = build_lora_mm(model.output, cur, model.output_s);

    cb(cur, "result_output", -1);
    res->t_logits = cur;
}
