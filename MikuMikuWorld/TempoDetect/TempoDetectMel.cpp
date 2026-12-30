// Copyright (C) 2026 Kyle Chang (ported from next-sekai-editor-experiments)
// Licensed under the GNU AGPL-3.0-or-later; see Licenses/NextSekaiTempoDetect-AGPL-3.0-or-later.txt.
#include "TempoDetectMel.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <numeric>

namespace MikuMikuWorld::TempoDetect
{
	namespace
	{
		constexpr int TARGET_SAMPLE_RATE = 22050;
		constexpr int N_FFT = 1024;
		constexpr int HOP_LENGTH = 441;
		constexpr int N_FREQ_BINS = N_FFT / 2 + 1;
		constexpr double LOG_MULTIPLIER = 1000.0;
		constexpr double FRAME_NORM = 32.0; // sqrt(1024)
		constexpr double F_MIN = 30.0;
		constexpr double F_MAX = 11000.0;
		constexpr double RESAMPLE_PASSBAND = 0.9136;
		constexpr double RESAMPLE_STOPBAND = 1.0;
		constexpr double RESAMPLE_ATTENUATION_DB = 130.0;
		constexpr double PI = 3.14159265358979323846;

		inline float finiteSample(float v)
		{
			return std::isfinite(v) ? v : 0.0f;
		}

		// Exact IEEE-754 binary16 round-to-nearest-even conversion
		inline uint16_t float32ToF16Bits(float value)
		{
			uint32_t bits = 0;
			std::memcpy(&bits, &value, sizeof(bits));
			const uint32_t sign = (bits >> 16) & 0x8000u;
			const uint32_t exp = (bits >> 23) & 0xffu;
			const uint32_t mant = bits & 0x7fffffu;
			if (exp == 255u)
				return static_cast<uint16_t>(mant != 0u ? (sign | 0x7e00u) : (sign | 0x7c00u));
			const int unbiased = static_cast<int>(exp) - 127;
			if (unbiased > 15)
				return static_cast<uint16_t>(sign | 0x7c00u);
			if (unbiased < -24)
				return static_cast<uint16_t>(sign);
			if (unbiased < -14)
			{
				const int shift = -14 - unbiased;
				const uint32_t fullMant = 0x800000u | mant;
				const uint32_t halfMant = fullMant >> (shift + 13);
				const uint32_t roundBit = (fullMant >> (shift + 12)) & 1u;
				const uint32_t sticky = (fullMant & ((1u << (shift + 12)) - 1u)) != 0u ? 1u : 0u;
				return static_cast<uint16_t>(sign | (halfMant + (roundBit & (sticky | (halfMant & 1u)))));
			}
			const uint32_t hExp = static_cast<uint32_t>(unbiased + 15);
			const uint32_t roundBit = (mant >> 12) & 1u;
			const uint32_t sticky = (mant & 0xfffu) != 0u ? 1u : 0u;
			const uint32_t hMant = (mant >> 13) + (roundBit & (sticky | ((mant >> 13) & 1u)));
			if (hMant == 0x400u)
				return static_cast<uint16_t>(hExp + 1u >= 31u ? (sign | 0x7c00u) : (sign | ((hExp + 1u) << 10)));
			return static_cast<uint16_t>(sign | (hExp << 10) | hMant);
		}

		inline float f16BitsToFloat32(uint16_t bits)
		{
			const uint32_t sign = static_cast<uint32_t>(bits & 0x8000u) << 16;
			const uint32_t exp = (bits >> 10) & 0x1fu;
			const uint32_t mant = bits & 0x03ffu;
			uint32_t outBits = 0;
			if (exp == 0u)
			{
				if (mant == 0u)
				{
					outBits = sign;
				}
				else
				{
					int e = -14;
					uint32_t m = mant;
					while ((m & 0x0400u) == 0u)
					{
						m <<= 1;
						--e;
					}
					m &= 0x03ffu;
					outBits = sign | (static_cast<uint32_t>(e + 127) << 23) | (m << 13);
				}
			}
			else if (exp == 31u)
			{
				outBits = sign | 0x7f800000u | (mant << 13);
			}
			else
			{
				outBits = sign | ((exp - 15u + 127u) << 23) | (mant << 13);
			}
			float out = 0.0f;
			std::memcpy(&out, &outBits, sizeof(out));
			return out;
		}

