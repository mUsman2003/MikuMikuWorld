// Copyright (C) 2026 Kyle Chang (ported from next-sekai-editor-experiments)
// Licensed under the GNU AGPL-3.0-or-later; see Licenses/NextSekaiTempoDetect-AGPL-3.0-or-later.txt.
#include "TempoDetectEngine.h"
#include "TempoDetectAssets.h"

#include <glad/glad.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace MikuMikuWorld::TempoDetect
{
	namespace
	{
		constexpr int MAX_TEX_SIZE = 2048;
		constexpr int STRIP_HEIGHT = 1024;
		constexpr int W4 = TD_MODEL_WIDTH / 4; // 64
		constexpr int POS_STRETCH = 256;
		constexpr int HEAD_DIM = 32;
		constexpr int HEAD_DIM4 = HEAD_DIM / 4; // 8
		constexpr int NUM_HEADS = TD_MODEL_WIDTH / HEAD_DIM; // 8
		constexpr float RMS_EPS = 1e-6f;
		constexpr float BN1D_EPS = 1e-5f;
		constexpr double PI = 3.14159265358979323846;

		// ---- Windowing & Stitching (windows.ts + protocol.ts) ----
		std::vector<std::pair<int, int>> nWindows(int nPos)
		{
			if (nPos <= TD_WINDOW_POSITIONS)
				return { { 0, nPos } };
			if (nPos <= (TD_WINDOW_POSITIONS * 3) / 2)
			{
				const int width = (2 * nPos + 2) / 3;
				return { { 0, width }, { nPos - width, nPos } };
			}
			std::vector<std::pair<int, int>> out;
			const int step = TD_WINDOW_POSITIONS / 2;
			for (int s = 0; s < nPos - TD_WINDOW_POSITIONS; s += step)
				out.push_back({ s, s + TD_WINDOW_POSITIONS });
			out.push_back({ nPos - TD_WINDOW_POSITIONS, nPos });
			return out;
		}

		std::vector<std::pair<int, int>> spansOf(int frames, int block = TD_BLOCK)
		{
			if (frames <= 0) return {};
			const int nPos = (frames + TD_STRIDE - 1) / TD_STRIDE;
			auto wins = nWindows(nPos);
			std::vector<std::pair<int, int>> spans;
			spans.reserve(wins.size());
			for (auto [p, q] : wins)
			{
				const int a = p * TD_STRIDE;
				const int b = std::min(frames, q * TD_STRIDE);
				if (b == frames)
				{
					const int s = ((a + block - 1) / block) * block;
					spans.push_back({ s, frames });
				}
				else
				{
					const int s = (a / block) * block;
					spans.push_back({ s, s + (b - a) });
				}
			}
			return spans;
		}

		std::vector<double> hannWeights(int n)
		{
			std::vector<double> out(static_cast<size_t>(n));
			const double denom = static_cast<double>(n + 1);
			for (int i = 0; i < n; ++i)
				out[static_cast<size_t>(i)] = 0.5 - 0.5 * std::cos((2.0 * PI * (i + 1)) / denom);
			return out;
		}

		struct WindowStitcher
		{
			int frames{ 0 };
			bool many{ false };
			std::vector<double> beat;
			std::vector<double> bar;
			std::vector<double> tempo;
			std::vector<double> wsum;

			void init(int nFrames, int windowCount)
			{
				frames = nFrames;
				many = windowCount > 1;
				beat.assign(static_cast<size_t>(nFrames), 0.0);
				bar.assign(static_cast<size_t>(nFrames), 0.0);
				tempo.assign(static_cast<size_t>(nFrames) * TD_TEMPO_CLASSES, 0.0);
				wsum.assign(static_cast<size_t>(nFrames), 0.0);
			}

			void addWindow(int from, int to, const std::vector<float>& wBeat, const std::vector<float>& wBar, const std::vector<float>& wCoarse, int coarseWidth)
			{
				const int len = to - from;
				std::vector<double> wt = many ? hannWeights(len) : std::vector<double>(static_cast<size_t>(len), 1.0);
				const int half = len / 2;
				if (many && from == 0)
					std::fill(wt.begin(), wt.begin() + half, 1.0);
				if (many && to == frames)
					std::fill(wt.begin() + half, wt.end(), 1.0);

				for (int i = 0; i < len; ++i)
				{
					const int f = from + i;
					const double w = wt[static_cast<size_t>(i)];
					beat[static_cast<size_t>(f)] += static_cast<double>(wBeat[static_cast<size_t>(i)]) * w;
					bar[static_cast<size_t>(f)] += static_cast<double>(wBar[static_cast<size_t>(i)]) * w;
					wsum[static_cast<size_t>(f)] += w;
					const int p = i / TD_STRIDE;
					double* dst = tempo.data() + static_cast<size_t>(f) * TD_TEMPO_CLASSES;
					const float* src = wCoarse.data() + static_cast<size_t>(p) * coarseWidth;
					for (int j = 0; j < TD_TEMPO_CLASSES; ++j)
						dst[j] += static_cast<double>(src[j]) * w;
				}
			}

			InferenceLogits finalize() const
			{
				InferenceLogits out;
				out.frames = frames;
				out.tempoFrames = frames / TD_STRIDE;
				out.beat.resize(static_cast<size_t>(frames));
				out.bar.resize(static_cast<size_t>(frames));
				std::vector<float> tempo50(static_cast<size_t>(frames) * TD_TEMPO_CLASSES);

				for (int i = 0; i < frames; ++i)
				{
					const double denom = std::max(wsum[static_cast<size_t>(i)], 1e-6);
					out.beat[static_cast<size_t>(i)] = static_cast<float>(beat[static_cast<size_t>(i)] / denom);
					out.bar[static_cast<size_t>(i)] = static_cast<float>(bar[static_cast<size_t>(i)] / denom);
					const double* src = tempo.data() + static_cast<size_t>(i) * TD_TEMPO_CLASSES;
					float* dst = tempo50.data() + static_cast<size_t>(i) * TD_TEMPO_CLASSES;
					for (int j = 0; j < TD_TEMPO_CLASSES; ++j)
						dst[j] = static_cast<float>(src[j] / denom);
				}

				// Downsample 50 fps tempo logits to 12.5 Hz coarse blocks (tempoFrames * 24)
				out.tempo.assign(static_cast<size_t>(out.tempoFrames) * TD_TEMPO_CLASSES, 0.0f);
				constexpr float invStride = 1.0f / static_cast<float>(TD_STRIDE);
				for (int m = 0; m < out.tempoFrames; ++m)
				{
					float* dst = out.tempo.data() + static_cast<size_t>(m) * TD_TEMPO_CLASSES;
					for (int sub = 0; sub < TD_STRIDE; ++sub)
					{
						const float* src = tempo50.data() + static_cast<size_t>(m * TD_STRIDE + sub) * TD_TEMPO_CLASSES;
						for (int c = 0; c < TD_TEMPO_CLASSES; ++c)
							dst[c] += src[c];
					}
					for (int c = 0; c < TD_TEMPO_CLASSES; ++c)
						dst[c] *= invStride;
				}
				return out;
			}
		};

		// ---- OpenGL 3.3 Core Shaders ----
		constexpr const char* VERTEX_SHADER = R"GLSL(#version 330 core
const vec2 POS[3] = vec2[3](vec2(-1.0, -1.0), vec2(3.0, -1.0), vec2(-1.0, 3.0));
void main() {
    gl_Position = vec4(POS[gl_VertexID], 0.0, 1.0);
}
)GLSL";

		constexpr const char* PROBE_FRAG = R"GLSL(#version 330 core
out vec4 fragColor;
void main() {
    fragColor = vec4(-3.25, 42.5, 0.125, 1024.0);
}
)GLSL";

		constexpr const char* STEM_CONV_FRAG = R"GLSL(#version 330 core
uniform sampler2D uMel;
uniform sampler2D uBnScale;
uniform sampler2D uBnShift;
uniform sampler2D uWeight;
uniform sampler2D uBias;
uniform int uL;
uniform int uS0;
uniform int uLead;
uniform int uEnd;
out vec4 fragColor;
float erfApprox(float x) {
    float s = x < 0.0 ? -1.0 : 1.0;
    float ax = abs(x);
    float t = 1.0 / (1.0 + 0.3275911 * ax);
    float poly = (((((1.061405429 * t - 1.453152027) * t) + 1.421413741) * t - 0.284496736) * t + 0.254829592) * t;
    return s * (1.0 - poly * exp(-ax * ax));
}
vec4 geluExact(vec4 v) {
    const float INV_SQRT2 = 0.7071067811865475;
    return 0.5 * v * vec4(
        1.0 + erfApprox(v.x * INV_SQRT2),
        1.0 + erfApprox(v.y * INV_SQRT2),
        1.0 + erfApprox(v.z * INV_SQRT2),
        1.0 + erfApprox(v.w * INV_SQRT2)
    );
}
void main() {
    int x = int(gl_FragCoord.x);
    int t = int(gl_FragCoord.y);
    int fOut = x / 8;
    int c4 = x - fOut * 8;
    vec4 acc = texelFetch(uBias, ivec2(c4, 0), 0);
    for (int kt = 0; kt < 3; kt++) {
        int ti = t + kt - 1;
        if (ti < 0 || ti >= uL) continue;
        int g = uS0 + ti;
        if (g < uLead || g >= uEnd) continue;
        vec4 mv = texelFetch(uMel, ivec2(fOut, ti), 0);
        vec4 sc = texelFetch(uBnScale, ivec2(fOut, 0), 0);
        vec4 sh = texelFetch(uBnShift, ivec2(fOut, 0), 0);
        vec4 bn = mv * sc + sh;
        acc += bn.x * texelFetch(uWeight, ivec2(c4, 0 * 3 + kt), 0);
        acc += bn.y * texelFetch(uWeight, ivec2(c4, 1 * 3 + kt), 0);
        acc += bn.z * texelFetch(uWeight, ivec2(c4, 2 * 3 + kt), 0);
        acc += bn.w * texelFetch(uWeight, ivec2(c4, 3 * 3 + kt), 0);
    }
    fragColor = geluExact(acc);
}
)GLSL";

		constexpr const char* BLOCK_CONV_FRAG = R"GLSL(#version 330 core
