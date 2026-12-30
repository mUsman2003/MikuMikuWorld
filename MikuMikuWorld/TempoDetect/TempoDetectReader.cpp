// Copyright (C) 2026 Kyle Chang (ported from next-sekai-editor-experiments)
// Licensed under the GNU AGPL-3.0-or-later; see Licenses/NextSekaiTempoDetect-AGPL-3.0-or-later.txt.
#include "TempoDetectReader.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <numeric>
#include <set>
#include <string>
#include <unordered_map>

namespace MikuMikuWorld::TempoDetect
{
	namespace
	{
		constexpr double LOGIT_CLIP = 50.0;
		constexpr double LO_CLIP = 0.99;
		constexpr double HUBER = 1.5;
		constexpr double MIN_SIGMA = 0.002;
		constexpr double SEED_S = 10.0;
		constexpr int SEED_CANDIDATES = 3;
		constexpr double GROW_S = 5.0;
		constexpr double SEED_COMB_S = 0.015;
		constexpr double SCALE = 0.01;
		constexpr double CLIP = 9.0;
		constexpr double SNAP_STEPS[5] = { 1.0, 0.5, 0.25, 0.1, 0.01 };
		constexpr double SNAP_BEATS = 0.25;
		constexpr double SNAP_S = 0.02;
		constexpr double JOIN_LIMIT = 0.05;

		constexpr double SPAN_TRIM_S = 2.0;
		constexpr int MIN_MODE_SECONDS = 10;
		constexpr int EV_RADIUS = 2;
		constexpr double CONT_LO = 0.71;
		constexpr double CONT_HI = 1.41;
		constexpr double EXACT_TWO = 0.02;
		constexpr double BAR_DURATION_TOL = 0.1;
		constexpr int BAR_MIN_FOR_DUR = 3;
		constexpr double FACTORS[3] = { 0.5, 1.0, 2.0 };
		constexpr double ALL_FACTORS[5] = { 0.25, 0.5, 1.0, 2.0, 4.0 };
		constexpr double BAR_FOUR_SHARE = 2.0 / 3.0;
		constexpr int BAR_EV_RADIUS = 2;

		constexpr int MIN_FIT_BEATS = 8;
		constexpr double MIN_COVERAGE = 0.6;
		constexpr double MIN_PERIOD_DIFF = 0.005;
		constexpr double OCTAVE_TOL = 0.02;
		constexpr double METRIC_RATIOS[6] = { 1.5, 2.0 / 3.0, 4.0 / 3.0, 0.75, 3.0, 1.0 / 3.0 };
		constexpr double REACQ_TEMPO = 0.005;
		constexpr double REACQ_BEATS = 0.15;
		constexpr double HOLD_MIN_BEATS = 1.5;
		constexpr int SEG_STEP = 4;
		constexpr double PROPOSE_RATE = 3.0;
		constexpr double PROPOSE_MIN = 30.0;
		constexpr int LOCAL_WINDOW = 16;
		constexpr double LOCAL_OFF = 0.015;
		constexpr int REFINE_WINDOW = 16;
		constexpr int REFINE_REACH = 12;
		constexpr double REFINE_TIE = 1e-6;
		constexpr int TEMPO_WINDOW = 8;
		constexpr double RESTART_TEMPO = 0.005;
		constexpr double RAMP_MIN_S = 2.0;
		constexpr int RAMP_CLASSES = 3;

		constexpr double CFG_BAR_TRACK_PRICE = 10.0;
		constexpr int CFG_BAR_TRACK_STEADY_MIN_BARS = 8;
		constexpr int CFG_BAR_TRACK_CHANGING_MIN_BARS = 4;
		constexpr double CFG_BAR_TRACK_CONTRAST_GAP = 5.5;
		constexpr double CFG_METER_GAP_MARGIN = 1.5;
		constexpr double CFG_VITERBI_PENALTY = 18.0;
		constexpr double CFG_RESIDUAL_LIMIT_S = 0.025;
		constexpr double CFG_JS_CONFIRM = 0.2;
		constexpr double CFG_TH_CONFIRM_MIN = 36.0;
		constexpr double CFG_TH_CONFIRM_RATE = 3.0;
		constexpr double CFG_PHASE_BREAK_MIN_OFFSET = 0.1;
		constexpr double CFG_REFINE_BONUS = 2.0;

		inline double sigmoidScalar(double x)
		{
			if (x >= 0.0) return 1.0 / (1.0 + std::exp(-x));
			const double ez = std::exp(x);
			return ez / (1.0 + ez);
		}

		inline double roundDecimals(double x, int decimals)
		{
			const double scale = std::pow(10.0, decimals);
			return std::floor(x * scale + 0.5) / scale;
		}

		inline double clampLogit(double v)
		{
			if (!std::isfinite(v)) return -LOGIT_CLIP;
			return std::clamp(v, -LOGIT_CLIP, LOGIT_CLIP);
		}

		inline int foldedClass(double period)
		{
			const double raw = std::log2(60.0 / period);
			double frac = std::fmod(raw, 1.0);
			if (frac < 0.0) frac += 1.0;
			return modInt(static_cast<int>(std::floor(frac * TD_TEMPO_CLASSES)), TD_TEMPO_CLASSES);
		}

		inline int circDist(int c1, int c2, int k = TD_TEMPO_CLASSES)
		{
			const int d = std::abs(c1 - c2) % k;
			return std::min(d, k - d);
		}

		std::vector<double> diffVec(const double* a, int n)
		{
			if (n < 2) return {};
			std::vector<double> out(static_cast<size_t>(n - 1));
			for (int i = 0; i < n - 1; ++i) out[static_cast<size_t>(i)] = a[i + 1] - a[i];
			return out;
		}

		std::vector<double> maxNear(const std::vector<double>& z, const std::vector<double>& times, double latencyS, int radius = 2)
		{
			const int n = static_cast<int>(z.size());
			const int m = static_cast<int>(times.size());
			std::vector<double> out(static_cast<size_t>(m));
			if (m == 0) return out;
			double floorVal = -10.0;
			if (n > 0)
			{
				floorVal = z[0];
				for (int i = 1; i < n; ++i) floorVal = std::min(floorVal, z[i]);
			}
			for (int i = 0; i < m; ++i)
			{
				const int f = static_cast<int>(roundHalfUp((times[i] + latencyS) * TD_FPS));
				double best = -std::numeric_limits<double>::infinity();
				for (int d = -radius; d <= radius; ++d)
				{
					const int g = f + d;
					if (g >= 0 && g < n) best = std::max(best, z[g]);
				}
				out[i] = std::isfinite(best) ? best : floorVal;
			}
			return out;
		}

		std::string formatHalfBeats(int hb)
		{
			if (modInt(hb, 2) == 0) return std::to_string(hb / 2);
			return std::to_string(hb) + "/2";
		}

		std::vector<int> findMaxima(const std::vector<double>& z, int radius = TD_PEAK_RADIUS)
		{
			const int n = static_cast<int>(z.size());
			std::vector<int> found;
			if (n < 3) return found;
			for (int i = 1; i <= n - 2; ++i)
			{
				const double zi = z[i];
				double lmax = -std::numeric_limits<double>::infinity();
				for (int l = std::max(0, i - radius); l < i; ++l) lmax = std::max(lmax, z[l]);
				if (!(lmax < zi - TD_TIE_EPS)) continue;
				double rmax = -std::numeric_limits<double>::infinity();
				for (int r = i + 1; r <= std::min(n - 1, i + radius); ++r) rmax = std::max(rmax, z[r]);
				if (rmax <= zi + TD_TIE_EPS) found.push_back(i);
			}
			return found;
		}

		std::vector<double> subframeCentroid(const std::vector<double>& z, const std::vector<int>& idx)
		{
			const int n = static_cast<int>(z.size());
			std::vector<double> p(static_cast<size_t>(n));
			for (int i = 0; i < n; ++i) p[i] = sigmoidScalar(z[i]);
			std::vector<double> out(idx.size());
			for (size_t j = 0; j < idx.size(); ++j)
			{
				const int k = idx[j];
				const int lo = std::max(0, k - 2);
				const int hi = std::min(n - 1, k + 2);
				double num = 0.0, den = 0.0;
				for (int f = lo; f <= hi; ++f) { num += f * p[f]; den += p[f]; }
				out[j] = (den > 1e-15) ? (num / den) : static_cast<double>(k);
			}
			return out;
		}

		std::vector<double> subframeParabola(const std::vector<double>& z, const std::vector<int>& idx)
		{
			std::vector<double> out(idx.size());
			for (size_t j = 0; j < idx.size(); ++j)
			{
				const int k = idx[j];
				const double y0 = z[k - 1], y1 = z[k], y2 = z[k + 1];
				const double den = y0 - 2.0 * y1 + y2;
				double shift = 0.0;
				if (den < -1e-12) shift = std::clamp((0.5 * (y0 - y2)) / den, -0.5, 0.5);
				out[j] = k + shift;
			}
			return out;
		}

		Peaks findPeaks(const std::vector<double>& z, const Platt& cal, double threshold, double latencyS, bool centroid, bool rawLogit = false)
		{
			const auto idx = findMaxima(z, TD_PEAK_RADIUS);
			std::vector<int> selIdx;
			Peaks out;
			for (int k : idx)
			{
				const double zk = z[k];
				const double pk = cal.probScalar(zk);
				if (rawLogit ? (zk > threshold) : (pk > threshold))
				{
					selIdx.push_back(k);
					out.probs.push_back(pk);
				}
			}
			if (selIdx.empty()) return out;
			const auto pos = centroid ? subframeCentroid(z, selIdx) : subframeParabola(z, selIdx);
			out.times.resize(pos.size());
			for (size_t i = 0; i < pos.size(); ++i) out.times[i] = pos[i] / TD_FPS - latencyS;
			return out;
		}

		double js2Divergence(const std::vector<double>& p, const std::vector<double>& q)
		{
			double sa = 0.0, sb = 0.0;
			for (size_t i = 0; i < p.size(); ++i) { sa += p[i]; sb += q[i]; }
			if (sa <= 1e-15 || sb <= 1e-15) return 0.0;
			double total = 0.0;
			for (size_t i = 0; i < p.size(); ++i)
			{
				const double pi = p[i] / sa, qi = q[i] / sb;
				const double mi = 0.5 * (pi + qi);
				if (pi > 1e-15 && mi > 1e-15) total += 0.5 * pi * std::log2(pi / mi);
				if (qi > 1e-15 && mi > 1e-15) total += 0.5 * qi * std::log2(qi / mi);
			}
			return std::clamp(total, 0.0, 1.0);
		}

		void robustLine(const int* ks, const double* ts, int n, bool hasStart, double& origin, double& period, double& sigma, const double* prior)
		{
			const int nIters = hasStart ? 4 : 5;
			std::vector<double> res(static_cast<size_t>(n)), w(static_cast<size_t>(n));
			for (int it = 0; it < nIters; ++it)
			{
				if (hasStart || it > 0)
				{
					for (int i = 0; i < n; ++i) res[i] = std::abs(ts[i] - origin - period * ks[i]);
					sigma = std::max(MIN_SIGMA, 1.4826 * sortedMedian(res));
					const double c = HUBER * sigma;
					for (int i = 0; i < n; ++i)
					{
						const double ri = res[i];
						const double pr = prior ? prior[i] : 1.0;
						w[i] = ((ri <= c) ? 1.0 : (c / std::max(ri, 1e-12))) * pr;
					}
				}
				else
				{
					for (int i = 0; i < n; ++i) w[i] = prior ? prior[i] : 1.0;
				}
				double s0 = 0.0, s1 = 0.0, s2 = 0.0, t1 = 0.0, t2 = 0.0;
				for (int i = 0; i < n; ++i)
				{
					const double wi = w[i], ki = static_cast<double>(ks[i]), ti = ts[i];
					s0 += wi; s1 += wi * ki; s2 += wi * ki * ki; t1 += wi * ti; t2 += wi * ki * ti;
				}
				const double det = s0 * s2 - s1 * s1;
				if (det <= 1e-12) break;
				period = (s0 * t2 - s1 * t1) / det;
				origin = (t1 - period * s1) / s0;
			}
			if (n > 0)
			{
				for (int i = 0; i < n; ++i) res[i] = std::abs(ts[i] - origin - period * ks[i]);
				sigma = std::max(MIN_SIGMA, 1.4826 * sortedMedian(res));
			}
			else sigma = MIN_SIGMA;
		}

		int selectPeaks(const double* pt, int n, double origin, double period, std::vector<int>& indices)
		{
			if (!(period > 0.0)) return 0;
			int count = 0;
			bool hasLast = false;
			double lastBeat = 0.0, bestDist = 0.0;
			for (int i = 0; i < n; ++i)
			{
				const double x = (pt[i] - origin) / period;
				const double beat = roundHalfUp(x);
				const double dist = std::abs(x - beat);
				if (!(dist <= KEEP_TOL)) continue;
				const double rounded = roundHalfUp(dist / TD_TIE_EPS);
				if (!hasLast || beat != lastBeat)
				{
					hasLast = true;
					lastBeat = beat;
					++count;
				}
				else if (rounded >= bestDist) continue;
				indices[count - 1] = i;
				bestDist = rounded;
			}
			return count;
		}