		inline float roundF16(float v)
		{
			return f16BitsToFloat32(float32ToF16Bits(v));
		}

		double modifiedBesselZero(double x)
		{
			const double ax = std::abs(x);
			if (ax < 3.75)
			{
				const double y = (ax / 3.75) * (ax / 3.75);
				return 1.0 + y * (3.5156229 + y * (3.0899424 + y * (1.2067492 + y * (0.2659732 + y * (0.0360768 + y * 0.0045813)))));
			}
			const double y = 3.75 / ax;
			return (std::exp(ax) / std::sqrt(ax)) *
				(0.39894228 + y * (0.01328592 + y * (0.00225319 + y * (-0.00157565 + y * (0.00916281 +
				y * (-0.02057706 + y * (0.02635537 + y * (-0.01647633 + y * 0.00392377))))))));
		}

		double kaiserBeta(double attenuationDb)
		{
			if (attenuationDb > 50.0)
				return 0.1102 * (attenuationDb - 8.7);
			if (attenuationDb >= 21.0)
				return 0.5842 * std::pow(attenuationDb - 21.0, 0.4) + 0.07886 * (attenuationDb - 21.0);
			return 0.0;
		}

		double sinc(double t)
		{
			if (t == 0.0) return 1.0;
			const double pt = PI * t;
			return std::sin(pt) / pt;
		}

		struct FftTables
		{
			uint16_t bitRev[N_FFT]{};
			double twRe[N_FFT / 2]{};
			double twIm[N_FFT / 2]{};
			double hann[N_FFT]{};

			FftTables()
			{
				for (int i = 0; i < N_FFT; ++i)
				{
					uint16_t rev = 0;
					int x = i;
					for (int b = 0; b < 10; ++b)
					{
						rev = static_cast<uint16_t>((rev << 1) | (x & 1));
						x >>= 1;
					}
					bitRev[i] = rev;
					hann[i] = 0.5 * (1.0 - std::cos((2.0 * PI * i) / N_FFT));
				}
				for (int i = 0; i < N_FFT / 2; ++i)
				{
					const double angle = (-2.0 * PI * i) / N_FFT;
					twRe[i] = std::cos(angle);
					twIm[i] = std::sin(angle);
				}
			}
		};

		const FftTables& getFftTables()
		{
			static const FftTables tables;
			return tables;
		}

		void fft1024InPlace(double* re, double* im)
		{
			const auto& tb = getFftTables();
			for (int i = 0; i < N_FFT; ++i)
			{
				const int j = tb.bitRev[i];
				if (j > i)
				{
					std::swap(re[i], re[j]);
					std::swap(im[i], im[j]);
				}
			}
			for (int size = 2; size <= N_FFT; size <<= 1)
			{
				const int half = size >> 1;
				const int step = N_FFT / size;
				for (int start = 0; start < N_FFT; start += size)
				{
					for (int k = 0; k < half; ++k)
					{
						const int tw = k * step;
						const double wr = tb.twRe[tw];
						const double wi = tb.twIm[tw];
						const int i0 = start + k;
						const int i1 = i0 + half;
						const double r1 = re[i1];
						const double m1 = im[i1];
						const double tr = wr * r1 - wi * m1;
						const double ti = wr * m1 + wi * r1;
						const double r0 = re[i0];
						const double m0 = im[i0];
						re[i0] = r0 + tr;
						im[i0] = m0 + ti;
						re[i1] = r0 - tr;
						im[i1] = m0 - ti;
					}
				}
			}
		}

		double hzToMelSlaney(double freq)
		{
			constexpr double fSp = 200.0 / 3.0;
			constexpr double minLogHz = 1000.0;
			constexpr double minLogMel = minLogHz / fSp;
			static const double logStep = std::log(6.4) / 27.0;
			return freq >= minLogHz ? minLogMel + std::log(freq / minLogHz) / logStep : freq / fSp;
		}

		double melToHzSlaney(double mel)
		{
			constexpr double fSp = 200.0 / 3.0;
			constexpr double minLogHz = 1000.0;
			constexpr double minLogMel = minLogHz / fSp;
			static const double logStep = std::log(6.4) / 27.0;
			return mel >= minLogMel ? minLogHz * std::exp(logStep * (mel - minLogMel)) : fSp * mel;
		}

