#include "TimingEditorWindow.h"
#include "TempoDetect/TempoDetectAssets.h"
#include "TempoDetect/TempoDetectAssist.h"
#include "TempoDetect/TempoDetectEngine.h"
#include "TempoDetect/TempoDetectMel.h"
#include "TempoDetect/TempoDetectReader.h"
#include "Application.h"
#include "Constants.h"
#include "IO.h"
#include "IconsFontAwesome5.h"
#include "ScoreContext.h"
#include "ScoreEditorTimeline.h"
#include "Tempo.h"
#include "ImGui/imgui.h"
#include "ImGui/imgui_stdlib.h"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <limits>
#include <map>
#include <numeric>
#include <set>
#include <sstream>

namespace MikuMikuWorld
{
	namespace
	{
		constexpr double MIN_TIMING_BPM = 1.0;
		constexpr double MAX_TIMING_BPM = 10000.0;
		constexpr double MAX_TIMING_BEAT = 100000.0;
		constexpr double MAX_TIMING_METER = 100000.0;
		constexpr double MIN_SECTION_BEAT_GAP = 1.0 / 48.0;
		constexpr double MIN_SECTION_TIME_GAP_S = 0.001;
		constexpr double BEAT_EPS = 1e-9;
		constexpr double TIME_EPS = 1e-12;
		constexpr size_t MAX_HISTORY_ENTRIES = 100;

		constexpr double MIN_PX_PER_SEC = 18.0;
		constexpr double MAX_PX_PER_SEC = 1400.0;
		constexpr double CLICK_LOOKAHEAD_S = 0.045;
		constexpr double MIN_LOOP_DURATION_S = 0.10;

		constexpr int MAX_TAP_SAMPLES = 24;
		constexpr double TAP_RESET_GAP_S = 2.5;
		constexpr double TAP_CLICK_RETURN_MIN_S = 0.6;
		constexpr double TAP_CLICK_RETURN_MAX_S = 2.4;
		constexpr double TAP_CLICK_RETURN_SINGLE_S = 1.5;
		constexpr double TAP_CLICK_RETURN_MULT = 2.5;

		constexpr double SNAP_GRID_WINDOW_S = 0.050;
		constexpr double SNAP_DETECTED_WINDOW_S = 0.100;
		constexpr double SNAP_DIVS[] = { 1.0, 2.0, 3.0, 4.0, 6.0, 8.0 };
		constexpr const char* SNAP_LABELS[] = { "1 Beat", "1/2", "1/3", "1/4", "1/6", "1/8", "Detected" };

		double normalizeZero(double v)
		{
			return (!std::isfinite(v) || v == 0.0) ? 0.0 : v;
		}

		bool isValidBpm(double bpm)
		{
			return std::isfinite(bpm) && bpm >= MIN_TIMING_BPM && bpm <= MAX_TIMING_BPM;
		}

		bool isValidMeter(double meter)
		{
			return std::isfinite(meter) && meter > 0.0 && meter <= MAX_TIMING_METER;
		}

		double clampBpm(double bpm)
		{
			return std::clamp(bpm, MIN_TIMING_BPM, MAX_TIMING_BPM);
		}

		double clampMaxBeat(double beat)
		{
			return (beat > MAX_TIMING_BEAT && beat <= MAX_TIMING_BEAT + BEAT_EPS) ? MAX_TIMING_BEAT : beat;
		}

		double bpmFromSpan(double beats, double seconds)
		{
			if (seconds <= 1e-9 || beats <= 0.0)
				return MIN_TIMING_BPM;
			double bpm = (60.0 * beats) / seconds;
			double limit = clampBpm(bpm);
			return (std::abs((60.0 * beats) / limit - seconds) <= TIME_EPS) ? limit : bpm;
		}

		std::string formatCompactDouble(double v, int maxDecimals = 4)
		{
			char buf[64];
			std::snprintf(buf, sizeof(buf), "%.*f", maxDecimals, v);
			std::string s(buf);
			if (s.find('.') != std::string::npos)
			{
				while (!s.empty() && s.back() == '0')
					s.pop_back();
				if (!s.empty() && s.back() == '.')
					s.pop_back();
			}
			if (s == "-0")
				return "0";
			return s;
		}

		std::string formatTimeMmSsMs(double sec)
		{
			bool neg = sec < 0.0;
			double a = std::abs(sec);
			int totalMs = static_cast<int>(std::llround(a * 1000.0));
			int ms = totalMs % 1000;
			int totalSec = totalMs / 1000;
			int s = totalSec % 60;
			int totalMin = totalSec / 60;
			int m = totalMin % 60;
			int h = totalMin / 60;

			char buf[64];
			if (h > 0)
				std::snprintf(buf, sizeof(buf), "%s%d:%02d:%02d.%03d", neg ? "-" : "", h, m, s, ms);
			else
				std::snprintf(buf, sizeof(buf), "%s%02d:%02d.%03d", neg ? "-" : "", m, s, ms);
			return buf;
		}

		std::string formatOffsetMs(double offsetS)
		{
			double ms = normalizeZero(offsetS * 1000.0);
			char buf[64];
			std::snprintf(buf, sizeof(buf), "%.2f", ms);
			std::string s(buf);
			if (s.find('.') != std::string::npos)
			{
				while (!s.empty() && s.back() == '0')
					s.pop_back();
				if (!s.empty() && s.back() == '.')
					s.pop_back();
			}
			if (s == "-0")
				return "0";
			return s;
		}

		bool parseDecimalInput(const std::string& raw, double& out)
		{
			std::string s = IO::trim(raw);
			if (s.empty())
				return false;
			// Handle unicode minus
			if (s.size() >= 3 && static_cast<unsigned char>(s[0]) == 0xE2 &&
				static_cast<unsigned char>(s[1]) == 0x88 && static_cast<unsigned char>(s[2]) == 0x92)
			{
				s.replace(0, 3, "-");
			}
			bool hasDot = (s.find('.') != std::string::npos);
			bool hasComma = (s.find(',') != std::string::npos);
			if (hasDot && hasComma)
				return false;
			std::replace(s.begin(), s.end(), ',', '.');
			char* endPtr = nullptr;
			double val = std::strtod(s.c_str(), &endPtr);
			if (endPtr == s.c_str() || *endPtr != '\0' || !std::isfinite(val))
				return false;
			out = normalizeZero(val);
			return true;
		}

		bool parseTimeInput(const std::string& raw, double& out)
		{
			std::string s = IO::trim(raw);
			if (s.empty())
				return false;
			if (s.size() >= 3 && static_cast<unsigned char>(s[0]) == 0xE2 &&
				static_cast<unsigned char>(s[1]) == 0x88 && static_cast<unsigned char>(s[2]) == 0x92)
			{
				s.replace(0, 3, "-");
			}
			if (s.find(':') == std::string::npos)
				return parseDecimalInput(s, out);

			double sign = 1.0;
			if (!s.empty() && s[0] == '-')
			{
				sign = -1.0;
				s.erase(0, 1);
			}
			else if (!s.empty() && s[0] == '+')
			{
				s.erase(0, 1);
			}

			std::vector<std::string> parts = IO::split(s, ":");
			if (parts.size() != 2 && parts.size() != 3)
				return false;

			double sec = 0.0;
			if (!parseDecimalInput(parts.back(), sec) || sec < 0.0 || sec >= 60.0)
				return false;

			double minVal = 0.0;
			if (!parseDecimalInput(parts[parts.size() - 2], minVal) || minVal < 0.0 || std::floor(minVal) != minVal)
				return false;

			double hrs = 0.0;
			if (parts.size() == 3)
			{
				if (minVal >= 60.0)
					return false;
				if (!parseDecimalInput(parts[0], hrs) || hrs < 0.0 || std::floor(hrs) != hrs)
					return false;
			}

			double total = sign * (hrs * 3600.0 + minVal * 60.0 + sec);
			if (!std::isfinite(total))
				return false;
			out = normalizeZero(total);
			return true;
		}

		std::vector<double> getAnchorTimesS(const TimingDraft& d)
		{
			std::vector<double> times;
			times.reserve(d.anchors.size());
			double t = d.offsetS;
			for (size_t i = 0; i < d.anchors.size(); ++i)
			{
				if (i > 0)
				{
					const auto& prev = d.anchors[i - 1];
					const auto& cur = d.anchors[i];
					double bpm = (prev.bpm > 0.0) ? prev.bpm : 60.0;
					t += (cur.beat - prev.beat) * (60.0 / bpm);
				}
				times.push_back(t);
			}
			return times;
		}

		int findSectionIndexAtBeat(const TimingDraft& d, double beat)
		{
			if (d.anchors.empty())
				return 0;
			int idx = 0;
			for (size_t i = 1; i < d.anchors.size(); ++i)
			{
				if (d.anchors[i].beat <= beat + BEAT_EPS)
					idx = static_cast<int>(i);
				else
					break;
			}
			return idx;
		}

		int findSectionIndexAtTime(const TimingDraft& d, const std::vector<double>& times, double audioS)
		{
			if (times.empty())
				return 0;
			int idx = 0;
			for (size_t i = 1; i < times.size(); ++i)
			{
				if (times[i] <= audioS + TIME_EPS)
					idx = static_cast<int>(i);
				else
					break;
			}
			return idx;
		}

		double draftBeatToAudioS(const TimingDraft& d, double beat)
		{
			if (d.anchors.empty())
				return d.offsetS;
			const auto times = getAnchorTimesS(d);
			int idx = findSectionIndexAtBeat(d, beat);
			const auto& a = d.anchors[idx];
			double bpm = (a.bpm > 0.0) ? a.bpm : 60.0;
			return times[idx] + (beat - a.beat) * (60.0 / bpm);
		}

		double audioSToDraftBeat(const TimingDraft& d, double audioS)
		{
			if (d.anchors.empty())
				return 0.0;
			const auto times = getAnchorTimesS(d);
			int idx = findSectionIndexAtTime(d, times, audioS);
			const auto& a = d.anchors[idx];
			double bpm = (a.bpm > 0.0) ? a.bpm : 60.0;
			return a.beat + (audioS - times[idx]) * (bpm / 60.0);
		}

		bool isDraftEqual(const TimingDraft& a, const TimingDraft& b)
		{
			if (std::abs(normalizeZero(a.offsetS) - normalizeZero(b.offsetS)) > TIME_EPS)
				return false;
			if (a.anchors.size() != b.anchors.size())
				return false;
			for (size_t i = 0; i < a.anchors.size(); ++i)
			{
				if (std::abs(a.anchors[i].beat - b.anchors[i].beat) > BEAT_EPS ||
					std::abs(a.anchors[i].bpm - b.anchors[i].bpm) > 1e-9 ||
					std::abs(a.anchors[i].meter - b.anchors[i].meter) > 1e-9)
				{
					return false;
				}
			}
			return true;
		}

		double sortedMedian(std::vector<double> vals)
		{
			if (vals.empty())
				return 0.0;
			std::sort(vals.begin(), vals.end());
			size_t n = vals.size();
			return (n % 2 == 1) ? vals[n / 2] : 0.5 * (vals[n / 2 - 1] + vals[n / 2]);
		}

		// Robust Huber IRLS linear fit: t_i ≈ origin + period * k_i
		// Returns true if fit succeeds, populating outOrigin, outPeriod, outSigmaS.
		bool robustLineFit(
			const std::vector<double>& ks,
			const std::vector<double>& ts,
			double initOrigin,
			double initPeriod,
			double& outOrigin,
			double& outPeriod,
			double& outSigmaS)
		{
			const size_t n = ks.size();
			if (n < 2 || ts.size() != n || !(initPeriod > 0.0))
				return false;

			double a = initOrigin;
			double b = initPeriod;
			double sigma = 0.0;

			std::vector<double> w(n, 1.0);
			std::vector<double> absRes(n, 0.0);

			for (int iter = 0; iter < 8; ++iter)
			{
				for (size_t i = 0; i < n; ++i)
					absRes[i] = std::abs(ts[i] - (a + b * ks[i]));

				double mad = sortedMedian(absRes);
				sigma = std::max(0.002, 1.4826 * mad);
				double kHuber = 1.345 * sigma;

				double sw = 0.0, sx = 0.0, sy = 0.0, sxx = 0.0, sxy = 0.0;
				for (size_t i = 0; i < n; ++i)
				{
					double r = absRes[i];
					double wi = (r <= kHuber) ? 1.0 : (kHuber / std::max(1e-12, r));
					w[i] = wi;
					sw += wi;
					sx += wi * ks[i];
					sy += wi * ts[i];
					sxx += wi * ks[i] * ks[i];
					sxy += wi * ks[i] * ts[i];
				}

				double denom = sw * sxx - sx * sx;
				if (std::abs(denom) <= 1e-12)
					return false;
				b = (sw * sxy - sx * sy) / denom;
				a = (sy - b * sx) / sw;
				if (!(b > 0.0) || !std::isfinite(a) || !std::isfinite(b))
					return false;
			}

			for (size_t i = 0; i < n; ++i)
				absRes[i] = std::abs(ts[i] - (a + b * ks[i]));
			sigma = 1.4826 * sortedMedian(absRes);

			outOrigin = a;
			outPeriod = b;
			outSigmaS = sigma;
			return true;
		}

		// ---- Draft Edit Operations (MIT port of next-sekai-editor-experiments core/draft.ts) ----

		bool editSetOffset(TimingDraft& d, double newOffsetS)
		{
			if (!std::isfinite(newOffsetS))
				return false;
			d.offsetS = normalizeZero(newOffsetS);
			return true;
		}

		bool editSetBpm(TimingDraft& d, int idx, double newBpm, bool lockLaterTimes, std::string& outErr)
		{
			if (idx < 0 || idx >= static_cast<int>(d.anchors.size()))
				return false;
			if (!isValidBpm(newBpm))
			{
				outErr = "BPM must be between 1 and 10,000.";
				return false;
			}

			const auto times = getAnchorTimesS(d);
			TimingDraft next = d;
			next.anchors[idx].bpm = newBpm;

			if (lockLaterTimes && idx + 1 < static_cast<int>(d.anchors.size()))
			{
				double spanS = times[idx + 1] - times[idx];
				double newNextBeat = d.anchors[idx].beat + (spanS * newBpm) / 60.0;
				double deltaBeat = newNextBeat - d.anchors[idx + 1].beat;

				if (newNextBeat - d.anchors[idx].beat < MIN_SECTION_BEAT_GAP - BEAT_EPS)
				{
					outErr = "Resulting section would be shorter than 1/48 beat.";
					return false;
				}
				if (d.anchors.back().beat + deltaBeat > MAX_TIMING_BEAT + BEAT_EPS)
				{
					outErr = "Later section would exceed maximum beat limit.";
					return false;
				}

				for (size_t j = static_cast<size_t>(idx) + 1; j < next.anchors.size(); ++j)
				{
					next.anchors[j].beat = clampMaxBeat(d.anchors[j].beat + deltaBeat);
				}
			}

			d = std::move(next);
			return true;
		}

		bool editSetBeat(TimingDraft& d, int idx, double newBeat, std::string& outErr)
		{
			if (idx <= 0 || idx >= static_cast<int>(d.anchors.size()))
			{
				outErr = "Beat 1 (first marker) cannot be moved in beats; adjust Offset instead.";
				return false;
			}
			if (!std::isfinite(newBeat) || newBeat < 0.0 || newBeat > MAX_TIMING_BEAT)
			{
				outErr = "Beat out of valid range.";
				return false;
			}
			double minBeat = d.anchors[idx - 1].beat + MIN_SECTION_BEAT_GAP;
			double maxBeat = (idx + 1 < static_cast<int>(d.anchors.size()))
				? (d.anchors[idx + 1].beat - MIN_SECTION_BEAT_GAP)
				: MAX_TIMING_BEAT;
			if (newBeat < minBeat - BEAT_EPS)
			{
				outErr = "Cannot move before the previous section.";
				return false;
			}
			if (newBeat > maxBeat + BEAT_EPS)
			{
				outErr = "Cannot move past the next section.";
				return false;
			}
			d.anchors[idx].beat = clampMaxBeat(std::clamp(newBeat, minBeat, maxBeat));
			return true;
		}

