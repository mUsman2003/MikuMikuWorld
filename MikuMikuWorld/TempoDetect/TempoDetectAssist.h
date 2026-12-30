// Copyright (C) 2026 Kyle Chang (ported from next-sekai-editor-experiments)
// Licensed under the GNU AGPL-3.0-or-later; see Licenses/NextSekaiTempoDetect-AGPL-3.0-or-later.txt.
#pragma once

#include "TempoDetectTypes.h"
#include "../TimingEditorWindow.h"
#include <string>

namespace MikuMikuWorld::TempoDetect
{
	struct FitSectionSummary
	{
		int matchedBeats{ 0 };
		int clickCount{ 0 };
		int peakCount{ 0 };
		bool hasMedianError{ false };
		double medianErrorMs{ 0.0 };
		bool downbeatMismatch{ false };
	};

	struct FitModelResult
	{
		bool ok{ false };
		std::string reason;
		int sectionIndex{ 0 };
		TimingDraft previewDraft{};
		double fittedBpm{ 0.0 };
		FitSectionSummary summary{};
	};

	TimingDraft mapDetectedTimingToDraft(const CachedTimingModel& model, double durationS, int& nextAnchorId);

	FitSectionSummary checkFitWithModel(
		const TimingDraft& draft,
		int sectionIndex,
		const CachedTimingModel& model,
		double durationS,
		bool includeTransition = false);

	FitModelResult previewFitSectionWithModel(
		const TimingDraft& draft,
		int sectionIndex,
		const CachedTimingModel& model,
		double durationS,
		bool lockLaterSections,
		bool hasContent,
		int& nextAnchorId);
}