		struct SparseMelBand
		{
			int startBin{ 0 };
			std::vector<double> weights;
		};

		const std::vector<SparseMelBand>& getSlaneyMelBands()
		{
			static const std::vector<SparseMelBand> bands = []() {
				std::vector<double> allFreqs(N_FREQ_BINS);
				const double nyquist = static_cast<double>(TARGET_SAMPLE_RATE / 2);
				for (int i = 0; i < N_FREQ_BINS; ++i)
					allFreqs[i] = (nyquist * i) / (N_FREQ_BINS - 1);

				const double mMin = hzToMelSlaney(F_MIN);
				const double mMax = hzToMelSlaney(F_MAX);
				std::vector<double> fPts(TD_MELS + 2);
				for (int i = 0; i < TD_MELS + 2; ++i)
					fPts[i] = melToHzSlaney(mMin + ((mMax - mMin) * i) / (TD_MELS + 1));

				std::vector<SparseMelBand> out;
				out.reserve(TD_MELS);
				for (int m = 0; m < TD_MELS; ++m)
				{
					const double fLeft = fPts[m];
					const double fMid = fPts[m + 1];
					const double fRight = fPts[m + 2];
					const double dLeft = fMid - fLeft;
					const double dRight = fRight - fMid;
					int start = N_FREQ_BINS;
					int end = -1;
					std::vector<double> dense(N_FREQ_BINS, 0.0);
					for (int k = 0; k < N_FREQ_BINS; ++k)
					{
						const double fk = allFreqs[k];
						const double w = std::max(0.0, std::min((fk - fLeft) / dLeft, (fRight - fk) / dRight));
						if (w > 0.0)
						{
							dense[k] = w;
							start = std::min(start, k);
							end = std::max(end, k);
						}
					}
					if (end >= start)
						out.push_back({ start, std::vector<double>(dense.begin() + start, dense.begin() + end + 1) });
					else
						out.push_back({ 0, {} });
				}
				return out;
			}();
			return bands;
		}

		inline int reflectIndex(int idx, int length)
		{
			if (length <= 1) return 0;
			const int period = 2 * (length - 1);
			int i = idx % period;
			if (i < 0) i += period;
			return i >= length ? period - i : i;
		}
	}

	std::vector<float> downmixInt16ToMonoFloat(const int16_t* samples, uint64_t frames, uint32_t channels)
	{
		if (!samples || frames == 0 || channels == 0)
			return {};
		std::vector<float> mono(static_cast<size_t>(frames));
		const double invScale = 1.0 / (32768.0 * static_cast<double>(channels));
		if (channels == 1)
		{
			for (uint64_t i = 0; i < frames; ++i)
				mono[static_cast<size_t>(i)] = static_cast<float>(samples[i] / 32768.0);
		}
		else if (channels == 2)
		{
			for (uint64_t i = 0; i < frames; ++i)
			{
				const double l = static_cast<double>(samples[i * 2]);
				const double r = static_cast<double>(samples[i * 2 + 1]);
				mono[static_cast<size_t>(i)] = static_cast<float>(0.5 * (l + r) / 32768.0);
			}
		}
		else
		{
			for (uint64_t i = 0; i < frames; ++i)
			{
				double sum = 0.0;
				const uint64_t base = i * channels;
				for (uint32_t ch = 0; ch < channels; ++ch)
					sum += static_cast<double>(samples[base + ch]);
				mono[static_cast<size_t>(i)] = static_cast<float>(sum * invScale);
			}
		}
		return mono;
	}