		bool editSetTime(TimingDraft& d, int idx, double newTimeS, bool lockLaterTimes, std::string& outErr)
		{
			if (idx < 0 || idx >= static_cast<int>(d.anchors.size()) || !std::isfinite(newTimeS))
				return false;
			if (idx == 0)
			{
				d.offsetS = normalizeZero(newTimeS);
				return true;
			}

			const auto times = getAnchorTimesS(d);
			double tPrev = times[idx - 1];
			double dTimePrev = newTimeS - tPrev;
			if (dTimePrev < MIN_SECTION_TIME_GAP_S - TIME_EPS)
			{
				outErr = "Too close to previous section (min 1 ms).";
				return false;
			}
			double dBeatPrev = d.anchors[idx].beat - d.anchors[idx - 1].beat;
			double newPrevBpm = bpmFromSpan(dBeatPrev, dTimePrev);
			if (!isValidBpm(newPrevBpm))
			{
				outErr = "Preceding BPM would fall outside [1, 10000].";
				return false;
			}

			TimingDraft next = d;
			next.anchors[idx - 1].bpm = newPrevBpm;

			if (lockLaterTimes && idx + 1 < static_cast<int>(d.anchors.size()))
			{
				double tNext = times[idx + 1];
				double dTimeNext = tNext - newTimeS;
				if (dTimeNext < MIN_SECTION_TIME_GAP_S - TIME_EPS)
				{
					outErr = "Too close to next section (min 1 ms).";
					return false;
				}
				double dBeatNext = d.anchors[idx + 1].beat - d.anchors[idx].beat;
				double newCurBpm = bpmFromSpan(dBeatNext, dTimeNext);
				if (!isValidBpm(newCurBpm))
				{
					outErr = "Section BPM would fall outside [1, 10000].";
					return false;
				}
				next.anchors[idx].bpm = newCurBpm;
			}

			d = std::move(next);
			return true;
		}

		bool editSetMeter(TimingDraft& d, int idx, double newMeter, std::string& outErr)
		{
			if (idx < 0 || idx >= static_cast<int>(d.anchors.size()))
				return false;
			if (!isValidMeter(newMeter))
			{
				outErr = "Meter must be positive (up to 100,000).";
				return false;
			}
			d.anchors[idx].meter = newMeter;
			return true;
		}

		bool editAlignToWholeBeat(TimingDraft& d, int idx, bool lockLaterTimes, std::string& outErr)
		{
			if (idx <= 0 || idx >= static_cast<int>(d.anchors.size()))
			{
				outErr = "First marker is already on Beat 1.";
				return false;
			}
			double curBeat = d.anchors[idx].beat;
			double targetBeat = std::round(curBeat);
			if (std::abs(curBeat - targetBeat) <= BEAT_EPS)
			{
				outErr = "Section is already on a whole beat.";
				return false;
			}

			auto tryTarget = [&](double candBeat, TimingDraft& outDraft) -> bool {
				const auto times = getAnchorTimesS(d);
				double tCur = times[idx];
				double tPrev = times[idx - 1];
				double dTimePrev = tCur - tPrev;
				double dBeatPrev = candBeat - d.anchors[idx - 1].beat;
				if (dBeatPrev < MIN_SECTION_BEAT_GAP - BEAT_EPS || dTimePrev < MIN_SECTION_TIME_GAP_S - TIME_EPS)
					return false;
				double newPrevBpm = bpmFromSpan(dBeatPrev, dTimePrev);
				if (!isValidBpm(newPrevBpm))
					return false;

				TimingDraft trial = d;
				trial.anchors[idx - 1].bpm = newPrevBpm;
				trial.anchors[idx].beat = candBeat;
				double deltaBeat = candBeat - curBeat;

				if (lockLaterTimes)
				{
					if (d.anchors.back().beat + deltaBeat > MAX_TIMING_BEAT + BEAT_EPS)
						return false;
					for (size_t j = static_cast<size_t>(idx) + 1; j < trial.anchors.size(); ++j)
						trial.anchors[j].beat = clampMaxBeat(d.anchors[j].beat + deltaBeat);
				}
				else if (idx + 1 < static_cast<int>(trial.anchors.size()))
				{
					if (trial.anchors[idx + 1].beat - candBeat < MIN_SECTION_BEAT_GAP - BEAT_EPS)
						return false;
				}
				outDraft = std::move(trial);
				return true;
			};

			TimingDraft result{};
			if (tryTarget(targetBeat, result))
			{
				d = std::move(result);
				return true;
			}
			// Fallback on exact half-beat to lower integer
			if (std::abs(std::abs(curBeat - std::floor(curBeat)) - 0.5) <= BEAT_EPS)
			{
				if (tryTarget(std::floor(curBeat), result))
				{
					d = std::move(result);
					return true;
				}
			}
			outErr = "Nearest whole beat is unavailable or exceeds BPM limits.";
			return false;
		}

		bool editScaleSong(TimingDraft& d, double factor, std::string& outErr)
		{
			TimingDraft next = d;
			for (size_t i = 0; i < next.anchors.size(); ++i)
			{
				double newBpm = d.anchors[i].bpm * factor;
				double newBeat = d.anchors[i].beat * factor;
				if (!isValidBpm(newBpm))
				{
					outErr = "Scaling would push a BPM outside [1, 10000].";
					return false;
				}
				if (newBeat < 0.0 || newBeat > MAX_TIMING_BEAT + BEAT_EPS)
				{
					outErr = "Scaling would exceed maximum beat limit.";
					return false;
				}
				if (i > 0 && newBeat - next.anchors[i - 1].beat < MIN_SECTION_BEAT_GAP - BEAT_EPS)
				{
					outErr = "Scaling would collapse two adjacent sections.";
					return false;
				}
				next.anchors[i].beat = clampMaxBeat(newBeat);
				next.anchors[i].bpm = newBpm;
			}
			d = std::move(next);
			return true;
		}

		bool editDeleteSection(TimingDraft& d, int idx, bool lockLaterTimes, int& outNewSelId, std::string& outErr)
		{
			if (idx <= 0 || idx >= static_cast<int>(d.anchors.size()))
			{
				outErr = "Cannot delete the first section.";
				return false;
			}
			const auto times = getAnchorTimesS(d);
			int prevId = d.anchors[idx - 1].id;
			double deltaBeat = 0.0;
			if (lockLaterTimes && idx + 1 < static_cast<int>(d.anchors.size()))
			{
				double spanS = times[idx + 1] - times[idx - 1];
				double newNextBeat = d.anchors[idx - 1].beat + (spanS * d.anchors[idx - 1].bpm) / 60.0;
				deltaBeat = newNextBeat - d.anchors[idx + 1].beat;
				if (d.anchors.back().beat + deltaBeat > MAX_TIMING_BEAT + BEAT_EPS)
				{
					outErr = "Deleting would push a later section past maximum beat limit.";
					return false;
				}
			}
			TimingDraft next{};
			next.offsetS = d.offsetS;
			for (size_t j = 0; j < d.anchors.size(); ++j)
			{
				if (static_cast<int>(j) == idx)
					continue;
				TimingAnchor a = d.anchors[j];
				if (static_cast<int>(j) > idx && lockLaterTimes)
					a.beat = clampMaxBeat(a.beat + deltaBeat);
				next.anchors.push_back(a);
			}
			d = std::move(next);
			outNewSelId = prevId;
			return true;
		}

		double snapAudioTime(
			const TimingDraft& d,
			const CachedTimingAnalysis& analysis,
			double rawAudioS,
			bool snapEnabled,
			int snapTargetIdx,
			double maxPxTimeWindowS = 1e9)
		{
			if (!snapEnabled)
				return rawAudioS;

			if (snapTargetIdx == 6) // Detected Beats
			{
				double win = std::min(SNAP_DETECTED_WINDOW_S, maxPxTimeWindowS);
				double bestT = rawAudioS;
				double bestD = win;
				for (double pt : analysis.peakTimesS)
				{
					double dist = std::abs(pt - rawAudioS);
					if (dist <= bestD)
					{
						bestD = dist;
						bestT = pt;
					}
				}
				return bestT;
			}

			int divIdx = std::clamp(snapTargetIdx, 0, 5);
			double div = SNAP_DIVS[divIdx];
			double rawBeat = audioSToDraftBeat(d, rawAudioS);
			int secIdx = findSectionIndexAtBeat(d, rawBeat);
			double secBeat = d.anchors[secIdx].beat;
			double meter = std::max(0.01, d.anchors[secIdx].meter);

			// Snap relative to barlines (meter restarts every bar)
			double rel = rawBeat - secBeat;
			double barIdx = std::floor(rel / meter);
			double inBar = rel - barIdx * meter;
			double snappedInBar = std::round(inBar * div) / div;
			double candBeat = secBeat + barIdx * meter + snappedInBar;
			double candT = draftBeatToAudioS(d, candBeat);
			double win = std::min(SNAP_GRID_WINDOW_S, maxPxTimeWindowS);
			if (std::abs(candT - rawAudioS) <= win)
				return candT;
			return rawAudioS;
		}

		TimingShiftInfo computeTimingShift(const Score& score, double origOffsetS, const TimingDraft& origDraft, const TimingDraft& curDraft)
		{
			TimingShiftInfo info{};
			double minS = std::numeric_limits<double>::infinity();
			double maxS = -std::numeric_limits<double>::infinity();
			std::set<int> seenTicks;

			auto checkTick = [&](int tick, bool isNote) {
				if (seenTicks.contains(tick))
					return;
				seenTicks.insert(tick);
				double beat = static_cast<double>(tick) / static_cast<double>(TICKS_PER_BEAT);
				double oldT = draftBeatToAudioS(origDraft, beat) + (origOffsetS - origDraft.offsetS);
				double newT = draftBeatToAudioS(curDraft, beat);
				double shiftMs = (newT - oldT) * 1000.0;
				if (std::abs(shiftMs) > 0.5 + 1e-6)
				{
					minS = std::min(minS, shiftMs);
					maxS = std::max(maxS, shiftMs);
					++info.affectedCount;
					if (!isNote)
						info.notesOnly = false;
				}
			};

			for (const auto& [_, n] : score.notes)
				checkTick(n.tick, true);
			for (const auto& [_, sc] : score.speedChanges)
				checkTick(sc.tick, false);
			for (const auto& [_, ts] : score.timeSkips)
				checkTick(ts.tick, false);
			for (const auto& [_, h] : score.hiders)
				checkTick(h.tick, false);

			if (info.affectedCount > 0)
			{
				info.minShiftMs = minS;
				info.maxShiftMs = maxS;
			}
			return info;
		}

		// ---- Clean-Room MIT DSP Onset Detection & Waveform Pyramid ----
		void computeAudioAnalysis(const Audio::SoundBuffer& mb, CachedTimingAnalysis& out)
		{
			out = {};
			if (!mb.isValid() || !mb.samples || mb.frameCount == 0 || mb.sampleRate == 0)
				return;

			out.sourcePtr = mb.samples;
			out.sourceFrameCount = mb.frameCount;
			out.sourceSampleRate = mb.sampleRate;
			const double sr = static_cast<double>(mb.sampleRate);
			const uint32_t ch = std::max(1u, mb.channelCount);
			const size_t frames = static_cast<size_t>(mb.frameCount);
			out.durationS = static_cast<double>(frames) / sr;

			// 1. Waveform peak pyramid (200 Hz & 25 Hz)
			const size_t hiBins = std::max<size_t>(1, static_cast<size_t>(std::ceil(out.durationS * CachedTimingAnalysis::HI_RATE_HZ)));
			const size_t loBins = std::max<size_t>(1, static_cast<size_t>(std::ceil(out.durationS * CachedTimingAnalysis::LO_RATE_HZ)));
			out.waveHi.assign(hiBins, 0.0f);
			out.waveLo.assign(loBins, 0.0f);

			constexpr float INV_S16 = 1.0f / 32768.0f;
			for (size_t f = 0; f < frames; ++f)
			{
				float sum = 0.0f;
				for (uint32_t c = 0; c < ch; ++c)
					sum += static_cast<float>(mb.samples[f * ch + c]) * INV_S16;
				float a = std::abs(sum / static_cast<float>(ch));
				size_t hiIdx = std::min(hiBins - 1, static_cast<size_t>((static_cast<double>(f) / sr) * CachedTimingAnalysis::HI_RATE_HZ));
				size_t loIdx = std::min(loBins - 1, static_cast<size_t>((static_cast<double>(f) / sr) * CachedTimingAnalysis::LO_RATE_HZ));
				if (a > out.waveHi[hiIdx]) out.waveHi[hiIdx] = a;
				if (a > out.waveLo[loIdx]) out.waveLo[loIdx] = a;
			}

			// 2. Multi-band onset strength envelope at 100 Hz (10 ms hop)
			constexpr double ENV_HZ = 100.0;
			const size_t hop = std::max<size_t>(1, static_cast<size_t>(std::round(sr / ENV_HZ)));
			const size_t numHops = frames / hop;
			if (numHops < 8)
			{
				out.valid = true;
				return;
			}

			// 1-pole filter coefficients for bass (<180 Hz) & mid/high split (~2000 Hz)
			const float aLow = std::exp(-2.0f * 3.14159265f * 180.0f / static_cast<float>(sr));
			const float aMid = std::exp(-2.0f * 3.14159265f * 2000.0f / static_cast<float>(sr));
			float lpLow = 0.0f, lpMid = 0.0f;
			float prevLogLow = -12.0f, prevLogMid = -12.0f, prevLogHigh = -12.0f;

			std::vector<double> odf(numHops, 0.0);
			for (size_t h = 0; h < numHops; ++h)
			{
				double eLow = 0.0, eMid = 0.0, eHigh = 0.0;
				size_t base = h * hop;
				for (size_t i = 0; i < hop; ++i)
				{
					size_t f = base + i;
					float sum = 0.0f;
					for (uint32_t c = 0; c < ch; ++c)
						sum += static_cast<float>(mb.samples[f * ch + c]) * INV_S16;
					float x = sum / static_cast<float>(ch);

					lpLow = aLow * lpLow + (1.0f - aLow) * x;
					lpMid = aMid * lpMid + (1.0f - aMid) * x;
					float midBand = lpMid - lpLow;
					float highBand = x - lpMid;

					eLow += static_cast<double>(lpLow * lpLow);
					eMid += static_cast<double>(midBand * midBand);
					eHigh += static_cast<double>(highBand * highBand);
				}

				float lLow = std::log(static_cast<float>(eLow / hop) + 1e-6f);
				float lMid = std::log(static_cast<float>(eMid / hop) + 1e-6f);
				float lHigh = std::log(static_cast<float>(eHigh / hop) + 1e-6f);

				float fluxLow = std::max(0.0f, lLow - prevLogLow);
				float fluxMid = std::max(0.0f, lMid - prevLogMid);
				float fluxHigh = std::max(0.0f, lHigh - prevLogHigh);
				prevLogLow = lLow;
				prevLogMid = lMid;
				prevLogHigh = lHigh;

				odf[h] = static_cast<double>(fluxLow * 1.4f + fluxMid * 1.0f + fluxHigh * 0.65f);
			}

			// Adaptive local mean subtraction (+/- 0.30s = 30 hops)
			std::vector<double> normOdf(numHops, 0.0);
			const int winR = 25;
			double globalMax = 0.0;
			for (size_t h = 0; h < numHops; ++h)
			{
				size_t lo = (static_cast<int>(h) > winR) ? (h - winR) : 0;
				size_t hi = std::min(numHops, h + winR + 1);
				double sum = 0.0;
				for (size_t k = lo; k < hi; ++k)
					sum += odf[k];
				double mean = sum / static_cast<double>(hi - lo);
				double v = std::max(0.0, odf[h] - mean * 1.25 - 0.08);
				normOdf[h] = v;
				if (v > globalMax) globalMax = v;
			}

			if (globalMax <= 1e-5)
			{
				out.valid = true;
				return;
			}

			// Peak picking with minimum spacing (~100 ms = 10 hops) and parabolic interpolation
			const double hopSec = static_cast<double>(hop) / sr;
			const double minStrength = globalMax * 0.14;
			int lastPeakH = -100;
			for (size_t h = 1; h + 1 < numHops; ++h)
			{
				double v = normOdf[h];
				if (v < minStrength || v < normOdf[h - 1] || v <= normOdf[h + 1])
					continue;
				if (static_cast<int>(h) - lastPeakH < 10)
				{
					if (!out.peakStrengths.empty() && v > out.peakStrengths.back())
					{
						double denom = normOdf[h - 1] - 2.0 * v + normOdf[h + 1];
						double delta = (std::abs(denom) > 1e-9) ? std::clamp(0.5 * (normOdf[h - 1] - normOdf[h + 1]) / denom, -0.5, 0.5) : 0.0;
						out.peakTimesS.back() = (static_cast<double>(h) + 0.5 + delta) * hopSec;
						out.peakStrengths.back() = v / globalMax;
						lastPeakH = static_cast<int>(h);
					}
					continue;
				}
				double denom = normOdf[h - 1] - 2.0 * v + normOdf[h + 1];
				double delta = (std::abs(denom) > 1e-9) ? std::clamp(0.5 * (normOdf[h - 1] - normOdf[h + 1]) / denom, -0.5, 0.5) : 0.0;
				out.peakTimesS.push_back((static_cast<double>(h) + 0.5 + delta) * hopSec);
				out.peakStrengths.push_back(v / globalMax);
				lastPeakH = static_cast<int>(h);
			}

			out.valid = true;
		}
	}

