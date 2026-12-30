// Copyright (C) 2026 Kyle Chang (ported from next-sekai-editor-experiments)
// Licensed under the GNU AGPL-3.0-or-later; see Licenses/NextSekaiTempoDetect-AGPL-3.0-or-later.txt.
#pragma once

#include "TempoDetectTypes.h"
#include <memory>
#include <string>
#include <vector>

namespace MikuMikuWorld::TempoDetect
{
	class GLTempoInferenceSession
	{
	  public:
		enum class StepResult : int
		{
			Running = 0,
			Done = 1,
			Error = 2
		};

		GLTempoInferenceSession();
		~GLTempoInferenceSession();

		GLTempoInferenceSession(const GLTempoInferenceSession&) = delete;
		GLTempoInferenceSession& operator=(const GLTempoInferenceSession&) = delete;

		bool begin(const std::vector<float>& mel, int frames, const ModelBundle& bundle, std::string& outError);
		StepResult step(double maxBudgetMs, float& outFraction, std::string& outError);
		InferenceLogits takeLogits();
		void dispose();

	  private:
		struct Impl;
		std::unique_ptr<Impl> impl;
	};
}