uniform sampler2D uIn;
uniform sampler2D uWeight;
uniform sampler2D uBias;
uniform int uInC4;
uniform int uOutC4;
uniform int uL;
uniform int uS0;
uniform int uLead;
uniform int uEnd;
out vec4 fragColor;
float erfApprox(float x) {
    float s = x < 0.0 ? -1.0 : 1.0;
    float ax = abs(x);
    float t = 1.0 / (1.0 + 0.3275911 * ax);
    float poly = (((((1.061405429 * t - 1.453152027) * t) + 1.421413741) * t - 0.284496736) * t + 0.254829592) * t;
    return s * (1.0 - poly * exp(-ax * ax));
}
vec4 geluExact(vec4 v) {
    const float INV_SQRT2 = 0.7071067811865475;
    return 0.5 * v * vec4(
        1.0 + erfApprox(v.x * INV_SQRT2),
        1.0 + erfApprox(v.y * INV_SQRT2),
        1.0 + erfApprox(v.z * INV_SQRT2),
        1.0 + erfApprox(v.w * INV_SQRT2)
    );
}
void main() {
    int x = int(gl_FragCoord.x);
    int t = int(gl_FragCoord.y);
    int fOut = x / uOutC4;
    int o4 = x - fOut * uOutC4;
    vec4 acc = texelFetch(uBias, ivec2(o4, 0), 0);
    for (int kt = 0; kt < 3; kt++) {
        int ti = t + kt - 1;
        if (ti < 0 || ti >= uL) continue;
        int g = uS0 + ti;
        if (g < uLead || g >= uEnd) continue;
        for (int kf = 0; kf < 2; kf++) {
            int fIn = fOut * 2 + kf;
            int inBaseX = fIn * uInC4;
            for (int ic4 = 0; ic4 < uInC4; ic4++) {
                vec4 xv = texelFetch(uIn, ivec2(inBaseX + ic4, ti), 0);
                int c0 = ic4 * 4;
                acc += xv.x * texelFetch(uWeight, ivec2(o4, ((c0 + 0) * 2 + kf) * 3 + kt), 0);
                acc += xv.y * texelFetch(uWeight, ivec2(o4, ((c0 + 1) * 2 + kf) * 3 + kt), 0);
                acc += xv.z * texelFetch(uWeight, ivec2(o4, ((c0 + 2) * 2 + kf) * 3 + kt), 0);
                acc += xv.w * texelFetch(uWeight, ivec2(o4, ((c0 + 3) * 2 + kf) * 3 + kt), 0);
            }
        }
    }
    fragColor = geluExact(acc);
}
)GLSL";

		constexpr const char* RMS_NORM_FRAG = R"GLSL(#version 330 core
uniform sampler2D uX;
uniform sampler2D uGamma;
uniform int uC4;
uniform float uEps;
out vec4 fragColor;
void main() {
    int x = int(gl_FragCoord.x);
    int y = int(gl_FragCoord.y);
    int group = x / uC4;
    int c4 = x - group * uC4;
    int base = group * uC4;
    float sumSq = 0.0;
    for (int i = 0; i < uC4; i++) {
        vec4 v = texelFetch(uX, ivec2(base + i, y), 0);
        sumSq += dot(v, v);
    }
    float invRms = inversesqrt(sumSq / float(uC4 * 4) + uEps);
    vec4 xv = texelFetch(uX, ivec2(x, y), 0);
    vec4 g = texelFetch(uGamma, ivec2(c4, 0), 0);
    fragColor = xv * invRms * g;
}
)GLSL";

		constexpr const char* LINEAR_FRAG = R"GLSL(#version 330 core
uniform sampler2D uX;
uniform sampler2D uW;
uniform sampler2D uBias;
uniform sampler2D uRes;
uniform int uInC4;
uniform int uOutC4;
uniform int uXRowOffset;
uniform int uResRowOffset;
uniform int uHasBias;
uniform int uGelu;
uniform int uHasRes;
out vec4 fragColor;
float erfApprox(float x) {
    float s = x < 0.0 ? -1.0 : 1.0;
    float ax = abs(x);
    float t = 1.0 / (1.0 + 0.3275911 * ax);
    float poly = (((((1.061405429 * t - 1.453152027) * t) + 1.421413741) * t - 0.284496736) * t + 0.254829592) * t;
    return s * (1.0 - poly * exp(-ax * ax));
}
vec4 geluExact(vec4 v) {
    const float INV_SQRT2 = 0.7071067811865475;
    return 0.5 * v * vec4(
        1.0 + erfApprox(v.x * INV_SQRT2),
        1.0 + erfApprox(v.y * INV_SQRT2),
        1.0 + erfApprox(v.z * INV_SQRT2),
        1.0 + erfApprox(v.w * INV_SQRT2)
    );
}
void main() {
    int x = int(gl_FragCoord.x);
    int y = int(gl_FragCoord.y);
    int group = x / uOutC4;
    int o4 = x - group * uOutC4;
    int xBase = group * uInC4;
    int xRow = y + uXRowOffset;
    vec4 acc = uHasBias != 0 ? texelFetch(uBias, ivec2(o4, 0), 0) : vec4(0.0);
    for (int k4 = 0; k4 < uInC4; k4++) {
        vec4 xv = texelFetch(uX, ivec2(xBase + k4, xRow), 0);
        int k = k4 * 4;
        acc += xv.x * texelFetch(uW, ivec2(o4, k + 0), 0);
        acc += xv.y * texelFetch(uW, ivec2(o4, k + 1), 0);
        acc += xv.z * texelFetch(uW, ivec2(o4, k + 2), 0);
        acc += xv.w * texelFetch(uW, ivec2(o4, k + 3), 0);
    }
    if (uGelu != 0) acc = geluExact(acc);
    if (uHasRes != 0) acc += texelFetch(uRes, ivec2(x, y + uResRowOffset), 0);
    fragColor = acc;
}
)GLSL";

		constexpr const char* FREQ_ATTN_FRAG = R"GLSL(#version 330 core
uniform sampler2D uQkv;
uniform sampler2D uGates;
uniform sampler2D uCos;
uniform sampler2D uSin;
uniform int uF;
uniform int uHeads;
out vec4 fragColor;
void main() {
    int x = int(gl_FragCoord.x);
    int t = int(gl_FragCoord.y);
    int c4 = uHeads * 8;
    int fQ = x / c4;
    int hd4 = x - fQ * c4;
    int h = hd4 / 8;
    int d4 = hd4 - h * 8;
    int qkvStride = 3 * c4;

    vec4 qRot[8];
    int qBase = fQ * qkvStride + h * 8;
    for (int i = 0; i < 8; i++) {
        vec4 qv = texelFetch(uQkv, ivec2(qBase + i, t), 0);
        vec4 cv = texelFetch(uCos, ivec2(i, fQ), 0);
        vec4 sv = texelFetch(uSin, ivec2(i, fQ), 0);
        qRot[i] = qv * cv + vec4(-qv.y, qv.x, -qv.w, qv.z) * sv;
    }

    float maxS = -3.402823e38;
    float sumExp = 0.0;
    vec4 acc = vec4(0.0);
    const float SCALE = 0.17677669529663687;

    for (int fK = 0; fK < 32; fK++) {
        if (fK >= uF) break;
        int kBase = fK * qkvStride + c4 + h * 8;
        float s = 0.0;
        for (int i = 0; i < 8; i++) {
            vec4 kv = texelFetch(uQkv, ivec2(kBase + i, t), 0);
            vec4 cv = texelFetch(uCos, ivec2(i, fK), 0);
            vec4 sv = texelFetch(uSin, ivec2(i, fK), 0);
            vec4 kRot = kv * cv + vec4(-kv.y, kv.x, -kv.w, kv.z) * sv;
            s += dot(qRot[i], kRot);
        }
        s *= SCALE;
        float nextMax = max(maxS, s);
        float oldScale = exp(maxS - nextMax);
        float w = exp(s - nextMax);
        int vX = fK * qkvStride + 2 * c4 + h * 8 + d4;
        vec4 vv = texelFetch(uQkv, ivec2(vX, t), 0);
        acc = acc * oldScale + w * vv;
        sumExp = sumExp * oldScale + w;
        maxS = nextMax;
    }

    vec4 gVec = texelFetch(uGates, ivec2(fQ, t), 0);
    float gVal = h == 0 ? gVec.x : (h == 1 ? gVec.y : (h == 2 ? gVec.z : gVec.w));
    float gate = 1.0 / (1.0 + exp(-gVal));
    fragColor = (acc / sumExp) * gate;
}
)GLSL";

		constexpr const char* ENC_CONCAT_LINEAR_FRAG = R"GLSL(#version 330 core
uniform sampler2D uBlk2;
uniform sampler2D uW;
uniform sampler2D uBias;
uniform int uCtx;
out vec4 fragColor;
void main() {
    int o4 = int(gl_FragCoord.x);
    int y = int(gl_FragCoord.y);
    int t = y + uCtx;
    vec4 acc = texelFetch(uBias, ivec2(o4, 0), 0);
    for (int c4 = 0; c4 < 64; c4++) {
        vec4 f0 = texelFetch(uBlk2, ivec2(0 * 64 + c4, t), 0);
        vec4 f1 = texelFetch(uBlk2, ivec2(1 * 64 + c4, t), 0);
        vec4 f2 = texelFetch(uBlk2, ivec2(2 * 64 + c4, t), 0);
        vec4 f3 = texelFetch(uBlk2, ivec2(3 * 64 + c4, t), 0);
        int cBase = c4 * 4;
        int k0 = (cBase + 0) * 4;
        acc += f0.x * texelFetch(uW, ivec2(o4, k0 + 0), 0);
        acc += f1.x * texelFetch(uW, ivec2(o4, k0 + 1), 0);
        acc += f2.x * texelFetch(uW, ivec2(o4, k0 + 2), 0);
        acc += f3.x * texelFetch(uW, ivec2(o4, k0 + 3), 0);
        int k1 = (cBase + 1) * 4;
        acc += f0.y * texelFetch(uW, ivec2(o4, k1 + 0), 0);
        acc += f1.y * texelFetch(uW, ivec2(o4, k1 + 1), 0);
        acc += f2.y * texelFetch(uW, ivec2(o4, k1 + 2), 0);
        acc += f3.y * texelFetch(uW, ivec2(o4, k1 + 3), 0);
        int k2 = (cBase + 2) * 4;
        acc += f0.z * texelFetch(uW, ivec2(o4, k2 + 0), 0);
        acc += f1.z * texelFetch(uW, ivec2(o4, k2 + 1), 0);
        acc += f2.z * texelFetch(uW, ivec2(o4, k2 + 2), 0);
        acc += f3.z * texelFetch(uW, ivec2(o4, k2 + 3), 0);
        int k3 = (cBase + 3) * 4;
        acc += f0.w * texelFetch(uW, ivec2(o4, k3 + 0), 0);
        acc += f1.w * texelFetch(uW, ivec2(o4, k3 + 1), 0);
        acc += f2.w * texelFetch(uW, ivec2(o4, k3 + 2), 0);
        acc += f3.w * texelFetch(uW, ivec2(o4, k3 + 3), 0);
    }
    fragColor = acc;
}
)GLSL";

		constexpr const char* STRIP_GATHER_FRAG = R"GLSL(#version 330 core
uniform sampler2D uStrip;
uniform sampler2D uStartVec;
uniform sampler2D uEndVec;
uniform int uStart;
uniform int uTotalRows;
uniform int uMaskValid;
uniform int uValidStart;
uniform int uValidEnd;
uniform int uAddStart;
uniform int uAddEnd;
uniform int uFirstPos;
uniform int uLastPos;
out vec4 fragColor;
void main() {
    int c4 = int(gl_FragCoord.x);
    int y = int(gl_FragCoord.y);
    int g = uStart + y;
    vec4 v = vec4(0.0);
    if (g >= 0 && g < uTotalRows) {
        if (uMaskValid == 0 || (g >= uValidStart && g < uValidEnd)) {
            int strip = g / 1024;
            int row = g - strip * 1024;
            v = texelFetch(uStrip, ivec2(strip * 64 + c4, row), 0);
        }
    }
    if (uAddStart != 0 && g == uFirstPos) v += texelFetch(uStartVec, ivec2(c4, 0), 0);
    if (uAddEnd != 0 && g == uLastPos) v += texelFetch(uEndVec, ivec2(c4, 0), 0);
    fragColor = v;
}
)GLSL";

		constexpr const char* STRIP_SCATTER_FRAG = R"GLSL(#version 330 core