	// ---- TapTempoSession (MIT port of next-sekai-editor-experiments core/tapTempo.ts) ----

	void TapTempoSession::reset()
	{
		samples.clear();
		wallSamples.clear();
		lastWallS = -1.0;
		lastMode = -1;
	}

	TapTempoEstimate TapTempoSession::tap(double wallTimeS, bool hasAudioTime, double unwrappedAudioS, double& outClickReturnDelayS)
	{
		int mode = hasAudioTime ? 1 : 0;
		double sampleT = hasAudioTime ? unwrappedAudioS : wallTimeS;

		bool timedOut = (lastWallS >= 0.0) && ((wallTimeS - lastWallS) > TAP_RESET_GAP_S);
		bool modeChanged = (lastMode >= 0) && (lastMode != mode);
		bool nonMonotonic = !samples.empty() && (sampleT <= samples.back());
		if (samples.empty() || timedOut || modeChanged || nonMonotonic)
			reset();

		samples.push_back(sampleT);
		wallSamples.push_back(wallTimeS);
		if (static_cast<int>(samples.size()) > MAX_TAP_SAMPLES)
		{
			samples.erase(samples.begin());
			wallSamples.erase(wallSamples.begin());
		}
		lastWallS = wallTimeS;
		lastMode = mode;

		if (wallSamples.size() < 2)
		{
			outClickReturnDelayS = TAP_CLICK_RETURN_SINGLE_S;
		}
		else
		{
			std::vector<double> wDiffs;
			for (size_t i = 1; i < wallSamples.size(); ++i)
			{
				double d = wallSamples[i] - wallSamples[i - 1];
				if (d > 1e-4) wDiffs.push_back(d);
			}
			outClickReturnDelayS = wDiffs.empty()
				? TAP_CLICK_RETURN_SINGLE_S
				: std::clamp(TAP_CLICK_RETURN_MULT * sortedMedian(wDiffs), TAP_CLICK_RETURN_MIN_S, TAP_CLICK_RETURN_MAX_S);
		}

		TapTempoEstimate est{};
		est.tapCount = static_cast<int>(samples.size());
		if (samples.size() < 2)
			return est;

		std::vector<double> diffs;
		for (size_t i = 1; i < samples.size(); ++i)
		{
			double d = samples[i] - samples[i - 1];
			if (d > 1e-4) diffs.push_back(d);
		}
		if (diffs.empty())
			return est;

		double p0 = sortedMedian(diffs);
		if (!(p0 > 0.0))
			return est;

		auto snapHint = [&](double rawBpm, double origin, const std::vector<double>& ks, const std::vector<double>& ts, double period) {
			if (ks.size() < 2)
				return std::round(rawBpm * 10.0) / 10.0;
			double kLo = ks.front(), kHi = ks.back();
			double tol = std::min(0.15 * period, 0.020);
			const double steps[] = { 1.0, 0.5, 0.1 };
			for (double step : steps)
			{
				double cand = std::round(std::round(rawBpm / step) * step * 100.0) / 100.0;
				if (!isValidBpm(cand)) continue;
				double q = 60.0 / cand;
				double meanOrigin = 0.0;
				for (size_t i = 0; i < ks.size(); ++i)
					meanOrigin += ts[i] - ks[i] * q;
				meanOrigin /= static_cast<double>(ks.size());
				double devLo = std::abs(meanOrigin + kLo * q - (origin + kLo * period));
				double devHi = std::abs(meanOrigin + kHi * q - (origin + kHi * period));
				if (std::max(devLo, devHi) <= tol)
					return cand;
			}
			return std::round(rawBpm * 100.0) / 100.0;
		};

		if (samples.size() < 4)
		{
			est.bpm = clampBpm(60.0 / p0);
			est.inlierCount = est.tapCount;
			std::vector<double> ks;
			for (size_t i = 0; i < samples.size(); ++i) ks.push_back(static_cast<double>(i));
			est.snappedBpm = snapHint(est.bpm, samples[0], ks, samples, p0);
			return est;
		}

		double t0 = samples[0];
		std::vector<double> ks, ts;
		for (size_t i = 0; i < samples.size(); ++i)
		{
			double k = std::floor((samples[i] - t0) / p0 + 0.5);
			if (std::abs((samples[i] - t0) / p0 - k) <= 0.25)
			{
				ks.push_back(k);
				ts.push_back(samples[i]);
			}
		}

		double origin = t0, period = p0, sigmaS = 0.0;
		if (ks.size() >= 2 && ks.back() > ks.front() && robustLineFit(ks, ts, t0, p0, origin, period, sigmaS))
		{
			est.bpm = clampBpm(60.0 / period);
			est.snappedBpm = snapHint(est.bpm, origin, ks, ts, period);
			est.sigmaMs = std::round(sigmaS * 10000.0) / 10.0;
			est.inlierCount = static_cast<int>(ks.size());
		}
		else
		{
			est.bpm = clampBpm(60.0 / p0);
			est.snappedBpm = std::round(est.bpm * 10.0) / 10.0;
			est.inlierCount = est.tapCount;
		}
		return est;
	}

	// ---- TimingEditorWindow ----

	TimingEditorWindow::TimingEditorWindow() = default;

	TimingEditorWindow::~TimingEditorWindow()
	{
		cancelMlAnalysis();
	}

	bool TimingEditorWindow::isMlModelValidFor(const ScoreContext& context) const
	{
		const auto& mb = context.audio.musicBuffer;
		return mlModel.valid && mb.isValid() &&
			mlModel.sourcePtr == mb.samples &&
			mlModel.sourceFrameCount == mb.frameCount &&
			mlModel.sourceSampleRate == mb.sampleRate;
	}

	void TimingEditorWindow::cancelMlAnalysis()
	{
		mlCancel.store(true);
		if (mlThread.joinable())
			mlThread.join();
		if (glSession)
		{
			glSession->dispose();
			glSession.reset();
		}
		mlPendingMono.clear();
		mlPendingMono.shrink_to_fit();
		mlPendingMel = {};
		mlPendingLogits = {};
		pendingMlAction = PendingMLAction::None;
		mlStage.store(static_cast<int>(MLStage::Idle));
		mlProgress.store(0.0f);
		mlCancel.store(false);
	}

	void TimingEditorWindow::startMlAnalysis(const ScoreContext& context, PendingMLAction action)
	{
		const auto& mb = context.audio.musicBuffer;
		if (!mb.isValid())
		{
			statusMessage = "Load a music file before running tempo detection.";
			statusSeverity = 1;
			return;
		}
		if (isMlModelValidFor(context))
		{
			if (action == PendingMLAction::Detect) finishDetectWithModel();
			else if (action == PendingMLAction::Fit) finishFitWithModel(false);
			return;
		}

		cancelMlAnalysis();
		pendingMlAction = action;
		mlSourcePtr = mb.samples;
		mlSourceFrameCount = mb.frameCount;
		mlSourceSampleRate = mb.sampleRate;
		mlSourceDurationS = mb.sampleRate > 0 ? (static_cast<double>(mb.frameCount) / static_cast<double>(mb.sampleRate)) : 0.0;
		mlPendingSampleRate = static_cast<int>(mb.sampleRate);
		mlPendingMono = TempoDetect::downmixInt16ToMonoFloat(mb.samples, mb.frameCount, mb.channelCount);

		{
			std::lock_guard<std::mutex> lk(mlMutex);
			mlStatusText = loadedBundle ? "Computing log-mel spectrogram..." : "Checking tempo detection model...";
			mlErrorText.clear();
		}
		mlCancel.store(false);
		mlProgress.store(0.0f);
		mlStage.store(static_cast<int>(MLStage::PrepAsync));

		mlThread = std::thread([this]() {
			try
			{
				if (!loadedBundle || !loadedBundle->valid)
				{
					auto bundle = std::make_shared<TempoDetect::ModelBundle>();
					std::string err;
					const bool ok = TempoDetect::loadOrDownloadAssets(
						*bundle,
						mlCancel,
						[this](float f, const char* txt) {
							mlProgress.store(f * 0.60f);
							std::lock_guard<std::mutex> lk(mlMutex);
							mlStatusText = txt;
						},
						err);
					if (mlCancel.load())
						return;
					if (!ok)
					{
						std::lock_guard<std::mutex> lk(mlMutex);
						mlErrorText = err.empty() ? "Failed to load tempo model." : err;
						mlStage.store(static_cast<int>(MLStage::Error));
						return;
					}
					loadedBundle = std::move(bundle);
				}

				auto mel = TempoDetect::computeLogMel(
					mlPendingMono,
					mlPendingSampleRate,
					mlCancel,
					[this](float f, const char* txt) {
						mlProgress.store(0.60f + f * 0.40f);
						std::lock_guard<std::mutex> lk(mlMutex);
						mlStatusText = txt;
					});
				mlPendingMono.clear();
				mlPendingMono.shrink_to_fit();

				if (mlCancel.load())
					return;
				if (mel.frames <= 0 || mel.mel.empty())
				{
					std::lock_guard<std::mutex> lk(mlMutex);
					mlErrorText = "Failed to compute log-mel spectrogram for audio.";
					mlStage.store(static_cast<int>(MLStage::Error));
					return;
				}
				mlPendingMel = std::move(mel);
				mlProgress.store(0.0f);
				{
					std::lock_guard<std::mutex> lk(mlMutex);
					mlStatusText = "Running neural tempo detector (GPU)...";
				}
				mlStage.store(static_cast<int>(MLStage::GpuInfer));
			}
			catch (const std::exception& ex)
			{
				if (!mlCancel.load())
				{
					std::lock_guard<std::mutex> lk(mlMutex);
					mlErrorText = std::string("Tempo detection error: ") + ex.what();
					mlStage.store(static_cast<int>(MLStage::Error));
				}
			}
		});
	}

	void TimingEditorWindow::pollMlAnalysis(const ScoreContext& context)
	{
		const MLStage st = static_cast<MLStage>(mlStage.load());
		if (st == MLStage::Idle || st == MLStage::PrepAsync || st == MLStage::DecodeAsync)
			return;

		if (st == MLStage::GpuInfer)
		{
			if (mlThread.joinable())
				mlThread.join();

			if (!glSession)
			{
				glSession = std::make_unique<TempoDetect::GLTempoInferenceSession>();
				std::string err;
				if (!glSession->begin(mlPendingMel.mel, mlPendingMel.frames, *loadedBundle, err))
				{
					glSession.reset();
					std::lock_guard<std::mutex> lk(mlMutex);
					mlErrorText = err.empty() ? "GPU tempo inference initialization failed." : err;
					mlStage.store(static_cast<int>(MLStage::Error));
					return;
				}
			}

			float frac = 0.0f;
			std::string err;
			const auto res = glSession->step(12.0, frac, err);
			mlProgress.store(frac);

			if (res == TempoDetect::GLTempoInferenceSession::StepResult::Error)
			{
				glSession->dispose();
				glSession.reset();
				std::lock_guard<std::mutex> lk(mlMutex);
				mlErrorText = err.empty() ? "GPU tempo inference failed." : err;
				mlStage.store(static_cast<int>(MLStage::Error));
				return;
			}
			if (res == TempoDetect::GLTempoInferenceSession::StepResult::Done)
			{
				mlPendingLogits = glSession->takeLogits();
				glSession->dispose();
				glSession.reset();
				mlPendingMel = {};
				mlProgress.store(0.0f);
				{
					std::lock_guard<std::mutex> lk(mlMutex);
					mlStatusText = "Decoding tempo map...";
				}
				mlStage.store(static_cast<int>(MLStage::DecodeAsync));
				mlThread = std::thread([this]() {
					try
					{
						if (mlCancel.load()) return;
						TempoDetect::CachedTimingModel model;
						model.sourcePtr = mlSourcePtr;
						model.sourceFrameCount = mlSourceFrameCount;
						model.sourceSampleRate = mlSourceSampleRate;
						model.durationS = mlSourceDurationS;
						model.result = TempoDetect::readTempoMap(mlPendingLogits);
						TempoDetect::extractModelPeaks(mlPendingLogits, model);
						model.valid = true;
						mlPendingLogits = {};
						if (mlCancel.load()) return;
						mlModel = std::move(model);
						mlStage.store(static_cast<int>(MLStage::Done));
					}
					catch (const std::exception& ex)
					{
						if (!mlCancel.load())
						{
							std::lock_guard<std::mutex> lk(mlMutex);
							mlErrorText = std::string("Tempo decode error: ") + ex.what();
							mlStage.store(static_cast<int>(MLStage::Error));
						}
					}
				});
			}
			return;
		}

		if (st == MLStage::Done)
		{
			if (mlThread.joinable())
				mlThread.join();
			mlStage.store(static_cast<int>(MLStage::Idle));
			mlProgress.store(0.0f);

			if (isMlModelValidFor(context))
			{
				// Upgrade canvas onset ticks to neural beat peaks
				analysis.peakTimesS = mlModel.beatPeakTimes;
				analysis.peakStrengths = mlModel.beatPeakProbs;
			}

			const PendingMLAction act = pendingMlAction;
			pendingMlAction = PendingMLAction::None;
			if (act == PendingMLAction::Detect) finishDetectWithModel();
			else if (act == PendingMLAction::Fit) finishFitWithModel(false);
			return;
		}

		if (st == MLStage::Error)
		{
			if (mlThread.joinable())
				mlThread.join();
			std::string err;
			{
				std::lock_guard<std::mutex> lk(mlMutex);
				err = mlErrorText;
			}
			mlStage.store(static_cast<int>(MLStage::Idle));
			pendingMlAction = PendingMLAction::None;
			statusMessage = err.empty() ? "Tempo detection failed." : err;
			statusSeverity = 2;
		}
	}

	void TimingEditorWindow::finishDetectWithModel()
	{
		if (!mlModel.valid)
			return;
		TimingDraft prop = TempoDetect::mapDetectedTimingToDraft(mlModel, analysis.durationS, nextAnchorId);
		const double bpm0 = prop.anchors.empty() ? 120.0 : prop.anchors[0].bpm;
		const double off0 = prop.offsetS;

		preview = {};
		preview.kind = TimingPreviewState::Kind::Detect;
		preview.sectionIndex = 0;
		preview.proposedBpm = bpm0;
		preview.rawFittedBpm = bpm0;
		preview.rawStartTimeS = off0;
		const auto summary = TempoDetect::checkFitWithModel(prop, 0, mlModel, analysis.durationS, true);
		preview.matchedBeats = summary.matchedBeats;
		preview.clickCount = summary.clickCount;
		preview.peakCount = summary.peakCount;
		preview.hasMedianError = summary.hasMedianError;
		preview.medianErrorMs = summary.medianErrorMs;
		preview.baseDraft = draft;
		preview.previewDraft = std::move(prop);

		char buf[192];
		std::snprintf(buf, sizeof(buf),
			"Detected %.2f BPM, offset %s ms (%zu section%s, confidence %.0f%%).",
			bpm0,
			formatOffsetMs(off0).c_str(),
			preview.previewDraft.anchors.size(),
			preview.previewDraft.anchors.size() == 1 ? "" : "s",
			mlModel.result.confidence * 100.0);
		statusMessage = buf;
		statusSeverity = 0;
	}