		Line finishLine(const double* pt, const double* pw, int n, double origin, double period, double sigma, double lo, double hi)
		{
			const auto kp = keptPeaks(pt, pw, n, origin, period);
			double cost = 0.0;
			if (n > 0)
			{
				double keptCost = 0.0, wsSum = 0.0, pwSum = 0.0;
				for (size_t i = 0; i < kp.ks.size(); ++i)
				{
					const double r = (kp.ts[i] - origin - period * kp.ks[i]) / SCALE;
					const double r2 = r * r;
					keptCost += kp.ws[i] * std::min(r2, CLIP);
					wsSum += kp.ws[i];
				}
				for (int i = 0; i < n; ++i) pwSum += pw[i];
				cost = keptCost + CLIP * (pwSum - wsSum);
			}
			const int first = static_cast<int>(std::ceil((lo - origin) / period - 1e-9));
			const int last = static_cast<int>(std::floor((hi - origin) / period + 1e-9));
			const int total = last - first + 1;
			int inSpan = 0;
			for (int k : kp.ks) if (k >= first && k <= last) ++inSpan;
			const double cov = (total > 0) ? (static_cast<double>(inSpan) / total) : 0.0;
			return Line{ origin, period, sigma, n, static_cast<int>(kp.ks.size()), cov, cost, lo, hi };
		}

		double seedOrigin(const double* pt, const double* pw, int n, double period)
		{
			std::vector<int> idx(static_cast<size_t>(n));
			double bestO = pt[0], bestW = -1.0;
			for (int i = 0; i < std::min(16, n); ++i)
			{
				const int count = selectPeaks(pt, n, pt[i], period, idx);
				double w = 0.0;
				for (int j = 0; j < count; ++j) w += pw[idx[j]];
				if (w > bestW + TD_TIE_EPS) { bestW = w; bestO = pt[i]; }
			}
			return bestO;
		}

		bool seedMedian(const double* pt, const double* pw, int n, double& outO, double& outP)
		{
			if (n < 2) return false;
			const double p = sortedMedian(diffVec(pt, n));
			if (!(p > 0.0)) return false;
			outP = p;
			outO = seedOrigin(pt, pw, n, p);
			return true;
		}

		bool seedScan(const double* pt, const double* pw, int n, double& outO, double& outP)
		{
			if (n < 2) return false;
			const double m = sortedMedian(diffVec(pt, n));
			if (!(m > 0.0)) return false;
			const double maxLag = 4.5 * 1.4 * m;
			std::vector<double> lags, wws;
			for (int i = 0; i < n; ++i)
			{
				for (int j = i + 1; j < n; ++j)
				{
					const double lg = pt[j] - pt[i];
					if (lg > maxLag) break;
					lags.push_back(lg);
					wws.push_back(pw[i] * pw[j]);
				}
			}
			if (lags.empty()) return seedMedian(pt, pw, n, outO, outP);
			const double logLo = std::log(0.7), logHi = std::log(1.4), logStep = std::log(1.005);
			const int nPeriods = static_cast<int>(std::ceil((logHi - logLo) / logStep));
			const double invSig = 1.0 / SEED_COMB_S;
			double bestV = -1.0, bestP = m;
			for (int pi = 0; pi < nPeriods; ++pi)
			{
				const double period = m * std::exp(logLo + pi * logStep);
				double v = 0.0;
				for (size_t idx = 0; idx < lags.size(); ++idx)
				{
					const double lg = lags[idx];
					const double mult = std::clamp(roundHalfUp(lg / period), 1.0, 4.0);
					const double z = (lg - mult * period) * invSig;
					v += wws[idx] * std::exp(-0.5 * z * z);
				}
				if (v > bestV + TD_TIE_EPS) { bestV = v; bestP = period; }
			}
			outP = bestP;
			outO = seedOrigin(pt, pw, n, bestP);
			return true;
		}

		std::vector<double> seedWindows(const double* pt, int n, int maxOut = SEED_CANDIDATES)
		{
			if (n < MIN_PEAKS) return {};
			struct Row { double share, start, m; };
			std::vector<Row> rows;
			for (int i = 0; i < n; ++i)
			{
				const int e = searchSorted(pt, n, pt[i] + SEED_S);
				if (e - i < MIN_PEAKS) continue;
				auto d = diffVec(pt + i, e - i);
				const double m = sortedMedian(d);
				if (!(m > 0.0)) continue;
				int ok = 0;
				for (double v : d) if (std::abs(v / m - 1.0) <= 0.05) ++ok;
				rows.push_back({ static_cast<double>(ok) / d.size(), pt[i], m });
			}
			if (rows.empty()) return {};
			std::vector<Row> good;
			for (const auto& r : rows) if (r.share >= 0.8) good.push_back(r);
			if (good.empty()) good = rows;
			const double logStep = std::log(1.01);
			std::vector<int> bins(good.size());
			std::map<int, int> counts;
			for (size_t i = 0; i < good.size(); ++i)
			{
				bins[i] = static_cast<int>(roundHalfUp(std::log(good[i].m) / logStep));
				++counts[bins[i]];
			}
			int bestBin = bins[0], bestCnt = -1;
			for (const auto& [b, cnt] : counts)
				if (cnt > bestCnt || (cnt == bestCnt && b < bestBin)) { bestCnt = cnt; bestBin = b; }
			std::vector<Row> pool;
			for (size_t i = 0; i < good.size(); ++i)
				if (std::abs(bins[i] - bestBin) <= 1) pool.push_back(good[i]);
			std::stable_sort(pool.begin(), pool.end(), [](const Row& a, const Row& b) {
				if (b.share != a.share) return b.share > a.share;
				return a.start < b.start;
			});
			std::vector<double> out;
			for (const auto& r : pool)
			{
				bool farEnough = true;
				for (double prev : out) if (std::abs(r.start - prev) < SEED_S) { farEnough = false; break; }
				if (farEnough) out.push_back(r.start);
				if (static_cast<int>(out.size()) == maxOut) break;
			}
			return out;
		}

		bool fitHeld(const double* pt, const double* pw, int n, double anchor, double period0, double lo, double hi, Line& out)
		{
			if (n < 2 || !(period0 > 0.0)) return false;
			double period = period0, sigma = MIN_SIGMA;
			for (int outer = 0; outer < 3; ++outer)
			{
				auto kp = keptPeaks(pt, pw, n, anchor, period);
				const int m = static_cast<int>(kp.ks.size());
				if (m < 2) return false;
				std::vector<double> y(m), res(m);
				for (int i = 0; i < m; ++i) y[i] = kp.ts[i] - anchor;
				for (int inner = 0; inner < 4; ++inner)
				{
					for (int i = 0; i < m; ++i) res[i] = std::abs(y[i] - period * kp.ks[i]);
					sigma = std::max(MIN_SIGMA, 1.4826 * sortedMedian(res));
					const double c = HUBER * sigma;
					double num = 0.0, den = 0.0;
					for (int i = 0; i < m; ++i)
					{
						const double ri = res[i];
						const double wi = ((ri <= c) ? 1.0 : (c / std::max(ri, 1e-12))) * kp.ws[i];
						num += wi * kp.ks[i] * y[i];
						den += wi * kp.ks[i] * kp.ks[i];
					}
					if (den <= 1e-12) break;
					period = num / den;
				}
			}
			if (!(period > 0.0)) return false;
			out = finishLine(pt, pw, n, anchor, period, sigma, lo, hi);
			return true;
		}

		double gridDev(double start, double q, const Line& line, const std::vector<int>& ks)
		{
			if (ks.empty()) return 0.0;
			const int k0 = ks.front(), kLast = ks.back();
			const double tFirst = line.origin + k0 * line.period;
			const double tLast = line.origin + kLast * line.period;
			const double j = roundHalfUp((tFirst - start) / q);
			const double eFirst = start + j * q;
			const double eLast = eFirst + (kLast - k0) * q;
			return std::max(std::abs(eFirst - tFirst), std::abs(eLast - tLast));
		}

		bool snapHeld(const Line& line, const std::vector<int>& ks, double start, double tol, double& outBpm)
		{
			const double free = lineBpm(line);
			for (double step : SNAP_STEPS)
			{
				const double b = roundHalfUp(roundHalfUp(free / step) * step * 100.0) / 100.0;
				if (b > 0.0 && gridDev(start, 60.0 / b, line, ks) <= tol + TD_TIE_EPS)
				{
					outBpm = b;
					return true;
				}
			}
			return false;
		}

		bool tempoHead125Hz(const InferenceLogits& logits, double latencyS, std::vector<double>& qOut, int& mOut, std::vector<double>& tCentersOut)
		{
			mOut = 0;
			if (logits.frames < TD_HEAD_STRIDE || logits.tempo.empty()) return false;
			const int expectedFloor = logits.frames / TD_HEAD_STRIDE;
			const int rows = static_cast<int>(logits.tempo.size()) / TD_TEMPO_CLASSES;
			if (rows < expectedFloor) return false;
			mOut = expectedFloor;
			qOut.assign(static_cast<size_t>(mOut) * TD_TEMPO_CLASSES, 0.0);
			tCentersOut.resize(static_cast<size_t>(mOut));

			for (int m = 0; m < mOut; ++m)
			{
				const float* src = logits.tempo.data() + static_cast<size_t>(m) * TD_TEMPO_CLASSES;
				bool allFinite = true;
				for (int c = 0; c < TD_TEMPO_CLASSES; ++c)
					if (!std::isfinite(src[c])) { allFinite = false; break; }
				if (allFinite)
				{
					double xmax = clampLogit(src[0]);
					for (int c = 1; c < TD_TEMPO_CLASSES; ++c) xmax = std::max(xmax, clampLogit(src[c]));
					double sumExp = 0.0;
					double* dst = qOut.data() + static_cast<size_t>(m) * TD_TEMPO_CLASSES;
					for (int c = 0; c < TD_TEMPO_CLASSES; ++c)
					{
						dst[c] = std::exp(clampLogit(src[c]) - xmax);
						sumExp += dst[c];
					}
					const double inv = 1.0 / sumExp;
					for (int c = 0; c < TD_TEMPO_CLASSES; ++c) dst[c] *= inv;
				}
				tCentersOut[m] = (TD_HEAD_STRIDE * m + 1.5) / TD_FPS - latencyS;
			}
			return mOut >= 2;
		}

		double offModeScore(const std::vector<double>& q, int mCount, const std::vector<double>& beatLogits, double logitCut)
		{
			const auto idx = findMaxima(beatLogits, TD_PEAK_RADIUS);
			int first = -1, last = -1, cnt = 0;
			for (int k : idx)
			{
				if (beatLogits[k] > logitCut) { if (first < 0) first = k; last = k; ++cnt; }
			}
			if (cnt < 2 || mCount == 0) return 0.0;
			const double sp0 = first / TD_FPS + SPAN_TRIM_S;
			const double sp1 = last / TD_FPS - SPAN_TRIM_S;
			const int nSec = (mCount * TD_HEAD_STRIDE) / static_cast<int>(TD_FPS) + 2;
			std::vector<double> sums(static_cast<size_t>(nSec) * TD_TEMPO_CLASSES, 0.0);
			for (int m = 0; m < mCount; ++m)
			{
				const int s = std::clamp(static_cast<int>((m * TD_HEAD_STRIDE + 1.5) / TD_FPS), 0, nSec - 1);
				for (int c = 0; c < TD_TEMPO_CLASSES; ++c) sums[s * TD_TEMPO_CLASSES + c] += q[m * TD_TEMPO_CLASSES + c];
			}
			std::vector<int> kept;
			for (int s = 0; s < nSec; ++s) if (s >= sp0 && s + 1.0 <= sp1) kept.push_back(s);
			if (static_cast<int>(kept.size()) < MIN_MODE_SECONDS) return 0.0;
			std::vector<int> top(kept.size()), counts(TD_TEMPO_CLASSES, 0);
			for (size_t i = 0; i < kept.size(); ++i)
			{
				const int base = kept[i] * TD_TEMPO_CLASSES;
				int bestC = 0; double bestV = sums[base];
				for (int c = 1; c < TD_TEMPO_CLASSES; ++c)
					if (sums[base + c] > bestV + TD_TIE_EPS) { bestV = sums[base + c]; bestC = c; }
				top[i] = bestC;
				++counts[bestC];
			}
			int modeC = 0;
			for (int c = 1; c < TD_TEMPO_CLASSES; ++c) if (counts[c] > counts[modeC]) modeC = c;
			int off = 0;
			for (int tc : top) if (circDist(tc, modeC) > 1) ++off;
			return static_cast<double>(off) / kept.size();
		}