	std::vector<float> kaiserSincResample(
		const std::vector<float>& input,
		int inRate,
		int outRate,
		const std::atomic<bool>& cancel,
		const ProgressFn& onProgress)
	{
		const int64_t nIn = static_cast<int64_t>(input.size());
		if (nIn == 0 || inRate <= 0 || outRate <= 0)
			return {};

		std::vector<float> samples(static_cast<size_t>(nIn));
		for (int64_t i = 0; i < nIn; ++i)
			samples[static_cast<size_t>(i)] = finiteSample(input[static_cast<size_t>(i)]);

		if (inRate == outRate)
			return samples;

		const int64_t g = std::gcd(outRate, inRate);
		const int64_t up = outRate / g;
		const int64_t down = inRate / g;
		const double filterRate = static_cast<double>(down * outRate);
		const double nyquist = static_cast<double>(std::min(inRate, outRate)) * 0.5;
		const double fp = RESAMPLE_PASSBAND * nyquist;
		const double fs = RESAMPLE_STOPBAND * nyquist;
		const double fc = 0.5 * (fp + fs);
		const int64_t halfLen = static_cast<int64_t>(std::ceil(
			((RESAMPLE_ATTENUATION_DB - 7.95) * filterRate) / (2.285 * 4.0 * PI * (fs - fp))));
		const double beta = kaiserBeta(RESAMPLE_ATTENUATION_DB);
		const double invBesselBeta = 1.0 / modifiedBesselZero(beta);
		const double scale = static_cast<double>(up) * ((2.0 * fc) / filterRate);
		const double freqStep = (2.0 * fc) / filterRate;

		const int64_t nOut = (nIn * up + down - 1) / down;
		std::vector<float> out(static_cast<size_t>(nOut), 0.0f);
		const int64_t jHi = halfLen / up;
		const int64_t jLo = -((halfLen + up - 1) / up);
		const int64_t tapCount = jHi - jLo + 1;

		auto computePhaseTaps = [&](int64_t phase, std::vector<double>& target) {
			for (int64_t idx = 0; idx < tapCount; ++idx)
			{
				const int64_t j = jHi - idx;
				const int64_t n = j * up + phase;
				if (std::llabs(n) > halfLen)
				{
					target[static_cast<size_t>(idx)] = 0.0;
					continue;
				}
				const double r = static_cast<double>(n) / static_cast<double>(halfLen);
				const double radical = 1.0 - r * r;
				const double w = modifiedBesselZero(beta * std::sqrt(std::max(0.0, radical))) * invBesselBeta;
				target[static_cast<size_t>(idx)] = scale * sinc(freqStep * static_cast<double>(n)) * w;
			}
		};

		const bool cachePhases = up <= 512;
		std::vector<std::vector<double>> cachedTaps;
		if (cachePhases)
		{
			cachedTaps.resize(static_cast<size_t>(up));
			for (int64_t p = 0; p < up; ++p)
			{
				cachedTaps[static_cast<size_t>(p)].resize(static_cast<size_t>(tapCount));
				computePhaseTaps(p, cachedTaps[static_cast<size_t>(p)]);
			}
		}
		std::vector<double> scratchTaps(static_cast<size_t>(tapCount));

		auto offsetOf = [&](int64_t k) -> int64_t { return (k * down) / up - jHi; };
		auto phaseOf = [&](int64_t k) -> int64_t { return (k * down) % up; };

		int64_t nextCheck = 0;
		for (int64_t k = 0; k < nOut; )
		{
			if (k >= nextCheck)
			{
				if (cancel.load()) return {};
				if (onProgress) onProgress(static_cast<float>(k) / static_cast<float>(nOut), "Resampling audio...");
				nextCheck = k + 16384;
			}

			const int64_t base0 = offsetOf(k);
			if (cachePhases && k + 3 < nOut && base0 >= 0 && offsetOf(k + 3) + tapCount <= nIn)
			{
				const int64_t b1 = offsetOf(k + 1);
				const int64_t b2 = offsetOf(k + 2);
				const int64_t b3 = offsetOf(k + 3);
				const double* t0 = cachedTaps[static_cast<size_t>(phaseOf(k))].data();
				const double* t1 = cachedTaps[static_cast<size_t>(phaseOf(k + 1))].data();
				const double* t2 = cachedTaps[static_cast<size_t>(phaseOf(k + 2))].data();
				const double* t3 = cachedTaps[static_cast<size_t>(phaseOf(k + 3))].data();
				double a0 = 0.0, a1 = 0.0, a2 = 0.0, a3 = 0.0;
				const float* s = samples.data();
				for (int64_t i = 0; i < tapCount; ++i)
				{
					a0 += t0[i] * s[base0 + i];
					a1 += t1[i] * s[b1 + i];
					a2 += t2[i] * s[b2 + i];
					a3 += t3[i] * s[b3 + i];
				}
				out[static_cast<size_t>(k++)] = static_cast<float>(a0);
				out[static_cast<size_t>(k++)] = static_cast<float>(a1);
				out[static_cast<size_t>(k++)] = static_cast<float>(a2);
				out[static_cast<size_t>(k++)] = static_cast<float>(a3);
				continue;
			}

			const int64_t ph = phaseOf(k);
			const double* taps = nullptr;
			if (cachePhases)
			{
				taps = cachedTaps[static_cast<size_t>(ph)].data();
			}
			else
			{
				computePhaseTaps(ph, scratchTaps);
				taps = scratchTaps.data();
			}
			const int64_t lo = std::max<int64_t>(0, -base0);
			const int64_t hi = std::min<int64_t>(tapCount, nIn - base0);
			double acc = 0.0;
			for (int64_t i = lo; i < hi; ++i)
				acc += taps[i] * samples[static_cast<size_t>(base0 + i)];
			out[static_cast<size_t>(k++)] = static_cast<float>(acc);
		}
		return out;
	}