	void TimingEditorWindow::finishFitWithModel(bool fromToggle)
	{
		if (!mlModel.valid)
			return;
		const int idx = findSelectedIndex(draft);
		const bool hasObjects = !chartNoteBeats.empty();
		const auto fitRes = TempoDetect::previewFitSectionWithModel(
			draft, idx, mlModel, analysis.durationS, lockLaterTimes, hasObjects, nextAnchorId);
		if (!fitRes.ok)
		{
			statusMessage = (fitRes.reason == "offBeat")
				? "Section start is too far from any detected beat to fit."
				: "Could not fit this section from detected beats.";
			statusSeverity = 1;
			return;
		}

		preview = {};
		preview.kind = TimingPreviewState::Kind::Fit;
		preview.sectionIndex = fitRes.sectionIndex;
		preview.proposedBpm = fitRes.fittedBpm;
		preview.rawFittedBpm = fitRes.fittedBpm;
		preview.rawStartTimeS = getAnchorTimesS(fitRes.previewDraft)[fitRes.sectionIndex];
		preview.matchedBeats = fitRes.summary.matchedBeats;
		preview.clickCount = fitRes.summary.clickCount;
		preview.peakCount = fitRes.summary.peakCount;
		preview.hasMedianError = fitRes.summary.hasMedianError;
		preview.medianErrorMs = fitRes.summary.medianErrorMs;
		preview.baseDraft = draft;
		preview.previewDraft = fitRes.previewDraft;

		if (!fromToggle)
		{
			char buf[192];
			if (preview.hasMedianError)
				std::snprintf(buf, sizeof(buf), "Fit preview: %.3f BPM (%d/%d beats matched, median err %.1f ms).",
					preview.proposedBpm, preview.matchedBeats, preview.peakCount, preview.medianErrorMs);
			else
				std::snprintf(buf, sizeof(buf), "Fit preview: %.3f BPM (%d/%d beats matched).",
					preview.proposedBpm, preview.matchedBeats, preview.peakCount);
			statusMessage = buf;
			statusSeverity = 0;
		}
	}

	void TimingEditorWindow::ensureAnalysis(const ScoreContext& context)
	{
		const auto& mb = context.audio.musicBuffer;
		if (!mb.isValid())
		{
			if (analysis.valid)
				analysis = {};
			return;
		}
		if (analysis.valid &&
			analysis.sourcePtr == mb.samples &&
			analysis.sourceFrameCount == mb.frameCount &&
			analysis.sourceSampleRate == mb.sampleRate)
		{
			return;
		}
		computeAudioAnalysis(mb, analysis);
		if (isMlModelValidFor(context))
		{
			analysis.peakTimesS = mlModel.beatPeakTimes;
			analysis.peakStrengths = mlModel.beatPeakProbs;
		}
	}

	int TimingEditorWindow::findSelectedIndex(const TimingDraft& d) const
	{
		for (size_t i = 0; i < d.anchors.size(); ++i)
		{
			if (d.anchors[i].id == selectedAnchorId)
				return static_cast<int>(i);
		}
		return 0;
	}

	void TimingEditorWindow::refreshInputBuffers(const TimingDraft& activeDraft)
	{
		int idx = findSelectedIndex(activeDraft);
		if (idx < 0 || idx >= static_cast<int>(activeDraft.anchors.size()))
			return;
		const auto times = getAnchorTimesS(activeDraft);
		const auto& a = activeDraft.anchors[idx];
		timeInputBuf = formatTimeMmSsMs(times[idx]);
		beatInputBuf = formatCompactDouble(a.beat + 1.0, 4); // 1-based display like next-sekai
		bpmInputBuf = formatCompactDouble(a.bpm, 4);
		meterInputBuf = formatCompactDouble(a.meter, 3);
		offsetInputBuf = formatOffsetMs(activeDraft.offsetS);
		syncedAnchorId = a.id;
		syncedDraftRevision = draftRevision;
	}

	void TimingEditorWindow::commitDraft(const TimingDraft& nextDraft, int newSelectedId, const std::string& feedback)
	{
		if (isDraftEqual(nextDraft, draft))
		{
			selectedAnchorId = newSelectedId;
			++draftRevision;
			if (!feedback.empty())
			{
				statusMessage = feedback;
				statusSeverity = 0;
			}
			return;
		}
		undoStack.push_back({ draft, selectedAnchorId });
		if (undoStack.size() > MAX_HISTORY_ENTRIES)
			undoStack.erase(undoStack.begin());
		redoStack.clear();

		draft = nextDraft;
		selectedAnchorId = newSelectedId;
		++draftRevision;
		if (!feedback.empty())
		{
			statusMessage = feedback;
			statusSeverity = 0;
		}
	}

	void TimingEditorWindow::draftUndo()
	{
		if (dragMode != DragMode::None)
		{
			draft = dragBaseDraft;
			dragMode = DragMode::None;
			++draftRevision;
			return;
		}
		if (preview.kind != TimingPreviewState::Kind::None)
		{
			cancelPreview();
			return;
		}
		if (undoStack.empty())
			return;
		redoStack.push_back({ draft, selectedAnchorId });
		HistorySnapshot snap = undoStack.back();
		undoStack.pop_back();
		draft = std::move(snap.draft);
		selectedAnchorId = snap.selectedId;
		++draftRevision;
		statusMessage = "Undid timing edit.";
		statusSeverity = 0;
	}

	void TimingEditorWindow::draftRedo()
	{
		if (redoStack.empty())
			return;
		undoStack.push_back({ draft, selectedAnchorId });
		HistorySnapshot snap = redoStack.back();
		redoStack.pop_back();
		draft = std::move(snap.draft);
		selectedAnchorId = snap.selectedId;
		++draftRevision;
		statusMessage = "Redid timing edit.";
		statusSeverity = 0;
	}

	void TimingEditorWindow::cancelPreview()
	{
		preview = {};
		++draftRevision;
	}

	void TimingEditorWindow::openForContext(ScoreContext& context, ScoreEditorTimeline& timeline)
	{
		timeline.setPlaying(context, false);
		ensureAnalysis(context);

		savedMusicOffsetMs = context.workingData.musicOffset;
		origOffsetS = normalizeZero(-static_cast<double>(savedMusicOffsetMs) / 1000.0);

		// Build draft from chart tempoChanges & integer timeSignatures
		std::map<int, TimingAnchor> byTick;
		int seq = 1;
		for (const auto& tc : context.score.tempoChanges)
		{
			double beat = static_cast<double>(tc.tick) / static_cast<double>(TICKS_PER_BEAT);
			double meter = 4.0;
			int measure = accumulateMeasures(tc.tick, TICKS_PER_BEAT, context.score.timeSignatures);
			int tsIdx = findTimeSignature(measure, context.score.timeSignatures);
			if (context.score.timeSignatures.contains(tsIdx))
				meter = beatsPerMeasure(context.score.timeSignatures.at(tsIdx));
			byTick[tc.tick] = TimingAnchor{ seq++, beat, std::max(MIN_TIMING_BPM, static_cast<double>(tc.bpm)), std::max(0.25, meter) };
		}

		draft = {};
		draft.offsetS = origOffsetS;
		for (auto& [_, a] : byTick)
			draft.anchors.push_back(a);

		if (draft.anchors.empty() || draft.anchors[0].beat > BEAT_EPS)
		{
			double fallbackBpm = draft.anchors.empty() ? 160.0 : draft.anchors[0].bpm;
			double fallbackMeter = draft.anchors.empty() ? 4.0 : draft.anchors[0].meter;
			draft.anchors.insert(draft.anchors.begin(), TimingAnchor{ seq++, 0.0, fallbackBpm, fallbackMeter });
		}
		draft.anchors[0].beat = 0.0;
		nextAnchorId = seq + 10;
		origDraft = draft;

		// Cache unique note beats for read-only timeline ticks
		std::set<double> nBeats;
		for (const auto& [_, n] : context.score.notes)
			nBeats.insert(static_cast<double>(n.tick) / static_cast<double>(TICKS_PER_BEAT));
		chartNoteBeats.assign(nBeats.begin(), nBeats.end());

		// Default Lock Later Sections: Times on blank chart, Beats when notes/events exist
		bool hasObjects = !context.score.notes.empty() || !context.score.speedChanges.empty() ||
			!context.score.timeSkips.empty() || !context.score.hiders.empty();
		lockLaterTimes = !hasObjects;

		undoStack.clear();
		redoStack.clear();
		preview = {};
		tapSession.reset();
		hasTapEstimate = false;
		lastTapEstimate = {};
		hasSelectedTickTarget = false;
		dragMode = DragMode::None;
		playing = false;
		loopEnabled = false;
		playbackSpeed = 1.0f;
		clicksEnabled = true;
		snapEnabled = true;
		snapTargetIndex = 0;

		// Initial playhead at chart cursor's audio time (clamped to audio range)
		double cursorChartT = static_cast<double>(context.getTimeAtCurrentTick());
		double initialAudioS = cursorChartT + draft.offsetS;
		double maxAudioS = analysis.valid ? analysis.durationS : std::max(10.0, initialAudioS + 10.0);
		if (initialAudioS >= maxAudioS && analysis.valid)
			initialAudioS = std::clamp(draft.offsetS, 0.0, maxAudioS);
		playheadAudioS = std::clamp(initialAudioS, std::min(0.0, draft.offsetS), maxAudioS);

		const auto times = getAnchorTimesS(draft);
		int secIdx = findSectionIndexAtTime(draft, times, playheadAudioS);
		selectedAnchorId = draft.anchors[secIdx].id;

		pxPerSecond = 120.0;
		viewStartS = std::max(std::min(-0.5, draft.offsetS - 0.5), playheadAudioS - 2.5);

		statusMessage = "Drag flags to shift Offset/Beat, drag barlines to adjust BPM, or click Detect BPM / Fit Section.";
		statusSeverity = 0;
		++draftRevision;
		refreshInputBuffers(draft);

		// Temporarily put AudioManager into raw audio-seconds mode while modal is open
		if (context.audio.isMusicInitialized())
		{
			context.audio.setPlaybackSpeed(1.0f, static_cast<float>(playheadAudioS));
			context.audio.setMusicOffset(static_cast<float>(playheadAudioS), 0.0f);
			savedAudioOffsetActive = true;
		}
		else
		{
			savedAudioOffsetActive = false;
		}

		openModal = true;
		isOpen = true;
	}

	void TimingEditorWindow::startPlayback(ScoreContext& context)
	{
		if (!context.audio.isMusicInitialized())
		{
			statusMessage = "Load a music file to play audio in the Timing Editor.";
			statusSeverity = 1;
			return;
		}
		context.audio.stopMusic();
		context.audio.stopSoundEffects(true);
		playing = true;
		hasSelectedTickTarget = false;
		if (playheadAudioS >= 0.0)
		{
			context.audio.setMusicOffset(static_cast<float>(playheadAudioS), 0.0f);
			context.audio.setPlaybackSpeed(playbackSpeed, static_cast<float>(playheadAudioS));
			context.audio.playMusic(static_cast<float>(playheadAudioS));
			musicActuallyStarted = true;
		}
		else
		{
			musicActuallyStarted = false;
		}
		playStartAudioS = playheadAudioS;
		playStartEngineS = static_cast<double>(context.audio.getAudioEngineAbsoluteTime());
		lastClickScheduledAudioS = playheadAudioS - 1e-4;
	}

	void TimingEditorWindow::stopPlayback(ScoreContext& context)
	{
		if (playing)
		{
			context.audio.stopMusic();
			context.audio.stopSoundEffects(true);
			playing = false;
		}
		musicActuallyStarted = false;
	}

	void TimingEditorWindow::seekAudio(ScoreContext& context, double audioS)
	{
		double minS = std::min(-2.0, draft.offsetS - 1.0);
		double maxS = analysis.valid ? analysis.durationS : 600.0;
		playheadAudioS = std::clamp(audioS, minS, maxS);
		hasSelectedTickTarget = false;
		if (playing)
		{
			context.audio.stopMusic();
			context.audio.stopSoundEffects(true);
			if (playheadAudioS >= 0.0)
			{
				context.audio.setMusicOffset(static_cast<float>(playheadAudioS), 0.0f);
				context.audio.setPlaybackSpeed(playbackSpeed, static_cast<float>(playheadAudioS));
				context.audio.playMusic(static_cast<float>(playheadAudioS));
				musicActuallyStarted = true;
			}
			else
			{
				musicActuallyStarted = false;
			}
			playStartAudioS = playheadAudioS;
			playStartEngineS = static_cast<double>(context.audio.getAudioEngineAbsoluteTime());
			lastClickScheduledAudioS = playheadAudioS - 1e-4;
		}
	}

	void TimingEditorWindow::updatePlaybackAndClicks(ScoreContext& context)
	{
		if (!playing)
			return;

		double nowEngine = static_cast<double>(context.audio.getAudioEngineAbsoluteTime());
		double prevAudio = playheadAudioS;
		playheadAudioS = playStartAudioS + (nowEngine - playStartEngineS) * static_cast<double>(playbackSpeed);

		if (!musicActuallyStarted && playheadAudioS >= 0.0)
		{
			context.audio.setMusicOffset(static_cast<float>(playheadAudioS), 0.0f);
			context.audio.setPlaybackSpeed(playbackSpeed, static_cast<float>(playheadAudioS));
			context.audio.playMusic(static_cast<float>(playheadAudioS));
			musicActuallyStarted = true;
		}

		double maxAudioS = analysis.valid ? analysis.durationS : 600.0;
		if (loopEnabled && loopEndS > loopStartS + MIN_LOOP_DURATION_S && playheadAudioS >= loopEndS)
		{
			unwrappedTapAudioS += (playheadAudioS - prevAudio);
			seekAudio(context, loopStartS);
			return;
		}
		if (playheadAudioS >= maxAudioS && analysis.valid)
		{
			stopPlayback(context);
			playheadAudioS = maxAudioS;
			return;
		}
		unwrappedTapAudioS += std::max(0.0, playheadAudioS - prevAudio);

		// Keep playhead comfortably in view when playing
		const double visibleSpan = 800.0 / std::max(1.0, pxPerSecond);
		if (playheadAudioS > viewStartS + visibleSpan * 0.88 || playheadAudioS < viewStartS)
		{
			viewStartS = playheadAudioS - visibleSpan * 0.15;
		}

		// Duck clicks during active Tap Tempo and fade back in after adaptive delay
		double wallNow = ImGui::GetTime();
		bool tapDucking = tapSession.isActive() && (wallNow - lastTapWallS < tapClickReturnDelayS);
		if (!clicksEnabled || tapDucking)
		{
			lastClickScheduledAudioS = playheadAudioS;
			return;
		}

		const TimingDraft& active = (preview.kind != TimingPreviewState::Kind::None) ? preview.previewDraft : draft;
		const auto times = getAnchorTimesS(active);
		double winStart = std::max(playheadAudioS, lastClickScheduledAudioS + 1e-4);
		double winEnd = playheadAudioS + CLICK_LOOKAHEAD_S * static_cast<double>(playbackSpeed);
		if (loopEnabled && loopEndS > loopStartS + MIN_LOOP_DURATION_S)
			winEnd = std::min(winEnd, loopEndS);

		if (winEnd <= winStart)
			return;

		for (size_t s = 0; s < active.anchors.size(); ++s)
		{
			double secStartT = times[s];
			double secEndT = (s + 1 < active.anchors.size()) ? times[s + 1] : (winEnd + 1.0);
			if (secEndT <= winStart || secStartT > winEnd)
				continue;

			const auto& a = active.anchors[s];
			double beatDur = 60.0 / std::max(1.0, a.bpm);
			double meter = std::max(0.1, a.meter);

			// Enumerate bar starts & integer beats within each bar
			double startRelS = std::max(0.0, winStart - secStartT);
			double endRelS = std::min(secEndT, winEnd) - secStartT;
			double startBeatRel = startRelS / beatDur;
			double endBeatRel = endRelS / beatDur;

			int barLo = std::max(0, static_cast<int>(std::floor(startBeatRel / meter)));
			int barHi = static_cast<int>(std::floor(endBeatRel / meter)) + 1;
			for (int bar = barLo; bar <= barHi; ++bar)
			{
				double barStartBeat = bar * meter;
				int maxBeatInBar = static_cast<int>(std::ceil(meter - 1e-6));
				for (int b = 0; b < maxBeatInBar; ++b)
				{
					double bRel = barStartBeat + b;
					if (bRel >= (bar + 1) * meter - 1e-6)
						break;
					double tClick = secStartT + bRel * beatDur;
					if (tClick < winStart || tClick > winEnd || tClick >= secEndT - 0.005)
						continue;
					double delayWallS = std::max(0.0, (tClick - playheadAudioS) / static_cast<double>(playbackSpeed));
					const char* se = (b == 0) ? SE_METRONOME_STRONG : SE_METRONOME_WEAK;
					context.audio.playSoundEffect(se, static_cast<float>(nowEngine + delayWallS), -1.0f, static_cast<float>(playheadAudioS));
				}
			}
		}
		lastClickScheduledAudioS = winEnd;
	}

