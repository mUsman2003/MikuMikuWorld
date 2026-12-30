// Copyright (C) 2026 Kyle Chang (ported from next-sekai-editor-experiments)
// Licensed under the GNU AGPL-3.0-or-later; see Licenses/NextSekaiTempoDetect-AGPL-3.0-or-later.txt.
#include "TempoDetectAssist.h"
#include "TempoDetectReader.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <unordered_set>
#include <vector>

namespace MikuMikuWorld::TempoDetect
{
	namespace
	{
		constexpr double MIN_TIMING_BPM = 1.0;
		constexpr double MAX_TIMING_BPM = 1000.0;
		constexpr double MAX_BEAT = 100000.0;
		constexpr double MIN_SECTION_BEAT_GAP = 0.0625;
		constexpr double MIN_SECTION_TIME_GAP_S = 0.01;
		constexpr double MIN_CLICK_INTERVAL_S = 0.05;
		constexpr double BEAT_MATCH_WINDOW_S = 0.05;
		constexpr double DETECTED_RADIUS_S = 0.15;
		constexpr double LEVEL_MATCH_TOL = 0.02;
		constexpr double BEAT_EPS = 1e-9;
		constexpr double TIME_EPS = 1e-12;
		constexpr double FACTORS[3] = { 0.5, 1.0, 2.0 };

		inline bool isValidBpm(double bpm)
		{
			return std::isfinite(bpm) && bpm >= MIN_TIMING_BPM && bpm <= MAX_TIMING_BPM;
		}
		inline double clampBpm(double bpm) { return std::clamp(bpm, MIN_TIMING_BPM, MAX_TIMING_BPM); }
		inline double normalizeOffset(double o) { return (std::abs(o) < 1e-12) ? 0.0 : o; }
		inline double roundBoundary(double b) { return std::round(b * 1e6) / 1e6; }
		inline bool nearTempo(double bpm, double target)
		{
			return std::abs(std::log2(bpm / target)) < std::log2(4.0 / 3.0) * 0.5;
		}

		std::vector<double> getAnchorTimesS(const TimingDraft& d)
		{
			std::vector<double> times(d.anchors.size(), d.offsetS);
			double cur = d.offsetS;
			for (size_t i = 0; i < d.anchors.size(); ++i)
			{
				if (i > 0)
					cur += (d.anchors[i].beat - d.anchors[i - 1].beat) * (60.0 / std::max(1.0, d.anchors[i - 1].bpm));
				times[i] = cur;
			}
			return times;
		}

		double fitStart(double t) { return std::max(0.0, t - BEAT_MATCH_WINDOW_S); }

		double alignOffset(double origin, double step, double ref, double limit = std::numeric_limits<double>::infinity())
		{
			double t = origin + std::round((ref - origin) / step) * step;
			if (std::isfinite(limit) && t > limit)
				t -= std::ceil((t - limit) / step) * step;
			return (std::abs(t - ref) <= TIME_EPS) ? ref : normalizeOffset(t);
		}

		bool nearestIndex(const std::vector<double>& sorted, double target, double maxDist, int& outIdx)
		{
			if (sorted.empty()) return false;
			int i = searchSorted(sorted, target);
			int best = -1; double bestD = maxDist + TIME_EPS;
			for (int cand : { i - 1, i })
			{
				if (cand < 0 || cand >= static_cast<int>(sorted.size())) continue;
				const double d = std::abs(sorted[cand] - target);
				if (d < bestD) { bestD = d; best = cand; }
			}
			if (best < 0) return false;
			outIdx = best;
			return true;
		}

		struct MeasuredBars
		{
			bool consistent{ false };
			double firstS{ 0.0 };
			double durationS{ 0.0 };
		};