		std::vector<double> viterbiTempoJumps(const std::vector<double>& q, int mCount, const std::vector<double>& tCenters, double switchPen = 18.0, double adjPen = 1.5, double dedupS = 1.5)
		{
			if (mCount < 2) return {};
			std::vector<double> logq(q.size());
			for (size_t i = 0; i < q.size(); ++i) logq[i] = std::log(std::max(q[i], 1e-6));
			double trans[TD_TEMPO_CLASSES][TD_TEMPO_CLASSES];
			for (int i = 0; i < TD_TEMPO_CLASSES; ++i)
				for (int j = 0; j < TD_TEMPO_CLASSES; ++j)
				{
					const int d = circDist(i, j);
					trans[i][j] = (d == 0) ? 0.0 : ((d == 1) ? -adjPen : -switchPen);
				}
			std::vector<double> dp(static_cast<size_t>(mCount) * TD_TEMPO_CLASSES, 0.0);
			std::vector<int> back(static_cast<size_t>(mCount) * TD_TEMPO_CLASSES, 0);
			for (int c = 0; c < TD_TEMPO_CLASSES; ++c) dp[c] = logq[c];
			double col[TD_TEMPO_CLASSES];
			for (int t = 1; t < mCount; ++t)
			{
				const int prevB = (t - 1) * TD_TEMPO_CLASSES, curB = t * TD_TEMPO_CLASSES;
				for (int cur = 0; cur < TD_TEMPO_CLASSES; ++cur)
				{
					double maxS = -std::numeric_limits<double>::infinity();
					for (int prev = 0; prev < TD_TEMPO_CLASSES; ++prev)
					{
						col[prev] = dp[prevB + prev] + trans[prev][cur];
						maxS = std::max(maxS, col[prev]);
					}
					const double th = maxS - TD_TIE_EPS;
					int bestP = 0;
					for (int prev = 0; prev < TD_TEMPO_CLASSES; ++prev) if (col[prev] >= th) { bestP = prev; break; }
					dp[curB + cur] = col[bestP] + logq[curB + cur];
					back[curB + cur] = bestP;
				}
			}
			std::vector<int> path(mCount);
			const int lastB = (mCount - 1) * TD_TEMPO_CLASSES;
			int bestLast = 0;
			for (int c = 1; c < TD_TEMPO_CLASSES; ++c)
				if (dp[lastB + c] > dp[lastB + bestLast] + TD_TIE_EPS) bestLast = c;
			path[mCount - 1] = bestLast;
			for (int t = mCount - 2; t >= 0; --t) path[t] = back[(t + 1) * TD_TEMPO_CLASSES + path[t + 1]];
			std::vector<double> jumps;
			for (int t = 1; t < mCount; ++t)
			{
				if (circDist(path[t], path[t - 1]) >= 2)
				{
					const double tj = tCenters[t];
					if (jumps.empty() || tj - jumps.back() >= dedupS) jumps.push_back(tj);
				}
			}
			return jumps;
		}

		struct TempoBoundaryFeatures
		{
			bool hasTempoLocal{ false };
			double js{ 0.0 };
			bool thAgrees{ false };
		};

		double massNear(const std::vector<double>& p, int c)
		{
			return p[modInt(c - 1, TD_TEMPO_CLASSES)] + p[modInt(c, TD_TEMPO_CLASSES)] + p[modInt(c + 1, TD_TEMPO_CLASSES)];
		}

		TempoBoundaryFeatures segmentTempoFeatures(const std::vector<double>& q, int mCount, const std::vector<double>& tCenters, const Line& aLine, const Line& bLine, double tCut)
		{
			TempoBoundaryFeatures out;
			if (mCount < 4) return out;
			const double preLo = std::max(aLine.lo, tCut - 4.0), preHi = tCut - 0.25;
			const double postLo = tCut + 0.25, postHi = std::min(bLine.hi, tCut + 4.0);
			if (preHi <= preLo || postHi <= postLo) return out;
			std::vector<double> pa(TD_TEMPO_CLASSES, 0.0), pb(TD_TEMPO_CLASSES, 0.0);
			int preCnt = 0, postCnt = 0;
			for (int m = 0; m < mCount; ++m)
			{
				const double tc = tCenters[m];
				if (tc >= preLo - 1e-9 && tc <= preHi + 1e-9)
				{
					++preCnt;
					for (int c = 0; c < TD_TEMPO_CLASSES; ++c) pa[c] += q[m * TD_TEMPO_CLASSES + c];
				}
				if (tc >= postLo - 1e-9 && tc <= postHi + 1e-9)
				{
					++postCnt;
					for (int c = 0; c < TD_TEMPO_CLASSES; ++c) pb[c] += q[m * TD_TEMPO_CLASSES + c];
				}
			}
			if (preCnt < 2 || postCnt < 2) return out;
			double sa = 0.0, sb = 0.0;
			for (int c = 0; c < TD_TEMPO_CLASSES; ++c) { pa[c] /= preCnt; pb[c] /= postCnt; sa += pa[c]; sb += pb[c]; }
			sa = std::max(sa, 1e-12); sb = std::max(sb, 1e-12);
			for (int c = 0; c < TD_TEMPO_CLASSES; ++c) { pa[c] /= sa; pb[c] /= sb; }
			out.hasTempoLocal = true;
			out.js = js2Divergence(pa, pb);
			const int ca = foldedClass(aLine.period), cb = foldedClass(bLine.period);
			const double maA = massNear(pa, ca), maB = massNear(pa, cb), mbB = massNear(pb, cb), mbA = massNear(pb, ca);
			out.thAgrees = circDist(ca, cb) >= 1 && maA >= 0.45 && mbB >= 0.45 && maA >= maB + 0.15 && mbB >= mbA + 0.15;
			return out;
		}

		bool tempoHeadModalBpm(const std::vector<double>& q, int mCount, double& outBpm, int& outClass)
		{
			outBpm = 120.0; outClass = -1;
			if (mCount == 0) return false;
			std::vector<double> meanQ(TD_TEMPO_CLASSES, 0.0);
			for (int m = 0; m < mCount; ++m)
				for (int c = 0; c < TD_TEMPO_CLASSES; ++c) meanQ[c] += q[m * TD_TEMPO_CLASSES + c];
			double sumQ = 0.0;
			for (int c = 0; c < TD_TEMPO_CLASSES; ++c) { meanQ[c] /= mCount; sumQ += meanQ[c]; }
			const double den = std::max(sumQ, 1e-12);
			double ent = 0.0; int bestC = 0;
			for (int c = 0; c < TD_TEMPO_CLASSES; ++c)
			{
				meanQ[c] /= den;
				if (meanQ[c] > 1e-15) ent -= meanQ[c] * std::log2(meanQ[c]);
				if (c > 0 && meanQ[c] > meanQ[bestC] + TD_TIE_EPS) bestC = c;
			}
			outClass = bestC;
			if (ent >= 3.5) return false;
			double bpm = std::pow(2.0, (bestC + 0.5) / TD_TEMPO_CLASSES);
			while (bpm < 80.0) bpm *= 2.0;
			while (bpm > 160.0) bpm *= 0.5;
			outBpm = bpm;
			return true;
		}

		double sectionTempoAgreement(const std::vector<double>& q, int mCount, const std::vector<double>& tCenters, double startS, double endS, double bpm)
		{
			if (mCount == 0) return 0.0;
			std::vector<double> meanQ(TD_TEMPO_CLASSES, 0.0);
			int cnt = 0;
			for (int m = 0; m < mCount; ++m)
			{
				if (tCenters[m] >= startS && tCenters[m] <= endS)
				{
					++cnt;
					for (int c = 0; c < TD_TEMPO_CLASSES; ++c) meanQ[c] += q[m * TD_TEMPO_CLASSES + c];
				}
			}
			if (cnt == 0) return 0.0;
			int bestC = 0;
			for (int c = 1; c < TD_TEMPO_CLASSES; ++c)
				if (meanQ[c] > meanQ[bestC] + TD_TIE_EPS) bestC = c;
			return static_cast<double>(circDist(bestC, foldedClass(60.0 / bpm)));
		}

		Line autocorrFallbackLine(const std::vector<double>& beatLogits, double latencyS, int modalClass)
		{
			const int n = static_cast<int>(beatLogits.size());
			const double dur = n / TD_FPS;
			std::vector<double> p(n);
			double meanP = 0.0;
			for (int i = 0; i < n; ++i) { p[i] = sigmoidScalar(beatLogits[i]); meanP += p[i]; }
			if (n > 0) meanP /= n;
			std::vector<double> pc(n);
			for (int i = 0; i < n; ++i) pc[i] = p[i] - meanP;
			int bestLag = 25; double bestScore = -1e18;
			for (int lag = 15; lag <= 50 && lag < n; ++lag)
			{
				double dot = 0.0;
				const int cnt = n - lag;
				for (int i = 0; i < cnt; ++i) dot += pc[i] * pc[i + lag];
				double ac = dot / std::max(cnt, 1);
				if (modalClass >= 0 && circDist(foldedClass(lag / TD_FPS), modalClass) <= 1) ac *= 1.05;
				if (ac > bestScore + TD_TIE_EPS) { bestScore = ac; bestLag = lag; }
			}
			const double period = bestLag / TD_FPS;
			int bestPh = 0; double bestVal = -1e18;
			for (int ph = 0; ph < bestLag; ++ph)
			{
				double sum = 0.0; int cnt = 0;
				for (int i = ph; i < n; i += bestLag) { sum += p[i]; ++cnt; }
				const double val = cnt > 0 ? (sum / cnt) : 0.0;
				if (val > bestVal + TD_TIE_EPS) { bestVal = val; bestPh = ph; }
			}
			const double origin = std::max(0.0, bestPh / TD_FPS - latencyS);
			return Line{ origin, period, 0.025, 0, 0, 0.0, 0.0, origin, std::max(origin, dur) };
		}

		// ---- Bar decoding ----
		struct BarPiece
		{
			int startBeat{ 0 }, endBeat{ 0 }, barBeats{ 4 };
			std::vector<int> relBarBeats;
			bool hasBarAlt{ false };
			int barAltRel{ 0 };
			double barMargin{ 0.0 }, barConfidence{ 0.0 };
			std::vector<ReaderV2BarPhaseCandidate> phaseCandidates;
			std::string changeKindOverride;
		};

		std::pair<int, double> barCountFromIntervals(const std::vector<int>& iv)
		{
			std::map<int, int> counts;
			int valid = 0;
			for (int x : iv) if (x >= 2) { ++counts[x]; ++valid; }
			if (valid < BAR_MIN_FOR_DUR) return { -1, 0.0 };
			int bestC = 4, bestCnt = -1;
			for (const auto& [c, cnt] : counts)
				if (cnt > bestCnt || (cnt == bestCnt && c < bestC)) { bestCnt = cnt; bestC = c; }
			const double agree = static_cast<double>(bestCnt) / valid;
			return { agree >= BAR_AGREE - TD_TIE_EPS ? bestC : -1, agree };
		}

		bool fourFits(const std::vector<int>& idx, const std::vector<double>& w)
		{
			if (static_cast<int>(idx.size()) < BAR_MIN_BARS + 1) return false;
			for (size_t i = 0; i + 1 < idx.size(); ++i) if (idx[i + 1] - idx[i] <= 0) return false;
			double v4[4]{}, v3[3]{};
			for (size_t i = 0; i < idx.size(); ++i) { v4[modInt(idx[i], 4)] += w[i]; v3[modInt(idx[i], 3)] += w[i]; }
			double max4 = v4[0], sum4 = 0.0;
			for (int i = 0; i < 4; ++i) { max4 = std::max(max4, v4[i]); sum4 += v4[i]; }
			double max3 = v3[0], sum3 = 0.0;
			for (int i = 0; i < 3; ++i) { max3 = std::max(max3, v3[i]); sum3 += v3[i]; }
			const double s4 = max4 / std::max(sum4, 1e-12), s3 = max3 / std::max(sum3, 1e-12);
			return s4 >= BAR_FOUR_SHARE - TD_TIE_EPS && s4 > s3 + TD_TIE_EPS;
		}

		double runnerUpGap(const std::vector<double>& zBar, int c, int a, int b, std::vector<double>& means)
		{
			std::vector<double> sums(c, 0.0); std::vector<int> cnts(c, 0);
			const int lo = std::max(0, a), hi = std::min(b, static_cast<int>(zBar.size()));
			for (int k = lo; k < hi; ++k) { const int r = modInt(k, c); sums[r] += zBar[k]; ++cnts[r]; }
			means.assign(c, -50.0);
			for (int r = 0; r < c; ++r) if (cnts[r] > 0) means[r] = sums[r] / cnts[r];
			if (c <= 1) return 0.0;
			int bestR = 0;
			for (int r = 1; r < c; ++r) if (means[r] > means[bestR] + TD_TIE_EPS) bestR = r;
			int secR = (bestR == 0) ? 1 : 0;
			for (int r = 0; r < c; ++r) if (r != bestR && means[r] > means[secR] + TD_TIE_EPS) secR = r;
			return means[bestR] - means[secR];
		}

