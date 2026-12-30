// Copyright (C) 2026 Kyle Chang (ported from next-sekai-editor-experiments)
// Licensed under the GNU AGPL-3.0-or-later; see Licenses/NextSekaiTempoDetect-AGPL-3.0-or-later.txt.
#pragma once

#include "TempoDetectTypes.h"
#include <vector>

namespace MikuMikuWorld::TempoDetect
{
	constexpr double FROZEN_BEAT_A = 1.0915932599181533;
	constexpr double FROZEN_BEAT_B = -0.6556891239050977;
	constexpr double FROZEN_LATENCY_S = -0.00015080096463293557;
	constexpr double FROZEN_BEAT_THRESHOLD = 0.7;
	constexpr double SHIP_BAR_A = 1.4405075163635401;
	constexpr double SHIP_BAR_B = -4.569164205011504;
	constexpr double SHIP_CHANGE_MODE_THRESHOLD = 0.05;
	constexpr double MAX_LEAD_PAD_S = 0.15;
	constexpr double KEEP_TOL = 0.15;
	constexpr double SNAP_MARGIN = 0.5;
	constexpr double MIN_FIT_COVERAGE = 0.75;
	constexpr int MIN_PEAKS = 8;
	constexpr double BAR_AGREE = 2.0 / 3.0;
	constexpr int BAR_MIN_BARS = 3;

	inline double roundHalfUp(double x) { return std::floor(x + 0.5); }
	inline int modInt(int a, int m) { return ((a % m) + m) % m; }
	int searchSorted(const std::vector<double>& arr, double target);
	int searchSorted(const double* arr, int n, double target);
	double sortedMedian(const double* vals, int n);
	double sortedMedian(const std::vector<double>& vals);

	struct Platt
	{
		double a{ 1.0 };
		double b{ 0.0 };
		double probScalar(double z) const;
		std::vector<double> prob(const std::vector<double>& z) const;
		std::vector<double> logOdds(const std::vector<double>& z, double clip = 0.99) const;
		double logitCut(double p) const;
	};

	struct Line
	{
		double origin{ 0.0 };
		double period{ 0.5 };
		double sigma{ 0.01 };
		int peakCount{ 0 };
		int kept{ 0 };
		double coverage{ 0.0 };
		double cost{ 0.0 };
		double lo{ 0.0 };
		double hi{ 0.0 };
	};

	inline double lineBpm(const Line& l) { return 60.0 / l.period; }
	inline bool coversPulse(const Line& l) { return l.coverage >= MIN_FIT_COVERAGE && l.kept >= MIN_FIT_COVERAGE * l.peakCount; }

	struct KeptPeaks
	{
		std::vector<int> ks;
		std::vector<double> ts;
		std::vector<double> ws;
	};

	KeptPeaks keptPeaks(const double* pt, const double* pw, int n, double origin, double period);
	bool fitAt(const double* pt, const double* pw, int n, double originInit, double periodInit, double lo, double hi, Line& out);
	bool fitQuick(const double* pt, const double* pw, int n, double lo, double hi, int minPeaks, Line& out);
	bool fitGrown(const double* pt, const double* pw, int n, double lo, double hi, Line& out);
	void snapFree(const Line& line, const KeptPeaks& kp, bool anchored, double margin, double& outBpm, double& outOrigin);

	double levelEvidence(const std::vector<double>& beatLogits, const Line& line, double factor, const Platt& cal, double latencyS, double& outOrigin);
	bool barDurationIn(const std::vector<double>& barTimes, double lo, double hi, double& outDuration);
	void sampleBeatBars(const std::vector<double>& barLogits, double startS, double period, int nBeats, double latencyS, const Platt& barPlatt, std::vector<double>& outZ, std::vector<double>& outP);
	void barCountsFromPeaks(const std::vector<double>& barTimes, const std::vector<double>& barProbs, double startS, double period, double endS, std::vector<int>& outIdx, std::vector<double>& outW);
	int voteBarPhase(const std::vector<int>& pidx, const std::vector<double>& pw, const std::vector<double>& pBar, int c, int k0, int k1);

	struct ReaderEvent
	{
		double timeS{ 0.0 };
		double bpm{ 120.0 };
		double meter{ 4.0 };
		double measureFromS{ 0.0 };
		double measureToS{ 0.0 };
	};

	std::vector<ReaderEvent> readerTimingEvents(const ReaderV2Result& result, double durationS, double minGapS);

	ReaderV2Result readTempoMap(const InferenceLogits& logits);
	void extractModelPeaks(const InferenceLogits& logits, CachedTimingModel& out);
}