		bool measureBars(const std::vector<double>& peaks, double lo, double hi, MeasuredBars& out)
		{
			double dur = 0.0;
			if (!barDurationIn(peaks, lo, hi, dur)) return false;
			const int start = searchSorted(peaks, lo);
			const double tol = std::min(2.0 * BEAT_MATCH_WINDOW_S, dur / 10.0);
			int total = 0, matched = 0;
			bool hasFirst = false, hasPrecise = false;
			double firstS = 0.0, preciseS = 0.0;
			for (int i = start; i + 1 < static_cast<int>(peaks.size()); ++i)
			{
				const double a = peaks[i], b = peaks[i + 1];
				if (b > hi) break;
				++total;
				const double err = std::abs(b - a - dur);
				if (err > tol + TIME_EPS) continue;
				++matched;
				if (!hasFirst) { hasFirst = true; firstS = a; }
				if (!hasPrecise && err / dur <= LEVEL_MATCH_TOL) { hasPrecise = true; preciseS = a; }
			}
			if (!hasFirst) return false;
			out = { matched * 2 > total, hasPrecise ? preciseS : firstS, dur };
			return true;
		}

		bool barsMatch(bool hasBars, const MeasuredBars& bars, double bpm, double meter)
		{
			return hasBars && std::abs((bars.durationS * bpm) / (60.0 * meter) - 1.0) <= LEVEL_MATCH_TOL;
		}

		double suggestedBpm(double bpm, double startS, double endS, double startBeat = 0.0, double tolS = 0.01 + TIME_EPS)
		{
			const double spanS = endS - startS;
			const double beats = std::round(startBeat + (spanS * bpm) / 60.0) - startBeat;
			const double aligned = (60.0 * beats) / spanS;
			const double err = std::abs((beats * 60.0) / bpm - spanS);
			if (err > TIME_EPS && err <= tolS && isValidBpm(aligned) && std::abs(aligned / bpm - 1.0) <= 0.02)
				return aligned;
			return bpm;
		}

		struct SectionData { double beat{ 0.0 }, bpm{ 120.0 }, meter{ 4.0 }; };
		struct JoinResult { bool ok{ false }; double beat{ 0.0 }; bool hasBridge{ false }; SectionData bridge{}; };

		JoinResult joinSections(const SectionData& prev, double startS, double endS, const std::vector<double>& peaks, double refBeat = 0.0)
		{
			const double period = 60.0 / prev.bpm;
			const double ideal = prev.beat + (endS - startS) / period;
			const double whole = std::round(ideal);
			const double beat = (std::abs(ideal - whole) <= BEAT_EPS) ? whole : (refBeat + std::round(ideal - refBeat + BEAT_EPS));
			if (beat - prev.beat < MIN_SECTION_BEAT_GAP - BEAT_EPS || endS - startS < MIN_SECTION_TIME_GAP_S - TIME_EPS)
				return {};
			if (std::abs(ideal - beat) <= BEAT_EPS)
				return { true, beat, false, {} };

			const double first = std::ceil(prev.beat + std::max(MIN_SECTION_BEAT_GAP, MIN_SECTION_TIME_GAP_S / period) - BEAT_EPS);
			const double last = std::floor(beat) - 1.0;
			double from = std::max(first, last);
			if (last > first && prev.meter > 1.0)
			{
				const double bars = std::ceil(roundBoundary((beat - prev.beat) / prev.meter)) - 1.0;
				const double bar = roundBoundary(prev.beat + bars * prev.meter);
				double aligned = bar;
				for (int n = 1; n < 4 && std::floor(aligned) != aligned; ++n)
					aligned = roundBoundary(prev.beat + (bars - n) * prev.meter);
				const double finalPulse = bar + std::ceil(roundBoundary(beat - bar)) - 1.0;
				const double err = std::abs(ideal - beat) * period;
				if (std::floor(aligned) == aligned && aligned >= first && aligned <= last &&
					err * (finalPulse - aligned) <= 0.02 * (beat - aligned))
				{
					from = aligned;
				}
				else if (!peaks.empty())
				{
					const int idx = searchSorted(peaks, endS - BEAT_MATCH_WINDOW_S) - 1;
					const double finalPk = (idx >= 0) ? peaks[idx] : -std::numeric_limits<double>::infinity();
					const double clear = std::ceil(prev.beat + (finalPk - BEAT_MATCH_WINDOW_S - startS) / period);
					from = std::min(last, std::max(first, std::max(std::ceil(bar), clear)));
				}
			}
			const double remaining = endS - startS - (from - prev.beat) * period;
			if (beat - from < MIN_SECTION_BEAT_GAP - BEAT_EPS || remaining < MIN_SECTION_TIME_GAP_S - TIME_EPS)
				return {};
			const double bpm = (60.0 * (beat - from)) / remaining;
			if (!isValidBpm(bpm)) return {};
			return { true, beat, true, { from, bpm, prev.meter } };
		}