		std::vector<BarPiece> decodeSectionBars(const std::vector<double>& barLogits, const Peaks& bk, double startS, double period, double totalBeats, double endS, double latencyS, const Platt& barCal, bool changing)
		{
			const int hiK = std::max(1, static_cast<int>(std::ceil(totalBeats - 1e-9)));
			std::vector<double> zBar, pBar;
			sampleBeatBars(barLogits, startS, period, hiK, latencyS, barCal, zBar, pBar);
			std::vector<int> bi; std::vector<double> bw;
			barCountsFromPeaks(bk.times, bk.probs, startS, period, endS, bi, bw);

			// Meter change splits
			std::vector<int> cutBeats;
			std::map<int, int> cutMeters;
			const int minBars = changing ? 4 : 6;
			if (hiK >= 2 * minBars * 3 && static_cast<int>(bi.size()) >= 2 * BAR_MIN_BARS)
			{
				std::vector<int> iv;
				for (size_t i = 0; i + 1 < bi.size(); ++i) iv.push_back(bi[i + 1] - bi[i]);
				int startK = 0;
				size_t j = BAR_MIN_BARS;
				while (j + BAR_MIN_BARS <= iv.size())
				{
					const int kSplit = bi[j];
					if (kSplit - startK < minBars * 3 || hiK - kSplit < minBars * 3) { ++j; continue; }
					std::vector<int> ivL(iv.begin(), iv.begin() + j), ivR(iv.begin() + j, iv.end());
					auto [lC, lAg] = barCountFromIntervals(ivL);
					auto [rC, rAg] = barCountFromIntervals(ivR);
					if (lC > 0 && rC > 0 && lC != rC && (std::max(lC, rC) % std::min(lC, rC) != 0) &&
						(lC == 3 || lC == 4 || lAg >= 0.85) && (rC == 3 || rC == 4 || rAg >= 0.85) &&
						kSplit - startK >= minBars * lC && hiK - kSplit >= minBars * rC)
					{
						std::vector<double> tmp;
						const double gLL = runnerUpGap(zBar, lC, startK, kSplit, tmp);
						const double gLR = runnerUpGap(zBar, rC, startK, kSplit, tmp);
						const double gRR = runnerUpGap(zBar, rC, kSplit, hiK, tmp);
						const double gRL = runnerUpGap(zBar, lC, kSplit, hiK, tmp);
						if (gLL >= gLR + CFG_METER_GAP_MARGIN && gRR >= gRL + CFG_METER_GAP_MARGIN)
						{
							if (cutBeats.empty()) cutMeters[0] = lC;
							cutBeats.push_back(kSplit);
							cutMeters[kSplit] = rC;
							startK = kSplit;
							j += BAR_MIN_BARS;
							continue;
						}
					}
					++j;
				}
			}

			std::vector<int> pieceStarts{ 0 };
			pieceStarts.insert(pieceStarts.end(), cutBeats.begin(), cutBeats.end());
			std::vector<int> pieceEnds = cutBeats;
			pieceEnds.push_back(hiK);

			std::vector<BarPiece> pieces;
			for (size_t pi = 0; pi < pieceStarts.size(); ++pi)
			{
				const int k0 = pieceStarts[pi], k1 = pieceEnds[pi];
				std::vector<int> pidx; std::vector<double> pw;
				for (size_t i = 0; i < bi.size(); ++i)
					if (bi[i] >= k0 && bi[i] < k1) { pidx.push_back(bi[i]); pw.push_back(bw[i]); }

				int c = 4; bool unc = false;
				auto cmIt = cutMeters.find(k0);
				if (cmIt != cutMeters.end()) { c = cmIt->second; }
				else
				{
					std::vector<int> iv;
					for (size_t i = 0; i + 1 < pidx.size(); ++i) iv.push_back(pidx[i + 1] - pidx[i]);
					auto [decC, ag] = pidx.size() > 1 ? barCountFromIntervals(iv) : std::pair<int, double>{ -1, 0.0 };
					if (decC > 0) c = decC;
					else if (fourFits(pidx, pw)) c = 4;
					else
					{
						unc = true;
						const int lo = std::max(0, k0), hi = std::min(k1, static_cast<int>(pBar.size()));
						double v4[4]{}, v3[3]{};
						for (int k = lo; k < hi; ++k) { v4[modInt(k, 4)] += pBar[k]; v3[modInt(k, 3)] += pBar[k]; }
						double max4 = v4[0], sum4 = 0.0;
						for (int i = 0; i < 4; ++i) { max4 = std::max(max4, v4[i]); sum4 += v4[i]; }
						double max3 = std::max({ v3[0], v3[1], v3[2] });
						const double tot = std::max(sum4, 1e-12);
						std::vector<double> tmp;
						const double g4 = runnerUpGap(zBar, 4, lo, hi, tmp);
						const double g3 = runnerUpGap(zBar, 3, lo, hi, tmp);
						c = (max3 / tot > max4 / tot + 0.08 && g3 > g4 + 1.0) ? 3 : 4;
					}
				}

				const int ph = voteBarPhase(pidx, pw, pBar, c, k0, k1);
				BarPiece bp;
				bp.startBeat = k0; bp.endBeat = k1; bp.barBeats = c;
				for (int k = k0; k < k1; ++k) if (modInt(k - ph, c) == 0) bp.relBarBeats.push_back(k - k0);
				if (pi > 0) bp.changeKindOverride = "meter";

				std::vector<double> meansZ;
				const double logitGap = std::max(0.0, runnerUpGap(zBar, c, k0, k1, meansZ));
				double pSum = 0.0; int pCnt = 0;
				for (int k = std::max(0, k0); k < std::min(k1, static_cast<int>(pBar.size())); ++k)
					if (modInt(k, c) == ph) { pSum += pBar[k]; ++pCnt; }
				const double pScale = std::clamp((pSum / std::max(pCnt, 1)) / 0.5, 0.2, 1.0);
				bp.barConfidence = roundDecimals(sigmoidScalar(0.35 * (logitGap - 3.0)) * pScale * (unc ? 0.5 : 1.0), 4);
				pieces.push_back(std::move(bp));
			}
			return pieces;
		}

		// ---- Segmenting ----
		struct Seg
		{
			int i0{ 0 }, i1{ 0 };
			bool hasLine{ false };
			Line line{};
			int run{ 0 };
			double rejectedGain{ 0.0 };
			double factor{ 1.0 };
			double margin{ 0.0 };
		};

		bool usable(const Seg& s) { return s.hasLine && s.line.kept >= MIN_FIT_BEATS && s.line.coverage >= MIN_COVERAGE; }

		bool octaveOrMetric(double r, double tol = 0.01)
		{
			const double oct[4] = { 0.5, 2.0, 0.25, 4.0 };
			for (double m : oct) if (std::abs(r / m - 1.0) <= OCTAVE_TOL) return true;
			for (double m : METRIC_RATIOS) if (std::abs(r / m - 1.0) <= tol) return true;
			return false;
		}

		bool fitSection(const double* pt, const double* pw, int n, Line& out)
		{
			if (!fitGrown(pt, pw, n, pt[0], pt[n - 1], out)) return false;
			if (coversPulse(out)) return true;
			for (int sz : { MIN_PEAKS, 2 * MIN_PEAKS })
			{
				if (sz >= n) break;
				for (int start : { 0, n - sz })
				{
					Line local, cand;
					if (!fitQuick(pt + start, pw + start, sz, pt[start], pt[start + sz - 1], MIN_PEAKS, local) || !coversPulse(local))
						continue;
					if (fitAt(pt, pw, n, local.origin, local.period, out.lo, out.hi, cand) &&
						cand.kept >= out.kept && cand.coverage >= out.coverage && cand.cost < out.cost - TD_TIE_EPS)
					{
						out = cand;
					}
				}
			}
			return true;
		}

		int bestSplit(const double* pt, const double* pw, int i0, int i1, int step, double& outGain, bool& outHasA, Line& outA, bool& outHasB, Line& outB)
		{
			const int n = i1 - i0;
			Line whole;
			double wholeCost = 0.0;
			if (fitQuick(pt + i0, pw + i0, n, pt[i0], pt[i1 - 1], MIN_PEAKS, whole)) wholeCost = whole.cost;
			else { double sw = 0.0; for (int i = i0; i < i1; ++i) sw += pw[i]; wholeCost = CLIP * sw; }
			int bestK = -1; double bestGain = -1e18;
			outHasA = outHasB = false;
			for (int k = i0 + MIN_FIT_BEATS; k <= i1 - MIN_FIT_BEATS; k += step)
			{
				Line a, b;
				if (!fitQuick(pt + i0, pw + i0, k - i0, pt[i0], pt[k - 1], MIN_PEAKS, a) ||
					!fitQuick(pt + k, pw + k, i1 - k, pt[k], pt[i1 - 1], MIN_PEAKS, b)) continue;
				const double gain = wholeCost - (a.cost + b.cost);
				if (gain > bestGain + TD_TIE_EPS)
				{
					bestK = k; bestGain = gain;
					outHasA = outHasB = true; outA = a; outB = b;
				}
			}
			outGain = bestGain;
			return bestK;
		}

		std::vector<Seg> binarySegment(const double* pt, const double* pw, int i0, int i1, int depth = 0)
		{
			if (i1 - i0 < 2 * MIN_FIT_BEATS || depth > 12) return { Seg{ i0, i1 } };
			double gain = 0.0; bool hasA = false, hasB = false; Line a, b;
			const int k = bestSplit(pt, pw, i0, i1, SEG_STEP, gain, hasA, a, hasB, b);
			if (k >= 0 && hasA && hasB)
			{
				const int nMin = std::max(std::min(a.kept, b.kept), 1);
				if (gain >= PROPOSE_MIN && gain / nMin >= PROPOSE_RATE)
				{
					auto left = binarySegment(pt, pw, i0, k, depth + 1);
					auto right = binarySegment(pt, pw, k, i1, depth + 1);
					left.insert(left.end(), right.begin(), right.end());
					return left;
				}
			}
			Seg s{ i0, i1 };
			if (k >= 0 && hasA && hasB) s.rejectedGain = std::max(gain, 0.0) / std::max(std::min(a.kept, b.kept), 1);
			return { s };
		}

		std::vector<int> localCandidates(const std::vector<double>& pt, int i0, int i1)
		{
			if (i1 - i0 < 2 * LOCAL_WINDOW) return {};
			const double m = sortedMedian(diffVec(pt.data() + i0, i1 - i0));
			if (!(m > 0.0)) return {};
			std::vector<std::pair<int, bool>> flags;
			const double oct[4] = { 0.5, 2.0, 0.25, 4.0 };
			for (int k = i0; k < i1 - LOCAL_WINDOW; k += SEG_STEP)
			{
				const double r = sortedMedian(diffVec(pt.data() + k, LOCAL_WINDOW)) / m;
				bool isOct = false;
				for (double x : oct) if (std::abs(r / x - 1.0) <= 0.03) isOct = true;
				flags.push_back({ k, std::abs(r - 1.0) > LOCAL_OFF && !isOct });
			}
			std::vector<int> out;
			const int half = LOCAL_WINDOW / 2;
			for (size_t j = 0; j < flags.size(); ++j)
			{
				const bool prev = (j > 0) ? flags[j - 1].second : false;
				const int c = (flags[j].second && !prev) ? (flags[j].first + half) : ((prev && !flags[j].second) ? (flags[j - 1].first + half) : -1);
				if (c >= i0 + MIN_FIT_BEATS && c <= i1 - MIN_FIT_BEATS) out.push_back(c);
			}
			return out;
		}

		std::vector<Seg> cutAt(const std::vector<Seg>& segs, const std::vector<int>& cuts)
		{
			std::vector<Seg> out;
			for (const auto& sg : segs)
			{
				std::set<int> innerSet;
				for (int c : cuts) if (c >= sg.i0 + MIN_FIT_BEATS && c <= sg.i1 - MIN_FIT_BEATS) innerSet.insert(c);
				std::vector<int> bounds{ sg.i0 };
				int last = sg.i0;
				for (int c : innerSet)
					if (c - last >= MIN_FIT_BEATS && sg.i1 - c >= MIN_FIT_BEATS) { bounds.push_back(c); last = c; }
				bounds.push_back(sg.i1);
				for (size_t i = 0; i + 1 < bounds.size(); ++i)
				{
					Seg ns; ns.i0 = bounds[i]; ns.i1 = bounds[i + 1]; ns.run = sg.run; ns.rejectedGain = sg.rejectedGain;
					out.push_back(ns);
				}
			}
			return out;
		}

		double localCost(const double* pt, const double* pw, int n, const Line& line)
		{
			double sum = 0.0;
			for (int i = 0; i < n; ++i)
			{
				const double x = (pt[i] - line.origin) / line.period;
				const double r = ((x - std::floor(x + 0.5)) * line.period) / SCALE;
				sum += pw[i] * std::min(r * r, CLIP);
			}
			return sum;
		}