uniform sampler2D uChunk;
uniform int uSrcRowOffset;
uniform int uCols4;
uniform int uDestColBase;
uniform int uMaskValid;
uniform int uGlobalRowBase;
uniform int uValidStart;
uniform int uValidEnd;
out vec4 fragColor;
void main() {
    int x = int(gl_FragCoord.x);
    int y = int(gl_FragCoord.y);
    int c4 = x - uDestColBase;
    int srcRow = y + uSrcRowOffset;
    if (uMaskValid != 0) {
        int g = uGlobalRowBase + srcRow;
        if (g < uValidStart || g >= uValidEnd) {
            fragColor = vec4(0.0);
            return;
        }
    }
    fragColor = texelFetch(uChunk, ivec2(c4, srcRow), 0);
}
)GLSL";

		constexpr const char* SLIDING_ATTN_FRAG = R"GLSL(#version 330 core
uniform sampler2D uQkv;
uniform sampler2D uGates;
uniform sampler2D uCos;
uniform sampler2D uSin;
uniform int uF0;
uniform int uValidStart;
uniform int uValidEnd;
uniform int uAbsoluteRope;
out vec4 fragColor;
void main() {
    int x = int(gl_FragCoord.x);
    int y = int(gl_FragCoord.y);
    int h = x / 8;
    int d4 = x - h * 8;
    int tile = y / 128;
    int q = y - tile * 128;
    int qRow = (tile + 1) * 128 + q;
    int qRopeRow = uAbsoluteRope != 0 ? qRow : (128 + q);

    vec4 qRot[8];
    int qBase = h * 8;
    for (int i = 0; i < 8; i++) {
        vec4 qv = texelFetch(uQkv, ivec2(qBase + i, qRow), 0);
        vec4 cv = texelFetch(uCos, ivec2(i, qRopeRow), 0);
        vec4 sv = texelFetch(uSin, ivec2(i, qRopeRow), 0);
        qRot[i] = qv * cv + vec4(-qv.y, qv.x, -qv.w, qv.z) * sv;
    }

    int tileKeyBase = tile * 128;
    int gMin = uF0 + tileKeyBase + q;
    int gMax = gMin + 256;
    bool hasAnyValid = max(gMin, uValidStart) <= min(gMax, uValidEnd - 1);

    float maxS = -3.402823e38;
    float sumExp = 0.0;
    vec4 acc = vec4(0.0);
    const float SCALE = 0.17677669529663687;
    int kBase = 64 + h * 8;
    int vX = 128 + h * 8 + d4;

    for (int off = 0; off <= 256; off++) {
        int kk = q + off;
        int kRow = tileKeyBase + kk;
        int gKey = uF0 + kRow;
        if (hasAnyValid && (gKey < uValidStart || gKey >= uValidEnd)) continue;
        int kRopeRow = uAbsoluteRope != 0 ? kRow : kk;
        float s = 0.0;
        for (int i = 0; i < 8; i++) {
            vec4 kv = texelFetch(uQkv, ivec2(kBase + i, kRow), 0);
            vec4 cv = texelFetch(uCos, ivec2(i, kRopeRow), 0);
            vec4 sv = texelFetch(uSin, ivec2(i, kRopeRow), 0);
            vec4 kRot = kv * cv + vec4(-kv.y, kv.x, -kv.w, kv.z) * sv;
            s += dot(qRot[i], kRot);
        }
        s *= SCALE;
        float nextMax = max(maxS, s);
        float oldScale = exp(maxS - nextMax);
        float w = exp(s - nextMax);
        vec4 vv = texelFetch(uQkv, ivec2(vX, kRow), 0);
        acc = acc * oldScale + w * vv;
        sumExp = sumExp * oldScale + w;
        maxS = nextMax;
    }

    vec4 gVec = texelFetch(uGates, ivec2(h / 4, y), 0);
    int rem = h - (h / 4) * 4;
    float gVal = rem == 0 ? gVec.x : (rem == 1 ? gVec.y : (rem == 2 ? gVec.z : gVec.w));
    float gate = 1.0 / (1.0 + exp(-gVal));
    fragColor = (acc / sumExp) * gate;
}
)GLSL";

		constexpr const char* DOWN_CONV_FRAG = R"GLSL(#version 330 core
uniform sampler2D uX;
uniform sampler2D uW;
uniform sampler2D uBias;
out vec4 fragColor;
void main() {
    int o4 = int(gl_FragCoord.x);
    int p = int(gl_FragCoord.y);
    vec4 acc = texelFetch(uBias, ivec2(o4, 0), 0);
    for (int k = 0; k < 8; k++) {
        int f = p * 4 + k;
        int wX = k * 64 + o4;
        for (int ic4 = 0; ic4 < 64; ic4++) {
            vec4 xv = texelFetch(uX, ivec2(ic4, f), 0);
            int ic = ic4 * 4;
            acc += xv.x * texelFetch(uW, ivec2(wX, ic + 0), 0);
            acc += xv.y * texelFetch(uW, ivec2(wX, ic + 1), 0);
            acc += xv.z * texelFetch(uW, ivec2(wX, ic + 2), 0);
            acc += xv.w * texelFetch(uW, ivec2(wX, ic + 3), 0);
        }
    }
    fragColor = acc;
}
)GLSL";

		constexpr const char* UP_CONV_T_FRAG = R"GLSL(#version 330 core
uniform sampler2D uZ;
uniform sampler2D uSkip;
uniform sampler2D uW;
uniform sampler2D uBias;
out vec4 fragColor;
void main() {
    int o4 = int(gl_FragCoord.x);
    int f = int(gl_FragCoord.y);
    int o = f + 6;
    int k0 = o - (o / 4) * 4;
    int p0 = (o - k0) / 4;
    int k1 = k0 + 4;
    int p1 = p0 - 1;
    int wX0 = k0 * 64 + o4;
    int wX1 = k1 * 64 + o4;
    vec4 acc = texelFetch(uBias, ivec2(o4, 0), 0) + texelFetch(uSkip, ivec2(o4, f), 0);
    for (int ic4 = 0; ic4 < 64; ic4++) {
        vec4 z0 = texelFetch(uZ, ivec2(ic4, p0), 0);
        vec4 z1 = texelFetch(uZ, ivec2(ic4, p1), 0);
        int ic = ic4 * 4;
        acc += z0.x * texelFetch(uW, ivec2(wX0, ic + 0), 0);
        acc += z0.y * texelFetch(uW, ivec2(wX0, ic + 1), 0);
        acc += z0.z * texelFetch(uW, ivec2(wX0, ic + 2), 0);
        acc += z0.w * texelFetch(uW, ivec2(wX0, ic + 3), 0);
        acc += z1.x * texelFetch(uW, ivec2(wX1, ic + 0), 0);
        acc += z1.y * texelFetch(uW, ivec2(wX1, ic + 1), 0);
        acc += z1.z * texelFetch(uW, ivec2(wX1, ic + 2), 0);
        acc += z1.w * texelFetch(uW, ivec2(wX1, ic + 3), 0);
    }
    fragColor = acc;
}
)GLSL";

		constexpr const char* BEAT_BAR_HEAD_FRAG = R"GLSL(#version 330 core