		bool planFitInternal(
			const TimingDraft& inDraft,
			int index,
			double startS,
			double bpm,
			bool lockLater,
			const std::vector<double>& peaks,
			int& nextAnchorId,
			TimingDraft& outDraft,
			std::string& outReason)
		{
			if (index < 0 || index >= static_cast<int>(inDraft.anchors.size()) || !isValidBpm(bpm))
			{
				outReason = "bpmRange";
				return false;
			}
			TimingDraft draft = inDraft;
			const auto allTimes = getAnchorTimesS(draft);

			// Build targets skipping bridge markers after keepThrough
			const int keepThrough = lockLater ? index : static_cast<int>(draft.anchors.size());
			std::vector<double> tTimes;
			std::vector<TimingAnchor> tAnchors;
			std::vector<int> tIndices;
			if (!draft.bridgeIds.empty() && keepThrough < static_cast<int>(draft.anchors.size()) - 1)
			{
				for (int i = 0; i < static_cast<int>(draft.anchors.size()); ++i)
				{
					if (i > keepThrough && draft.bridgeIds.count(draft.anchors[i].id)) continue;
					tTimes.push_back(allTimes[i]);
					tAnchors.push_back(draft.anchors[i]);
					tIndices.push_back(i);
				}
				tIndices.push_back(static_cast<int>(draft.anchors.size()));
			}
			else
			{
				tTimes = allTimes;
				tAnchors = draft.anchors;
			}

			int curTargetIdx = index;
			for (size_t i = 0; i < tAnchors.size(); ++i)
				if (tAnchors[i].id == draft.anchors[index].id) { curTargetIdx = static_cast<int>(i); break; }

			const auto cur = draft.anchors[index];
			const double originalS = allTimes[index];
			double beat = cur.beat;
			int start = index;
			bool hasBefore = false;
			SectionData before{};

			if (index > 0 && std::abs(startS - originalS) > TIME_EPS)
			{
				if (draft.bridgeIds.count(draft.anchors[index - 1].id)) --start;
				if (start - 1 < 0) { outReason = "previousSection"; return false; }
				const auto& prev = draft.anchors[start - 1];
				const double prevS = allTimes[start - 1];
				const double spanS = startS - prevS;
				const double whole = std::round(prev.beat + (spanS * prev.bpm) / 60.0 + BEAT_EPS);
				const double gridS = prevS + ((whole - prev.beat) * 60.0) / prev.bpm;
				if (whole <= MAX_BEAT && whole - prev.beat >= MIN_SECTION_BEAT_GAP - BEAT_EPS &&
					gridS - prevS >= MIN_SECTION_TIME_GAP_S - TIME_EPS &&
					std::abs(gridS - startS) <= MIN_CLICK_INTERVAL_S &&
					std::abs(gridS - originalS) <= DETECTED_RADIUS_S)
				{
					beat = whole;
					startS = gridS;
				}
				else
				{
					const auto jr = joinSections({ prev.beat, prev.bpm, prev.meter }, prevS, startS, peaks, cur.beat);
					if (jr.ok && std::abs(jr.beat - cur.beat) < BEAT_EPS)
					{
						hasBefore = jr.hasBridge;
						before = jr.bridge;
					}
					else
					{
						outReason = "offBeat";
						return false;
					}
				}
			}

			if (curTargetIdx + 1 < static_cast<int>(tAnchors.size()) && lockLater)
			{
				const double endS = tTimes[curTargetIdx + 1];
				const double tol = std::min({ MIN_CLICK_INTERVAL_S, (std::min(1.0, cur.meter) * 15.0) / bpm, (endS - startS) / 10.0 });
				bpm = suggestedBpm(bpm, startS, endS, beat, tol + TIME_EPS);
			}

			if (bpm == cur.bpm && std::abs(startS - originalS) <= TIME_EPS)
			{
				outDraft = draft;
				return true;
			}

			if (beat > MAX_BEAT) { outReason = "beatRange"; return false; }
			SectionData proposed{ beat, bpm, cur.meter };
			struct FollowEntry { bool isAnchor; TimingAnchor a; SectionData s; };
			std::vector<FollowEntry> following;
			int end = curTargetIdx + 1;
			double delta = 0.0;
			double curTimeS = startS;
			SectionData curSec = proposed;

			if (!lockLater && end < static_cast<int>(tAnchors.size()) && tAnchors[end].beat - beat < MIN_SECTION_BEAT_GAP - BEAT_EPS)
			{
				outReason = "nextSection";
				return false;
			}

			while (lockLater && end < static_cast<int>(tAnchors.size()))
			{
				const auto& anchor = tAnchors[end];
				const double endS = tTimes[end];
				const double rBeat = roundBoundary(anchor.beat);
				const double ref = (std::floor(rBeat) == rBeat) ? rBeat : roundBoundary(rBeat + delta);
				const auto after = joinSections(curSec, curTimeS, endS, peaks, ref);
				if (!after.ok) { outReason = "nextSection"; return false; }
				if (after.beat > MAX_BEAT) { outReason = "beatRange"; return false; }
				if (after.hasBridge) following.push_back({ false, {}, after.bridge });
				delta = roundBoundary(after.beat - anchor.beat);
				if (std::floor(delta) == delta) break;
				TimingAnchor upd = anchor; upd.beat = after.beat;
				following.push_back({ true, upd, {} });
				curSec = { upd.beat, upd.bpm, upd.meter };
				curTimeS = endS;
				++end;
			}

			const int endIdx = !tIndices.empty() ? tIndices[std::min(end, static_cast<int>(tIndices.size()) - 1)] : end;
			if (!draft.anchors.empty() && draft.anchors.back().beat + delta > MAX_BEAT)
			{
				outReason = "beatRange";
				return false;
			}

			outDraft = {};
			outDraft.offsetS = (index == 0) ? normalizeOffset(startS) : draft.offsetS;
			outDraft.bridgeIds = draft.bridgeIds;
			for (int i = 0; i < start; ++i) outDraft.anchors.push_back(draft.anchors[i]);
			for (int i = start; i < std::min(endIdx, static_cast<int>(draft.anchors.size())); ++i)
				outDraft.bridgeIds.erase(draft.anchors[i].id);
			if (hasBefore)
			{
				const int bid = nextAnchorId++;
				outDraft.bridgeIds.insert(bid);
				outDraft.anchors.push_back(TimingAnchor{ bid, before.beat, before.bpm, before.meter });
			}
			outDraft.anchors.push_back(TimingAnchor{ cur.id, proposed.beat, proposed.bpm, proposed.meter });
			for (const auto& f : following)
			{
				if (f.isAnchor) outDraft.anchors.push_back(f.a);
				else
				{
					const int bid = nextAnchorId++;
					outDraft.bridgeIds.insert(bid);
					outDraft.anchors.push_back(TimingAnchor{ bid, f.s.beat, f.s.bpm, f.s.meter });
				}
			}
			for (int i = endIdx; i < static_cast<int>(draft.anchors.size()); ++i)
			{
				TimingAnchor tail = draft.anchors[i];
				if (delta != 0.0) tail.beat += delta;
				outDraft.anchors.push_back(tail);
			}
			return true;
		}
	}

