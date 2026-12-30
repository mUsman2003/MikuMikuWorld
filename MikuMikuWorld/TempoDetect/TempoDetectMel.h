// Copyright (C) 2026 Kyle Chang (ported from next-sekai-editor-experiments)
// Licensed under the GNU AGPL-3.0-or-later; see Licenses/NextSekaiTempoDetect-AGPL-3.0-or-later.txt.
#pragma once

#include "TempoDetectTypes.h"
#include <atomic>
#include <cstdint>
#include <vector>

namespace MikuMikuWorld::TempoDetect
{
	std::vector<float> downmixInt16ToMonoFloat(const int16_t* samples, uint64_t frames, uint32_t channels);

	std::vector<float> kaiserSincResample(
		const std::vector<float>& input,
		int inRate,
		int outRate,
		const std::atomic<bool>& cancel,
		const ProgressFn& onProgress);

	LogMelResult computeLogMel(
		const std::vector<float>& mono,
		int sampleRate,
		const std::atomic<bool>& cancel,
		const ProgressFn& onProgress);
}