		void refineBoundaries(const Peaks& pk, const Peaks& bk, std::vector<Seg>& segs)
		{
			const int nPk = static_cast<int>(pk.times.size());
			for (size_t j = 0; j + 1 < segs.size(); ++j)
			{
				auto& a = segs[j];
				auto& b = segs[j + 1];
				if (!a.hasLine || !b.hasLine || a.run != b.run) continue;
				const Line A = a.line, B = b.line;
				const int k0 = static_cast<int>(roundHalfUp((pk.times[b.i0] - A.origin) / A.period));
				double bestCost = std::numeric_limits<double>::infinity();
				int bestCut = -1;
				for (int d = -REFINE_REACH; d <= REFINE_REACH; ++d)
				{
					const double tb = A.origin + (k0 + d) * A.period;
					const int cut = searchSorted(pk.times, tb - 0.25 * A.period);
					if (cut - a.i0 < MIN_FIT_BEATS || b.i1 - cut < MIN_FIT_BEATS) continue;
					const int lo = std::max(searchSorted(pk.times, tb - REFINE_WINDOW * A.period), a.i0);
					const int hi = std::min(searchSorted(pk.times, tb + REFINE_WINDOW * B.period), b.i1);
					double cost = localCost(pk.times.data() + lo, pk.probs.data() + lo, cut - lo, A) +
								  localCost(pk.times.data() + cut, pk.probs.data() + cut, hi - cut, B);
					if (CFG_REFINE_BONUS > 0.0 && !bk.times.empty())
					{
						double minDist = std::numeric_limits<double>::infinity();
						for (double bt : bk.times) minDist = std::min(minDist, std::abs(bt - tb));
						if (minDist <= 0.07) cost -= CFG_REFINE_BONUS;
					}
					if (cost < bestCost - REFINE_TIE) { bestCost = cost; bestCut = cut; }
				}
				if (bestCut >= 0 && bestCut != b.i0 && bestCut < nPk)
				{
					a.i1 = bestCut; b.i0 = bestCut;
					a.hasLine = fitSection(pk.times.data() + a.i0, pk.probs.data() + a.i0, a.i1 - a.i0, a.line);
					b.hasLine = fitSection(pk.times.data() + b.i0, pk.probs.data() + b.i0, b.i1 - b.i0, b.line);
				}
			}
		}

		bool boundaryStands(const Peaks& pk, const Seg& a, const Seg& b, bool hasOne, const Line& one, bool changing, const std::vector<double>& q, int mCount, const std::vector<double>& tCenters)
		{
			if (!a.hasLine || !b.hasLine) return !(hasOne && one.kept >= MIN_FIT_BEATS && one.coverage >= MIN_COVERAGE);
			const double gain = (hasOne ? one.cost : std::numeric_limits<double>::infinity()) - (a.line.cost + b.line.cost);
			const int nMin = std::min(a.line.kept, b.line.kept);
			const double rate = gain / std::max(nMin, 1);
			const double r = a.line.period / b.line.period;
			const double tCut = pk.times[b.i0];
			const auto thf = segmentTempoFeatures(q, mCount, tCenters, a.line, b.line, tCut);
			if (std::abs(r - 1.0) > MIN_PERIOD_DIFF)
			{
				double rateReq = changing ? 4.0 : 7.0;
				double minReq = 60.0;
				const bool confirmed = changing && thf.hasTempoLocal && thf.js >= CFG_JS_CONFIRM && thf.thAgrees;
				if (confirmed) { rateReq = CFG_TH_CONFIRM_RATE; minReq = CFG_TH_CONFIRM_MIN; }
				if (nMin >= MIN_FIT_BEATS && gain >= minReq && rate >= rateReq) return true;
				if (confirmed && nMin >= MIN_FIT_BEATS && std::max(a.line.sigma, b.line.sigma) <= 0.015 && std::min(a.line.coverage, b.line.coverage) >= 0.65)
					return true;
				auto kpA = keptPeaks(pk.times.data() + a.i0, pk.probs.data() + a.i0, a.i1 - a.i0, a.line.origin, a.line.period);
				auto kpB = keptPeaks(pk.times.data() + b.i0, pk.probs.data() + b.i0, b.i1 - b.i0, b.line.origin, b.line.period);
				Line la, lb;
				if (static_cast<int>(kpA.ts.size()) >= 16 && static_cast<int>(kpB.ts.size()) >= 16 &&
					fitQuick(kpA.ts.data() + kpA.ts.size() - 16, kpA.ws.data() + kpA.ws.size() - 16, 16, kpA.ts[kpA.ts.size() - 16], kpA.ts.back(), MIN_PEAKS, la) &&
					fitQuick(kpB.ts.data(), kpB.ws.data(), 16, kpB.ts.front(), kpB.ts[15], MIN_PEAKS, lb) &&
					std::min(la.kept, lb.kept) >= 12 && std::max(la.sigma, lb.sigma) <= 0.015)
				{
					const double lr = la.period / lb.period;
					if (std::abs(lr - 1.0) > 0.03 && !octaveOrMetric(lr, 0.01)) return true;
				}
				return false;
			}
			const double rateReq = changing ? 4.0 : 7.0;
			const double xb = b.line.origin + roundHalfUp((tCut - b.line.origin) / b.line.period) * b.line.period;
			const double xOff = (xb - a.line.origin) / a.line.period;
			const double phaseOff = std::abs(xOff - roundHalfUp(xOff));
			return nMin >= MIN_FIT_BEATS && gain >= 60.0 && rate >= rateReq && phaseOff >= CFG_PHASE_BREAK_MIN_OFFSET;
		}

		void acceptPass(const Peaks& pk, std::vector<Seg>& segs, bool changing, const std::vector<double>& q, int mCount, const std::vector<double>& tCenters)
		{
			bool changed = true;
			while (changed)
			{
				changed = false;
				for (size_t j = 0; j + 1 < segs.size(); ++j)
				{
					if (segs[j].run != segs[j + 1].run) continue;
					Line one;
					const bool hasOne = fitGrown(pk.times.data() + segs[j].i0, pk.probs.data() + segs[j].i0, segs[j + 1].i1 - segs[j].i0, pk.times[segs[j].i0], pk.times[segs[j + 1].i1 - 1], one);
					if (!boundaryStands(pk, segs[j], segs[j + 1], hasOne, one, changing, q, mCount, tCenters))
					{
						Seg both;
						both.i0 = segs[j].i0; both.i1 = segs[j + 1].i1; both.run = segs[j].run;
						both.hasLine = hasOne; both.line = one;
						both.rejectedGain = std::max(segs[j].rejectedGain, segs[j + 1].rejectedGain);
						segs[j] = both;
						segs.erase(segs.begin() + static_cast<ptrdiff_t>(j + 1));
						changed = true;
						break;
					}
				}
			}
		}

		void mergeSame(const Peaks& pk, std::vector<Seg>& segs)
		{
			size_t j = 0;
			while (j + 1 < segs.size())
			{
				auto& a = segs[j]; auto& b = segs[j + 1];
				if (a.hasLine && b.hasLine && a.run == b.run)
				{
					const double bFirst = b.line.origin + roundHalfUp((b.line.lo - b.line.origin) / b.line.period) * b.line.period;
					const double x = (bFirst - a.line.origin) / a.line.period;
					if (std::abs(a.line.period / b.line.period - 1.0) <= REACQ_TEMPO && std::abs(x - roundHalfUp(x)) <= REACQ_BEATS)
					{
						const int n = b.i1 - a.i0;
						const double* pt = pk.times.data() + a.i0;
						const double* pw = pk.probs.data() + a.i0;
						Line c1, c2, c3, best; bool hasBest = false;
						auto tryCand = [&](bool ok, const Line& c) {
							if (!ok) return;
							if (!hasBest || c.cost < best.cost - TD_TIE_EPS) { best = c; hasBest = true; }
						};
						tryCand(fitAt(pt, pw, n, a.line.origin, a.line.period, a.line.lo, b.line.hi, c1), c1);
						tryCand(fitAt(pt, pw, n, b.line.origin, b.line.period, a.line.lo, b.line.hi, c2), c2);
						tryCand(fitGrown(pt, pw, n, a.line.lo, b.line.hi, c3), c3);
						if (hasBest)
						{
							a.i1 = b.i1; a.line = best; a.hasLine = true;
							a.rejectedGain = std::max(a.rejectedGain, b.rejectedGain);
							a.margin = std::min(a.margin, b.margin);
							segs.erase(segs.begin() + static_cast<ptrdiff_t>(j + 1));
							continue;
						}
					}
				}
				++j;
			}
		}

		std::vector<double> levelPathDp(const std::vector<double>& beatLogits, const std::vector<Line>& lines, const std::vector<double>& barTimes, const Platt& cal, double latencyS, double& outGMargin)
		{
			const size_t n = lines.size();
			if (n == 0) { outGMargin = 0.0; return {}; }
			std::vector<std::map<double, double>> ev(n);
			std::vector<std::pair<bool, double>> bdur(n);
			for (size_t i = 0; i < n; ++i)
			{
				for (double f : ALL_FACTORS)
				{
					double dummyO = 0.0;
					ev[i][f] = levelEvidence(beatLogits, lines[i], f, cal, latencyS, dummyO);
				}
				double d = 0.0;
				bool hasD = barDurationIn(barTimes, lines[i].lo, lines[i].hi, d);
				bdur[i] = { hasD, d };
				const bool twoBeats = hasD && std::abs(d / (2.0 * lines[i].period) - 1.0) <= BAR_DURATION_TOL + TD_TIE_EPS;
				if (lineBpm(lines[i]) >= 50.0 - TD_TIE_EPS && coversPulse(lines[i]) && !twoBeats)
				{
					const double pulse = ev[i][1.0];
					for (auto& [factor, score] : ev[i])
						if (factor > 1.0 && score > pulse) score = pulse;
				}
			}

			auto trans = [&](size_t i, double fa, double fb) -> double {
				const double rho = (lineBpm(lines[i]) * fa) / (lineBpm(lines[i + 1]) * fb);
				double c = (rho >= CONT_LO && rho <= CONT_HI) ? 0.0 : 20.0;
				for (double m : { 2.0, 0.5, 4.0, 0.25 })
				{
					if (std::abs(rho / m - 1.0) <= EXACT_TWO)
					{
						const bool changes = bdur[i].first && bdur[i + 1].first && std::abs(bdur[i].second / bdur[i + 1].second - 1.0) > BAR_DURATION_TOL;
						if (!changes) c += 4000.0;
						break;
					}
				}
				return c;
			};

			std::vector<std::map<double, double>> cost(n), back(n);
			for (double f : FACTORS) cost[0][f] = -ev[0][f];
			for (size_t i = 1; i < n; ++i)
			{
				for (double fb : FACTORS)
				{
					double bestFa = FACTORS[0];
					double bestV = cost[i - 1][bestFa] + trans(i - 1, bestFa, fb);
					for (int fi = 1; fi < 3; ++fi)
					{
						const double fa = FACTORS[fi];
						const double v = cost[i - 1][fa] + trans(i - 1, fa, fb);
						if (v < bestV - TD_TIE_EPS) { bestV = v; bestFa = fa; }
					}
					cost[i][fb] = bestV - ev[i][fb];
					back[i][fb] = bestFa;
				}
			}
			double fEnd = FACTORS[0];
			for (int fi = 1; fi < 3; ++fi)
				if (cost[n - 1][FACTORS[fi]] < cost[n - 1][fEnd] - TD_TIE_EPS) fEnd = FACTORS[fi];
			std::vector<double> path(n);
			for (int i = static_cast<int>(n) - 1; i >= 0; --i)
			{
				path[i] = fEnd;
				if (i > 0) fEnd = back[i][fEnd];
			}

			std::vector<std::pair<double, double>> totals;
			for (double g : FACTORS)
			{
				bool valid = true; double sum = 0.0;
				for (size_t i = 0; i < n; ++i)
				{
					const double p = path[i] * g;
					if (p < 0.25 - 1e-9 || p > 4.0 + 1e-9) { valid = false; break; }
					sum += ev[i][p];
				}
				if (valid) totals.push_back({ g, sum });
			}
			std::sort(totals.begin(), totals.end(), [](const auto& a, const auto& b) {
				return (b.second != a.second) ? (b.second < a.second) : (a.first < b.first);
			});
			const double gBest = totals.empty() ? 1.0 : totals[0].first;
			outGMargin = (totals.size() > 1) ? ((totals[0].second - totals[1].second) / std::max(std::abs(totals[0].second), 1e-9)) : 0.0;
			for (double& p : path) p *= gBest;
			return path;
		}
	}

	int searchSorted(const double* arr, int n, double target)
	{
		int lo = 0, hi = n;
		while (lo < hi)
		{
			const int mid = (lo + hi) >> 1;
			if (arr[mid] < target) lo = mid + 1;
			else hi = mid;
		}
		return lo;
	}

	int searchSorted(const std::vector<double>& arr, double target)
	{
		return searchSorted(arr.data(), static_cast<int>(arr.size()), target);
	}

	double sortedMedian(const double* vals, int n)
	{
		if (n <= 0) return 0.0;
		std::vector<double> s(vals, vals + n);
		const int mid = n >> 1;
		std::nth_element(s.begin(), s.begin() + mid, s.end());
		const double upper = s[mid];
		if (n & 1) return upper;
		const double lower = *std::max_element(s.begin(), s.begin() + mid);
		return 0.5 * (lower + upper);
	}

	double sortedMedian(const std::vector<double>& vals)
	{
		return sortedMedian(vals.data(), static_cast<int>(vals.size()));
	}