	TimingDraft mapDetectedTimingToDraft(const CachedTimingModel& model, double durationS, int& nextAnchorId)
	{
		const auto source = readerTimingEvents(model.result, durationS, 60.0 / MAX_TIMING_BPM - TIME_EPS);
		TimingDraft out;
		if (source.empty())
		{
			out.anchors.push_back(TimingAnchor{ nextAnchorId++, 0.0, 120.0, 4.0 });
			return out;
		}

		out.offsetS = normalizeOffset(source[0].timeS);
		double startS = out.offsetS;
		for (size_t i = 0; i < source.size(); ++i)
		{
			double bpm = source[i].bpm;
			const double meter = source[i].meter;
			const double timeS = source[i].timeS;
			const double spanS = (i + 1 < source.size()) ? (source[i + 1].timeS - timeS) : std::numeric_limits<double>::infinity();
			const double beats = (spanS * bpm) / 60.0;
			if (beats < 1.5 - BEAT_EPS && std::abs(beats - 1.0) > BEAT_EPS && spanS <= 60.0 / MIN_TIMING_BPM)
				bpm = std::min(60.0 / spanS, MAX_TIMING_BPM);

			JoinResult end{ true, 0.0, false, {} };
			if (!out.anchors.empty())
			{
				const auto& prev = out.anchors.back();
				end = joinSections({ prev.beat, prev.bpm, prev.meter }, startS, timeS, model.beatPeakTimes);
				if (!end.ok) continue;
			}
			if (end.beat > MAX_BEAT) break;
			if (end.hasBridge)
			{
				const int bid = nextAnchorId++;
				out.bridgeIds.insert(bid);
				out.anchors.push_back(TimingAnchor{ bid, end.bridge.beat, end.bridge.bpm, end.bridge.meter });
			}
			out.anchors.push_back(TimingAnchor{ nextAnchorId++, end.beat, bpm, meter });
			startS = timeS;
		}
		if (out.anchors.empty())
			out.anchors.push_back(TimingAnchor{ nextAnchorId++, 0.0, 120.0, 4.0 });
		return out;
	}