	void TimingEditorWindow::handleTap(ScoreContext&)
	{
		double wallNow = ImGui::GetTime();
		bool hasAudio = playing;
		if (playing && !tapSession.isActive())
			unwrappedTapAudioS = playheadAudioS;
		lastTapEstimate = tapSession.tap(wallNow, hasAudio, unwrappedTapAudioS, tapClickReturnDelayS);
		lastTapWallS = wallNow;
		hasTapEstimate = (lastTapEstimate.tapCount >= 2);
		if (hasTapEstimate)
		{
			char buf[128];
			std::snprintf(buf, sizeof(buf), "Tap: %.2f BPM (suggested %.1f, +/-%.1f ms, %d taps)",
				lastTapEstimate.bpm, lastTapEstimate.snappedBpm, lastTapEstimate.sigmaMs, lastTapEstimate.tapCount);
			statusMessage = buf;
			statusSeverity = 0;
		}
		else
		{
			statusMessage = "Tap again to estimate BPM...";
			statusSeverity = 0;
		}
	}

	void TimingEditorWindow::runDetect()
	{
		if (!analysis.valid || analysis.peakTimesS.size() < 4)
		{
			statusMessage = "Not enough clear audio transients detected to auto-detect BPM.";
			statusSeverity = 1;
			return;
		}

		// Weighted comb-filter tempo search over 60..220 BPM (coarse 0.5 BPM -> fine 0.01 BPM)
		auto scoreTempo = [&](double bpm, double& outBestOffset) -> double {
			double period = 60.0 / bpm;
			// Sweep 32 phase bins for offset alignment
			int bins = 32;
			double bestPhaseScore = -1.0;
			double bestPhase = 0.0;
			for (int ph = 0; ph < bins; ++ph)
			{
				double offset = period * (static_cast<double>(ph) / bins);
				double s = 0.0;
				for (size_t i = 0; i < analysis.peakTimesS.size(); ++i)
				{
					double t = analysis.peakTimesS[i] - offset;
					double r = (t / period) - std::floor(t / period + 0.5);
					double errS = std::abs(r * period);
					if (errS <= 0.035)
					{
						double gauss = std::exp(-(errS * errS) / (2.0 * 0.016 * 0.016));
						s += analysis.peakStrengths[i] * gauss;
					}
				}
				if (s > bestPhaseScore)
				{
					bestPhaseScore = s;
					bestPhase = offset;
				}
			}
			// Gentle perceptual tempo prior centered around ~132 BPM
			double logDist = std::log2(bpm / 132.0);
			double prior = 1.0 - 0.14 * (logDist * logDist);
			outBestOffset = bestPhase;
			return bestPhaseScore * prior;
		};

		double bestBpm = 120.0, bestOffset = 0.0, bestScore = -1.0;
		for (double bpm = 60.0; bpm <= 220.0; bpm += 0.5)
		{
			double off = 0.0;
			double sc = scoreTempo(bpm, off);
			if (sc > bestScore)
			{
				bestScore = sc;
				bestBpm = bpm;
				bestOffset = off;
			}
		}

		double coarseBpm = bestBpm;
		for (double bpm = std::max(50.0, coarseBpm - 1.0); bpm <= std::min(240.0, coarseBpm + 1.0); bpm += 0.05)
		{
			double off = 0.0;
			double sc = scoreTempo(bpm, off);
			if (sc > bestScore)
			{
				bestScore = sc;
				bestBpm = bpm;
				bestOffset = off;
			}
		}

		// Huber IRLS refinement on inlier peaks
		double period = 60.0 / bestBpm;
		double tol = std::min(0.050, 0.25 * period);
		std::vector<double> ks, ts;
		for (double pt : analysis.peakTimesS)
		{
			double k = std::floor((pt - bestOffset) / period + 0.5);
			double err = std::abs(pt - (bestOffset + k * period));
			if (err <= tol)
			{
				ks.push_back(k);
				ts.push_back(pt);
			}
		}

		double refinedOrigin = bestOffset, refinedPeriod = period, sigmaS = 0.0;
		if (ks.size() >= 4 && robustLineFit(ks, ts, bestOffset, period, refinedOrigin, refinedPeriod, sigmaS))
		{
			bestBpm = clampBpm(60.0 / refinedPeriod);
			// Shift origin forward/back so it is closest to >= 0 within one period
			while (refinedOrigin < 0.0) refinedOrigin += refinedPeriod;
			while (refinedOrigin >= refinedPeriod) refinedOrigin -= refinedPeriod;
			bestOffset = refinedOrigin;
		}

		double roundedBpm = std::round(bestBpm * 100.0) / 100.0;

		TimingDraft prop{};
		prop.offsetS = normalizeZero(bestOffset);
		prop.anchors.push_back(TimingAnchor{ nextAnchorId++, 0.0, roundedBpm, 4.0 });

		preview = {};
		preview.kind = TimingPreviewState::Kind::Detect;
		preview.sectionIndex = 0;
		preview.proposedBpm = roundedBpm;
		preview.rawFittedBpm = roundedBpm;
		preview.rawStartTimeS = bestOffset;
		preview.matchedBeats = static_cast<int>(ks.size());
		preview.peakCount = static_cast<int>(analysis.peakTimesS.size());
		preview.hasMedianError = (sigmaS > 0.0);
		preview.medianErrorMs = std::round(sigmaS * 674.5) / 1.0; // approx median abs error from 1.4826*MAD
		preview.baseDraft = draft;
		preview.previewDraft = std::move(prop);

		char buf[128];
		std::snprintf(buf, sizeof(buf), "Detected %.2f BPM, offset %s ms (%d matched beats).",
			roundedBpm, formatOffsetMs(bestOffset).c_str(), preview.matchedBeats);
		statusMessage = buf;
		statusSeverity = 0;
	}

	void TimingEditorWindow::runFit(bool fromToggle)
	{
		if (!analysis.valid || analysis.peakTimesS.size() < 2)
		{
			statusMessage = "Not enough detected transients to fit this section.";
			statusSeverity = 1;
			return;
		}

		int idx = findSelectedIndex(draft);
		const auto times = getAnchorTimesS(draft);
		double tStart = times[idx];
		double tEnd = (idx + 1 < static_cast<int>(draft.anchors.size())) ? times[idx + 1] : analysis.durationS;
		double seedBpm = draft.anchors[idx].bpm;
		double seedPeriod = 60.0 / std::max(1.0, seedBpm);
		double tol = std::min(0.050, 0.25 * seedPeriod);

		std::vector<double> ks, ts;
		int peaksInSection = 0;
		for (double pt : analysis.peakTimesS)
		{
			if (pt < tStart - tol || pt > tEnd + tol)
				continue;
			++peaksInSection;
			double k = std::floor((pt - tStart) / seedPeriod + 0.5);
			double err = std::abs(pt - (tStart + k * seedPeriod));
			if (err <= tol)
			{
				ks.push_back(k);
				ts.push_back(pt);
			}
		}

		if (ks.size() < 2 || ks.back() <= ks.front())
		{
			statusMessage = "Too few matching beats in this section to fit BPM.";
			statusSeverity = 1;
			return;
		}

		double fitOrigin = tStart, fitPeriod = seedPeriod, sigmaS = 0.0;
		if (!robustLineFit(ks, ts, tStart, seedPeriod, fitOrigin, fitPeriod, sigmaS))
		{
			statusMessage = "Fit failed to converge for this section.";
			statusSeverity = 1;
			return;
		}

		preview = {};
		preview.kind = TimingPreviewState::Kind::Fit;
		preview.sectionIndex = idx;
		preview.rawFittedBpm = clampBpm(60.0 / fitPeriod);
		preview.rawStartTimeS = fitOrigin;
		preview.matchedBeats = static_cast<int>(ks.size());
		preview.peakCount = peaksInSection;
		preview.clickCount = std::max(1, static_cast<int>(std::round((tEnd - tStart) / fitPeriod)));
		preview.hasMedianError = true;
		preview.medianErrorMs = std::round((sigmaS / 1.4826) * 10000.0) / 10.0;
		preview.baseDraft = draft;
		rebuildFitPreview();

		if (!fromToggle)
		{
			char buf[128];
			std::snprintf(buf, sizeof(buf), "Fit preview: %.3f BPM (%d/%d beats matched, median err %.1f ms).",
				preview.proposedBpm, preview.matchedBeats, preview.peakCount, preview.medianErrorMs);
			statusMessage = buf;
			statusSeverity = 0;
		}
	}

	void TimingEditorWindow::rebuildFitPreview()
	{
		if (preview.kind != TimingPreviewState::Kind::Fit)
			return;
		preview.previewDraft = preview.baseDraft;
		preview.proposedBpm = clampBpm(preview.rawFittedBpm);
		std::string err;
		editSetTime(preview.previewDraft, preview.sectionIndex, preview.rawStartTimeS, lockLaterTimes, err);
		editSetBpm(preview.previewDraft, preview.sectionIndex, preview.proposedBpm, lockLaterTimes, err);
		if (mlModel.valid && mlModel.sourcePtr == analysis.sourcePtr &&
			mlModel.sourceFrameCount == analysis.sourceFrameCount &&
			mlModel.sourceSampleRate == analysis.sourceSampleRate)
		{
			const auto summary = TempoDetect::checkFitWithModel(
				preview.previewDraft, preview.sectionIndex, mlModel, analysis.durationS, lockLaterTimes);
			preview.matchedBeats = summary.matchedBeats;
			preview.clickCount = summary.clickCount;
			preview.peakCount = summary.peakCount;
			preview.hasMedianError = summary.hasMedianError;
			preview.medianErrorMs = summary.medianErrorMs;
		}
	}

	void TimingEditorWindow::applyPreview()
	{
		if (preview.kind == TimingPreviewState::Kind::None)
			return;
		int newSelId = (preview.sectionIndex < static_cast<int>(preview.previewDraft.anchors.size()))
			? preview.previewDraft.anchors[preview.sectionIndex].id
			: preview.previewDraft.anchors[0].id;
		std::string msg = (preview.kind == TimingPreviewState::Kind::Detect)
			? "Applied detected timing."
			: "Applied fitted section timing.";
		commitDraft(preview.previewDraft, newSelId, msg);
		preview = {};
	}

	void TimingEditorWindow::restoreAudio(ScoreContext& context)
	{
		stopPlayback(context);
		if (savedAudioOffsetActive && context.audio.isMusicInitialized())
		{
			context.audio.setPlaybackSpeed(1.0f, context.getTimeAtCurrentTick());
			context.audio.setMusicOffset(context.getTimeAtCurrentTick(), savedMusicOffsetMs);
		}
		savedAudioOffsetActive = false;
	}

	void TimingEditorWindow::closeAndRestore(ScoreContext& context)
	{
		cancelMlAnalysis();
		if (!isOpen)
			return;
		restoreAudio(context);
		isOpen = false;
		openModal = false;
		preview = {};
		dragMode = DragMode::None;
	}

	void TimingEditorWindow::applyToScore(ScoreContext& context, ScoreEditorTimeline& timeline)
	{
		stopPlayback(context);

		Score prevScore = context.score;
		float newMusicOffsetMs = static_cast<float>(normalizeZero(-draft.offsetS * 1000.0));

		// Rebuild tempoChanges from draft anchors
		context.score.tempoChanges.clear();
		for (const auto& a : draft.anchors)
		{
			int tick = static_cast<int>(std::llround(a.beat * static_cast<double>(TICKS_PER_BEAT)));
			context.score.tempoChanges.emplace_back(tick, static_cast<float>(a.bpm));
		}
		std::sort(context.score.tempoChanges.begin(), context.score.tempoChanges.end(),
			[](const Tempo& a, const Tempo& b) { return a.tick < b.tick; });
		if (context.score.tempoChanges.empty())
			context.score.tempoChanges.emplace_back(0, 160.0f);

		// Update integer time signatures cleanly at measure boundaries
		std::map<int, TimeSignature> newTs;
		newTs[0] = TimeSignature{ 0, std::max(1, static_cast<int>(std::round(draft.anchors[0].meter))), 4 };
		for (size_t i = 1; i < draft.anchors.size(); ++i)
		{
			double m = draft.anchors[i].meter;
			if (std::abs(m - std::round(m)) <= 1e-4 && m >= 1.0)
			{
				int tick = static_cast<int>(std::llround(draft.anchors[i].beat * static_cast<double>(TICKS_PER_BEAT)));
				int meas = accumulateMeasures(tick, TICKS_PER_BEAT, newTs);
				newTs[meas] = TimeSignature{ meas, static_cast<int>(std::round(m)), 4 };
			}
		}
		context.score.timeSignatures = std::move(newTs);

		context.workingData.musicOffset = newMusicOffsetMs;
		context.score.metadata.musicOffset = newMusicOffsetMs;
		savedMusicOffsetMs = newMusicOffsetMs;

		context.history.pushHistory("Edit Timing", prevScore, context.score);
		context.upToDate = false;
		context.scoreStats.calculateStats(context.score, context.cursorTick);
		timeline.calculateMaxOffsetFromScore(context.score);

		restoreAudio(context);
		isOpen = false;
		openModal = false;
		preview = {};
		dragMode = DragMode::None;
	}