	double Platt::probScalar(double z) const { return sigmoidScalar(a * z + b); }
	std::vector<double> Platt::prob(const std::vector<double>& z) const
	{
		std::vector<double> out(z.size());
		for (size_t i = 0; i < z.size(); ++i) out[i] = probScalar(z[i]);
		return out;
	}
	std::vector<double> Platt::logOdds(const std::vector<double>& z, double clip) const
	{
		std::vector<double> out(z.size());
		const double lo = 1.0 - clip;
		for (size_t i = 0; i < z.size(); ++i)
		{
			const double p = std::clamp(probScalar(z[i]), lo, clip);
			out[i] = std::log(p / (1.0 - p));
		}
		return out;
	}
	double Platt::logitCut(double p) const
	{
		return (std::log(p / (1.0 - p)) - b) / a;
	}

	KeptPeaks keptPeaks(const double* pt, const double* pw, int n, double origin, double period)
	{
		std::vector<int> idx(static_cast<size_t>(std::max(1, n)));
		const int count = selectPeaks(pt, n, origin, period, idx);
		KeptPeaks kp;
		kp.ks.resize(count); kp.ts.resize(count); kp.ws.resize(count);
		for (int i = 0; i < count; ++i)
		{
			const int j = idx[i];
			kp.ks[i] = static_cast<int>(roundHalfUp((pt[j] - origin) / period));
			kp.ts[i] = pt[j];
			kp.ws[i] = pw[j];
		}
		return kp;
	}

	bool fitAt(const double* pt, const double* pw, int n, double originInit, double periodInit, double lo, double hi, Line& out)
	{
		double origin = originInit, period = periodInit, sigma = MIN_SIGMA;
		for (int iter = 0; iter < 3; ++iter)
		{
			auto kp = keptPeaks(pt, pw, n, origin, period);
			if (kp.ks.size() < 2) return false;
			robustLine(kp.ks.data(), kp.ts.data(), static_cast<int>(kp.ks.size()), true, origin, period, sigma, kp.ws.data());
			if (!(period > 0.0)) return false;
		}
		out = finishLine(pt, pw, n, origin, period, sigma, lo, hi);
		return true;
	}

	bool fitQuick(const double* pt, const double* pw, int n, double lo, double hi, int minPeaks, Line& out)
	{
		if (n < minPeaks) return false;
		double origin = 0.0, period = 0.0, sigma = MIN_SIGMA;
		if (!seedMedian(pt, pw, n, origin, period)) return false;
		for (int iter = 0; iter < 3; ++iter)
		{
			auto kp = keptPeaks(pt, pw, n, origin, period);
			if (kp.ks.size() < 2) return false;
			robustLine(kp.ks.data(), kp.ts.data(), static_cast<int>(kp.ks.size()), true, origin, period, sigma, kp.ws.data());
			if (!(period > 0.0)) return false;
		}
		out = finishLine(pt, pw, n, origin, period, sigma, lo, hi);
		return true;
	}

	bool fitGrown(const double* pt, const double* pw, int n, double lo, double hi, Line& out)
	{
		if (n < MIN_PEAKS) return false;
		auto wins = seedWindows(pt, n);
		std::vector<std::pair<double, double>> spans;
		if (!wins.empty()) for (double w : wins) spans.push_back({ w, w + SEED_S });
		else spans.push_back({ pt[0], pt[n - 1] });

		bool hasBest = false;
		for (auto [aInit, bInit] : spans)
		{
			const int s0 = searchSorted(pt, n, aInit);
			int e0 = searchSorted(pt, n, bInit);
			while (e0 < n && pt[e0] == bInit) ++e0;
			double origin = 0.0, period = 0.0, sigma = MIN_SIGMA;
			if (!seedScan(pt + s0, pw + s0, e0 - s0, origin, period)) continue;

			auto refit = [&](double wa, double wb) {
				const int sa = searchSorted(pt, n, wa);
				int sb = searchSorted(pt, n, wb);
				while (sb < n && pt[sb] == wb) ++sb;
				auto kp = keptPeaks(pt + sa, pw + sa, sb - sa, origin, period);
				if (kp.ks.size() >= 2)
					robustLine(kp.ks.data(), kp.ts.data(), static_cast<int>(kp.ks.size()), true, origin, period, sigma, kp.ws.data());
			};

			double a = aInit, b = bInit;
			refit(a, b);
			while (a > pt[0] || b < pt[n - 1])
			{
				a -= GROW_S; b += GROW_S;
				refit(a, b);
				if (!(period > 0.0)) break;
			}
			if (!(period > 0.0)) continue;
			refit(a, b);
			if (!(period > 0.0)) continue;
			const Line cand = finishLine(pt, pw, n, origin, period, sigma, lo, hi);
			if (!hasBest || cand.cost < out.cost - TD_TIE_EPS || (std::abs(cand.cost - out.cost) <= TD_TIE_EPS && cand.kept > out.kept))
			{
				out = cand;
				hasBest = true;
			}
		}
		return hasBest;
	}

	void snapFree(const Line& line, const KeptPeaks& kp, bool anchored, double margin, double& outBpm, double& outOrigin)
	{
		const double pOrig = line.period;
		const double free = 60.0 / pOrig;
		outBpm = free; outOrigin = line.origin;
		if (kp.ks.empty()) return;
		double wSum = 0.0;
		int kLo = kp.ks[0], kHi = kp.ks[0];
		for (size_t i = 0; i < kp.ks.size(); ++i)
		{
			wSum += kp.ws[i];
			kLo = std::min(kLo, kp.ks[i]);
			kHi = std::max(kHi, kp.ks[i]);
		}
		if (wSum <= 0.0) return;
		const double tol = margin * std::min(SNAP_BEATS * pOrig, SNAP_S);
		for (double step : SNAP_STEPS)
		{
			const double b = roundHalfUp(roundHalfUp(free / step) * step * 100.0) / 100.0;
			if (b <= 0.0) continue;
			const double q = 60.0 / b;
			double origin = line.origin;
			if (!anchored)
			{
				double num = 0.0;
				for (size_t i = 0; i < kp.ks.size(); ++i) num += kp.ws[i] * (kp.ts[i] - kp.ks[i] * q);
				origin = num / wSum;
			}
			const double devLo = std::abs(origin + kLo * q - (line.origin + kLo * pOrig));
			const double devHi = std::abs(origin + kHi * q - (line.origin + kHi * pOrig));
			if (std::max(devLo, devHi) <= tol + TD_TIE_EPS) { outBpm = b; outOrigin = origin; return; }
		}
	}

	double levelEvidence(const std::vector<double>& beatLogits, const Line& line, double factor, const Platt& cal, double latencyS, double& outOrigin)
	{
		const double period = line.period / factor;
		const double nBeats = std::max(1.0, (line.hi - line.lo) / line.period);
		const int nPhases = (factor < 1.0) ? std::max(1, static_cast<int>(roundHalfUp(1.0 / factor))) : 1;
		double bestE = -1e18; outOrigin = line.origin;
		for (int ph = 0; ph < nPhases; ++ph)
		{
			const double o = line.origin + ph * line.period;
			const int k0 = static_cast<int>(std::ceil((line.lo - o) / period - 1e-9));
			const int k1 = static_cast<int>(std::floor((line.hi - o) / period + 1e-9));
			if (k1 < k0) continue;
			const int lenG = k1 - k0 + 1;
			std::vector<double> g(lenG);
			for (int i = 0; i < lenG; ++i) g[i] = o + period * (k0 + i);
			const auto loG = cal.logOdds(maxNear(beatLogits, g, latencyS, EV_RADIUS), LO_CLIP);
			double sumG = 0.0; for (double v : loG) sumG += v;
			const double eg = sumG / lenG;
			double eh = 0.0;
			if (lenG > 1)
			{
				std::vector<double> h(lenG - 1);
				for (int i = 0; i < lenG - 1; ++i) h[i] = g[i] + 0.5 * period;
				const auto loH = cal.logOdds(maxNear(beatLogits, h, latencyS, EV_RADIUS), LO_CLIP);
				double sumH = 0.0; for (double v : loH) sumH += v;
				eh = sumH / (lenG - 1);
			}
			const double e = nBeats * (eg - eh);
			if (e > bestE + TD_TIE_EPS) { bestE = e; outOrigin = o; }
		}
		return bestE > -1e17 ? bestE : -std::numeric_limits<double>::infinity();
	}

	bool barDurationIn(const std::vector<double>& barTimes, double lo, double hi, double& outDuration)
	{
		const int first = searchSorted(barTimes, lo);
		int end = first;
		while (end < static_cast<int>(barTimes.size()) && barTimes[end] <= hi) ++end;
		if (end - first < BAR_MIN_FOR_DUR + 1) return false;
		outDuration = sortedMedian(diffVec(barTimes.data() + first, end - first));
		return true;
	}

	void sampleBeatBars(const std::vector<double>& barLogits, double startS, double period, int nBeats, double latencyS, const Platt& barPlatt, std::vector<double>& outZ, std::vector<double>& outP)
	{
		if (nBeats <= 0) { outZ.clear(); outP.clear(); return; }
		std::vector<double> times(nBeats);
		for (int i = 0; i < nBeats; ++i) times[i] = startS + period * i;
		outZ = maxNear(barLogits, times, latencyS, BAR_EV_RADIUS);
		outP = barPlatt.prob(outZ);
	}

	void barCountsFromPeaks(const std::vector<double>& barTimes, const std::vector<double>& barProbs, double startS, double period, double endS, std::vector<int>& outIdx, std::vector<double>& outW)
	{
		outIdx.clear(); outW.clear();
		struct Entry { int k; double w; size_t order; };
		std::vector<Entry> raw;
		const double minT = startS - 0.25 * period;
		for (size_t i = 0; i < barTimes.size(); ++i)
		{
			const double t = barTimes[i];
			if (t < minT || t >= endS) continue;
			const double x = (t - startS) / period;
			const int k = static_cast<int>(std::floor(x + 0.5));
			if (std::abs(x - k) <= 0.25) raw.push_back({ k, barProbs[i], raw.size() });
		}
		std::sort(raw.begin(), raw.end(), [](const Entry& a, const Entry& b) {
			return (a.k != b.k) ? (a.k < b.k) : (a.order < b.order);
		});
		for (size_t i = 0; i < raw.size(); ++i)
		{
			if (i == 0 || raw[i].k != raw[i - 1].k) { outIdx.push_back(raw[i].k); outW.push_back(raw[i].w); }
		}
	}

	int voteBarPhase(const std::vector<int>& pidx, const std::vector<double>& pw, const std::vector<double>& pBar, int c, int k0, int k1)
	{
		std::vector<double> votes(c, 0.0);
		double sum = 0.0;
		for (size_t i = 0; i < pidx.size(); ++i)
		{
			if (pidx[i] < k0 || pidx[i] >= k1) continue;
			votes[modInt(pidx[i], c)] += pw[i];
			sum += pw[i];
		}
		if (sum <= 0.0)
		{
			const int lim = std::min(k1, static_cast<int>(pBar.size()));
			for (int k = k0; k < lim; ++k) votes[modInt(k, c)] += pBar[k];
		}
		int ph = 0;
		for (int r = 1; r < c; ++r) if (votes[r] > votes[ph] + TD_TIE_EPS) ph = r;
		return ph;
	}

	void extractModelPeaks(const InferenceLogits& logits, CachedTimingModel& out)
	{
		const Platt beatCal{ FROZEN_BEAT_A, FROZEN_BEAT_B };
		const Platt barCal{ SHIP_BAR_A, SHIP_BAR_B };
		std::vector<double> beat(logits.beat.size()), bar(logits.bar.size());
		for (size_t i = 0; i < beat.size(); ++i) beat[i] = clampLogit(logits.beat[i]);
		for (size_t i = 0; i < bar.size(); ++i) bar[i] = clampLogit(logits.bar[i]);
		const auto pk = findPeaks(beat, beatCal, FROZEN_BEAT_THRESHOLD, FROZEN_LATENCY_S, true);
		const auto bk = findPeaks(bar, barCal, 0.5, FROZEN_LATENCY_S, false);
		out.beat = logits.beat;
		out.bar = logits.bar;
		out.beatPeakTimes = pk.times;
		out.beatPeakProbs = pk.probs;
		out.barPeakTimes = bk.times;
		out.barPeakProbs = bk.probs;
	}