	FitSectionSummary checkFitWithModel(
		const TimingDraft& draft,
		int sectionIndex,
		const CachedTimingModel& model,
		double durationS,
		bool includeTransition)
	{
		FitSectionSummary out;
		if (sectionIndex < 0 || sectionIndex >= static_cast<int>(draft.anchors.size()))
			return out;

		const auto times = getAnchorTimesS(draft);
		const auto& anchor = draft.anchors[sectionIndex];
		const double startS = times[sectionIndex];
		bool useBridge = includeTransition && (sectionIndex + 1 < static_cast<int>(draft.anchors.size())) &&
							   draft.bridgeIds.count(draft.anchors[sectionIndex + 1].id);
		const int endIdx = sectionIndex + (useBridge ? 2 : 1);
		const double nextStart = (endIdx < static_cast<int>(times.size())) ? times[endIdx] : std::numeric_limits<double>::infinity();
		const double endS = std::min(nextStart, durationS);
		const double period = 60.0 / std::max(1.0, anchor.bpm);
		if (!(period > 0.0) || endS <= startS) return out;

		const double matchTol = std::min(0.25 * period, BEAT_MATCH_WINDOW_S);

		// Generate click times for this section (and optional bridge)
		std::vector<double> clicks;
		auto emitRange = [&](const TimingAnchor& a, double sT, double eT) {
			const double bd = 60.0 / std::max(1.0, a.bpm);
			const double m = std::max(0.1, a.meter);
			for (int bar = 0; ; ++bar)
			{
				const double barT = sT + bar * m * bd;
				if (barT >= eT - 1e-6) break;
				const int maxB = static_cast<int>(std::ceil(m - 1e-6));
				for (int b = 0; b < maxB; ++b)
				{
					const double t = barT + b * bd;
					if (t >= eT - 1e-6 || t >= sT + (bar + 1) * m * bd - 1e-6) break;
					clicks.push_back(t);
				}
			}
		};
		if (useBridge)
		{
			const auto& br = draft.anchors[sectionIndex + 1];
			emitRange(anchor, startS, times[sectionIndex + 1]);
			emitRange(br, times[sectionIndex + 1], endS);
		}
		else
		{
			emitRange(anchor, startS, endS);
		}

		const auto& peakTimes = model.beatPeakTimes;
		const int first = searchSorted(peakTimes, startS - matchTol);
		const int end = searchSorted(peakTimes, std::min(durationS, nextStart - BEAT_MATCH_WINDOW_S));
		out.peakCount = std::max(0, end - first);
		out.clickCount = static_cast<int>(clicks.size());

		std::vector<double> errorsMs;
		int peak = first;
		for (size_t ci = 0; ci < clicks.size(); ++ci)
		{
			const double timeS = clicks[ci];
			if (peak >= end) break;
			double t = peakTimes[peak];
			while (peak + 1 < end)
			{
				const double later = peakTimes[peak + 1];
				if (std::abs(later - timeS) >= std::abs(t - timeS)) break;
				t = later; ++peak;
			}
			const double dist = std::abs(t - timeS);
			if (dist > matchTol) continue;
			if (ci + 1 < clicks.size() && std::abs(t - clicks[ci + 1]) < dist) continue;
			++peak;
			errorsMs.push_back(dist * 1000.0);
		}

		out.matchedBeats = static_cast<int>(errorsMs.size());
		if (!errorsMs.empty())
		{
			out.hasMedianError = true;
			out.medianErrorMs = std::round(sortedMedian(errorsMs) * 10.0) / 10.0;
		}
		return out;
	}