	LogMelResult computeLogMel(
		const std::vector<float>& mono,
		int sampleRate,
		const std::atomic<bool>& cancel,
		const ProgressFn& onProgress)
	{
		LogMelResult result;
		result.durationS = (sampleRate > 0) ? (static_cast<double>(mono.size()) / static_cast<double>(sampleRate)) : 0.0;
		if (mono.empty() || sampleRate <= 0)
			return result;

		if (onProgress) onProgress(0.05f, "Resampling audio...");
		auto resampled = kaiserSincResample(
			mono,
			sampleRate,
			TARGET_SAMPLE_RATE,
			cancel,
			[&](float f, const char*) {
				if (onProgress) onProgress(0.05f + 0.40f * f, "Resampling audio...");
			});
		if (cancel.load() || resampled.empty())
			return result;

		const int nSamples = static_cast<int>(resampled.size());
		const int frames = 1 + nSamples / HOP_LENGTH;
		result.frames = frames;
		result.mel.assign(static_cast<size_t>(frames) * TD_MELS, 0.0f);

		const int pad = N_FFT / 2;
		double re[N_FFT]{};
		double im[N_FFT]{};
		double mag[N_FREQ_BINS]{};
		constexpr double invNorm = 1.0 / FRAME_NORM;
		const auto& tb = getFftTables();
		const auto& bands = getSlaneyMelBands();

		for (int t = 0; t < frames; ++t)
		{
			if ((t & 255) == 0 && cancel.load())
				return {};
			if (onProgress && (t & 511) == 0)
				onProgress(0.45f + 0.55f * (static_cast<float>(t) / static_cast<float>(frames)), "Computing log-mel spectrogram...");

			const int start = t * HOP_LENGTH - pad;
			if (start >= 0 && start + N_FFT <= nSamples)
			{
				for (int i = 0; i < N_FFT; ++i)
				{
					re[i] = static_cast<double>(finiteSample(resampled[start + i])) * tb.hann[i];
					im[i] = 0.0;
				}
			}
			else
			{
				for (int i = 0; i < N_FFT; ++i)
				{
					const int ri = reflectIndex(start + i, nSamples);
					re[i] = static_cast<double>(finiteSample(resampled[ri])) * tb.hann[i];
					im[i] = 0.0;
				}
			}

			fft1024InPlace(re, im);
			for (int k = 0; k < N_FREQ_BINS; ++k)
				mag[k] = std::hypot(re[k], im[k]) * invNorm;

			float* outRow = result.mel.data() + static_cast<size_t>(t) * TD_MELS;
			for (int b = 0; b < TD_MELS; ++b)
			{
				const auto& band = bands[static_cast<size_t>(b)];
				double sum = 0.0;
				const int nw = static_cast<int>(band.weights.size());
				for (int j = 0; j < nw; ++j)
					sum += mag[band.startBin + j] * band.weights[static_cast<size_t>(j)];
				const float val = static_cast<float>(std::log1p(LOG_MULTIPLIER * sum));
				outRow[b] = roundF16(val);
			}
		}

		if (onProgress) onProgress(1.0f, "Computing log-mel spectrogram...");
		return result;
	}
}