	ReaderV2Result readTempoMap(const InferenceLogits& logits)
	{
		const Platt beatCal{ FROZEN_BEAT_A, FROZEN_BEAT_B };
		const Platt barCal{ SHIP_BAR_A, SHIP_BAR_B };
		const double latencyS = FROZEN_LATENCY_S;
		const double holdLogitCut = (std::log(0.2 / 0.8) - FROZEN_BEAT_B) / FROZEN_BEAT_A;

		const int nFrames = logits.frames;
		const double durS = nFrames / TD_FPS;
		std::vector<double> beat(nFrames), bar(nFrames);
		for (int i = 0; i < nFrames; ++i) { beat[i] = clampLogit(logits.beat[i]); bar[i] = clampLogit(logits.bar[i]); }

		std::vector<double> q, tCenters; int mCount = 0;
		const bool hasTempo = tempoHead125Hz(logits, latencyS, q, mCount, tCenters);
		bool changing = false;
		if (hasTempo)
			changing = offModeScore(q, mCount, beat, beatCal.logitCut(FROZEN_BEAT_THRESHOLD)) > SHIP_CHANGE_MODE_THRESHOLD;

		auto emitFallback = [&](const Peaks& pk, const Peaks& bk, bool hasLine, const Line& lineIn, const char* reason) -> ReaderV2Result {
			ReaderV2Result doc;
			doc.fallback = { true, reason };
			doc.mode = hasTempo ? "full" : "no_tempo";
			double bpm = 120.0, startS = 0.0, per = 0.5;
			Line ln = lineIn;
			if (!hasLine)
			{
				int mc = -1;
				tempoHeadModalBpm(q, mCount, bpm, mc);
				per = 60.0 / bpm;
				ln = Line{ 0.0, per, 0.05, 0, 0, 0.0, 0.0, 0.0, durS };
			}
			else
			{
				auto kp = keptPeaks(pk.times.data(), pk.probs.data(), static_cast<int>(pk.times.size()), ln.origin, ln.period);
				double origin = ln.origin;
				if (kp.ks.size() >= 2) snapFree(ln, kp, false, SNAP_MARGIN, bpm, origin);
				else bpm = lineBpm(ln);
				per = 60.0 / bpm;
				const double refT = !pk.times.empty() ? pk.times[0] : std::max(0.0, ln.lo);
				startS = origin + roundHalfUp((refT - origin) / per) * per;
				if (startS < 0.0) startS += std::ceil(-startS / per) * per;
				if (durS > 0.0 && startS >= durS) startS = 0.0;
			}
			const double endS = std::max(startS, durS);
			ReaderV2Section sec;
			sec.startS = startS; sec.endS = endS; sec.bpm = bpm; sec.changeKind = "initial";
			if (durS > 1e-6)
			{
				const auto pieces = decodeSectionBars(bar, bk, startS, per, std::max(1.0, (endS - startS) / per), endS, latencyS, barCal, false);
				if (!pieces.empty())
				{
					sec.beatsPerBar = std::to_string(pieces[0].barBeats);
					for (int r : pieces[0].relBarBeats) { const double t = startS + r * per; if (t < endS - 1e-6) sec.barStartsS.push_back(t); }
					sec.barConfidence = roundDecimals(std::min(0.35, pieces[0].barConfidence), 4);
				}
				if (sec.barStartsS.empty()) sec.barStartsS.push_back(startS);
				sec.hasFirstBar = true; sec.firstBarS = sec.barStartsS[0];
				sec.pickupBeats = std::max(0, static_cast<int>(roundHalfUp((sec.firstBarS - startS) / per)));
				for (int k = 0; startS + k * per < endS - 1e-9 && k < 100000; ++k) doc.beats.push_back(startS + k * per);
				doc.downbeats = sec.barStartsS;
			}
			sec.confidence = roundDecimals(std::min(0.35, std::max(0.05, 0.5 * ln.coverage)), 4);
			doc.confidence = roundDecimals(0.5 * sec.confidence, 4);
			doc.sections.push_back(std::move(sec));
			return doc;
		};

		if (nFrames < 50) return emitFallback({}, {}, false, {}, "short_audio");
		double maxSig = 0.0;
		for (double v : beat) maxSig = std::max(maxSig, sigmoidScalar(v));
		if (maxSig < 0.05) return emitFallback({}, {}, false, {}, "silent");

		const Peaks pk = findPeaks(beat, beatCal, FROZEN_BEAT_THRESHOLD, latencyS, true);
		const Peaks bk = findPeaks(bar, barCal, 0.5, latencyS, false);
		if (static_cast<int>(pk.times.size()) < MIN_FIT_BEATS)
		{
			Peaks pkLow = findPeaks(beat, beatCal, 0.5, latencyS, true, true);
			if (pkLow.times.size() < 4) pkLow = findPeaks(beat, beatCal, 0.0, latencyS, true, true);
			if (pkLow.times.size() >= 4)
			{
				Line ln;
				const bool ok = static_cast<int>(pkLow.times.size()) >= MIN_FIT_BEATS
					? fitGrown(pkLow.times.data(), pkLow.probs.data(), static_cast<int>(pkLow.times.size()), pkLow.times.front(), pkLow.times.back(), ln)
					: fitQuick(pkLow.times.data(), pkLow.probs.data(), static_cast<int>(pkLow.times.size()), pkLow.times.front(), pkLow.times.back(), 4, ln);
				return emitFallback(pkLow, bk, ok, ln, "few_beats");
			}
			double mb = 120.0; int mc = -1;
			tempoHeadModalBpm(q, mCount, mb, mc);
			const Line ac = autocorrFallbackLine(beat, latencyS, mc);
			return emitFallback(pkLow, bk, true, ac, "few_beats");
		}

		// Split runs on beat holds
		std::vector<std::pair<int, int>> runs;
		std::vector<std::pair<double, double>> gaps;
		{
			const int n = static_cast<int>(pk.times.size());
			auto d = diffVec(pk.times.data(), n);
			const double allMed = sortedMedian(d);
			std::vector<double> per(n, allMed);
			for (int i = 0; i < n; ++i)
			{
				const int a = std::max(0, i - TEMPO_WINDOW / 2), b = std::min(static_cast<int>(d.size()), i + TEMPO_WINDOW / 2);
				if (b > a) per[i] = sortedMedian(d.data() + a, b - a);
			}
			int start = 0;
			for (int i = 0; i < n - 1; ++i)
			{
				if (pk.times[i + 1] - pk.times[i] < HOLD_MIN_BEATS * per[i]) continue;
				const int f0 = std::max(0, static_cast<int>(std::ceil((pk.times[i] + latencyS) * TD_FPS)) + 2);
				const int f1 = std::min(nFrames, std::max(0, static_cast<int>(std::floor((pk.times[i + 1] + latencyS) * TD_FPS)) - 2));
				if (f1 > f0)
				{
					double mx = beat[f0];
					for (int f = f0 + 1; f < f1; ++f) mx = std::max(mx, beat[f]);
					if (mx >= holdLogitCut) continue;
				}
				runs.push_back({ start, i + 1 });
				gaps.push_back({ pk.times[i], pk.times[i + 1] });
				start = i + 1;
			}
			runs.push_back({ start, n });
		}

		const auto vitTimes = hasTempo ? viterbiTempoJumps(q, mCount, tCenters, CFG_VITERBI_PENALTY) : std::vector<double>{};
		std::vector<Seg> segs;
		for (int rIdx = 0; rIdx < static_cast<int>(runs.size()); ++rIdx)
		{
			auto [i0, i1] = runs[rIdx];
			auto rs = binarySegment(pk.times.data(), pk.probs.data(), i0, i1);
			for (auto& s : rs) s.run = rIdx;
			if (!vitTimes.empty())
			{
				std::vector<int> vc;
				for (double tv : vitTimes)
					if (tv >= pk.times[i0] && tv <= pk.times[i1 - 1])
					{
						const int idx = searchSorted(pk.times, tv - 0.035);
						if (idx >= i0 + MIN_FIT_BEATS && idx <= i1 - MIN_FIT_BEATS) vc.push_back(idx);
					}
				if (!vc.empty()) rs = cutAt(rs, vc);
			}
			std::vector<int> lc;
			for (const auto& s : rs) { auto c = localCandidates(pk.times, s.i0, s.i1); lc.insert(lc.end(), c.begin(), c.end()); }
			if (!lc.empty()) rs = cutAt(rs, lc);
			segs.insert(segs.end(), rs.begin(), rs.end());
		}

		for (auto& s : segs)
			s.hasLine = fitSection(pk.times.data() + s.i0, pk.probs.data() + s.i0, s.i1 - s.i0, s.line);
		refineBoundaries(pk, bk, segs);
		acceptPass(pk, segs, changing, q, mCount, tCenters);
		refineBoundaries(pk, bk, segs);
		refineBoundaries(pk, bk, segs);

		std::vector<Line> preUsable;
		for (auto& s : segs)
		{
			if (s.hasLine) preUsable.push_back(s.line);
			if (s.hasLine && !usable(s)) s.hasLine = false;
		}
		std::vector<size_t> fittedIdx;
		for (size_t i = 0; i < segs.size(); ++i) if (segs[i].hasLine) fittedIdx.push_back(i);
		if (fittedIdx.empty())
		{
			Line gLn; bool hasG = fitGrown(pk.times.data(), pk.probs.data(), static_cast<int>(pk.times.size()), pk.times.front(), pk.times.back(), gLn);
			std::vector<Line> pool;
			if (hasG) pool.push_back(gLn);
			pool.insert(pool.end(), preUsable.begin(), preUsable.end());
			Line bestLn; bool hasBest = false; double bestScore = -1e18;
			for (const auto& ln : pool)
			{
				for (double fv : FACTORS)
				{
					const double bp = lineBpm(ln) * fv;
					if (bp < 50.0 || bp > 240.0) continue;
					double oVal = ln.origin;
					const double eVal = levelEvidence(beat, ln, fv, beatCal, latencyS, oVal);
					if (eVal > bestScore + TD_TIE_EPS)
					{
						bestScore = eVal;
						bestLn = ln; bestLn.origin = oVal; bestLn.period = ln.period / fv;
						hasBest = true;
					}
				}
			}
			return emitFallback(pk, bk, hasBest, bestLn, "low_coverage");
		}

		std::vector<Line> fittedLines;
		for (size_t i : fittedIdx) fittedLines.push_back(segs[i].line);
		double gMargin = 0.0;
		const auto factors = levelPathDp(beat, fittedLines, bk.times, beatCal, latencyS, gMargin);
		for (size_t fi = 0; fi < fittedIdx.size(); ++fi)
		{
			auto& s = segs[fittedIdx[fi]];
			const double f = factors[fi];
			if (std::abs(f - 1.0) > 1e-9)
			{
				double oNew = s.line.origin;
				levelEvidence(beat, s.line, f, beatCal, latencyS, oNew);
				Line refined;
				if (fitAt(pk.times.data() + s.i0, pk.probs.data() + s.i0, s.i1 - s.i0, oNew, s.line.period / f, s.line.lo, s.line.hi, refined))
					s.line = refined;
			}
		}

		mergeSame(pk, segs);
		size_t firstF = segs.size(), lastF = 0;
		for (size_t i = 0; i < segs.size(); ++i)
			if (segs[i].hasLine) { if (firstF == segs.size()) firstF = i; lastF = i; }
		if (firstF == segs.size())
			return emitFallback(pk, bk, !preUsable.empty(), preUsable.empty() ? Line{} : preUsable[0], "low_coverage");
		segs = std::vector<Seg>(segs.begin() + firstF, segs.begin() + lastF + 1);

		// Build timeline items
		struct Item { Seg seg; Line line; int join; std::string changeKind; }; // 0=first, 1=held, 2=time
		std::vector<Item> items;
		bool hasPending = false;
		for (const auto& sg : segs)
		{
			if (!sg.hasLine) { hasPending = true; continue; }
			if (items.empty()) { items.push_back({ sg, sg.line, 0, "initial" }); hasPending = false; continue; }
			auto& prev = items.back();
			const double aLast = pk.times[prev.seg.i1 - 1];
			const double bFirst = pk.times[sg.i0];
			bool gapBetween = false;
			for (auto [g0, g1] : gaps) if (g0 >= aLast - 1e-9 && g1 <= bFirst + 1e-9) { gapBetween = true; break; }
			if (gapBetween && !hasPending)
			{
				const double x = (sg.line.origin + roundHalfUp((bFirst - sg.line.origin) / sg.line.period) * sg.line.period - prev.line.origin) / prev.line.period;
				if (std::abs(prev.line.period / sg.line.period - 1.0) <= REACQ_TEMPO && std::abs(x - roundHalfUp(x)) <= REACQ_BEATS)
				{
					std::vector<double> ptCat, pwCat;
					ptCat.insert(ptCat.end(), pk.times.begin() + prev.seg.i0, pk.times.begin() + prev.seg.i1);
					ptCat.insert(ptCat.end(), pk.times.begin() + sg.i0, pk.times.begin() + sg.i1);
					pwCat.insert(pwCat.end(), pk.probs.begin() + prev.seg.i0, pk.probs.begin() + prev.seg.i1);
					pwCat.insert(pwCat.end(), pk.probs.begin() + sg.i0, pk.probs.begin() + sg.i1);
					Line both;
					if (fitAt(ptCat.data(), pwCat.data(), static_cast<int>(ptCat.size()), prev.line.origin, prev.line.period, prev.line.lo, sg.line.hi, both))
					{
						prev.line = both;
						prev.seg.i1 = sg.i1;
						prev.seg.line = both;
						hasPending = false;
						continue;
					}
				}
				items.push_back({ sg, sg.line, 2, "gap" });
			}
			else if (hasPending)
			{
				items.push_back({ sg, sg.line, 2, "gap" });
			}
			else
			{
				const bool restart = std::abs(prev.line.period / sg.line.period - 1.0) <= MIN_PERIOD_DIFF;
				items.push_back({ sg, sg.line, 1, restart ? "restart" : "step" });
			}
			hasPending = false;
		}

		struct Emitted
		{
			Line line; Seg seg; std::string changeKind;
			double start{ 0.0 }, Q{ 0.5 }, bpm{ 120.0 };
			bool hasExact{ false }; int countHb{ 0 }; double countVal{ 0.0 };
		};
		std::vector<Emitted> em;
		for (const auto& it : items)
		{
			const double* pt = pk.times.data() + it.seg.i0;
			const double* pw = pk.probs.data() + it.seg.i0;
			const int n = it.seg.i1 - it.seg.i0;
			const auto kp = keptPeaks(pt, pw, n, it.line.origin, it.line.period);
			const double tol = std::min(SNAP_BEATS * it.line.period, SNAP_S);
			const double snapTol = SNAP_MARGIN * tol;

			if (it.join == 1 && !em.empty())
			{
				auto& prev = em.back();
				const int n0Half = 2 * static_cast<int>(roundHalfUp((pt[0] - prev.start) / prev.Q));
				bool chose = false;
				for (int dh : { 0, -2, -1, 1, 2 })
				{
					const int nh = n0Half + dh;
					if (nh <= 0) continue;
					const double anchor = prev.start + nh * 0.5 * prev.Q;
					Line held;
					if (!fitHeld(pt, pw, n, anchor, it.line.period, it.line.lo, it.line.hi, held)) continue;
					const double limit = it.line.cost + JOIN_LIMIT * CLIP * std::max(n, 1);
					if (!(held.cost <= limit && std::abs(held.period / it.line.period - 1.0) < 0.02)) continue;
					double bSnap = 0.0;
					const bool snapped = snapHeld(it.line, kp.ks, anchor, snapTol, bSnap);
					const double qPer = snapped ? (60.0 / bSnap) : held.period;
					if (gridDev(anchor, qPer, it.line, kp.ks) <= tol + TD_TIE_EPS)
					{
						prev.hasExact = true; prev.countHb = nh; prev.countVal = nh * 0.5;
						em.push_back({ it.line, it.seg, it.changeKind, anchor, qPer, snapped ? bSnap : (60.0 / held.period) });
						chose = true;
						break;
					}
				}
				if (chose) continue;
			}

			double bpm = 120.0, origin = it.line.origin;
			snapFree(it.line, kp, false, SNAP_MARGIN, bpm, origin);
			const double qPer = 60.0 / bpm;
			double start = origin + roundHalfUp((pt[0] - origin) / qPer) * qPer;
			if (!em.empty())
			{
				auto& prev = em.back();
				prev.hasExact = false;
				prev.countVal = std::max(1e-3, (start - prev.start) / prev.Q);
				start = prev.start + prev.countVal * prev.Q;
			}
			em.push_back({ it.line, it.seg, it.changeKind, start, qPer, bpm });
		}

		ReaderV2Result doc;
		doc.mode = hasTempo ? "full" : "no_tempo";
		double curStart = em.empty() ? 0.0 : em[0].start;
		for (size_t si = 0; si < em.size(); ++si)
		{
			const auto& e = em[si];
			const bool hasNext = (si + 1 < em.size());
			const double nxtT = hasNext ? (curStart + e.countVal * e.Q) : std::max(durS, e.line.hi + 0.5 * e.Q);
			const double totalBeats = std::max(1.0, (nxtT - curStart) / e.Q);
			const auto pieces = decodeSectionBars(bar, bk, curStart, e.Q, totalBeats, hasNext ? nxtT : durS, latencyS, barCal, changing);
			for (size_t pi = 0; pi < pieces.size(); ++pi)
			{
				const auto& bp = pieces[pi];
				const bool isLast = (pi + 1 == pieces.size());
				const double pStart = curStart + bp.startBeat * e.Q;
				ReaderV2Join jNext;
				double pEnd = pStart;
				if (!isLast)
				{
					jNext.kind = ReaderV2Join::Kind::ExactBeats;
					jNext.halfBeats = 2 * (bp.endBeat - bp.startBeat);
					jNext.beatsStr = formatHalfBeats(jNext.halfBeats);
					jNext.beats = static_cast<double>(bp.endBeat - bp.startBeat);
					pEnd = pStart + jNext.beats * e.Q;
				}
				else if (!hasNext)
				{
					pEnd = std::max(pStart, durS);
				}
				else if (e.hasExact)
				{
					const int remHb = e.countHb - 2 * bp.startBeat;
					if (remHb > 0)
					{
						jNext.kind = ReaderV2Join::Kind::ExactBeats;
						jNext.halfBeats = remHb;
						jNext.beatsStr = formatHalfBeats(remHb);
						jNext.beats = remHb * 0.5;
					}
					else
					{
						jNext.kind = ReaderV2Join::Kind::ByTime;
						jNext.beats = std::max(1e-3, e.countVal - bp.startBeat);
					}
					pEnd = pStart + jNext.beats * e.Q;
				}
				else
				{
					jNext.kind = ReaderV2Join::Kind::ByTime;
					jNext.beats = std::max(1e-3, e.countVal - bp.startBeat);
					pEnd = pStart + jNext.beats * e.Q;
				}

				ReaderV2Section sec;
				sec.startS = pStart; sec.endS = pEnd; sec.bpm = e.bpm;
				sec.beatsPerBar = std::to_string(bp.barBeats);
				for (int r : bp.relBarBeats) { const double bt = pStart + r * e.Q; if (bt < pEnd - 1e-6) sec.barStartsS.push_back(bt); }
				if (!sec.barStartsS.empty()) { sec.hasFirstBar = true; sec.firstBarS = sec.barStartsS[0]; sec.pickupBeats = std::max(0, static_cast<int>(roundHalfUp((sec.firstBarS - pStart) / e.Q))); }
				sec.joinToNext = jNext;
				sec.changeKind = !bp.changeKindOverride.empty() ? bp.changeKindOverride : (pi == 0 ? e.changeKind : "odd_bar");
				sec.barConfidence = bp.barConfidence;

				const int gridN = std::max(1, std::min(20000, static_cast<int>(std::floor((pEnd - pStart) / e.Q + 1e-9))));
				std::vector<double> gridT(gridN);
				for (int gi = 0; gi < gridN; ++gi) gridT[gi] = pStart + e.Q * gi;
				double meanP = 0.0;
				const auto probs = beatCal.prob(maxNear(beat, gridT, latencyS, 2));
				for (double p : probs) meanP += p;
				meanP /= std::max<size_t>(1, probs.size());
				const double cCov = std::clamp((e.line.coverage - 0.3) / 0.6, 0.0, 1.0);
				const double cSig = std::clamp(1.0 - (e.line.sigma * 1000.0 - 4.0) / 20.0, 0.0, 1.0);
				const double cErr = sectionTempoAgreement(q, mCount, tCenters, pStart, pEnd, e.bpm);
				const double cTempo = std::max(0.0, 1.0 - cErr / 3.0);
				sec.confidence = roundDecimals(0.4 * cCov + 0.25 * std::clamp(meanP, 0.0, 1.0) + 0.2 * cSig + 0.15 * cTempo, 4);
				doc.sections.push_back(std::move(sec));
			}
			if (hasNext) curStart += e.countVal * e.Q;
		}

		// Exact chain invariant
		for (size_t i = 0; i + 1 < doc.sections.size(); ++i)
		{
			auto& sa = doc.sections[i];
			auto& sb = doc.sections[i + 1];
			const double cntV = (sa.joinToNext.kind == ReaderV2Join::Kind::ExactBeats) ? (sa.joinToNext.halfBeats * 0.5) : sa.joinToNext.beats;
			sb.startS = sa.startS + cntV * (60.0 / sa.bpm);
			sa.endS = sb.startS;
		}
		if (!doc.sections.empty()) doc.sections.back().joinToNext = {};

		double totDur = 0.0, wConf = 0.0;
		for (const auto& s : doc.sections)
		{
			const double d = std::max(0.0, s.endS - s.startS);
			totDur += d; wConf += d * s.confidence;
			const double per = 60.0 / s.bpm;
			for (int k = 0; s.startS + k * per < s.endS - 1e-9 && k < 100000; ++k) doc.beats.push_back(s.startS + k * per);
			doc.downbeats.insert(doc.downbeats.end(), s.barStartsS.begin(), s.barStartsS.end());
		}
		std::sort(doc.downbeats.begin(), doc.downbeats.end());
		const double rawConf = wConf / std::max(totDur, 1e-9);
		const double marginScale = 0.85 + 0.15 * std::clamp(gMargin / 0.25, 0.0, 1.0);
		doc.confidence = roundDecimals(std::clamp(rawConf * marginScale, 0.0, 1.0), 4);
		return doc;
	}

