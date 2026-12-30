// Copyright (C) 2026 Kyle Chang (ported from next-sekai-editor-experiments)
// Licensed under the GNU AGPL-3.0-or-later; see Licenses/NextSekaiTempoDetect-AGPL-3.0-or-later.txt.
#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <unordered_map>
#include <vector>

namespace MikuMikuWorld::TempoDetect
{
	using ProgressFn = std::function<void(float fraction, const char* statusText)>;

	struct ByteSpan
	{
		const uint8_t* data{ nullptr };
		size_t size{ 0 };
	};

	struct ModelConfig
	{
		int coarse{ 24 };
		int encCtx{ 4 };
		int encReach{ 0 };
		int encStretch{ 500 };
		int localLayers{ 4 };
		int localReach{ 128 };
		int posStretch{ 512 };
		int tiles{ 8 };
		std::string trunkForm{ "layers" };
		std::vector<int> trunkReaches;
		int trunkTiles{ 8 };
		int trunkWidth{ 256 };
		int zw{ 384 };
		std::vector<std::string> graphs;
		std::vector<std::string> keys;
		std::unordered_map<std::string, uint32_t> graphBytes;
	};

	struct ModelBundle
	{
		ModelConfig config;
		std::vector<uint8_t> rawGraphs;
		std::unordered_map<std::string, ByteSpan> graphs;
		bool valid{ false };
	};

	struct LogMelResult
	{
		std::vector<float> mel; // frames * 128
		int frames{ 0 };
		double durationS{ 0.0 };
	};

	struct InferenceLogits
	{
		std::vector<float> beat;  // length = frames (50 fps)
		std::vector<float> bar;   // length = frames (50 fps)
		std::vector<float> tempo; // flat row-major 12.5 Hz coarse tempo logits (tempoFrames * 24)
		int frames{ 0 };
		int tempoFrames{ 0 };
	};

	struct Peaks
	{
		std::vector<double> times;
		std::vector<double> probs;
	};

	struct ReaderV2Join
	{
		enum class Kind : int { None = 0, ExactBeats = 1, ByTime = 2 };
		Kind kind{ Kind::None };
		std::string beatsStr;
		int halfBeats{ 0 };
		double beats{ 0.0 };
	};

	struct ReaderV2BarPhaseCandidate
	{
		int offsetBeats{ 0 };
		bool hasFirstBar{ false };
		double firstBarS{ 0.0 };
		double meanLogit{ 0.0 };
		double score{ 0.0 };
		std::string label;
	};

	struct ReaderV2TempoAlternative
	{
		double bpm{ 0.0 };
		std::string relation;
		double factor{ 1.0 };
		double score{ 0.0 };
	};

	struct ReaderV2Section
	{
		double startS{ 0.0 };
		double endS{ 0.0 };
		double bpm{ 120.0 };
		std::string beatsPerBar{ "4" };
		std::vector<double> barStartsS;
		ReaderV2Join joinFromPrevious{};
		ReaderV2Join joinToNext{};
		bool hasBarAlt{ false };
		double barAlt{ 0.0 };
		double barMargin{ 0.0 };
		std::string changeKind;
		int pickupBeats{ 0 };
		bool hasFirstBar{ false };
		double firstBarS{ 0.0 };
		double confidence{ 0.0 };
		double barConfidence{ 0.0 };
		std::vector<ReaderV2BarPhaseCandidate> barPhaseCandidates;
		std::vector<ReaderV2TempoAlternative> tempoAlternatives;
	};

	struct ReaderV2Warning
	{
		std::string kind;
		double startS{ 0.0 };
		double endS{ 0.0 };
		std::string reason;
		std::string scope;
	};

	struct ReaderV2Fallback
	{
		bool active{ false };
		std::string reason; // "low_coverage" | "few_beats" | "silent" | "short_audio"
	};

	struct ReaderV2Result
	{
		ReaderV2Fallback fallback{};
		double confidence{ 0.0 };
		std::vector<ReaderV2TempoAlternative> tempoAlternatives;
		std::vector<ReaderV2Section> sections;
		std::vector<double> beats;
		std::vector<double> downbeats;
		std::vector<ReaderV2Warning> warnings;
		std::string mode{ "full" };
	};

	struct CachedTimingModel
	{
		const int16_t* sourcePtr{ nullptr };
		uint64_t sourceFrameCount{ 0 };
		uint32_t sourceSampleRate{ 0 };
		double durationS{ 0.0 };

		std::vector<float> beat; // 50 fps logits
		std::vector<float> bar;  // 50 fps logits
		std::vector<double> beatPeakTimes;
		std::vector<double> beatPeakProbs;
		std::vector<double> barPeakTimes;
		std::vector<double> barPeakProbs;
		ReaderV2Result result{};
		bool valid{ false };
	};

	constexpr int TD_MELS = 128;
	constexpr int TD_MODEL_WIDTH = 256;
	constexpr int TD_BLOCK = 256;
	constexpr int TD_STRIDE = 4;
	constexpr int TD_TEMPO_CLASSES = 24;
	constexpr int TD_WINDOW_POSITIONS = 3000;
	constexpr double TD_FPS = 50.0;
	constexpr int TD_HEAD_STRIDE = 4;
	constexpr int TD_PEAK_RADIUS = 2;
	constexpr double TD_TIE_EPS = 1e-12;
}