	void TimingEditorWindow::drawTransportBar(ScoreContext& context)
	{
		if (ImGui::Button(playing ? (std::string(ICON_FA_PAUSE) + " Pause").c_str() : (std::string(ICON_FA_PLAY) + " Play").c_str(), ImVec2(78.0f, 0.0f)))
		{
			if (playing) stopPlayback(context);
			else startPlayback(context);
		}
		ImGui::SameLine(0.0f, 8.0f);

		// Speed selector
		ImGui::TextDisabled("Speed");
		ImGui::SameLine(0.0f, 4.0f);
		const float speeds[] = { 0.5f, 0.75f, 1.0f };
		const char* speedLbls[] = { "0.5x", "0.75x", "1x" };
		for (int i = 0; i < 3; ++i)
		{
			bool sel = (std::abs(playbackSpeed - speeds[i]) < 0.01f);
			if (sel) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.24f, 0.52f, 0.78f, 1.0f));
			if (ImGui::Button(speedLbls[i], ImVec2(42.0f, 0.0f)))
			{
				playbackSpeed = speeds[i];
				if (playing) seekAudio(context, playheadAudioS);
			}
			if (sel) ImGui::PopStyleColor();
			ImGui::SameLine(0.0f, 3.0f);
		}

		ImGui::SameLine(0.0f, 8.0f);
		if (ImGui::Checkbox("Loop", &loopEnabled))
		{
			if (loopEnabled)
			{
				const TimingDraft& active = (preview.kind != TimingPreviewState::Kind::None) ? preview.previewDraft : draft;
				double b = audioSToDraftBeat(active, playheadAudioS);
				int sIdx = findSectionIndexAtBeat(active, b);
				double meter = std::max(0.5, active.anchors[sIdx].meter);
				double bar = std::floor((b - active.anchors[sIdx].beat) / meter);
				double b0 = active.anchors[sIdx].beat + bar * meter;
				loopStartS = draftBeatToAudioS(active, b0);
				loopEndS = draftBeatToAudioS(active, b0 + meter * 2.0);
			}
		}

		ImGui::SameLine(0.0f, 8.0f);
		ImGui::Checkbox("Clicks", &clicksEnabled);

		ImGui::SameLine(0.0f, 8.0f);
		ImGui::Checkbox("Snap", &snapEnabled);
		ImGui::SameLine(0.0f, 4.0f);
		ImGui::BeginDisabled(!snapEnabled);
		ImGui::SetNextItemWidth(84.0f);
		ImGui::Combo("##timing_snap_div", &snapTargetIndex, SNAP_LABELS, IM_ARRAYSIZE(SNAP_LABELS));
		ImGui::EndDisabled();

		const bool mlBusy = (static_cast<MLStage>(mlStage.load()) != MLStage::Idle);
		ImGui::SameLine(0.0f, 12.0f);
		ImGui::BeginDisabled(!analysis.valid || mlBusy);
		if (ImGui::Button("Detect BPM"))
			startMlAnalysis(context, PendingMLAction::Detect);
		ImGui::SameLine(0.0f, 4.0f);
		ImGui::BeginDisabled(preview.kind != TimingPreviewState::Kind::None);
		if (ImGui::Button("Fit Section"))
			startMlAnalysis(context, PendingMLAction::Fit);
		ImGui::EndDisabled();
		ImGui::EndDisabled();

		ImGui::SameLine(0.0f, 12.0f);
		ImGui::BeginDisabled(undoStack.empty() && preview.kind == TimingPreviewState::Kind::None);
		if (ImGui::Button((std::string(ICON_FA_UNDO) + "##te_undo").c_str()))
			draftUndo();
		ImGui::EndDisabled();
		ImGui::SameLine(0.0f, 3.0f);
		ImGui::BeginDisabled(redoStack.empty());
		if (ImGui::Button((std::string(ICON_FA_REDO) + "##te_redo").c_str()))
			draftRedo();
		ImGui::EndDisabled();

		ImGui::SameLine(0.0f, 10.0f);
		if (ImGui::Button("Reset Zoom"))
		{
			pxPerSecond = 120.0;
			viewStartS = playheadAudioS - 2.5;
		}
	}

	void TimingEditorWindow::drawOverviewStrip(float width, float height)
	{
		ImVec2 p0 = ImGui::GetCursorScreenPos();
		ImVec2 p1(p0.x + width, p0.y + height);
		ImDrawList* dl = ImGui::GetWindowDrawList();

		ImGui::InvisibleButton("##te_overview", ImVec2(width, height));
		bool hovered = ImGui::IsItemHovered();
		bool active = ImGui::IsItemActive();

		dl->AddRectFilled(p0, p1, IM_COL32(20, 24, 30, 255), 3.0f);
		double maxS = std::max(1.0, analysis.valid ? analysis.durationS : 60.0);

		if (analysis.valid && !analysis.waveLo.empty())
		{
			float midY = p0.y + height * 0.5f;
			float halfH = height * 0.42f;
			for (int x = 0; x < static_cast<int>(width); ++x)
			{
				double t = (static_cast<double>(x) / std::max(1.0f, width)) * maxS;
				size_t bin = std::min(analysis.waveLo.size() - 1, static_cast<size_t>(t * CachedTimingAnalysis::LO_RATE_HZ));
				float amp = analysis.waveLo[bin] * halfH;
				dl->AddLine(ImVec2(p0.x + x, midY - amp), ImVec2(p0.x + x, midY + amp), IM_COL32(75, 135, 185, 175), 1.0f);
			}
		}

		// Section ticks
		const TimingDraft& activeDraft = (preview.kind != TimingPreviewState::Kind::None) ? preview.previewDraft : draft;
		const auto times = getAnchorTimesS(activeDraft);
		for (size_t i = 0; i < times.size(); ++i)
		{
			float x = p0.x + static_cast<float>(std::clamp(times[i] / maxS, 0.0, 1.0)) * width;
			dl->AddLine(ImVec2(x, p0.y), ImVec2(x, p1.y), IM_COL32(255, 195, 70, 230), 1.5f);
		}

		// Viewport window box
		double visDur = static_cast<double>(width) / std::max(1.0, pxPerSecond);
		float vx0 = p0.x + static_cast<float>(std::clamp(viewStartS / maxS, 0.0, 1.0)) * width;
		float vx1 = p0.x + static_cast<float>(std::clamp((viewStartS + visDur) / maxS, 0.0, 1.0)) * width;
		dl->AddRectFilled(ImVec2(vx0, p0.y), ImVec2(std::max(vx0 + 4.0f, vx1), p1.y), IM_COL32(130, 195, 255, 48), 2.0f);
		dl->AddRect(ImVec2(vx0, p0.y), ImVec2(std::max(vx0 + 4.0f, vx1), p1.y), IM_COL32(130, 195, 255, 190), 2.0f);

		// Playhead tick
		float phX = p0.x + static_cast<float>(std::clamp(playheadAudioS / maxS, 0.0, 1.0)) * width;
		dl->AddLine(ImVec2(phX, p0.y), ImVec2(phX, p1.y), IM_COL32(255, 95, 95, 255), 1.8f);

		if ((hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) || (active && ImGui::IsMouseDragging(ImGuiMouseButton_Left)))
		{
			double frac = std::clamp(static_cast<double>((ImGui::GetIO().MousePos.x - p0.x) / std::max(1.0f, width)), 0.0, 1.0);
			viewStartS = frac * maxS - visDur * 0.5;
		}
		dl->AddRect(p0, p1, IM_COL32(65, 72, 85, 255), 3.0f);
	}

	void TimingEditorWindow::drawMainCanvas(ScoreContext& context, float width, float height)
	{
		constexpr float FLAG_STRIP_H = 26.0f;
		constexpr float TICK_STRIP_H = 16.0f;
		const float waveTop = FLAG_STRIP_H;
		const float waveBot = height - TICK_STRIP_H;

		ImVec2 p0 = ImGui::GetCursorScreenPos();
		ImVec2 p1(p0.x + width, p0.y + height);
		ImDrawList* dl = ImGui::GetWindowDrawList();
		ImGuiIO& io = ImGui::GetIO();

		ImGui::InvisibleButton("##te_canvas", ImVec2(width, height), ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight | ImGuiButtonFlags_MouseButtonMiddle);
		bool hovered = ImGui::IsItemHovered();

		auto timeToX = [&](double t) -> float { return p0.x + static_cast<float>((t - viewStartS) * pxPerSecond); };
		auto xToTime = [&](float x) -> double { return viewStartS + static_cast<double>(x - p0.x) / std::max(1.0, pxPerSecond); };

		// Backgrounds
		dl->PushClipRect(p0, p1, true);
		dl->AddRectFilled(p0, p1, IM_COL32(18, 22, 28, 255));
		dl->AddRectFilled(p0, ImVec2(p1.x, p0.y + FLAG_STRIP_H), IM_COL32(28, 33, 42, 255));
		dl->AddRectFilled(ImVec2(p0.x, p0.y + waveBot), p1, IM_COL32(22, 26, 33, 255));

		// Audio region highlight & out-of-bounds shade
		double maxAudioS = analysis.valid ? analysis.durationS : 600.0;
		float xZero = timeToX(0.0);
		float xEnd = timeToX(maxAudioS);
		if (xZero > p0.x)
			dl->AddRectFilled(ImVec2(p0.x, p0.y + waveTop), ImVec2(std::min(xZero, p1.x), p0.y + waveBot), IM_COL32(10, 12, 16, 160));
		if (xEnd < p1.x)
			dl->AddRectFilled(ImVec2(std::max(xEnd, p0.x), p0.y + waveTop), ImVec2(p1.x, p0.y + waveBot), IM_COL32(10, 12, 16, 160));

		// Loop region
		if (loopEnabled && loopEndS > loopStartS + MIN_LOOP_DURATION_S)
		{
			float lx0 = timeToX(loopStartS);
			float lx1 = timeToX(loopEndS);
			dl->AddRectFilled(ImVec2(lx0, p0.y + waveTop), ImVec2(lx1, p0.y + waveBot), IM_COL32(75, 190, 130, 32));
			dl->AddLine(ImVec2(lx0, p0.y), ImVec2(lx0, p1.y), IM_COL32(95, 220, 150, 210), 2.0f);
			dl->AddLine(ImVec2(lx1, p0.y), ImVec2(lx1, p1.y), IM_COL32(95, 220, 150, 210), 2.0f);
		}

		// High-res waveform
		if (analysis.valid && !analysis.waveHi.empty())
		{
			float midY = p0.y + (waveTop + waveBot) * 0.5f;
			float halfH = (waveBot - waveTop) * 0.44f;
			for (int x = 0; x < static_cast<int>(width); ++x)
			{
				double t0 = xToTime(p0.x + x);
				double t1 = xToTime(p0.x + x + 1);
				if (t1 < 0.0 || t0 > analysis.durationS)
					continue;
				size_t b0 = static_cast<size_t>(std::max(0.0, t0 * CachedTimingAnalysis::HI_RATE_HZ));
				size_t b1 = std::min(analysis.waveHi.size(), static_cast<size_t>(std::ceil(t1 * CachedTimingAnalysis::HI_RATE_HZ)));
				if (b0 >= analysis.waveHi.size()) continue;
				if (b1 <= b0) b1 = std::min(analysis.waveHi.size(), b0 + 1);
				float amp = 0.0f;
				for (size_t b = b0; b < b1; ++b)
					if (analysis.waveHi[b] > amp) amp = analysis.waveHi[b];
				float h = amp * halfH;
				dl->AddLine(ImVec2(p0.x + x, midY - h), ImVec2(p0.x + x, midY + h), IM_COL32(85, 165, 225, 195), 1.0f);
			}
		}

		double visStartS = viewStartS;
		double visEndS = viewStartS + static_cast<double>(width) / std::max(1.0, pxPerSecond);

		// Draw grid helper
		auto drawGrid = [&](const TimingDraft& d, bool isPreviewOverlay) {
			const auto times = getAnchorTimesS(d);
			for (size_t s = 0; s < d.anchors.size(); ++s)
			{
				double secStart = times[s];
				double secEnd = (s + 1 < d.anchors.size()) ? times[s + 1] : (visEndS + 1.0);
				if (secEnd < visStartS || secStart > visEndS)
					continue;

				const auto& a = d.anchors[s];
				double beatDur = 60.0 / std::max(1.0, a.bpm);
				double meter = std::max(0.1, a.meter);

				double startBar = std::max(0.0, std::floor(((visStartS - secStart) / beatDur) / meter));
				double endBar = std::ceil(((std::min(secEnd, visEndS) - secStart) / beatDur) / meter) + 1.0;
				double pxPerBeat = beatDur * pxPerSecond;

				for (int bar = static_cast<int>(startBar); bar <= static_cast<int>(endBar); ++bar)
				{
					double barStartB = bar * meter;
					double tBar = secStart + barStartB * beatDur;
					if (tBar >= secEnd - 1e-6)
						break;
					if (tBar >= visStartS - 0.1 && tBar <= visEndS + 0.1)
					{
						float bx = timeToX(tBar);
						ImU32 col = isPreviewOverlay ? IM_COL32(115, 255, 175, 220) : IM_COL32(230, 238, 250, 175);
						dl->AddLine(ImVec2(bx, p0.y + waveTop), ImVec2(bx, p0.y + waveBot), col, isPreviewOverlay ? 2.0f : 1.4f);
					}

					if (!isPreviewOverlay && pxPerBeat >= 12.0)
					{
						int beatsInBar = static_cast<int>(std::ceil(meter - 1e-6));
						for (int b = 1; b < beatsInBar; ++b)
						{
							double bRel = barStartB + b;
							if (bRel >= (bar + 1) * meter - 1e-6)
								break;
							double tb = secStart + bRel * beatDur;
							if (tb >= secEnd - 1e-6 || tb < visStartS || tb > visEndS)
								continue;
							float bx = timeToX(tb);
							dl->AddLine(ImVec2(bx, p0.y + waveTop), ImVec2(bx, p0.y + waveBot), IM_COL32(170, 190, 220, 62), 1.0f);
						}
					}
				}
			}
		};

		drawGrid(draft, false);
		if (preview.kind != TimingPreviewState::Kind::None)
			drawGrid(preview.previewDraft, true);

		// Read-only chart note markers along bottom of waveform
		for (double nb : chartNoteBeats)
		{
			double nt = draftBeatToAudioS(draft, nb);
			if (nt < visStartS || nt > visEndS)
				continue;
			float nx = timeToX(nt);
			dl->AddLine(ImVec2(nx, p0.y + waveBot - 8.0f), ImVec2(nx, p0.y + waveBot), IM_COL32(120, 215, 255, 180), 1.5f);
		}

		// Detected onset / ML beat & downbeat ticks in bottom strip
		if (analysis.valid)
		{
			for (size_t i = 0; i < analysis.peakTimesS.size(); ++i)
			{
				double pt = analysis.peakTimesS[i];
				if (pt < visStartS || pt > visEndS)
					continue;
				float tx = timeToX(pt);
				bool isSel = hasSelectedTickTarget && std::abs(pt - selectedTickTimeS) < 0.002;
				float th = static_cast<float>(analysis.peakStrengths[i]) * (TICK_STRIP_H - 3.0f);
				ImU32 col = isSel ? IM_COL32(255, 230, 90, 255) : IM_COL32(255, 175, 85, 185);
				dl->AddLine(ImVec2(tx, p1.y - 2.0f - th), ImVec2(tx, p1.y - 2.0f), col, isSel ? 2.6f : 1.4f);
			}
			if (mlModel.valid && mlModel.sourcePtr == analysis.sourcePtr &&
				mlModel.sourceFrameCount == analysis.sourceFrameCount &&
				mlModel.sourceSampleRate == analysis.sourceSampleRate)
			{
				for (double dt : mlModel.barPeakTimes)
				{
					if (dt < visStartS || dt > visEndS)
						continue;
					float tx = timeToX(dt);
					dl->AddLine(ImVec2(tx, p1.y - TICK_STRIP_H), ImVec2(tx, p1.y - 2.0f), IM_COL32(115, 235, 255, 230), 2.0f);
				}
			}
		}

		// Section flags in top strip
		const TimingDraft& flagDraft = (preview.kind != TimingPreviewState::Kind::None) ? preview.previewDraft : draft;
		const auto flagTimes = getAnchorTimesS(flagDraft);
		struct FlagRect { int idx; float x0, x1; };
		std::vector<FlagRect> flagRects;
		for (size_t s = 0; s < flagDraft.anchors.size(); ++s)
		{
			double t = flagTimes[s];
			float fx = timeToX(t);
			if (fx < p0.x - 100.0f || fx > p1.x + 20.0f)
				continue;
			bool isSel = (flagDraft.anchors[s].id == selectedAnchorId);
			ImU32 lineCol = isSel ? IM_COL32(255, 215, 70, 255) : IM_COL32(255, 165, 65, 210);
			dl->AddLine(ImVec2(fx, p0.y), ImVec2(fx, p0.y + waveBot), lineCol, isSel ? 2.2f : 1.6f);

			char lbl[48];
			std::snprintf(lbl, sizeof(lbl), "S%zu %.1f", s + 1, flagDraft.anchors[s].bpm);
			ImVec2 tsz = ImGui::CalcTextSize(lbl);
			float rw = tsz.x + 10.0f;
			ImVec2 rp0(fx, p0.y + 3.0f);
			ImVec2 rp1(fx + rw, p0.y + FLAG_STRIP_H - 3.0f);
			ImU32 bgCol = isSel ? IM_COL32(235, 165, 45, 255) : IM_COL32(72, 84, 106, 235);
			ImU32 txCol = isSel ? IM_COL32(20, 22, 26, 255) : IM_COL32(240, 244, 250, 255);
			dl->AddRectFilled(rp0, rp1, bgCol, 3.0f);
			dl->AddText(ImVec2(rp0.x + 5.0f, rp0.y + (FLAG_STRIP_H - 6.0f - tsz.y) * 0.5f), txCol, lbl);
			flagRects.push_back({ static_cast<int>(s), rp0.x, rp1.x });
		}

		// Playhead
		float phX = timeToX(playheadAudioS);
		dl->AddLine(ImVec2(phX, p0.y), ImVec2(phX, p1.y), IM_COL32(255, 85, 85, 255), 2.0f);
		ImVec2 tri[3] = { ImVec2(phX - 5.0f, p0.y), ImVec2(phX + 5.0f, p0.y), ImVec2(phX, p0.y + 8.0f) };
		dl->AddTriangleFilled(tri[0], tri[1], tri[2], IM_COL32(255, 85, 85, 255));

		// Canvas border & divider lines
		dl->AddLine(ImVec2(p0.x, p0.y + FLAG_STRIP_H), ImVec2(p1.x, p0.y + FLAG_STRIP_H), IM_COL32(60, 68, 82, 255), 1.0f);
		dl->AddLine(ImVec2(p0.x, p0.y + waveBot), ImVec2(p1.x, p0.y + waveBot), IM_COL32(60, 68, 82, 255), 1.0f);
		dl->AddRect(p0, p1, IM_COL32(72, 80, 96, 255));
		dl->PopClipRect();

		// ---- Pointer Interaction ----
		const ImVec2 m = io.MousePos;
		if (hovered && std::abs(io.MouseWheel) > 0.01f)
		{
			if (io.KeyCtrl)
			{
				double anchorT = xToTime(m.x);
				double zoomFactor = (io.MouseWheel > 0.0f) ? 1.18 : (1.0 / 1.18);
				pxPerSecond = std::clamp(pxPerSecond * zoomFactor, MIN_PX_PER_SEC, MAX_PX_PER_SEC);
				viewStartS = anchorT - static_cast<double>(m.x - p0.x) / pxPerSecond;
			}
			else
			{
				double panDur = (static_cast<double>(width) / pxPerSecond) * 0.14;
				viewStartS -= static_cast<double>(io.MouseWheel) * panDur;
			}
		}

		// Right-click context menu
		if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Right))
		{
			double rawT = xToTime(m.x);
			double snappedT = io.KeyAlt ? rawT : snapAudioTime(draft, analysis, rawT, snapEnabled, snapTargetIndex);
			ctxTargetAudioS = snappedT;
			ctxTargetBeat = audioSToDraftBeat(draft, snappedT);
			ctxTargetFlagIdx = -1;
			for (const auto& fr : flagRects)
			{
				if (m.y >= p0.y && m.y <= p0.y + FLAG_STRIP_H && m.x >= fr.x0 && m.x <= fr.x1)
				{
					ctxTargetFlagIdx = fr.idx;
					selectedAnchorId = draft.anchors[fr.idx].id;
					break;
				}
			}
			openCanvasCtxMenu = true;
		}

		// Start drag on Left / Middle click
		if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Middle))
		{
			dragMode = DragMode::Pan;
			dragStartMouseX = m.x;
			dragStartViewS = viewStartS;
		}
		else if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left))
		{
			bool handled = false;

			// 1. Loop handles
			if (loopEnabled)
			{
				if (std::abs(m.x - timeToX(loopStartS)) <= 7.0f)
				{
					dragMode = DragMode::LoopStart;
					handled = true;
				}
				else if (std::abs(m.x - timeToX(loopEndS)) <= 7.0f)
				{
					dragMode = DragMode::LoopEnd;
					handled = true;
				}
			}

			// 2. Section flags (in top strip)
			if (!handled && m.y >= p0.y && m.y <= p0.y + FLAG_STRIP_H)
			{
				for (auto it = flagRects.rbegin(); it != flagRects.rend(); ++it)
				{
					if (m.x >= it->x0 && m.x <= it->x1)
					{
						selectedAnchorId = draft.anchors[it->idx].id;
						if (preview.kind == TimingPreviewState::Kind::None)
						{
							dragMode = DragMode::Flag;
							dragAnchorIndex = it->idx;
							dragBaseDraft = draft;
							dragStartMouseX = m.x;
							dragStartTimeS = getAnchorTimesS(draft)[it->idx];
						}
						handled = true;
						break;
					}
				}
			}

			// 3. Onset tick click (bottom strip)
			if (!handled && m.y >= p0.y + waveBot && analysis.valid)
			{
				double clickT = xToTime(m.x);
				double bestD = 7.0 / pxPerSecond;
				double bestT = -1.0;
				for (double pt : analysis.peakTimesS)
				{
					double d = std::abs(pt - clickT);
					if (d <= bestD)
					{
						bestD = d;
						bestT = pt;
					}
				}
				if (bestT >= 0.0)
				{
					seekAudio(context, bestT);
					hasSelectedTickTarget = true;
					selectedTickTimeS = bestT;
					handled = true;
				}
			}

			// 4. Barline drag (hold near interior barline in waveform area)
			if (!handled && m.y >= p0.y + waveTop && m.y < p0.y + waveBot && preview.kind == TimingPreviewState::Kind::None)
			{
				double clickT = xToTime(m.x);
				const auto curTimes = getAnchorTimesS(draft);
				int secIdx = findSectionIndexAtTime(draft, curTimes, clickT);
				const auto& sec = draft.anchors[secIdx];
				double beatDur = 60.0 / std::max(1.0, sec.bpm);
				double meter = std::max(0.1, sec.meter);
				double relBeats = (clickT - curTimes[secIdx]) / beatDur;
				double barIdx = std::round(relBeats / meter);
				double barBeat = sec.beat + barIdx * meter;
				double barT = curTimes[secIdx] + barIdx * meter * beatDur;
				double nextSecT = (secIdx + 1 < static_cast<int>(draft.anchors.size())) ? curTimes[secIdx + 1] : 1e9;
				if (barIdx >= 1.0 && barT < nextSecT - 0.005 && std::abs(m.x - timeToX(barT)) <= 6.0f)
				{
					dragMode = DragMode::Barline;
					dragAnchorIndex = secIdx;
					dragBarBeat = barBeat;
					dragBaseDraft = draft;
					dragStartMouseX = m.x;
					dragStartTimeS = barT;
					selectedAnchorId = sec.id;
					handled = true;
				}
			}

			// 5. Fallback: seek playhead
			if (!handled)
			{
				seekAudio(context, xToTime(m.x));
				dragMode = DragMode::Playhead;
			}
		}

		// Active drag update
		if (dragMode != DragMode::None)
		{
			if (!ImGui::IsMouseDown(ImGuiMouseButton_Left) && !ImGui::IsMouseDown(ImGuiMouseButton_Middle))
			{
				if (dragMode == DragMode::Flag || dragMode == DragMode::Barline)
				{
					TimingDraft finalDraft = draft;
					draft = dragBaseDraft;
					commitDraft(finalDraft, selectedAnchorId);
				}
				dragMode = DragMode::None;
			}
			else if (dragMode == DragMode::Pan)
			{
				viewStartS = dragStartViewS - static_cast<double>(m.x - dragStartMouseX) / std::max(1.0, pxPerSecond);
			}
			else if (dragMode == DragMode::Playhead)
			{
				seekAudio(context, xToTime(m.x));
			}
			else if (dragMode == DragMode::LoopStart)
			{
				loopStartS = std::min(xToTime(m.x), loopEndS - MIN_LOOP_DURATION_S);
			}
			else if (dragMode == DragMode::LoopEnd)
			{
				loopEndS = std::max(xToTime(m.x), loopStartS + MIN_LOOP_DURATION_S);
			}
			else if (dragMode == DragMode::Flag && dragAnchorIndex >= 0)
			{
				double rawT = dragStartTimeS + static_cast<double>(m.x - dragStartMouseX) / std::max(1.0, pxPerSecond);
				double snapWin = 6.0 / std::max(1.0, pxPerSecond);
				double targetT = io.KeyAlt ? rawT : snapAudioTime(dragBaseDraft, analysis, rawT, snapEnabled, snapTargetIndex, snapWin);
				TimingDraft trial = dragBaseDraft;
				std::string err;
				if (dragAnchorIndex == 0)
				{
					editSetOffset(trial, targetT);
					draft = std::move(trial);
					++draftRevision;
				}
				else
				{
					// Dragging a later flag adjusts its beat while keeping both BPMs
					double newBeat = audioSToDraftBeat(dragBaseDraft, targetT);
					if (editSetBeat(trial, dragAnchorIndex, newBeat, err))
					{
						draft = std::move(trial);
						++draftRevision;
					}
				}
			}
			else if (dragMode == DragMode::Barline && dragAnchorIndex >= 0)
			{
				double rawT = dragStartTimeS + static_cast<double>(m.x - dragStartMouseX) / std::max(1.0, pxPerSecond);
				double baseSecT = getAnchorTimesS(dragBaseDraft)[dragAnchorIndex];
				double dBeat = dragBarBeat - dragBaseDraft.anchors[dragAnchorIndex].beat;
				double dTime = rawT - baseSecT;
				if (dBeat > BEAT_EPS && dTime > MIN_SECTION_TIME_GAP_S)
				{
					double newBpm = bpmFromSpan(dBeat, dTime);
					TimingDraft trial = dragBaseDraft;
					std::string err;
					if (editSetBpm(trial, dragAnchorIndex, newBpm, lockLaterTimes, err))
					{
						draft = std::move(trial);
						++draftRevision;
					}
				}
			}
		}

		// Context Menu Popup
		if (openCanvasCtxMenu)
		{
			ImGui::OpenPopup("##te_canvas_ctx");
			openCanvasCtxMenu = false;
		}
		if (ImGui::BeginPopup("##te_canvas_ctx"))
		{
			if (ImGui::MenuItem("Add Section Here"))
			{
				double targetB = ctxTargetBeat;
				int secIdx = findSectionIndexAtBeat(draft, targetB);
				TimingDraft next = draft;
				if (targetB > draft.anchors[secIdx].beat + MIN_SECTION_BEAT_GAP &&
					(secIdx + 1 >= static_cast<int>(draft.anchors.size()) || targetB < draft.anchors[secIdx + 1].beat - MIN_SECTION_BEAT_GAP))
				{
					TimingAnchor a{ nextAnchorId++, targetB, draft.anchors[secIdx].bpm, draft.anchors[secIdx].meter };
					next.anchors.insert(next.anchors.begin() + secIdx + 1, a);
					commitDraft(next, a.id, "Added section.");
				}
				else
				{
					statusMessage = "Too close to an existing section marker.";
					statusSeverity = 1;
				}
			}
			if (ImGui::MenuItem("Set Offset Here (Beat 1)"))
			{
				TimingDraft next = draft;
				editSetOffset(next, ctxTargetAudioS);
				commitDraft(next, draft.anchors[0].id, "Updated offset.");
			}
			if (ctxTargetFlagIdx > 0)
			{
				ImGui::Separator();
				if (ImGui::MenuItem("Align to Whole Beat"))
				{
					TimingDraft next = draft;
					std::string err;
					if (editAlignToWholeBeat(next, ctxTargetFlagIdx, lockLaterTimes, err))
						commitDraft(next, next.anchors[ctxTargetFlagIdx].id, "Aligned section to whole beat.");
					else
					{
						statusMessage = err;
						statusSeverity = 1;
					}
				}
				if (ImGui::MenuItem("0.5x BPM"))
				{
					TimingDraft next = draft;
					std::string err;
					if (editSetBpm(next, ctxTargetFlagIdx, next.anchors[ctxTargetFlagIdx].bpm * 0.5, lockLaterTimes, err))
						commitDraft(next, next.anchors[ctxTargetFlagIdx].id, "Halved section BPM.");
				}
				if (ImGui::MenuItem("2x BPM"))
				{
					TimingDraft next = draft;
					std::string err;
					if (editSetBpm(next, ctxTargetFlagIdx, next.anchors[ctxTargetFlagIdx].bpm * 2.0, lockLaterTimes, err))
						commitDraft(next, next.anchors[ctxTargetFlagIdx].id, "Doubled section BPM.");
				}
				ImGui::Separator();
				if (ImGui::MenuItem("Delete Section"))
				{
					TimingDraft next = draft;
					int newSel = selectedAnchorId;
					std::string err;
					if (editDeleteSection(next, ctxTargetFlagIdx, lockLaterTimes, newSel, err))
						commitDraft(next, newSel, "Deleted section.");
					else
					{
						statusMessage = err;
						statusSeverity = 1;
					}
				}
			}
			ImGui::EndPopup();
		}
	}

	void TimingEditorWindow::drawSectionsAndInspector(ScoreContext& context, float width)
	{
		const TimingDraft& active = (preview.kind != TimingPreviewState::Kind::None) ? preview.previewDraft : draft;
		if (syncedAnchorId != selectedAnchorId || syncedDraftRevision != draftRevision)
			refreshInputBuffers(active);

		const auto times = getAnchorTimesS(active);
		int selIdx = findSelectedIndex(active);

		if (ImGui::BeginTable("##te_bottom_split", 2, ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_SizingStretchProp, ImVec2(width, 0.0f)))
		{
			ImGui::TableSetupColumn("Sections", ImGuiTableColumnFlags_WidthStretch, 0.38f);
			ImGui::TableSetupColumn("Inspector", ImGuiTableColumnFlags_WidthStretch, 0.62f);
			ImGui::TableNextRow();

			// ---- Left Column: Sections Table ----
			ImGui::TableSetColumnIndex(0);
			ImGui::TextUnformatted("Sections");
			if (ImGui::BeginTable("##te_sections_tbl", 5, ImGuiTableFlags_ScrollY | ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH, ImVec2(-1.0f, 168.0f)))
			{
				ImGui::TableSetupColumn("#", ImGuiTableColumnFlags_WidthFixed, 28.0f);
				ImGui::TableSetupColumn("Beat", ImGuiTableColumnFlags_WidthStretch, 0.25f);
				ImGui::TableSetupColumn("Time", ImGuiTableColumnFlags_WidthStretch, 0.32f);
				ImGui::TableSetupColumn("BPM", ImGuiTableColumnFlags_WidthStretch, 0.27f);
				ImGui::TableSetupColumn("M", ImGuiTableColumnFlags_WidthFixed, 34.0f);
				ImGui::TableHeadersRow();

				for (size_t i = 0; i < draft.anchors.size(); ++i)
				{
					const auto& a = draft.anchors[i];
					const auto baseTimes = getAnchorTimesS(draft);
					ImGui::TableNextRow();
					ImGui::TableSetColumnIndex(0);
					char idLbl[16];
					std::snprintf(idLbl, sizeof(idLbl), "S%zu", i + 1);
					bool isSel = (a.id == selectedAnchorId);
					if (ImGui::Selectable(idLbl, isSel, ImGuiSelectableFlags_SpanAllColumns))
					{
						if (preview.kind != TimingPreviewState::Kind::None)
							cancelPreview();
						selectedAnchorId = a.id;
						++draftRevision;
						seekAudio(context, baseTimes[i]);
					}
					ImGui::TableSetColumnIndex(1);
					ImGui::TextUnformatted(formatCompactDouble(a.beat + 1.0, 2).c_str());
					ImGui::TableSetColumnIndex(2);
					ImGui::TextUnformatted(formatTimeMmSsMs(baseTimes[i]).c_str());
					ImGui::TableSetColumnIndex(3);
					ImGui::Text("%.2f", a.bpm);
					ImGui::TableSetColumnIndex(4);
					ImGui::TextUnformatted(formatCompactDouble(a.meter, 2).c_str());
				}
				ImGui::EndTable();
			}

			ImGui::BeginDisabled(preview.kind != TimingPreviewState::Kind::None);
			if (ImGui::Button("+ Add at Playhead"))
			{
				double t = hasSelectedTickTarget ? selectedTickTimeS : playheadAudioS;
				double b = audioSToDraftBeat(draft, t);
				int sIdx = findSectionIndexAtBeat(draft, b);
				TimingDraft next = draft;
				if (b > draft.anchors[sIdx].beat + MIN_SECTION_BEAT_GAP &&
					(sIdx + 1 >= static_cast<int>(draft.anchors.size()) || b < draft.anchors[sIdx + 1].beat - MIN_SECTION_BEAT_GAP))
				{
					TimingAnchor na{ nextAnchorId++, b, draft.anchors[sIdx].bpm, draft.anchors[sIdx].meter };
					next.anchors.insert(next.anchors.begin() + sIdx + 1, na);
					commitDraft(next, na.id, "Added section at playhead.");
				}
				else
				{
					statusMessage = "Playhead is too close to an existing section marker.";
					statusSeverity = 1;
				}
			}
			ImGui::SameLine();
			ImGui::BeginDisabled(selIdx <= 0);
			if (ImGui::Button("Delete"))
			{
				TimingDraft next = draft;
				int newSel = selectedAnchorId;
				std::string err;
				if (editDeleteSection(next, selIdx, lockLaterTimes, newSel, err))
					commitDraft(next, newSel, "Deleted section.");
				else
				{
					statusMessage = err;
					statusSeverity = 1;
				}
			}
			ImGui::EndDisabled();
			ImGui::EndDisabled();

			// ---- Right Column: Inspector ----
			ImGui::TableSetColumnIndex(1);

			// Active Fit / Detect preview banner
			if (preview.kind != TimingPreviewState::Kind::None)
			{
				ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.10f, 0.25f, 0.18f, 0.85f));
				if (ImGui::BeginChild("##te_preview_banner", ImVec2(-1.0f, 52.0f), true))
				{
					if (preview.kind == TimingPreviewState::Kind::Detect)
						ImGui::Text("Detect Preview: %.2f BPM  |  Offset: %s ms  (%d matched)", preview.proposedBpm, formatOffsetMs(preview.previewDraft.offsetS).c_str(), preview.matchedBeats);
					else
						ImGui::Text("Fit Preview (S%d): %.3f BPM  (%d/%d matched, err %.1f ms)", preview.sectionIndex + 1, preview.proposedBpm, preview.matchedBeats, preview.peakCount, preview.medianErrorMs);

					if (ImGui::Button(preview.kind == TimingPreviewState::Kind::Detect ? "Use Detect" : "Use Fit", ImVec2(92.0f, 0.0f)))
						applyPreview();
					ImGui::SameLine();
					if (preview.kind == TimingPreviewState::Kind::Fit)
					{
						if (ImGui::Button("0.5x##pf")) { preview.rawFittedBpm *= 0.5; rebuildFitPreview(); }
						ImGui::SameLine();
						if (ImGui::Button("2x##pf")) { preview.rawFittedBpm *= 2.0; rebuildFitPreview(); }
						ImGui::SameLine();
					}
					if (ImGui::Button("Cancel Preview", ImVec2(110.0f, 0.0f)))
						cancelPreview();
				}
				ImGui::EndChild();
				ImGui::PopStyleColor();
			}

			ImGui::BeginDisabled(preview.kind != TimingPreviewState::Kind::None);

			// Section Time + ms nudges
			ImGui::SetNextItemWidth(120.0f);
			if (ImGui::InputText("Beat Time##te_time", &timeInputBuf, ImGuiInputTextFlags_EnterReturnsTrue))
			{
				double parsedT = 0.0;
				if (parseTimeInput(timeInputBuf, parsedT))
				{
					TimingDraft next = draft;
					std::string err;
					if (editSetTime(next, selIdx, parsedT, lockLaterTimes, err))
						commitDraft(next, next.anchors[selIdx].id);
					else { statusMessage = err; statusSeverity = 2; }
				}
				else { statusMessage = "Invalid time format (use mm:ss.mmm or seconds)."; statusSeverity = 2; }
			}
			const double nudges[] = { -0.010, -0.001, 0.001, 0.010 };
			const char* nudgeLbls[] = { "-10ms", "-1ms", "+1ms", "+10ms" };
			for (int n = 0; n < 4; ++n)
			{
				ImGui::SameLine(0.0f, 4.0f);
				if (ImGui::Button(nudgeLbls[n]))
				{
					TimingDraft next = draft;
					std::string err;
					if (editSetTime(next, selIdx, times[selIdx] + nudges[n], lockLaterTimes, err))
						commitDraft(next, next.anchors[selIdx].id);
					else { statusMessage = err; statusSeverity = 1; }
				}
			}

			// Beat (1-based, read-only on S1) & Offset (ms)
			ImGui::BeginDisabled(selIdx == 0);
			ImGui::SetNextItemWidth(100.0f);
			if (ImGui::InputText("Beat##te_beat", &beatInputBuf, ImGuiInputTextFlags_EnterReturnsTrue))
			{
				double dispB = 1.0;
				if (parseDecimalInput(beatInputBuf, dispB))
				{
					TimingDraft next = draft;
					std::string err;
					if (editSetBeat(next, selIdx, dispB - 1.0, err))
						commitDraft(next, next.anchors[selIdx].id);
					else { statusMessage = err; statusSeverity = 2; }
				}
			}
			ImGui::EndDisabled();
			ImGui::SameLine(0.0f, 16.0f);
			ImGui::TextDisabled("MMW4A Music Offset: %s ms", formatOffsetMs(-active.offsetS).c_str());

			// BPM & Meter
			ImGui::SetNextItemWidth(110.0f);
			if (ImGui::InputText("BPM##te_bpm", &bpmInputBuf, ImGuiInputTextFlags_EnterReturnsTrue))
			{
				double val = 0.0;
				if (parseDecimalInput(bpmInputBuf, val))
				{
					TimingDraft next = draft;
					std::string err;
					if (editSetBpm(next, selIdx, val, lockLaterTimes, err))
						commitDraft(next, next.anchors[selIdx].id);
					else { statusMessage = err; statusSeverity = 2; }
				}
			}
			ImGui::SameLine(0.0f, 18.0f);
			ImGui::SetNextItemWidth(76.0f);
			if (ImGui::InputText("Meter##te_meter", &meterInputBuf, ImGuiInputTextFlags_EnterReturnsTrue))
			{
				double val = 0.0;
				if (parseDecimalInput(meterInputBuf, val))
				{
					TimingDraft next = draft;
					std::string err;
					if (editSetMeter(next, selIdx, val, err))
						commitDraft(next, next.anchors[selIdx].id);
					else { statusMessage = err; statusSeverity = 2; }
				}
			}
			ImGui::EndDisabled();

			// Lock Later Sections (always interactive during Fit preview!)
			ImGui::TextUnformatted("Lock Later Sections:");
			ImGui::SameLine(0.0f, 8.0f);
			bool disableLock = (preview.kind == TimingPreviewState::Kind::Detect) ||
				(preview.kind == TimingPreviewState::Kind::Fit && preview.sectionIndex + 1 >= static_cast<int>(draft.anchors.size()));
			ImGui::BeginDisabled(disableLock);
			int lockMode = lockLaterTimes ? 0 : 1;
			bool lockChanged = false;
			lockChanged |= ImGui::RadioButton("Times", &lockMode, 0);
			ImGui::SameLine(0.0f, 10.0f);
			lockChanged |= ImGui::RadioButton("Beats", &lockMode, 1);
			if (lockChanged)
			{
				lockLaterTimes = (lockMode == 0);
				if (preview.kind == TimingPreviewState::Kind::Fit)
					rebuildFitPreview();
			}
			ImGui::EndDisabled();

			// Quick section & whole-song scaling
			ImGui::BeginDisabled(preview.kind != TimingPreviewState::Kind::None);
			if (ImGui::Button("0.5x BPM"))
			{
				TimingDraft next = draft;
				std::string err;
				if (editSetBpm(next, selIdx, next.anchors[selIdx].bpm * 0.5, lockLaterTimes, err))
					commitDraft(next, next.anchors[selIdx].id, "Halved section BPM.");
			}
			ImGui::SameLine(0.0f, 4.0f);
			if (ImGui::Button("2x BPM"))
			{
				TimingDraft next = draft;
				std::string err;
				if (editSetBpm(next, selIdx, next.anchors[selIdx].bpm * 2.0, lockLaterTimes, err))
					commitDraft(next, next.anchors[selIdx].id, "Doubled section BPM.");
			}
			ImGui::SameLine(0.0f, 8.0f);
			if (ImGui::Button("Whole Song 0.5x"))
			{
				TimingDraft next = draft;
				std::string err;
				if (editScaleSong(next, 0.5, err)) commitDraft(next, selectedAnchorId, "Scaled whole song by 0.5x.");
				else { statusMessage = err; statusSeverity = 1; }
			}
			ImGui::SameLine(0.0f, 4.0f);
			if (ImGui::Button("Whole Song 2x"))
			{
				TimingDraft next = draft;
				std::string err;
				if (editScaleSong(next, 2.0, err)) commitDraft(next, selectedAnchorId, "Scaled whole song by 2x.");
				else { statusMessage = err; statusSeverity = 1; }
			}
			ImGui::SameLine(0.0f, 8.0f);
			ImGui::BeginDisabled(selIdx <= 0);
			if (ImGui::Button("Align Whole Beat"))
			{
				TimingDraft next = draft;
				std::string err;
				if (editAlignToWholeBeat(next, selIdx, lockLaterTimes, err))
					commitDraft(next, next.anchors[selIdx].id, "Aligned section to whole beat.");
				else { statusMessage = err; statusSeverity = 1; }
			}
			ImGui::EndDisabled();

			// Tap Tempo row
			if (ImGui::Button("Tap (T)", ImVec2(76.0f, 0.0f)))
				handleTap(context);
			ImGui::SameLine(0.0f, 8.0f);
			if (hasTapEstimate)
			{
				ImGui::Text("%.2f BPM (~%.1f, +/-%.1fms, %d)", lastTapEstimate.bpm, lastTapEstimate.snappedBpm, lastTapEstimate.sigmaMs, lastTapEstimate.tapCount);
				ImGui::SameLine(0.0f, 8.0f);
				if (ImGui::Button("Use Tap"))
				{
					TimingDraft next = draft;
					std::string err;
					if (editSetBpm(next, selIdx, lastTapEstimate.snappedBpm, lockLaterTimes, err))
					{
						commitDraft(next, next.anchors[selIdx].id, "Applied tapped BPM.");
						tapSession.reset();
						hasTapEstimate = false;
					}
					else { statusMessage = err; statusSeverity = 2; }
				}
				ImGui::SameLine(0.0f, 4.0f);
				if (ImGui::Button("Reset##tap"))
				{
					tapSession.reset();
					hasTapEstimate = false;
				}
			}
			else
			{
				ImGui::TextDisabled("Tap to the beat (keyboard T) to estimate BPM.");
			}
			ImGui::EndDisabled();

			ImGui::EndTable();
		}
	}

	void TimingEditorWindow::update(ScoreContext& context, ScoreEditorTimeline& timeline)
	{
		if (openModal)
		{
			ImGui::OpenPopup("Timing Editor###timing_editor_modal");
			openModal = false;
		}
		if (!isOpen)
			return;

		const ImGuiViewport* mainVp = ImGui::GetMainViewport();
		ImGui::SetNextWindowPos(mainVp->GetWorkCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
		const float modalW = std::min(1140.0f, mainVp->WorkSize.x * 0.94f);
		ImGui::SetNextWindowSizeConstraints(ImVec2(modalW, 0.0f), ImVec2(modalW, std::max(520.0f, mainVp->WorkSize.y * 0.92f)));
		ImGui::SetNextWindowViewport(mainVp->ID);

		if (ImGui::BeginPopupModal("Timing Editor###timing_editor_modal", nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoResize))
		{
			if (timeline.isPlaying())
				timeline.setPlaying(context, false);

			ensureAnalysis(context);
			pollMlAnalysis(context);
			updatePlaybackAndClicks(context);

			// Keyboard shortcuts (only when not typing in an input field)
			ImGuiIO& io = ImGui::GetIO();
			if (!io.WantTextInput)
			{
				if (ImGui::IsKeyPressed(ImGuiKey_Space))
				{
					if (playing) stopPlayback(context);
					else startPlayback(context);
				}
				if (ImGui::IsKeyPressed(ImGuiKey_T))
					handleTap(context);
				if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_Z))
				{
					if (io.KeyShift) draftRedo();
					else draftUndo();
				}
				if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_Y))
					draftRedo();
				if (ImGui::IsKeyPressed(ImGuiKey_Comma) || ImGui::IsKeyPressed(ImGuiKey_Period))
				{
					int selIdx = findSelectedIndex(draft);
					const auto times = getAnchorTimesS(draft);
					double step = (ImGui::IsKeyPressed(ImGuiKey_Comma) ? -1.0 : 1.0) * (io.KeyShift ? 0.010 : 0.001);
					TimingDraft next = draft;
					std::string err;
					if (editSetTime(next, selIdx, times[selIdx] + step, lockLaterTimes, err))
						commitDraft(next, next.anchors[selIdx].id);
				}
				if ((ImGui::IsKeyPressed(ImGuiKey_J) || ImGui::IsKeyPressed(ImGuiKey_K)) && analysis.valid && !analysis.peakTimesS.empty())
				{
					bool nextDir = ImGui::IsKeyPressed(ImGuiKey_K);
					double target = playheadAudioS;
					if (nextDir)
					{
						for (double pt : analysis.peakTimesS)
						{
							if (pt > playheadAudioS + 0.002) { target = pt; break; }
						}
					}
					else
					{
						for (auto it = analysis.peakTimesS.rbegin(); it != analysis.peakTimesS.rend(); ++it)
						{
							if (*it < playheadAudioS - 0.002) { target = *it; break; }
						}
					}
					seekAudio(context, target);
					if (!playing)
					{
						hasSelectedTickTarget = true;
						selectedTickTimeS = target;
					}
				}
			}

			const float innerW = modalW - 18.0f;
			drawTransportBar(context);
			ImGui::Spacing();
			drawOverviewStrip(innerW, 28.0f);
			ImGui::Spacing();
			drawMainCanvas(context, innerW, 210.0f);

			// Live readout strip
			const TimingDraft& active = (preview.kind != TimingPreviewState::Kind::None) ? preview.previewDraft : draft;
			double curBeat = audioSToDraftBeat(active, playheadAudioS);
			int curSecIdx = findSectionIndexAtBeat(active, curBeat);
			const auto& curSec = active.anchors[curSecIdx];
			int curBar = 1 + static_cast<int>(std::floor((curBeat - curSec.beat) / std::max(0.1, curSec.meter)));
			ImGui::TextDisabled("Playhead: %s   |   Beat %.2f   |   Bar %d   |   S%d: %.2f BPM   |   Offset: %s ms",
				formatTimeMmSsMs(playheadAudioS).c_str(),
				curBeat + 1.0,
				curBar,
				curSecIdx + 1,
				curSec.bpm,
				formatOffsetMs(active.offsetS).c_str());

			ImGui::Separator();
			drawSectionsAndInspector(context, innerW);

			// Timing shift warning & status footer
			const bool mlBusyFooter = (static_cast<MLStage>(mlStage.load()) != MLStage::Idle);
			if (mlBusyFooter)
			{
				std::string mlLabel;
				{
					std::lock_guard<std::mutex> lk(mlMutex);
					mlLabel = mlStatusText;
				}
				ImGui::Separator();
				ImGui::ProgressBar(mlProgress.load(), ImVec2(innerW - 92.0f, 18.0f), mlLabel.c_str());
				ImGui::SameLine();
				if (ImGui::Button("Cancel##ml_cancel", ImVec2(80.0f, 18.0f)))
				{
					cancelMlAnalysis();
					statusMessage = "Tempo detection canceled.";
					statusSeverity = 1;
				}
			}

			TimingShiftInfo shift = computeTimingShift(context.score, origOffsetS, origDraft, active);
			ImGui::Separator();
			if (shift.affectedCount > 0)
			{
				ImGui::TextColored(ImVec4(1.0f, 0.78f, 0.35f, 1.0f),
					"Warning: %d %s shifted in audio time (%.1f ms to %.1f ms).",
					shift.affectedCount,
					shift.notesOnly ? "note(s)" : "object(s)",
					shift.minShiftMs,
					shift.maxShiftMs);
			}
			else if (!statusMessage.empty())
			{
				ImVec4 col = (statusSeverity == 2) ? ImVec4(1.0f, 0.45f, 0.45f, 1.0f)
					: (statusSeverity == 1) ? ImVec4(1.0f, 0.78f, 0.35f, 1.0f)
					: ImVec4(0.76f, 0.84f, 0.94f, 1.0f);
				ImGui::TextColored(col, "%s", statusMessage.c_str());
			}

			ImGui::Spacing();
			ImGui::BeginDisabled(mlBusyFooter);
			if (ImGui::Button("Apply", ImVec2(120.0f, 0.0f)))
			{
				applyToScore(context, timeline);
				ImGui::CloseCurrentPopup();
			}
			ImGui::EndDisabled();
			ImGui::SameLine();
			if (ImGui::Button("Cancel", ImVec2(100.0f, 0.0f)))
			{
				closeAndRestore(context);
				ImGui::CloseCurrentPopup();
			}

			ImGui::EndPopup();
		}
		else
		{
			// Popup dismissed externally
			closeAndRestore(context);
		}
	}
}