	std::vector<ReaderEvent> readerTimingEvents(const ReaderV2Result& result, double durationS, double minGapS)
	{
		auto parseMeter = [](const std::string& raw) -> double {
			if (raw.empty()) return 4.0;
			const auto slash = raw.find('/');
			double v = 4.0;
			try
			{
				if (slash != std::string::npos)
				{
					const double num = std::stod(raw.substr(0, slash));
					const double den = std::stod(raw.substr(slash + 1));
					v = (den > 0.0) ? (num / den) : 4.0;
				}
				else v = std::stod(raw);
			}
			catch (...) { v = 4.0; }
			return (std::isfinite(v) && v > 0.0) ? std::min(v, 32.0) : 4.0;
		};
		auto clampBpm = [](double bpm) { return (!std::isfinite(bpm) || bpm < 1.0) ? 120.0 : bpm; };
		auto roundBpm = [&](double bpm) { return std::round(clampBpm(bpm) * 1000.0) / 1000.0; };
		auto pickupDur = [&](const ReaderV2Section& s, double barS, double bpm) -> double {
			const double span = barS - s.startS;
			const double period = 60.0 / clampBpm(s.bpm);
			if (s.pickupBeats > 0 && std::abs(span - s.pickupBeats * period) <= 0.011) return (s.pickupBeats * 60.0) / bpm;
			const double half = std::round((span / period) * 2.0) / 2.0;
			if (half > 0.0 && std::abs(span - half * period) <= 0.001) return (half * 60.0) / bpm;
			return span;
		};

		std::vector<ReaderEvent> events;
		if (result.sections.empty()) return events;
		const auto& first = result.sections[0];
		const double bpm0 = roundBpm(first.bpm);
		const double meter0 = parseMeter(first.beatsPerBar);
		const double readerBarS = meter0 * (60.0 / clampBpm(first.bpm));
		const double firstBarS = first.hasFirstBar ? first.firstBarS : first.startS;
		const double leadS = (firstBarS > MAX_LEAD_PAD_S || first.pickupBeats != 0)
			? std::max(0.0, std::ceil(firstBarS / readerBarS - 1e-9)) * meter0 * (60.0 / bpm0)
			: 0.0;
		double offset = std::round((firstBarS - leadS) * 1000.0) / 1000.0;
		if (offset == 0.0) offset = 0.0;

		const double dur = (std::isfinite(durationS) && durationS > 0.0) ? durationS : 0.0;
		events.push_back({ offset, bpm0, meter0, std::max(0.0, first.startS), std::max({ 0.0, first.startS, first.endS > 0.0 ? first.endS : dur }) });

		double timeS = offset + leadS - pickupDur(first, firstBarS, bpm0);
		for (size_t i = 1; i < result.sections.size(); ++i)
		{
			auto& prev = events.back();
			const auto& prior = result.sections[i - 1];
			const auto& sec = result.sections[i];
			if (prior.joinToNext.kind == ReaderV2Join::Kind::ExactBeats)
				timeS += (prior.joinToNext.halfBeats * 30.0) / roundBpm(prior.bpm);
			else
				timeS = sec.startS;
			if (timeS - prev.timeS < minGapS)
			{
				prev.measureToS = std::max(prev.measureToS, sec.endS);
				continue;
			}
			const double bpm = roundBpm(sec.bpm);
			const double meter = parseMeter(sec.beatsPerBar);
			if (sec.hasFirstBar && sec.firstBarS > sec.startS + 1e-3 && sec.firstBarS < sec.endS - 1e-3)
			{
				const double barTimeS = timeS + pickupDur(sec, sec.firstBarS, bpm);
				if (barTimeS - timeS >= minGapS && barTimeS < sec.endS - 1e-3)
				{
					const double span = ((timeS - prev.timeS) * prev.bpm) / 60.0;
					if (prior.joinToNext.kind == ReaderV2Join::Kind::ExactBeats && std::abs(span - std::round(span)) < 1e-9 && prev.bpm == bpm && std::floor(prev.meter) == prev.meter)
						prev.measureToS = std::max(prev.measureToS, barTimeS);
					else
						events.push_back({ timeS, bpm, meter, std::max(0.0, barTimeS), std::max(0.0, sec.endS) });
					events.push_back({ barTimeS, bpm, meter, std::max(0.0, barTimeS), std::max(0.0, sec.endS) });
					continue;
				}
			}
			events.push_back({ timeS, bpm, meter, std::max(0.0, timeS), std::max(0.0, sec.endS) });
		}
		return events;
	}
}