uniform sampler2D uX;
uniform sampler2D uW;
uniform sampler2D uBias;
out vec4 fragColor;
void main() {
    int y = int(gl_FragCoord.y);
    vec4 acc = texelFetch(uBias, ivec2(0, 0), 0);
    for (int k4 = 0; k4 < 64; k4++) {
        vec4 xv = texelFetch(uX, ivec2(k4, y), 0);
        int k = k4 * 4;
        acc += xv.x * texelFetch(uW, ivec2(0, k + 0), 0);
        acc += xv.y * texelFetch(uW, ivec2(0, k + 1), 0);
        acc += xv.z * texelFetch(uW, ivec2(0, k + 2), 0);
        acc += xv.w * texelFetch(uW, ivec2(0, k + 3), 0);
    }
    fragColor = vec4(acc.x + acc.y, acc.y, 0.0, 0.0);
}
)GLSL";

		// ---- Weight Packing ----
		struct PackedMat { int width{ 0 }, height{ 0 }; std::vector<float> data; };

		PackedMat packMatMulWeight(const std::vector<float>& src, int inDim, int outDim)
		{
			const int out4 = (outDim + 3) / 4;
			PackedMat m{ out4, inDim, std::vector<float>(static_cast<size_t>(inDim) * out4 * 4, 0.0f) };
			for (int r = 0; r < inDim; ++r)
			{
				const float* s = src.data() + static_cast<size_t>(r) * outDim;
				float* d = m.data.data() + static_cast<size_t>(r) * out4 * 4;
				for (int c = 0; c < outDim; ++c) d[c] = s[c];
			}
			return m;
		}

		PackedMat packVector(const std::vector<float>& src)
		{
			const int w = std::max(1, static_cast<int>((src.size() + 3) / 4));
			PackedMat m{ w, 1, std::vector<float>(static_cast<size_t>(w) * 4, 0.0f) };
			std::memcpy(m.data.data(), src.data(), src.size() * sizeof(float));
			return m;
		}

		PackedMat packStemConvWeight(const std::vector<float>& src)
		{
			PackedMat m{ 8, 12, std::vector<float>(12 * 8 * 4, 0.0f) };
			for (int oc = 0; oc < 32; ++oc)
				for (int kf = 0; kf < 4; ++kf)
					for (int kt = 0; kt < 3; ++kt)
						m.data[(kf * 3 + kt) * 32 + oc] = src[(oc * 4 + kf) * 3 + kt];
			return m;
		}

		PackedMat packBlockConvWeight(const std::vector<float>& src, int outC, int inC)
		{
			PackedMat m{ outC / 4, inC * 6, std::vector<float>(static_cast<size_t>(inC * 6) * outC, 0.0f) };
			for (int oc = 0; oc < outC; ++oc)
				for (int ic = 0; ic < inC; ++ic)
					for (int kf = 0; kf < 2; ++kf)
						for (int kt = 0; kt < 3; ++kt)
							m.data[static_cast<size_t>((ic * 2 + kf) * 3 + kt) * outC + oc] =
								src[static_cast<size_t>(((oc * inC + ic) * 2 + kf) * 3 + kt)];
			return m;
		}

		std::vector<float> packDownWeight(const std::vector<float>& src)
		{
			std::vector<float> out(256u * 512u * 4u, 0.0f);
			for (int oc = 0; oc < 256; ++oc)
			{
				const int o4 = oc >> 2;
				const int lane = oc & 3;
				for (int ic = 0; ic < 256; ++ic)
					for (int k = 0; k < 8; ++k)
						out[static_cast<size_t>((ic * 512 + k * 64 + o4) * 4 + lane)] =
							src[static_cast<size_t>((oc * 256 + ic) * 8 + k)];
			}
			return out;
		}

		std::vector<float> packUpWeight(const std::vector<float>& src)
		{
			std::vector<float> out(256u * 512u * 4u, 0.0f);
			for (int ic = 0; ic < 256; ++ic)
				for (int oc = 0; oc < 256; ++oc)
				{
					const int o4 = oc >> 2;
					const int lane = oc & 3;
					for (int k = 0; k < 8; ++k)
						out[static_cast<size_t>((ic * 512 + k * 64 + o4) * 4 + lane)] =
							src[static_cast<size_t>((ic * 256 + oc) * 8 + k)];
				}
			return out;
		}

		struct ScopedGLState
		{
			GLint drawFbo{ 0 }, readFbo{ 0 }, prog{ 0 }, vao{ 0 }, activeTex{ 0 };
			GLint viewport[4]{};
			GLint tex2D[5]{};
			GLboolean blend{ 0 }, depth{ 0 }, cull{ 0 }, scissor{ 0 }, dither{ 0 };
			GLint packAlign{ 4 }, unpackAlign{ 4 };

			ScopedGLState(GLuint ownVao, GLuint ownFbo)
			{
				glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &drawFbo);
				glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &readFbo);
				glGetIntegerv(GL_VIEWPORT, viewport);
				glGetIntegerv(GL_CURRENT_PROGRAM, &prog);
				glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &vao);
				glGetIntegerv(GL_ACTIVE_TEXTURE, &activeTex);
				for (int i = 0; i < 5; ++i)
				{
					glActiveTexture(GL_TEXTURE0 + i);
					glGetIntegerv(GL_TEXTURE_BINDING_2D, &tex2D[i]);
				}
				blend = glIsEnabled(GL_BLEND);
				depth = glIsEnabled(GL_DEPTH_TEST);
				cull = glIsEnabled(GL_CULL_FACE);
				scissor = glIsEnabled(GL_SCISSOR_TEST);
				dither = glIsEnabled(GL_DITHER);
				glGetIntegerv(GL_PACK_ALIGNMENT, &packAlign);
				glGetIntegerv(GL_UNPACK_ALIGNMENT, &unpackAlign);

				glDisable(GL_BLEND);
				glDisable(GL_DEPTH_TEST);
				glDisable(GL_CULL_FACE);
				glDisable(GL_SCISSOR_TEST);
				glDisable(GL_DITHER);
				glPixelStorei(GL_PACK_ALIGNMENT, 1);
				glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
				glBindVertexArray(ownVao);
				glBindFramebuffer(GL_FRAMEBUFFER, ownFbo);
			}

			~ScopedGLState()
			{
				glBindFramebuffer(GL_DRAW_FRAMEBUFFER, static_cast<GLuint>(drawFbo));
				glBindFramebuffer(GL_READ_FRAMEBUFFER, static_cast<GLuint>(readFbo));
				glViewport(viewport[0], viewport[1], viewport[2], viewport[3]);
				glUseProgram(static_cast<GLuint>(prog));
				glBindVertexArray(static_cast<GLuint>(vao));
				for (int i = 0; i < 5; ++i)
				{
					glActiveTexture(GL_TEXTURE0 + i);
					glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(tex2D[i]));
				}
				glActiveTexture(static_cast<GLenum>(activeTex));
				if (blend) glEnable(GL_BLEND); else glDisable(GL_BLEND);
				if (depth) glEnable(GL_DEPTH_TEST); else glDisable(GL_DEPTH_TEST);
				if (cull) glEnable(GL_CULL_FACE); else glDisable(GL_CULL_FACE);
				if (scissor) glEnable(GL_SCISSOR_TEST); else glDisable(GL_SCISSOR_TEST);
				if (dither) glEnable(GL_DITHER); else glDisable(GL_DITHER);
				glPixelStorei(GL_PACK_ALIGNMENT, packAlign);
				glPixelStorei(GL_UNPACK_ALIGNMENT, unpackAlign);
			}
		};

		struct GpuTex { GLuint tex{ 0 }; int width{ 0 }; int height{ 0 }; };
		struct ProgramBundle { GLuint program{ 0 }; std::unordered_map<std::string, GLint> uniforms; };

		enum class StageKind : int
		{
			InitWindow = 0,
			EncChunk = 1,
			PreLocal = 2,
			Down = 3,
			Trunk = 4,
			Up = 5,
			PostLocal = 6,
			FinalizeWindow = 7,
			AllDone = 8
		};
	}

	struct GLTempoInferenceSession::Impl
	{
		GLuint vao{ 0 };
		GLuint fbo{ 0 };
		std::unordered_map<std::string, ProgramBundle> programs;
		std::vector<GLuint> ownedTextures;

		const std::vector<float>* melPtr{ nullptr };
		std::vector<float> melCopy;
		int frames{ 0 };
		const ModelBundle* bundle{ nullptr };
		std::vector<std::pair<int, int>> spans;
		WindowStitcher stitcher;
		InferenceLogits finalLogits;

		int totalSteps{ 1 };
		int doneSteps{ 0 };

		// Current window state
		int winIdx{ 0 };
		int winFrom{ 0 }, winTo{ 0 }, winT{ 0 }, winTp{ 0 }, winNpos{ 0 };
		int winFrameStrips{ 0 }, winPosStrips{ 0 };
		bool winAtStart{ false }, winAtEnd{ false };
		int winFirst{ 0 }, winLast{ 0 };

		GpuTex stripA{}, stripB{}, stripZ{}, stripZ2{}, beatBarStrip{}, tempoStrip{};
		GpuTex srcStrip{}, dstStrip{}, skipStrip{}, freeStrip{}, zsStrip{}, zdStrip{};

		// Per-stage state
		StageKind stage{ StageKind::AllDone };
		int layerIdx{ 0 };
		int chunkPos{ 0 };

		// Cached stage GPU weights
		EncWeights encW{};
		struct UploadedEncBlock
		{
			int dim{ 0 }, freq{ 0 }, heads{ 0 };
			GpuTex attnGamma{}, qkvW{}, cos{}, sin{}, gateW{}, gateBias{}, outW{};
			GpuTex ffGamma{}, ff1W{}, ff1Bias{}, ff2W{}, ff2Bias{}, convW{}, convBias{};
		};
		GpuTex bnScaleTex{}, bnShiftTex{}, stemWTex{}, stemBiasTex{}, linWTex{}, linBiasTex{};
		std::vector<UploadedEncBlock> encBlocks;

		SlidingLayerWeights slW{};
		GpuTex slAttnGamma{}, slQkvW{}, slGateW{}, slGateBias{}, slOutW{};
		GpuTex slFfGamma{}, slFf1W{}, slFf1Bias{}, slFf2W{}, slFf2Bias{};
		GpuTex slStartVec{}, slEndVec{}, slOutNormGamma{}, slBeatBarW{}, slBeatBarBias{};
		GpuTex slTrunkNormGamma{}, slTempoW{}, slTempoBias{}, slLocalCos{}, slLocalSin{};

		GpuTex convWTex{}, convBiasTex{};
		bool initialized{ false };
		bool disposed{ false };

		GLuint compileShader(GLenum type, const char* src, std::string& outError)
		{
			GLuint s = glCreateShader(type);
			glShaderSource(s, 1, &src, nullptr);
			glCompileShader(s);
			GLint ok = 0;
			glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
			if (!ok)
			{
				char log[2048]{};
				glGetShaderInfoLog(s, sizeof(log), nullptr, log);
				glDeleteShader(s);
				outError = std::string("OpenGL shader compile failed: ") + log;
				return 0;
			}
			return s;
		}

		bool compileProgram(const char* name, const char* fragSrc, std::string& outError)
		{
			GLuint vs = compileShader(GL_VERTEX_SHADER, VERTEX_SHADER, outError);
			if (!vs) return false;
			GLuint fs = compileShader(GL_FRAGMENT_SHADER, fragSrc, outError);
			if (!fs) { glDeleteShader(vs); return false; }
			GLuint p = glCreateProgram();
			glAttachShader(p, vs);
			glAttachShader(p, fs);
			glLinkProgram(p);
			glDeleteShader(vs);
			glDeleteShader(fs);
			GLint ok = 0;
			glGetProgramiv(p, GL_LINK_STATUS, &ok);
			if (!ok)
			{
				char log[2048]{};
				glGetProgramInfoLog(p, sizeof(log), nullptr, log);
				glDeleteProgram(p);
				outError = std::string("OpenGL program link failed (") + name + "): " + log;
				return false;
			}
			programs[name] = ProgramBundle{ p, {} };
			return true;
		}

		GpuTex createTex(int width, int height, const float* data, std::string& outError)
		{
			if (width <= 0 || height <= 0 || width > MAX_TEX_SIZE || height > MAX_TEX_SIZE)
			{
				outError = "Tempo detection texture dimensions out of range.";
				return {};
			}
			GLuint t = 0;
			glGenTextures(1, &t);
			ownedTextures.push_back(t);
			glBindTexture(GL_TEXTURE_2D, t);
			glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
			glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
			glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
			glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
			glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32F, width, height, 0, GL_RGBA, GL_FLOAT, data);
			return GpuTex{ t, width, height };
		}

		void delTex(GpuTex& gt)
		{
			if (gt.tex == 0) return;
			auto it = std::find(ownedTextures.begin(), ownedTextures.end(), gt.tex);
			if (it != ownedTextures.end()) ownedTextures.erase(it);
			glDeleteTextures(1, &gt.tex);
			gt = {};
		}

		ProgramBundle& useProg(const char* name)
		{
			auto& b = programs.at(name);
			glUseProgram(b.program);
			return b;
		}

		GLint loc(ProgramBundle& b, const char* name)
		{
			auto it = b.uniforms.find(name);
			if (it != b.uniforms.end()) return it->second;
			GLint l = glGetUniformLocation(b.program, name);
			b.uniforms[name] = l;
			return l;
		}

		void bindTex(ProgramBundle& b, const char* name, int unit, const GpuTex& gt)
		{
			glActiveTexture(GL_TEXTURE0 + unit);
			glBindTexture(GL_TEXTURE_2D, gt.tex);
			glUniform1i(loc(b, name), unit);
		}

		void setInt(ProgramBundle& b, const char* name, int v) { glUniform1i(loc(b, name), v); }
		void setFloat(ProgramBundle& b, const char* name, float v) { glUniform1f(loc(b, name), v); }

		void renderFull(const GpuTex& target)
		{
			glBindFramebuffer(GL_FRAMEBUFFER, fbo);
			glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, target.tex, 0);
			glViewport(0, 0, target.width, target.height);
			glDrawArrays(GL_TRIANGLES, 0, 3);
		}

		void scatterChunkToStrip(const GpuTex& chunk, const GpuTex& strip, int destStartRow, int rowCount, int cols4, bool maskValid, int validStart, int validEnd)
		{
			auto& p = useProg("stripScatter");
			bindTex(p, "uChunk", 0, chunk);
			setInt(p, "uCols4", cols4);
			setInt(p, "uMaskValid", maskValid ? 1 : 0);
			setInt(p, "uGlobalRowBase", destStartRow);
			setInt(p, "uValidStart", validStart);
			setInt(p, "uValidEnd", validEnd);

			glBindFramebuffer(GL_FRAMEBUFFER, fbo);
			glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, strip.tex, 0);

			int written = 0;
			while (written < rowCount)
			{
				const int globalRow = destStartRow + written;
				const int s = globalRow / STRIP_HEIGHT;
				const int y0 = globalRow - s * STRIP_HEIGHT;
				const int h = std::min(rowCount - written, STRIP_HEIGHT - y0);
				const int x0 = s * cols4;
				setInt(p, "uDestColBase", x0);
				setInt(p, "uSrcRowOffset", written - y0);
				glViewport(x0, y0, cols4, h);
				glDrawArrays(GL_TRIANGLES, 0, 3);
				written += h;
			}
		}

		void gatherStripToChunk(
			const GpuTex& strip,
			const GpuTex& dstChunk,
			int startRow,
			int totalRows,
			bool maskValid,
			int validStart,
			int validEnd,
			const GpuTex* startVec = nullptr,
			const GpuTex* endVec = nullptr,
			bool addStart = false,
			bool addEnd = false,
			int firstPos = 0,
			int lastPos = 0)
		{
			auto& p = useProg("stripGather");
			bindTex(p, "uStrip", 0, strip);
			bindTex(p, "uStartVec", 1, startVec && startVec->tex ? *startVec : strip);
			bindTex(p, "uEndVec", 2, endVec && endVec->tex ? *endVec : strip);
			setInt(p, "uStart", startRow);
			setInt(p, "uTotalRows", totalRows);
			setInt(p, "uMaskValid", maskValid ? 1 : 0);
			setInt(p, "uValidStart", validStart);
			setInt(p, "uValidEnd", validEnd);
			setInt(p, "uAddStart", addStart ? 1 : 0);
			setInt(p, "uAddEnd", addEnd ? 1 : 0);
			setInt(p, "uFirstPos", firstPos);
			setInt(p, "uLastPos", lastPos);
			renderFull(dstChunk);
		}

		void runRmsNorm(const GpuTex& x, const GpuTex& gamma, const GpuTex& out, int c4)
		{
			auto& p = useProg("rmsNorm");
			bindTex(p, "uX", 0, x);
			bindTex(p, "uGamma", 1, gamma);
			setInt(p, "uC4", c4);
			setFloat(p, "uEps", RMS_EPS);
			renderFull(out);
		}

		void runLinear(
			const GpuTex& x,
			const GpuTex& w,
			const GpuTex& out,
			int inC4,
			int outC4,
			const GpuTex* bias = nullptr,
			const GpuTex* res = nullptr,
			int xRowOffset = 0,
			int resRowOffset = 0,
			bool gelu = false)
		{
			auto& p = useProg("linear");
			bindTex(p, "uX", 0, x);
			bindTex(p, "uW", 1, w);
			bindTex(p, "uBias", 2, bias && bias->tex ? *bias : x);
			bindTex(p, "uRes", 3, res && res->tex ? *res : x);
			setInt(p, "uInC4", inC4);
			setInt(p, "uOutC4", outC4);
			setInt(p, "uXRowOffset", xRowOffset);
			setInt(p, "uResRowOffset", resRowOffset);
			setInt(p, "uHasBias", (bias && bias->tex) ? 1 : 0);
			setInt(p, "uGelu", gelu ? 1 : 0);
			setInt(p, "uHasRes", (res && res->tex) ? 1 : 0);
			renderFull(out);
		}

		void clearEncTextures()
		{
			delTex(bnScaleTex); delTex(bnShiftTex); delTex(stemWTex); delTex(stemBiasTex);
			delTex(linWTex); delTex(linBiasTex);
			for (auto& b : encBlocks)
			{
				delTex(b.attnGamma); delTex(b.qkvW); delTex(b.cos); delTex(b.sin);
				delTex(b.gateW); delTex(b.gateBias); delTex(b.outW);
				delTex(b.ffGamma); delTex(b.ff1W); delTex(b.ff1Bias);
				delTex(b.ff2W); delTex(b.ff2Bias); delTex(b.convW); delTex(b.convBias);
			}
			encBlocks.clear();
		}

		void clearSlidingTextures()
		{
			delTex(slAttnGamma); delTex(slQkvW); delTex(slGateW); delTex(slGateBias); delTex(slOutW);
			delTex(slFfGamma); delTex(slFf1W); delTex(slFf1Bias); delTex(slFf2W); delTex(slFf2Bias);
			delTex(slStartVec); delTex(slEndVec); delTex(slOutNormGamma); delTex(slBeatBarW); delTex(slBeatBarBias);
			delTex(slTrunkNormGamma); delTex(slTempoW); delTex(slTempoBias); delTex(slLocalCos); delTex(slLocalSin);
		}

		void clearConvTextures()
		{
			delTex(convWTex); delTex(convBiasTex);
		}

		void clearWindowStrips()
		{
			delTex(stripA); delTex(stripB); delTex(stripZ); delTex(stripZ2);
			delTex(beatBarStrip); delTex(tempoStrip);
		}

		bool requireGraph(const std::string& name, ByteSpan& out, std::string& outError) const
		{
			auto it = bundle->graphs.find(name);
			if (it == bundle->graphs.end())
			{
				outError = "Missing tempo model graph " + name;
				return false;
			}
			out = it->second;
			return true;
		}

		bool initEncStage(std::string& outError)
		{
			clearEncTextures();
			ByteSpan span{};
			if (!requireGraph("enc", span, outError) || !extractEncWeights(span, encW, outError))
				return false;

			std::vector<float> bnScale(128), bnShift(128);
			for (int i = 0; i < 128; ++i)
			{
				const float sc = encW.bn1dWeight[i] / std::sqrt(encW.bn1dVar[i] + BN1D_EPS);
				bnScale[i] = sc;
				bnShift[i] = encW.bn1dBias[i] - encW.bn1dMean[i] * sc;
			}
			bnScaleTex = createTex(32, 1, bnScale.data(), outError);
			bnShiftTex = createTex(32, 1, bnShift.data(), outError);
			auto stemW = packStemConvWeight(encW.stemConvWeight);
			stemWTex = createTex(stemW.width, stemW.height, stemW.data.data(), outError);
			stemBiasTex = createTex(8, 1, encW.stemConvBias.data(), outError);
			auto linW = packMatMulWeight(encW.linearWeight, 1024, 256);
			linWTex = createTex(linW.width, linW.height, linW.data.data(), outError);
			linBiasTex = createTex(64, 1, encW.linearBias.data(), outError);
			if (!outError.empty()) return false;

			encBlocks.reserve(encW.blocks.size());
			for (const auto& b : encW.blocks)
			{
				UploadedEncBlock ub{};
				ub.dim = b.dim; ub.freq = b.freq; ub.heads = b.heads;
				auto qkv = packMatMulWeight(b.qkvWeight, b.dim, b.dim * 3);
				auto gate = packMatMulWeight(b.gateWeight, b.dim, b.heads);
				auto outM = packMatMulWeight(b.outWeight, b.dim, b.dim);
				auto ff1 = packMatMulWeight(b.ff1Weight, b.dim, b.dim * 4);
				auto ff2 = packMatMulWeight(b.ff2Weight, b.dim * 4, b.dim);
				auto conv = packBlockConvWeight(b.convWeight, b.dim * 2, b.dim);
				auto gb = packVector(b.gateBias);
				ub.attnGamma = createTex(b.dim / 4, 1, b.attnGamma.data(), outError);
				ub.qkvW = createTex(qkv.width, qkv.height, qkv.data.data(), outError);
				ub.cos = createTex(HEAD_DIM4, b.freq, b.cos.data(), outError);
				ub.sin = createTex(HEAD_DIM4, b.freq, b.sin.data(), outError);
				ub.gateW = createTex(gate.width, gate.height, gate.data.data(), outError);
				ub.gateBias = createTex(gb.width, 1, gb.data.data(), outError);
				ub.outW = createTex(outM.width, outM.height, outM.data.data(), outError);
				ub.ffGamma = createTex(b.dim / 4, 1, b.ffGamma.data(), outError);
				ub.ff1W = createTex(ff1.width, ff1.height, ff1.data.data(), outError);
				ub.ff1Bias = createTex(b.dim, 1, b.ff1Bias.data(), outError);
				ub.ff2W = createTex(ff2.width, ff2.height, ff2.data.data(), outError);
				ub.ff2Bias = createTex(b.dim / 4, 1, b.ff2Bias.data(), outError);
				ub.convW = createTex(conv.width, conv.height, conv.data.data(), outError);
				ub.convBias = createTex((b.dim * 2) / 4, 1, b.convBias.data(), outError);
				if (!outError.empty()) return false;
				encBlocks.push_back(ub);
			}

			// Clear padding frames [winT .. winTp) in stripA
			const int zeroH = std::min(256, winTp);
			std::vector<float> zeros(static_cast<size_t>(zeroH) * TD_MODEL_WIDTH, 0.0f);
			GpuTex zeroEnc = createTex(W4, zeroH, zeros.data(), outError);
			if (!outError.empty()) return false;
			for (int r = winT; r < winTp; r += 256)
				scatterChunkToStrip(zeroEnc, stripA, r, std::min(256, winTp - r), W4, false, 0, winT);
			delTex(zeroEnc);

			chunkPos = 0;
			stage = StageKind::EncChunk;
			return true;
		}

		bool runOneEncChunk(std::string& outError)
		{
			const int ctx = bundle->config.encCtx;
			const int stretch = bundle->config.encStretch;
			const int s = chunkPos;
			const int e = std::min(winT, s + stretch);
			const int keep = e - s;
			const int l = keep + 2 * ctx;
			const int s0 = s - ctx;

			std::vector<float> melChunk(static_cast<size_t>(l) * TD_MELS, 0.0f);
			const int a = std::max(0, s0);
			const int b = std::min(winT, e + ctx);
			const float* melWin = melCopy.data() + static_cast<size_t>(winFrom) * TD_MELS;
			std::memcpy(
				melChunk.data() + static_cast<size_t>(a - s0) * TD_MELS,
				melWin + static_cast<size_t>(a) * TD_MELS,
				static_cast<size_t>(b - a) * TD_MELS * sizeof(float));

			GpuTex melTex = createTex(32, l, melChunk.data(), outError);
			GpuTex h0 = createTex(256, l, nullptr, outError);
			GpuTex h1 = createTex(256, l, nullptr, outError);
			GpuTex normTex = createTex(256, l, nullptr, outError);
			GpuTex qkvTex = createTex(768, l, nullptr, outError);
			GpuTex attnTex = createTex(256, l, nullptr, outError);
			GpuTex ffHidden = createTex(1024, l, nullptr, outError);
			GpuTex encOut = createTex(W4, keep, nullptr, outError);
			if (!outError.empty())
			{
				delTex(melTex); delTex(h0); delTex(h1); delTex(normTex);
				delTex(qkvTex); delTex(attnTex); delTex(ffHidden); delTex(encOut);
				return false;
			}

			auto& sp = useProg("stemConv");
			bindTex(sp, "uMel", 0, melTex);
			bindTex(sp, "uBnScale", 1, bnScaleTex);
			bindTex(sp, "uBnShift", 2, bnShiftTex);
			bindTex(sp, "uWeight", 3, stemWTex);
			bindTex(sp, "uBias", 4, stemBiasTex);
			setInt(sp, "uL", l);
			setInt(sp, "uS0", s0);
			setInt(sp, "uLead", 0);
			setInt(sp, "uEnd", winT);
			renderFull(h0);

			GpuTex cur = h0, nxt = h1;
			for (const auto& blk : encBlocks)
			{
				const int c4 = blk.dim / 4;
				GpuTex gatesTex = createTex(blk.freq, l, nullptr, outError);
				if (!outError.empty()) break;

				runRmsNorm(cur, blk.attnGamma, normTex, c4);
				runLinear(normTex, blk.qkvW, qkvTex, c4, c4 * 3);
				runLinear(normTex, blk.gateW, gatesTex, c4, 1, &blk.gateBias);
				auto& fa = useProg("freqAttn");
				bindTex(fa, "uQkv", 0, qkvTex);
				bindTex(fa, "uGates", 1, gatesTex);
				bindTex(fa, "uCos", 2, blk.cos);
				bindTex(fa, "uSin", 3, blk.sin);
				setInt(fa, "uF", blk.freq);
				setInt(fa, "uHeads", blk.heads);
				renderFull(attnTex);
				runLinear(attnTex, blk.outW, nxt, c4, c4, nullptr, &cur);
				std::swap(cur, nxt);

				runRmsNorm(cur, blk.ffGamma, normTex, c4);
				runLinear(normTex, blk.ff1W, ffHidden, c4, c4 * 4, &blk.ff1Bias, nullptr, 0, 0, true);
				runLinear(ffHidden, blk.ff2W, nxt, c4 * 4, c4, &blk.ff2Bias, &cur);
				std::swap(cur, nxt);

				auto& cp = useProg("blockConv");
				bindTex(cp, "uIn", 0, cur);
				bindTex(cp, "uWeight", 1, blk.convW);
				bindTex(cp, "uBias", 2, blk.convBias);
				setInt(cp, "uInC4", c4);
				setInt(cp, "uOutC4", c4 * 2);
				setInt(cp, "uL", l);
				setInt(cp, "uS0", s0);
				setInt(cp, "uLead", 0);
				setInt(cp, "uEnd", winT);
				renderFull(nxt);
				std::swap(cur, nxt);

				delTex(gatesTex);
			}

			if (outError.empty())
			{
				auto& cl = useProg("encConcatLinear");
				bindTex(cl, "uBlk2", 0, cur);
				bindTex(cl, "uW", 1, linWTex);
				bindTex(cl, "uBias", 2, linBiasTex);
				setInt(cl, "uCtx", ctx);
				renderFull(encOut);
				scatterChunkToStrip(encOut, stripA, s, keep, W4, true, 0, winT);
			}

			delTex(melTex); delTex(h0); delTex(h1); delTex(normTex);
			delTex(qkvTex); delTex(attnTex); delTex(ffHidden); delTex(encOut);
			if (!outError.empty()) return false;

			chunkPos += stretch;
			++doneSteps;
			if (chunkPos >= winT)
			{
				clearEncTextures();
				srcStrip = stripA;
				dstStrip = stripB;
				layerIdx = 0;
				if (!loadSlidingLayer("l0", SlidingLayerKind::Local, false, outError))
					return false;
				chunkPos = 0;
				stage = StageKind::PreLocal;
			}
			return true;
		}

		bool loadSlidingLayer(const std::string& name, SlidingLayerKind kind, bool isTrunk, std::string& outError)
		{
			clearSlidingTextures();
			ByteSpan span{};
			if (!requireGraph(name, span, outError) || !extractSlidingLayerWeights(span, kind, slW, outError))
				return false;

			slAttnGamma = createTex(W4, 1, slW.attnGamma.data(), outError);
			auto qkv = packMatMulWeight(slW.qkvWeight, TD_MODEL_WIDTH, TD_MODEL_WIDTH * 3);
			slQkvW = createTex(qkv.width, qkv.height, qkv.data.data(), outError);
			auto gate = packMatMulWeight(slW.gateWeight, TD_MODEL_WIDTH, NUM_HEADS);
			slGateW = createTex(gate.width, gate.height, gate.data.data(), outError);
			auto gb = packVector(slW.gateBias);
			slGateBias = createTex(gb.width, 1, gb.data.data(), outError);
			auto outM = packMatMulWeight(slW.outWeight, TD_MODEL_WIDTH, TD_MODEL_WIDTH);
			slOutW = createTex(outM.width, outM.height, outM.data.data(), outError);
			slFfGamma = createTex(W4, 1, slW.ffGamma.data(), outError);
			auto ff1 = packMatMulWeight(slW.ff1Weight, TD_MODEL_WIDTH, TD_MODEL_WIDTH * 4);
			slFf1W = createTex(ff1.width, ff1.height, ff1.data.data(), outError);
			slFf1Bias = createTex(TD_MODEL_WIDTH, 1, slW.ff1Bias.data(), outError);
			auto ff2 = packMatMulWeight(slW.ff2Weight, TD_MODEL_WIDTH * 4, TD_MODEL_WIDTH);
			slFf2W = createTex(ff2.width, ff2.height, ff2.data.data(), outError);
			slFf2Bias = createTex(W4, 1, slW.ff2Bias.data(), outError);

			if (!slW.startVec.empty()) slStartVec = createTex(W4, 1, slW.startVec.data(), outError);
			if (!slW.endVec.empty()) slEndVec = createTex(W4, 1, slW.endVec.data(), outError);
			if (!slW.outNormGamma.empty()) slOutNormGamma = createTex(W4, 1, slW.outNormGamma.data(), outError);
			if (!slW.beatBarWeight.empty())
			{
				auto bbW = packMatMulWeight(slW.beatBarWeight, TD_MODEL_WIDTH, 2);
				slBeatBarW = createTex(bbW.width, bbW.height, bbW.data.data(), outError);
			}
			if (!slW.beatBarBias.empty())
			{
				auto bbB = packVector(slW.beatBarBias);
				slBeatBarBias = createTex(bbB.width, 1, bbB.data.data(), outError);
			}
			if (!slW.trunkNormGamma.empty()) slTrunkNormGamma = createTex(W4, 1, slW.trunkNormGamma.data(), outError);
			if (!slW.tempoWeight.empty())
			{
				auto tW = packMatMulWeight(slW.tempoWeight, TD_MODEL_WIDTH, TD_TEMPO_CLASSES);
				slTempoW = createTex(tW.width, tW.height, tW.data.data(), outError);
			}
			if (!slW.tempoBias.empty())
				slTempoBias = createTex(TD_TEMPO_CLASSES / 4, 1, slW.tempoBias.data(), outError);

			if (!isTrunk && !slW.ropeAngles.empty())
			{
				const size_t count = static_cast<size_t>(3 * bundle->config.localReach * HEAD_DIM);
				std::vector<float> cosData(count), sinData(count);
				for (size_t i = 0; i < count; ++i)
				{
					cosData[i] = std::cos(slW.ropeAngles[i]);
					sinData[i] = std::sin(slW.ropeAngles[i]);
				}
				slLocalCos = createTex(HEAD_DIM4, 3 * bundle->config.localReach, cosData.data(), outError);
				slLocalSin = createTex(HEAD_DIM4, 3 * bundle->config.localReach, sinData.data(), outError);
			}
			return outError.empty();
		}

		bool runOneSlidingChunk(
			const GpuTex& src,
			const GpuTex* dst,
			int totalRows,
			int reach,
			int tilesPerChunk,
			int validStart,
			int validEnd,
			bool isTrunk,
			bool maskInput,
			bool maskOutput,
			bool addStart,
			bool addEnd,
			int firstPos,
			int lastPos,
			const GpuTex* outBeatBar,
			const GpuTex* outTempo,
			bool& outLayerDone,
			std::string& outError)
		{
			outLayerDone = false;
			const int numTiles = (totalRows + reach - 1) / reach;
			const int t0 = chunkPos;
			const int t1 = std::min(numTiles, t0 + tilesPerChunk);
			const int f0 = (t0 - 1) * reach;
			const int nIn = (t1 - t0 + 2) * reach;
			const int nOut = (t1 - t0) * reach;
			const int keepRows = std::min(totalRows, t1 * reach) - t0 * reach;

			GpuTex cosTex = slLocalCos;
			GpuTex sinTex = slLocalSin;
			bool ownedRope = false;
			if (isTrunk)
			{
				std::vector<float> cosData(static_cast<size_t>(nIn) * HEAD_DIM);
				std::vector<float> sinData(static_cast<size_t>(nIn) * HEAD_DIM);
				for (int r = 0; r < nIn; ++r)
				{
					const int pos = f0 + r;
					const size_t base = static_cast<size_t>(r) * HEAD_DIM;
					for (int f = 0; f < 16; ++f)
					{
						const float angle = static_cast<float>(pos) * slW.ropeFreqs[f];
						const float c = std::cos(angle);
						const float s = std::sin(angle);
						cosData[base + 2 * f] = c;
						cosData[base + 2 * f + 1] = c;
						sinData[base + 2 * f] = s;
						sinData[base + 2 * f + 1] = s;
					}
				}
				cosTex = createTex(HEAD_DIM4, nIn, cosData.data(), outError);
				sinTex = createTex(HEAD_DIM4, nIn, sinData.data(), outError);
				ownedRope = true;
			}

			GpuTex xIn = createTex(W4, nIn, nullptr, outError);
			GpuTex xNorm = createTex(W4, nIn, nullptr, outError);
			GpuTex qkv = createTex(W4 * 3, nIn, nullptr, outError);
			GpuTex gates = createTex(2, nOut, nullptr, outError);
			GpuTex attnOut = createTex(W4, nOut, nullptr, outError);
			GpuTex afterAttn = createTex(W4, nOut, nullptr, outError);
			GpuTex ffNorm = createTex(W4, nOut, nullptr, outError);
			GpuTex ffHidden = createTex(TD_MODEL_WIDTH, nOut, nullptr, outError);
			GpuTex yOut = createTex(W4, nOut, nullptr, outError);
			GpuTex postNorm{}, bbChunk{}, tempoChunk{};

			if (outError.empty())
			{
				gatherStripToChunk(src, xIn, f0, totalRows, maskInput, validStart, validEnd, &slStartVec, &slEndVec, addStart, addEnd, firstPos, lastPos);
				runRmsNorm(xIn, slAttnGamma, xNorm, W4);
				runLinear(xNorm, slQkvW, qkv, W4, W4 * 3);
				runLinear(xNorm, slGateW, gates, W4, 2, &slGateBias, nullptr, reach, 0, false);

				auto& sa = useProg("slidingAttn");
				bindTex(sa, "uQkv", 0, qkv);
				bindTex(sa, "uGates", 1, gates);
				bindTex(sa, "uCos", 2, cosTex);
				bindTex(sa, "uSin", 3, sinTex);
				setInt(sa, "uF0", f0);
				setInt(sa, "uValidStart", validStart);
				setInt(sa, "uValidEnd", validEnd);
				setInt(sa, "uAbsoluteRope", isTrunk ? 1 : 0);
				renderFull(attnOut);

				runLinear(attnOut, slOutW, afterAttn, W4, W4, nullptr, &xIn, 0, reach, false);
				runRmsNorm(afterAttn, slFfGamma, ffNorm, W4);
				runLinear(ffNorm, slFf1W, ffHidden, W4, TD_MODEL_WIDTH, &slFf1Bias, nullptr, 0, 0, true);
				runLinear(ffHidden, slFf2W, yOut, TD_MODEL_WIDTH, W4, &slFf2Bias, &afterAttn, 0, 0, false);

				if (outBeatBar && slOutNormGamma.tex && slBeatBarW.tex && slBeatBarBias.tex)
				{
					postNorm = createTex(W4, nOut, nullptr, outError);
					bbChunk = createTex(1, nOut, nullptr, outError);
					if (outError.empty())
					{
						runRmsNorm(yOut, slOutNormGamma, postNorm, W4);
						auto& bb = useProg("beatBarHead");
						bindTex(bb, "uX", 0, postNorm);
						bindTex(bb, "uW", 1, slBeatBarW);
						bindTex(bb, "uBias", 2, slBeatBarBias);
						renderFull(bbChunk);
						scatterChunkToStrip(bbChunk, *outBeatBar, t0 * reach, keepRows, 1, false, 0, 0);
					}
				}
				else if (outTempo && dst && slTrunkNormGamma.tex && slTempoW.tex && slTempoBias.tex)
				{
					postNorm = createTex(W4, nOut, nullptr, outError);
					tempoChunk = createTex(TD_TEMPO_CLASSES / 4, nOut, nullptr, outError);
					if (outError.empty())
					{
						runRmsNorm(yOut, slTrunkNormGamma, postNorm, W4);
						scatterChunkToStrip(postNorm, *dst, t0 * reach, keepRows, W4, true, validStart, validEnd);
						gatherStripToChunk(*dst, yOut, t0 * reach, totalRows, true, validStart, validEnd);
						runLinear(yOut, slTempoW, tempoChunk, W4, TD_TEMPO_CLASSES / 4, &slTempoBias, nullptr, 0, 0, false);
						scatterChunkToStrip(tempoChunk, *outTempo, t0 * reach, keepRows, TD_TEMPO_CLASSES / 4, false, 0, 0);
					}
				}
				else if (dst)
				{
					scatterChunkToStrip(yOut, *dst, t0 * reach, keepRows, W4, maskOutput, validStart, validEnd);
				}
			}

			if (ownedRope) { delTex(cosTex); delTex(sinTex); }
			delTex(xIn); delTex(xNorm); delTex(qkv); delTex(gates);
			delTex(attnOut); delTex(afterAttn); delTex(ffNorm); delTex(ffHidden); delTex(yOut);
			delTex(postNorm); delTex(bbChunk); delTex(tempoChunk);
			if (!outError.empty()) return false;

			chunkPos += tilesPerChunk;
			++doneSteps;
			if (chunkPos >= numTiles)
			{
				chunkPos = 0;
				outLayerDone = true;
			}
			return true;
		}

		bool initConvStage(const char* name, bool isDown, std::string& outError)
		{
			clearConvTextures();
			ByteSpan span{};
			Conv1dWeights cw;
			if (!requireGraph(name, span, outError)) return false;
			if (isDown ? !extractDownWeights(span, cw, outError) : !extractUpWeights(span, cw, outError))
				return false;
			auto packed = isDown ? packDownWeight(cw.weight) : packUpWeight(cw.weight);
			convWTex = createTex(512, 256, packed.data(), outError);
			convBiasTex = createTex(W4, 1, cw.bias.data(), outError);
			chunkPos = 0;
			return outError.empty();
		}

		bool readStrip(const GpuTex& strip, std::vector<float>& out)
		{
			out.resize(static_cast<size_t>(strip.width) * strip.height * 4u);
			glBindFramebuffer(GL_READ_FRAMEBUFFER, fbo);
			glFramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, strip.tex, 0);
			glReadBuffer(GL_COLOR_ATTACHMENT0);
			glReadPixels(0, 0, strip.width, strip.height, GL_RGBA, GL_FLOAT, out.data());
			return glGetError() == GL_NO_ERROR;
		}

		void disposeAll()
		{
			if (disposed) return;
			disposed = true;
			clearEncTextures();
			clearSlidingTextures();
			clearConvTextures();
			clearWindowStrips();
			for (GLuint t : ownedTextures) glDeleteTextures(1, &t);
			ownedTextures.clear();
			for (auto& [k, p] : programs) glDeleteProgram(p.program);
			programs.clear();
			if (fbo) { glDeleteFramebuffers(1, &fbo); fbo = 0; }
			if (vao) { glDeleteVertexArrays(1, &vao); vao = 0; }
		}
	};

	GLTempoInferenceSession::GLTempoInferenceSession() : impl(std::make_unique<Impl>()) {}
	GLTempoInferenceSession::~GLTempoInferenceSession() { dispose(); }

	bool GLTempoInferenceSession::begin(const std::vector<float>& mel, int frames, const ModelBundle& bundle, std::string& outError)
	{
		dispose();
		impl = std::make_unique<Impl>();
		if (!bundle.valid || frames <= 0)
		{
			outError = "Invalid input spectrogram or tempo model bundle.";
			return false;
		}

		GLint maxTex = 0;
		glGetIntegerv(GL_MAX_TEXTURE_SIZE, &maxTex);
		if (maxTex < MAX_TEX_SIZE)
		{
			outError = "GPU GL_MAX_TEXTURE_SIZE is too small for tempo detection.";
			return false;
		}

		glGenVertexArrays(1, &impl->vao);
		glGenFramebuffers(1, &impl->fbo);
		ScopedGLState guard(impl->vao, impl->fbo);

		// Verify unclamped RGBA32F render target
		if (!impl->compileProgram("probe", PROBE_FRAG, outError)) return false;
		GpuTex probeTex = impl->createTex(1, 1, nullptr, outError);
		if (!outError.empty()) return false;
		glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, probeTex.tex, 0);
		if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
		{
			impl->delTex(probeTex);
			outError = "RGBA32F framebuffer incomplete on this GPU driver.";
			return false;
		}
		glViewport(0, 0, 1, 1);
		glUseProgram(impl->programs.at("probe").program);
		glDrawArrays(GL_TRIANGLES, 0, 3);
		float px[4]{};
		glReadBuffer(GL_COLOR_ATTACHMENT0);
		glReadPixels(0, 0, 1, 1, GL_RGBA, GL_FLOAT, px);
		impl->delTex(probeTex);
		glDeleteProgram(impl->programs.at("probe").program);
		impl->programs.erase("probe");
		constexpr float expected[4] = { -3.25f, 42.5f, 0.125f, 1024.0f };
		for (int i = 0; i < 4; ++i)
		{
			if (!std::isfinite(px[i]) || std::abs(px[i] - expected[i]) > 1e-4f)
			{
				outError = "GPU RGBA32F float probe failed.";
				return false;
			}
		}

		const struct { const char* name; const char* src; } progs[] = {
			{ "stemConv",        STEM_CONV_FRAG },
			{ "blockConv",       BLOCK_CONV_FRAG },
			{ "rmsNorm",         RMS_NORM_FRAG },
			{ "linear",          LINEAR_FRAG },
			{ "freqAttn",        FREQ_ATTN_FRAG },
			{ "encConcatLinear", ENC_CONCAT_LINEAR_FRAG },
			{ "stripGather",     STRIP_GATHER_FRAG },
			{ "stripScatter",    STRIP_SCATTER_FRAG },
			{ "slidingAttn",     SLIDING_ATTN_FRAG },
			{ "downConv",        DOWN_CONV_FRAG },
			{ "upConvT",         UP_CONV_T_FRAG },
			{ "beatBarHead",     BEAT_BAR_HEAD_FRAG },
		};
		for (const auto& pr : progs)
		{
			if (!impl->compileProgram(pr.name, pr.src, outError))
				return false;
		}

		impl->melCopy = mel;
		impl->frames = frames;
		impl->bundle = &bundle;
		impl->spans = spansOf(frames);
		impl->stitcher.init(frames, static_cast<int>(impl->spans.size()));

		int total = 0;
		const auto& cfg = bundle.config;
		for (auto [a, b] : impl->spans)
		{
			const int len = b - a;
			const int tp = ((len + TD_BLOCK - 1) / TD_BLOCK) * TD_BLOCK;
			const int npos = tp / TD_STRIDE;
			const int encCalls = (len + cfg.encStretch - 1) / cfg.encStretch;
			const int localCalls = (((tp + cfg.localReach - 1) / cfg.localReach) + cfg.tiles - 1) / cfg.tiles * (2 * cfg.localLayers);
			const int downUpCalls = ((npos + POS_STRETCH - 1) / POS_STRETCH) * 2;
			int trunkCalls = 0;
			for (int rr : cfg.trunkReaches)
				trunkCalls += (((npos + rr - 1) / rr) + cfg.trunkTiles - 1) / cfg.trunkTiles;
			total += encCalls + localCalls + downUpCalls + trunkCalls + 1;
		}
		impl->totalSteps = std::max(1, total);
		impl->doneSteps = 0;
		impl->winIdx = 0;
		impl->stage = StageKind::InitWindow;
		impl->initialized = true;
		return true;
	}

	GLTempoInferenceSession::StepResult GLTempoInferenceSession::step(double maxBudgetMs, float& outFraction, std::string& outError)
	{
		if (!impl || !impl->initialized || impl->disposed)
		{
			outError = "Tempo inference session not initialized.";
			return StepResult::Error;
		}
		if (impl->stage == StageKind::AllDone)
		{
			outFraction = 1.0f;
			return StepResult::Done;
		}

		ScopedGLState guard(impl->vao, impl->fbo);
		const auto tStart = std::chrono::steady_clock::now();
		const auto& cfg = impl->bundle->config;

		while (impl->stage != StageKind::AllDone)
		{
			bool ok = true;
			switch (impl->stage)
			{
			case StageKind::InitWindow:
			{
				impl->clearWindowStrips();
				auto [from, to] = impl->spans[static_cast<size_t>(impl->winIdx)];
				impl->winFrom = from;
				impl->winTo = to;
				impl->winT = to - from;
				impl->winTp = ((impl->winT + TD_BLOCK - 1) / TD_BLOCK) * TD_BLOCK;
				impl->winNpos = impl->winTp / TD_STRIDE;
				impl->winFrameStrips = (impl->winTp + STRIP_HEIGHT - 1) / STRIP_HEIGHT;
				impl->winPosStrips = (impl->winNpos + STRIP_HEIGHT - 1) / STRIP_HEIGHT;
				impl->winAtStart = (from == 0);
				impl->winAtEnd = (to == impl->frames);
				impl->winFirst = 0;
				impl->winLast = (impl->winT - 1) / TD_STRIDE;

				impl->stripA = impl->createTex(impl->winFrameStrips * W4, STRIP_HEIGHT, nullptr, outError);
				impl->stripB = impl->createTex(impl->winFrameStrips * W4, STRIP_HEIGHT, nullptr, outError);
				impl->stripZ = impl->createTex(impl->winPosStrips * W4, STRIP_HEIGHT, nullptr, outError);
				impl->stripZ2 = impl->createTex(impl->winPosStrips * W4, STRIP_HEIGHT, nullptr, outError);
				impl->beatBarStrip = impl->createTex(impl->winFrameStrips, STRIP_HEIGHT, nullptr, outError);
				impl->tempoStrip = impl->createTex(impl->winPosStrips * (TD_TEMPO_CLASSES / 4), STRIP_HEIGHT, nullptr, outError);
				ok = outError.empty() && impl->initEncStage(outError);
				break;
			}
			case StageKind::EncChunk:
				ok = impl->runOneEncChunk(outError);
				break;
			case StageKind::PreLocal:
			{
				bool layerDone = false;
				ok = impl->runOneSlidingChunk(
					impl->srcStrip, &impl->dstStrip, impl->winTp, cfg.localReach, cfg.tiles,
					0, impl->winT, false, false, true, false, false, 0, 0, nullptr, nullptr,
					layerDone, outError);
				if (ok && layerDone)
				{
					std::swap(impl->srcStrip, impl->dstStrip);
					++impl->layerIdx;
					if (impl->layerIdx < cfg.localLayers)
					{
						ok = impl->loadSlidingLayer("l" + std::to_string(impl->layerIdx), SlidingLayerKind::Local, false, outError);
					}
					else
					{
						impl->clearSlidingTextures();
						impl->skipStrip = impl->srcStrip;
						impl->freeStrip = impl->dstStrip;
						ok = impl->initConvStage("down", true, outError);
						impl->stage = StageKind::Down;
					}
				}
				break;
			}
			case StageKind::Down:
			{
				const int p0 = impl->chunkPos;
				const int p1 = std::min(impl->winNpos, p0 + POS_STRETCH);
				const int pLen = p1 - p0;
				GpuTex xChunk = impl->createTex(W4, 4 * pLen + 4, nullptr, outError);
				GpuTex zChunk = impl->createTex(W4, pLen, nullptr, outError);
				if (outError.empty())
				{
					impl->gatherStripToChunk(impl->skipStrip, xChunk, TD_STRIDE * p0 - 2, impl->winTp, false, 0, impl->winTp);
					auto& dp = impl->useProg("downConv");
					impl->bindTex(dp, "uX", 0, xChunk);
					impl->bindTex(dp, "uW", 1, impl->convWTex);
					impl->bindTex(dp, "uBias", 2, impl->convBiasTex);
					impl->renderFull(zChunk);
					impl->scatterChunkToStrip(zChunk, impl->stripZ, p0, pLen, W4, false, 0, impl->winNpos);
				}
				impl->delTex(xChunk);
				impl->delTex(zChunk);
				ok = outError.empty();
				impl->chunkPos += POS_STRETCH;
				++impl->doneSteps;
				if (ok && impl->chunkPos >= impl->winNpos)
				{
					impl->clearConvTextures();
					impl->zsStrip = impl->stripZ;
					impl->zdStrip = impl->stripZ2;
					impl->layerIdx = 0;
					ok = impl->loadSlidingLayer("t0", SlidingLayerKind::TrunkFirst, true, outError);
					impl->chunkPos = 0;
					impl->stage = StageKind::Trunk;
				}
				break;
			}
			case StageKind::Trunk:
			{
				const int numTrunk = static_cast<int>(cfg.trunkReaches.size());
				const int rr = cfg.trunkReaches[static_cast<size_t>(impl->layerIdx)];
				const bool isFirst = (impl->layerIdx == 0);
				const bool isFinal = (impl->layerIdx == numTrunk - 1);
				bool layerDone = false;
				ok = impl->runOneSlidingChunk(
					impl->zsStrip, &impl->zdStrip, impl->winNpos, rr, cfg.trunkTiles,
					impl->winFirst, impl->winLast + 1, true, false, false,
					isFirst && impl->winAtStart, isFirst && impl->winAtEnd,
					impl->winFirst, impl->winLast,
					nullptr, isFinal ? &impl->tempoStrip : nullptr,
					layerDone, outError);
				if (ok && layerDone)
				{
					std::swap(impl->zsStrip, impl->zdStrip);
					++impl->layerIdx;
					if (impl->layerIdx < numTrunk)
					{
						const bool nextFinal = (impl->layerIdx == numTrunk - 1);
						ok = impl->loadSlidingLayer(
							"t" + std::to_string(impl->layerIdx),
							nextFinal ? SlidingLayerKind::TrunkFinal : SlidingLayerKind::Trunk,
							true, outError);
					}
					else
					{
						impl->clearSlidingTextures();
						ok = impl->initConvStage("up", false, outError);
						impl->stage = StageKind::Up;
					}
				}
				break;
			}
			case StageKind::Up:
			{
				const int p0 = impl->chunkPos;
				const int p1 = std::min(impl->winNpos, p0 + POS_STRETCH);
				const int pLen = p1 - p0;
				GpuTex zChunk = impl->createTex(W4, pLen + 2, nullptr, outError);
				GpuTex skipChunk = impl->createTex(W4, 4 * pLen, nullptr, outError);
				GpuTex outChunk = impl->createTex(W4, 4 * pLen, nullptr, outError);
				if (outError.empty())
				{
					impl->gatherStripToChunk(impl->zsStrip, zChunk, p0 - 1, impl->winNpos, false, 0, impl->winNpos);
					impl->gatherStripToChunk(impl->skipStrip, skipChunk, TD_STRIDE * p0, impl->winTp, false, 0, impl->winTp);
					auto& up = impl->useProg("upConvT");
					impl->bindTex(up, "uZ", 0, zChunk);
					impl->bindTex(up, "uSkip", 1, skipChunk);
					impl->bindTex(up, "uW", 2, impl->convWTex);
					impl->bindTex(up, "uBias", 3, impl->convBiasTex);
					impl->renderFull(outChunk);
					impl->scatterChunkToStrip(outChunk, impl->freeStrip, TD_STRIDE * p0, 4 * pLen, W4, false, 0, impl->winTp);
				}
				impl->delTex(zChunk);
				impl->delTex(skipChunk);
				impl->delTex(outChunk);
				ok = outError.empty();
				impl->chunkPos += POS_STRETCH;
				++impl->doneSteps;
				if (ok && impl->chunkPos >= impl->winNpos)
				{
					impl->clearConvTextures();
					impl->srcStrip = impl->freeStrip;
					impl->dstStrip = impl->skipStrip;
					impl->layerIdx = 0;
					const bool singleFinal = (cfg.localLayers == 1);
					ok = impl->loadSlidingLayer(
						"l" + std::to_string(cfg.localLayers),
						singleFinal ? SlidingLayerKind::LocalFinal : SlidingLayerKind::Local,
						false, outError);
					impl->chunkPos = 0;
					impl->stage = StageKind::PostLocal;
				}
				break;
			}
			case StageKind::PostLocal:
			{
				const bool isFinal = (impl->layerIdx == cfg.localLayers - 1);
				bool layerDone = false;
				ok = impl->runOneSlidingChunk(
					impl->srcStrip, isFinal ? nullptr : &impl->dstStrip, impl->winTp, cfg.localReach, cfg.tiles,
					0, impl->winT, false, true, false, false, false, 0, 0,
					isFinal ? &impl->beatBarStrip : nullptr, nullptr,
					layerDone, outError);
				if (ok && layerDone)
				{
					if (!isFinal)
					{
						std::swap(impl->srcStrip, impl->dstStrip);
						++impl->layerIdx;
						const bool nextFinal = (impl->layerIdx == cfg.localLayers - 1);
						ok = impl->loadSlidingLayer(
							"l" + std::to_string(cfg.localLayers + impl->layerIdx),
							nextFinal ? SlidingLayerKind::LocalFinal : SlidingLayerKind::Local,
							false, outError);
					}
					else
					{
						impl->clearSlidingTextures();
						impl->stage = StageKind::FinalizeWindow;
					}
				}
				break;
			}
			case StageKind::FinalizeWindow:
			{
				glFinish();
				std::vector<float> bbPixels, tempoPixels;
				if (!impl->readStrip(impl->beatBarStrip, bbPixels) || !impl->readStrip(impl->tempoStrip, tempoPixels))
				{
					outError = "Failed reading back tempo inference tensors from GPU.";
					ok = false;
					break;
				}
				std::vector<float> wBeat(static_cast<size_t>(impl->winT));
				std::vector<float> wBar(static_cast<size_t>(impl->winT));
				for (int f = 0; f < impl->winT; ++f)
				{
					const int s = f / STRIP_HEIGHT;
					const int row = f - s * STRIP_HEIGHT;
					const size_t idx = static_cast<size_t>(row * impl->winFrameStrips + s) * 4u;
					wBeat[static_cast<size_t>(f)] = bbPixels[idx];
					wBar[static_cast<size_t>(f)] = bbPixels[idx + 1];
				}
				const int nCoarse = (impl->winT + TD_STRIDE - 1) / TD_STRIDE;
				const int tc4 = TD_TEMPO_CLASSES / 4;
				const int tempoWidth = impl->winPosStrips * tc4;
				std::vector<float> wCoarse(static_cast<size_t>(nCoarse) * TD_TEMPO_CLASSES);
				for (int p = 0; p < nCoarse; ++p)
				{
					const int s = p / STRIP_HEIGHT;
					const int row = p - s * STRIP_HEIGHT;
					float* dst = wCoarse.data() + static_cast<size_t>(p) * TD_TEMPO_CLASSES;
					for (int c4 = 0; c4 < tc4; ++c4)
					{
						const size_t srcIdx = static_cast<size_t>(row * tempoWidth + s * tc4 + c4) * 4u;
						dst[c4 * 4 + 0] = tempoPixels[srcIdx + 0];
						dst[c4 * 4 + 1] = tempoPixels[srcIdx + 1];
						dst[c4 * 4 + 2] = tempoPixels[srcIdx + 2];
						dst[c4 * 4 + 3] = tempoPixels[srcIdx + 3];
					}
				}
				impl->stitcher.addWindow(impl->winFrom, impl->winTo, wBeat, wBar, wCoarse, TD_TEMPO_CLASSES);
				impl->clearWindowStrips();
				++impl->doneSteps;
				++impl->winIdx;
				if (impl->winIdx < static_cast<int>(impl->spans.size()))
				{
					impl->stage = StageKind::InitWindow;
				}
				else
				{
					impl->finalLogits = impl->stitcher.finalize();
					impl->stage = StageKind::AllDone;
				}
				break;
			}
			case StageKind::AllDone:
				break;
			}

			if (!ok)
			{
				outFraction = 0.0f;
				return StepResult::Error;
			}

			const double elapsedMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - tStart).count();
			if (elapsedMs >= maxBudgetMs)
				break;
		}

		glFlush();
		outFraction = std::clamp(static_cast<float>(impl->doneSteps) / static_cast<float>(impl->totalSteps), 0.0f, 1.0f);
		return (impl->stage == StageKind::AllDone) ? StepResult::Done : StepResult::Running;
	}

	InferenceLogits GLTempoInferenceSession::takeLogits()
	{
		if (!impl) return {};
		return std::move(impl->finalLogits);
	}

	void GLTempoInferenceSession::dispose()
	{
		if (impl)
		{
			impl->disposeAll();
			impl.reset();
		}
	}
}
