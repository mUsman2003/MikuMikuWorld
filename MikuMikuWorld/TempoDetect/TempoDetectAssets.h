// Copyright (C) 2026 Kyle Chang (ported from next-sekai-editor-experiments)
// Licensed under the GNU AGPL-3.0-or-later; see Licenses/NextSekaiTempoDetect-AGPL-3.0-or-later.txt.
#pragma once

#include "TempoDetectTypes.h"
#include <atomic>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace MikuMikuWorld::TempoDetect
{
	std::string sha256Hex(const uint8_t* data, size_t len);

	float float16BitsToFloat32(uint16_t bits);
	uint16_t float32ToFloat16Bits(float value);
	float roundToFloat16(float value);

	struct OnnxTensor
	{
		std::string name;
		int dataType{ 0 };
		std::vector<int64_t> dims;
		std::vector<float> data;
	};

	struct OnnxParsedGraph
	{
		std::unordered_map<std::string, OnnxTensor> initializers;
		std::vector<OnnxTensor> matMulWeights;
	};

	struct EncBlockWeights
	{
		int dim{ 0 };
		int freq{ 0 };
		int heads{ 0 };
		std::vector<float> attnGamma;
		std::vector<float> qkvWeight;
		std::vector<float> cos;
		std::vector<float> sin;
		std::vector<float> gateWeight;
		std::vector<float> gateBias;
		std::vector<float> outWeight;
		std::vector<float> ffGamma;
		std::vector<float> ff1Weight;
		std::vector<float> ff1Bias;
		std::vector<float> ff2Weight;
		std::vector<float> ff2Bias;
		std::vector<float> convWeight;
		std::vector<float> convBias;
	};

	struct EncWeights
	{
		std::vector<float> bn1dWeight;
		std::vector<float> bn1dBias;
		std::vector<float> bn1dMean;
		std::vector<float> bn1dVar;
		std::vector<float> stemConvWeight;
		std::vector<float> stemConvBias;
		std::vector<EncBlockWeights> blocks;
		std::vector<float> linearWeight;
		std::vector<float> linearBias;
	};

	enum class SlidingLayerKind : int
	{
		Local = 0,
		LocalFinal = 1,
		TrunkFirst = 2,
		Trunk = 3,
		TrunkFinal = 4
	};

	struct SlidingLayerWeights
	{
		std::vector<float> attnGamma;
		std::vector<float> qkvWeight;
		std::vector<float> gateWeight;
		std::vector<float> gateBias;
		std::vector<float> outWeight;
		std::vector<float> ffGamma;
		std::vector<float> ff1Weight;
		std::vector<float> ff1Bias;
		std::vector<float> ff2Weight;
		std::vector<float> ff2Bias;
		std::vector<float> ropeAngles; // [384 * 32] for local layers
		std::vector<float> ropeFreqs;  // [16] for trunk layers
		std::vector<float> startVec;
		std::vector<float> endVec;
		std::vector<float> outNormGamma;
		std::vector<float> beatBarWeight;
		std::vector<float> beatBarBias;
		std::vector<float> trunkNormGamma;
		std::vector<float> tempoWeight;
		std::vector<float> tempoBias;
	};

	struct Conv1dWeights
	{
		std::vector<float> weight;
		std::vector<float> bias;
	};

	bool parseOnnxGraph(ByteSpan bytes, OnnxParsedGraph& out, std::string& outError);
	bool extractEncWeights(ByteSpan bytes, EncWeights& out, std::string& outError);
	bool extractSlidingLayerWeights(ByteSpan bytes, SlidingLayerKind kind, SlidingLayerWeights& out, std::string& outError);
	bool extractDownWeights(ByteSpan bytes, Conv1dWeights& out, std::string& outError);
	bool extractUpWeights(ByteSpan bytes, Conv1dWeights& out, std::string& outError);

	bool loadOrDownloadAssets(
		ModelBundle& out,
		const std::atomic<bool>& cancel,
		const ProgressFn& onProgress,
		std::string& outError);
}