	FitModelResult previewFitSectionWithModel(
		const TimingDraft& draft,
		int sectionIndex,
		const CachedTimingModel& model,
		double durationS,
		bool lockLaterSections,
		bool hasContent,
		int& nextAnchorId)
	{
		FitModelResult res;
		res.sectionIndex = sectionIndex;
		if (sectionIndex < 0 || sectionIndex >= static_cast<int>(draft.anchors.size()))
		{
			res.reason = "noPeaks";
			return res;
		}

		const auto& anchor = draft.anchors[sectionIndex];
		const bool first = (sectionIndex == 0);
		const double safeDur = std::max(0.0, std::isfinite(durationS) ? durationS : (model.beat.size() / TD_FPS));
		const auto times = getAnchorTimesS(draft);
		const double anchorT = times[sectionIndex];
		const double startS = fitStart(anchorT);
		const double endS = std::min(safeDur, (sectionIndex + 1 < static_cast<int>(times.size())) ? times[sectionIndex + 1] : safeDur);
		if (endS <= anchorT) { res.reason = "noPeaks"; return res; }

		const int i0 = searchSorted(model.beatPeakTimes, startS);
		const int i1 = searchSorted(model.beatPeakTimes, endS);
		if (i1 - i0 < 2) { res.reason = "noPeaks"; return res; }

		std::vector<double> pt(model.beatPeakTimes.begin() + i0, model.beatPeakTimes.begin() + i1);
		std::vector<double> pw(model.beatPeakProbs.begin() + i0, model.beatPeakProbs.begin() + i1);
		const bool hasPrev = (sectionIndex > 0);
		const double prevBpm = hasPrev ? draft.anchors[sectionIndex - 1].bpm : 0.0;
		const bool isDefault = first && !hasContent && std::abs(anchor.bpm - 160.0) < 1e-9;
		const bool isInherited = hasPrev && std::abs(prevBpm - anchor.bpm) < 1e-9;

		// fitFromMarker
		Line runLine; bool hasRun = false, runFollowsBars = false;
		for (int sz = MIN_PEAKS; (!hasRun || runLine.peakCount < static_cast<int>(pt.size())); sz *= 2)
		{
			const int n = std::min(sz, static_cast<int>(pt.size()));
			const double hi = pt[n - 1];
			Line next;
			bool ok = hasRun
				? fitAt(pt.data(), pw.data(), n, runLine.origin, runLine.period, startS, hi, next)
				: fitQuick(pt.data(), pw.data(), n, startS, hi, 4, next);
			if (std::floor(anchor.meter) == anchor.meter && (!ok || !coversPulse(next)))
			{
				if (sz == MIN_PEAKS && sz < static_cast<int>(pt.size())) continue;
				if (!hasRun || runLine.peakCount != MIN_PEAKS) break;
				ok = fitQuick(pt.data(), pw.data(), n, startS, hi, 4, next);
			}
			if (!ok) break;
			const bool uniform = coversPulse(next);
			if (!uniform && std::floor(anchor.meter) == anchor.meter) break;
			runLine = next; hasRun = true; runFollowsBars = !uniform;
			if (n == static_cast<int>(pt.size())) break;
		}

		Line wholeLine; bool hasWhole = false;
		const bool agrees = hasRun && !isDefault && !isInherited && nearTempo(lineBpm(runLine), anchor.bpm);
		if (!hasRun || (first && !agrees))
		{
			hasWhole = fitGrown(pt.data(), pw.data(), static_cast<int>(pt.size()), startS, endS, wholeLine) ||
					   fitQuick(pt.data(), pw.data(), static_cast<int>(pt.size()), startS, endS, 4, wholeLine);
		}
		const bool useRun = hasRun && !(hasWhole && coversPulse(wholeLine));
		bool hasLine = useRun || hasWhole;
		Line line = useRun ? runLine : wholeLine;
		if (useRun && runLine.peakCount < static_cast<int>(pt.size()))
		{
			pt.resize(runLine.peakCount);
			pw.resize(runLine.peakCount);
		}

		MeasuredBars bars;
		const bool hasBars = measureBars(model.barPeakTimes, startS, useRun ? runLine.hi : (endS - BEAT_MATCH_WINDOW_S), bars);
		const Platt beatCal{ FROZEN_BEAT_A, FROZEN_BEAT_B };
		std::vector<double> beatD(model.beat.begin(), model.beat.end());
		std::vector<double> barD(model.bar.begin(), model.bar.end());

		if (hasLine && !(useRun && runFollowsBars))
		{
			const double baseBpm = lineBpm(line);
			double chosenFactor = 1.0, chosenOrigin = line.origin;
			bool foundFactor = false;
			for (double f : FACTORS)
				if (barsMatch(hasBars, bars, baseBpm * f, anchor.meter) && (isDefault || nearTempo(baseBpm * f, anchor.bpm)))
				{
					chosenFactor = f; foundFactor = true; break;
				}
			if (!foundFactor && !((isDefault ? (baseBpm >= 50.0 && baseBpm <= 240.0) : nearTempo(baseBpm, anchor.bpm)) && coversPulse(line)))
			{
				double bestScore = -std::numeric_limits<double>::infinity();
				double bestDist = std::numeric_limits<double>::infinity();
				for (double f : FACTORS)
				{
					const double bpm = baseBpm * f;
					const bool matchesTempo = !isDefault && std::abs(bpm / anchor.bpm - 1.0) <= LEVEL_MATCH_TOL;
					const bool measuredPulse = isInherited && f == 1.0;
					if ((bpm < 50.0 || bpm > 240.0) && !matchesTempo && !measuredPulse) continue;
					double ph = line.origin;
					const double sc = levelEvidence(beatD, line, f, beatCal, FROZEN_LATENCY_S, ph);
					const double dist = std::abs(std::log2(isDefault ? f : (bpm / anchor.bpm)));
					if (sc > bestScore + TD_TIE_EPS || (std::abs(sc - bestScore) <= TD_TIE_EPS && dist < bestDist))
					{
						bestScore = sc; bestDist = dist; chosenFactor = f; chosenOrigin = ph; foundFactor = true;
					}
				}
			}
			if (foundFactor && chosenFactor != 1.0)
			{
				Line refit;
				if (fitAt(pt.data(), pw.data(), static_cast<int>(pt.size()), chosenOrigin, line.period / chosenFactor, line.lo, line.hi, refit))
					line = refit;
				else { line.origin = chosenOrigin; line.period /= chosenFactor; }
			}
		}
		else if (!first && !hasLine)
		{
			hasLine = fitAt(pt.data(), pw.data(), static_cast<int>(pt.size()), pt[0], 60.0 / anchor.bpm, startS, endS, line);
		}
		if (!hasLine) { res.reason = "noPeaks"; return res; }

		auto kp = keptPeaks(pt.data(), pw.data(), static_cast<int>(pt.size()), line.origin, line.period);
		double bpm = lineBpm(line), origin = line.origin;
		if (kp.ks.size() >= 2) snapFree(line, kp, false, SNAP_MARGIN, bpm, origin);
		const double fittedBpm = clampBpm(bpm);
		double newStartS = anchorT;

		if (first)
		{
			const double nextT = (lockLaterSections && times.size() > 1) ? times[1] : std::numeric_limits<double>::infinity();
			const double limit = std::isfinite(nextT) ? (nextT - MIN_SECTION_TIME_GAP_S) : std::numeric_limits<double>::infinity();
			const double period = 60.0 / fittedBpm;
			const double barS = anchor.meter * period;
			double off = anchorT;
			const bool useBars = !(std::floor(anchor.meter) == anchor.meter && (hasContent || anchorT != 0.0)) && barsMatch(hasBars, bars, fittedBpm, anchor.meter);
			const double maxOff = useBars ? std::min(limit, (!hasContent && draft.offsetS == 0.0) ? MAX_LEAD_PAD_S : std::numeric_limits<double>::infinity()) : limit;
			if (!useBars)
			{
				off = alignOffset(origin, period, anchorT, maxOff);
			}
			else
			{
				const int firstBeatIdx = searchSorted(model.beatPeakTimes, fitStart(anchorT));
				const double firstBeat = (firstBeatIdx < static_cast<int>(model.beatPeakTimes.size())) ? model.beatPeakTimes[firstBeatIdx] : origin;
				double startB = origin + roundHalfUp((firstBeat - origin) / period) * period;
				if (startB < 0.0) startB += std::ceil(-startB / period) * period;
				const int nBeats = std::max(1, std::min(20000, static_cast<int>(std::ceil((safeDur - startB) / period))));
				if (!barD.empty() && nBeats >= static_cast<int>(anchor.meter) && std::floor(anchor.meter) == anchor.meter)
				{
					std::vector<double> zBar, pBar;
					sampleBeatBars(barD, startB, period, nBeats, FROZEN_LATENCY_S, Platt{ SHIP_BAR_A, SHIP_BAR_B }, zBar, pBar);
					std::vector<int> bi; std::vector<double> bw;
					barCountsFromPeaks(model.barPeakTimes, model.barPeakProbs, startB, period, safeDur, bi, bw);
					const int ph = voteBarPhase(bi, bw, pBar, static_cast<int>(anchor.meter), 0, nBeats);
					const double cand = startB + ph * period;
					if (cand < safeDur - 1e-6) startB = cand;
				}
				off = alignOffset(startB, barS, anchorT, maxOff);
			}
			const double rounded = normalizeOffset(std::round(off * 1000.0) / 1000.0);
			newStartS = (std::abs(off - draft.offsetS) < 0.0005) ? draft.offsetS : ((rounded <= limit) ? rounded : off);
		}
		else
		{
			const double period = 60.0 / bpm;
			const double pulse = (hasWhole && wholeLine.period < line.period) ? (period * 0.5) : period;
			const double tol = std::max(KEEP_TOL * period, BEAT_MATCH_WINDOW_S + TIME_EPS);
			const double aligned = alignOffset(origin, pulse, anchorT);
			const double err = std::abs(aligned - anchorT);
			const double reach = std::min(DETECTED_RADIUS_S, pulse / 3.0) + TIME_EPS;
			if (hasPrev && err > BEAT_MATCH_WINDOW_S + TIME_EPS && err <= reach)
				newStartS = aligned;
			else if (err > tol)
			{
				res.reason = "offBeat";
				return res;
			}
		}

		TimingDraft applied;
		std::string reason;
		if (!planFitInternal(draft, sectionIndex, newStartS, fittedBpm, lockLaterSections, model.beatPeakTimes, nextAnchorId, applied, reason))
		{
			res.reason = reason;
			return res;
		}

		int outIdx = sectionIndex;
		for (int i = 0; i < static_cast<int>(applied.anchors.size()); ++i)
			if (applied.anchors[i].id == anchor.id) { outIdx = i; break; }

		res.ok = true;
		res.sectionIndex = outIdx;
		res.previewDraft = std::move(applied);
		res.fittedBpm = res.previewDraft.anchors[outIdx].bpm;
		res.summary = checkFitWithModel(res.previewDraft, outIdx, model, safeDur, lockLaterSections);
		return res;
	}
}
